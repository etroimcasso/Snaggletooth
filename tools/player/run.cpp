#include "player/run.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "SDL3/SDL.h"
#include "player/default_snagpad.h"
#include "player/display.h"
#include "player/interlace.h"
#include "player/pads.h"
#include "player/panel.h"
#include "player/panel_sdl.h"
#include "player/pause.h"
#include "snaggletooth/snes/cartridge.h"
#include "snaggletooth/snes/video_frame.h"
#include "spc/wav_writer.h"
#include "video/avi_writer.h"

namespace snaggletooth::player {
namespace {

// The DSP's own rate and shape, which the playback device is asked for directly so
// nothing resamples what the machine made.
constexpr int kSampleRate = 32000;
constexpr int kChannels = 2;
constexpr int kBytesPerSample = kChannels * static_cast<int>(sizeof(std::int16_t));

// The rate a frame's interval works out to, in thousandths of a frame a second, so a
// rate is reported exactly without leaving the integers.
[[nodiscard]] std::uint64_t milliFps(std::uint64_t nanos, std::uint64_t frames) {
  if (nanos == 0u) return 0u;
  return frames * 1000u * kNanosPerSecond / nanos;
}

// A rate the tool holds as a ratio, in the same thousandths a measured one is
// reported in, so the rate a run is held to and the rate it achieves read alike.
[[nodiscard]] std::uint64_t milliFps(FrameRate rate) {
  if (!isRate(rate)) return 0u;
  return (rate.numerator * 1000u + rate.denominator / 2u) / rate.denominator;
}

[[nodiscard]] std::string rateText(std::uint64_t milli) {
  char text[32];
  std::snprintf(text, sizeof(text), "%llu.%03llu", static_cast<unsigned long long>(milli / 1000u),
                static_cast<unsigned long long>(milli % 1000u));
  return text;
}

bool readFile(const std::filesystem::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return true;
}

// ---- the disassembly's commands ----------------------------------------------------

// A process the player started, put under the player's own thread's class: the
// lowest nice value on macOS and Linux, below-normal on Windows.
void lowerProcess(Sint64 pid) {
#if defined(_WIN32)
  const HANDLE process = OpenProcess(PROCESS_SET_INFORMATION, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) return;
  SetPriorityClass(process, BELOW_NORMAL_PRIORITY_CLASS);
  CloseHandle(process);
#else
  setpriority(PRIO_PROCESS, static_cast<id_t>(pid), 19);
#endif
}

// The disassembly's hook for its two commands: the command started with the
// player's own standard output and error, lowered when asked, and waited for.
// Nothing when it could not be started.
std::optional<int> runCommand(const std::vector<std::string>& arguments, bool lowered) {
  std::vector<const char*> argv;
  argv.reserve(arguments.size() + 1u);
  for (const std::string& argument : arguments) argv.push_back(argument.c_str());
  argv.push_back(nullptr);
  SDL_Process* const process = SDL_CreateProcess(argv.data(), false);
  if (process == nullptr) return std::nullopt;
  if (lowered) {
    const Sint64 pid = SDL_GetNumberProperty(SDL_GetProcessProperties(process), SDL_PROP_PROCESS_PID_NUMBER, 0);
    if (pid > 0) lowerProcess(pid);
  }
  int status = 0;
  const bool waited = SDL_WaitProcess(process, true, &status);
  SDL_DestroyProcess(process);
  if (!waited) return std::nullopt;
  return status;
}

// What ends a process the close refuses to end, as the close's answer names it.
std::string howToEndThePlayer() {
#if defined(_WIN32)
  return "Task Manager's End Task";
#else
  return "kill -9 " + std::to_string(getpid());
#endif
}

[[nodiscard]] PadFamily familyOf(SDL_GamepadType type) {
  switch (type) {
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
      return PadFamily::Nintendo;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
      return PadFamily::Sony;
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
      return PadFamily::Xbox;
    case SDL_GAMEPAD_TYPE_GAMECUBE:
      return PadFamily::GameCube;
    case SDL_GAMEPAD_TYPE_STANDARD:
      return PadFamily::Standard;
    default:
      return PadFamily::Unknown;
  }
}

// The four letters this pad prints at its four face positions. A pad that prints
// something else there — a cross, a circle — prints none of these, which is an
// ordinary answer: it is read by its positions instead.
[[nodiscard]] FaceLabels labelsOf(SDL_Gamepad* pad) {
  const auto letter = [pad](SDL_GamepadButton at) {
    switch (SDL_GetGamepadButtonLabel(pad, at)) {
      case SDL_GAMEPAD_BUTTON_LABEL_A: return FaceLabel::A;
      case SDL_GAMEPAD_BUTTON_LABEL_B: return FaceLabel::B;
      case SDL_GAMEPAD_BUTTON_LABEL_X: return FaceLabel::X;
      case SDL_GAMEPAD_BUTTON_LABEL_Y: return FaceLabel::Y;
      default: return FaceLabel::None;
    }
  };
  return FaceLabels{{letter(SDL_GAMEPAD_BUTTON_SOUTH), letter(SDL_GAMEPAD_BUTTON_EAST),
                             letter(SDL_GAMEPAD_BUTTON_WEST), letter(SDL_GAMEPAD_BUTTON_NORTH)}};
}

[[nodiscard]] PadInput readPad(SDL_Gamepad* pad) {
  constexpr std::pair<PadButton, SDL_GamepadButton> kButtons[] = {
      {PadButton::South, SDL_GAMEPAD_BUTTON_SOUTH},
      {PadButton::East, SDL_GAMEPAD_BUTTON_EAST},
      {PadButton::West, SDL_GAMEPAD_BUTTON_WEST},
      {PadButton::North, SDL_GAMEPAD_BUTTON_NORTH},
      {PadButton::DpadUp, SDL_GAMEPAD_BUTTON_DPAD_UP},
      {PadButton::DpadDown, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
      {PadButton::DpadLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
      {PadButton::DpadRight, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
      {PadButton::LeftShoulder, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
      {PadButton::RightShoulder, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
      {PadButton::Start, SDL_GAMEPAD_BUTTON_START},
      {PadButton::Back, SDL_GAMEPAD_BUTTON_BACK},
      {PadButton::Guide, SDL_GAMEPAD_BUTTON_GUIDE},
      {PadButton::LeftStickClick, SDL_GAMEPAD_BUTTON_LEFT_STICK},
      {PadButton::RightStickClick, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
  };
  constexpr std::pair<PadAxis, SDL_GamepadAxis> kAxes[] = {
      {PadAxis::LeftX, SDL_GAMEPAD_AXIS_LEFTX},
      {PadAxis::LeftY, SDL_GAMEPAD_AXIS_LEFTY},
      {PadAxis::RightX, SDL_GAMEPAD_AXIS_RIGHTX},
      {PadAxis::RightY, SDL_GAMEPAD_AXIS_RIGHTY},
      {PadAxis::LeftTrigger, SDL_GAMEPAD_AXIS_LEFT_TRIGGER},
      {PadAxis::RightTrigger, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
  };

  PadInput input;
  for (const auto& [ours, theirs] : kButtons) input.press(ours, SDL_GetGamepadButton(pad, theirs));
  for (const auto& [ours, theirs] : kAxes) {
    input.move(ours, static_cast<float>(SDL_GetGamepadAxis(pad, theirs)) / 32767.0f);
  }
  return input;
}

}  // namespace

// Where the player keeps a person's files. The platform is asked — the one call
// that decides it, on every OS, with no path of ours written down anywhere — and
// the environment replaces the answer whole for anyone who wants their files
// somewhere else.
std::optional<std::filesystem::path> userFilesRoot(std::string& error) {
  // The windowing library's own reader rather than the standard one: what the C
  // library offers here is deprecated on one of the platforms this builds for, and
  // the player already has a portable answer linked into it.
  if (const char* elsewhere = SDL_getenv("SNAGGLETOOTH_USER_FILES");
      elsewhere != nullptr && *elsewhere != '\0') {
    return std::filesystem::path(elsewhere);
  }
  // An empty organization puts the directory at the top of the platform's per-user
  // data location rather than in a folder named for an organization.
  char* const answered = SDL_GetPrefPath("", "Snaggletooth");
  if (answered == nullptr) {
    error = SDL_GetError();
    return std::nullopt;
  }
  std::filesystem::path root(answered);
  SDL_free(answered);
  return root;
}

namespace {

// A key name as the keyboard's own scancode, as SDL names keys; nothing for a name
// SDL does not know.
std::optional<KeyId> keyIdFor(std::string_view name) {
  const SDL_Scancode code = SDL_GetScancodeFromName(std::string(name).c_str());
  if (code == SDL_SCANCODE_UNKNOWN) return std::nullopt;
  return static_cast<KeyId>(code);
}

}  // namespace

std::string chordText(const Chord& chord) {
  const bool mac = thisKeyboard() == KeyboardKind::Mac;
  std::string text;
  if ((chord.modifiers & kModifierCmd) != 0u) text += mac ? "Cmd+" : "Super+";
  if ((chord.modifiers & kModifierCtrl) != 0u) text += "Ctrl+";
  if ((chord.modifiers & kModifierAlt) != 0u) text += mac ? "Option+" : "Alt+";
  if ((chord.modifiers & kModifierShift) != 0u) text += "Shift+";
  return text + SDL_GetScancodeName(static_cast<SDL_Scancode>(chord.key));
}

std::optional<HotkeyMap> hotkeysFor(const std::string& configPath, std::string& error) {
  const std::optional<PadConfig> shipped = parsePadConfig(kDefaultPadConfig, error);
  if (!shipped) return std::nullopt;
  std::string filesError;
  const std::optional<std::filesystem::path> root = userFilesRoot(filesError);
  const std::optional<UserFiles> files = root ? std::optional<UserFiles>(UserFiles(*root)) : std::nullopt;
  const std::string path = chooseConfigPath(configPath, files ? &*files : nullptr);
  PadConfig config = *shipped;
  if (!path.empty()) {
    std::string text;
    if (!readFile(path, text)) {
      error = "cannot open " + path;
      return std::nullopt;
    }
    const std::optional<PadConfig> theirs = parsePadConfig(text, error);
    if (!theirs) return std::nullopt;
    config = *theirs;
    fillFrom(config, *shipped);
  }
  const std::optional<KeyboardMap> keys = resolveKeyboard(config, keyIdFor, error);
  if (!keys) return std::nullopt;
  return resolveHotkeys(config, *keys, thisKeyboard(), keyIdFor, error);
}

// ---- the devices -------------------------------------------------------------------
// Every call into the windowing library that reads an input is in this class. What it
// hands out is a controller per port, which is what the machine takes.
class Devices {
 public:
  ~Devices() {
    for (const Pad& pad : pads_) SDL_CloseGamepad(pad.handle);
  }

  Devices() = default;
  Devices(const Devices&) = delete;
  Devices& operator=(const Devices&) = delete;

  // Resolves the configuration against this keyboard. The key names are the only
  // thing about a keyboard the mapping cannot know, so they are looked up here.
  [[nodiscard]] bool configure(PadConfig config, bool quiet, std::string& error) {
    config_ = std::move(config);
    const std::optional<KeyboardMap> keys = resolveKeyboard(config_, keyIdFor, error);
    if (!keys) return false;
    const std::optional<HotkeyMap> hotkeys =
        resolveHotkeys(config_, *keys, thisKeyboard(), keyIdFor, error);
    if (!hotkeys) return false;
    keyboard_ = *keys;
    hotkeys_ = *hotkeys;
    quiet_ = quiet;
    return true;
  }

  // Whether `key`, pressed with `held`, is a chord the configuration gives to the
  // console's reset button, or to the pause chord. Left and right of a modifier are
  // one, and the locks are no part of a chord.
  [[nodiscard]] bool isReset(KeyId key, SDL_Keymod held) const {
    return pressed(hotkeys_.reset, key, modifiersOf(held));
  }
  [[nodiscard]] bool isPause(KeyId key, SDL_Keymod held) const {
    return pressed(hotkeys_.pause, key, modifiersOf(held));
  }
  // The pause chord as the person presses it, for the panel: the first one the
  // configuration gives, its modifiers and its key as the keyboard names them —
  // `Cmd+P` on a Mac, `Ctrl+P` elsewhere by default. Empty where none is given.
  [[nodiscard]] std::string pauseChordText() const {
    if (hotkeys_.pause.empty()) return {};
    return chordText(hotkeys_.pause.front());
  }
  [[nodiscard]] const HotkeyMap& hotkeys() const noexcept { return hotkeys_; }
  // `key` pressed with `held`, as a chord.
  [[nodiscard]] static Chord chordOf(KeyId key, SDL_Keymod held) { return Chord{.modifiers = modifiersOf(held), .key = key}; }

  // The keyboard drives its port only while `window` has the keyboard focus; with
  // none, while any of the application's windows has it.
  void needFocus(SDL_Window* window) noexcept { focus_ = window; }

  void opened(SDL_JoystickID id) {
    // A pad taken already, connected before the game opened, is not taken twice.
    for (const Pad& pad : pads_) {
      if (pad.id == id) return;
    }
    SDL_Gamepad* handle = SDL_OpenGamepad(id);
    if (handle == nullptr) {
      std::cerr << "a controller could not be opened: " << SDL_GetError() << "\n";
      return;
    }
    const PadFamily family = familyOf(SDL_GetGamepadType(handle));
    const GamepadMap map = resolve(config_, family, labelsOf(handle));
    const std::optional<snaggletooth::JoypadPort> port = ports_.plug(static_cast<int>(id), map.port);
    const char* name = SDL_GetGamepadName(handle);
    if (!quiet_) {
      std::cerr << (port ? (*port == snaggletooth::JoypadPort::One ? "port 1: " : "port 2: ")
                         : "no free port: ")
                << "a " << padFamilyName(family) << " pad"
                << (name != nullptr ? std::string(", ") + name : std::string()) << "\n";
      if (map.unprintedLabel) {
        std::cerr << "  its configuration names a letter this pad does not print;"
                     " nothing is held by it\n";
      }
    }
    if (!port) {
      SDL_CloseGamepad(handle);
      return;
    }
    pads_.push_back(Pad{.id = id, .handle = handle, .map = map, .port = *port});
  }

  void closed(SDL_JoystickID id) {
    for (std::size_t i = 0; i < pads_.size(); ++i) {
      if (pads_[i].id != id) continue;
      if (!quiet_) {
        std::cerr << "port " << (pads_[i].port == snaggletooth::JoypadPort::One ? 1 : 2)
                  << ": the pad was pulled out\n";
      }
      SDL_CloseGamepad(pads_[i].handle);
      pads_.erase(pads_.begin() + static_cast<std::ptrdiff_t>(i));
      break;
    }
    ports_.unplug(static_cast<int>(id));
  }

  // What each port holds now: the keyboard on its own port, every pad on the port it
  // took, and a port with neither left empty — which a program reads as an empty
  // socket rather than as a controller holding nothing.
  [[nodiscard]] std::optional<snaggletooth::Joypad> port(snaggletooth::JoypadPort which) {
    std::optional<snaggletooth::Joypad> held;
    if (keyboard_.port == which) held = keysDown();
    for (const Pad& pad : pads_) {
      if (pad.port != which) continue;
      const snaggletooth::Joypad from = padFromGamepad(readPad(pad.handle), pad.map);
      held = held ? either(*held, from) : from;
    }
    return held;
  }

 private:
  struct Pad {
    SDL_JoystickID id;
    SDL_Gamepad* handle;
    GamepadMap map;
    snaggletooth::JoypadPort port;
  };

  [[nodiscard]] static std::uint8_t modifiersOf(SDL_Keymod held) {
    unsigned modifiers = 0;
    if ((held & SDL_KMOD_GUI) != 0) modifiers |= kModifierCmd;
    if ((held & SDL_KMOD_CTRL) != 0) modifiers |= kModifierCtrl;
    if ((held & SDL_KMOD_ALT) != 0) modifiers |= kModifierAlt;
    if ((held & SDL_KMOD_SHIFT) != 0) modifiers |= kModifierShift;
    return static_cast<std::uint8_t>(modifiers);
  }

  [[nodiscard]] snaggletooth::Joypad keysDown() const {
    std::vector<KeyId> down;
    if (focus_ == nullptr || SDL_GetKeyboardFocus() == focus_) {
      int count = 0;
      const bool* state = SDL_GetKeyboardState(&count);
      for (int code = 0; code < count; ++code) {
        if (state[code]) down.push_back(static_cast<KeyId>(code));
      }
    }
    return padFromKeyboard(down, keyboard_);
  }

  PadConfig config_;
  SDL_Window* focus_ = nullptr;  // the window that must have the keyboard for it to drive a pad; null for any
  KeyboardMap keyboard_;
  HotkeyMap hotkeys_;
  PortAssignment ports_;
  std::vector<Pad> pads_;
  bool quiet_ = false;
};

// The default playback device, taking the DSP's frames as they are made. A tool
// that could not open one still runs — the machine is the point and the picture is
// still there — so every method is safe on a sink that never opened.
class Sound {
 public:
  ~Sound() {
    if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
  }

  Sound(const Sound&) = delete;
  Sound& operator=(const Sound&) = delete;
  Sound() = default;

  // Opens the device and starts it, telling it the rate the run delivers samples at
  // — the DSP's own where the run is held to the console, a shade under it where the
  // run is held to a slower panel. Says why it could not rather than failing the run.
  void open(int rate) {
    // How far the sound may run ahead of the speakers before a chunk is left out: a
    // quarter of a second, which is latency a person notices. The machine is paced to a
    // frame interval and the device consumes at its own crystal, so the two drift apart
    // slowly; dropping a chunk costs a tenth of a frame of sound and puts the queue back
    // where it belongs.
    bound_ = rate * kBytesPerSample / 4;
    const SDL_AudioSpec spec{.format = SDL_AUDIO_S16, .channels = kChannels, .freq = rate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream_ == nullptr) {
      std::cerr << "no sound: " << SDL_GetError() << "\n";
      return;
    }
    SDL_ResumeAudioStreamDevice(stream_);
  }

  // The frames the machine has just made, handed to the device — unless the sound
  // already queued has run far enough ahead of the speakers that keeping this chunk
  // would only add to the delay.
  void put(const std::vector<snaggletooth::StereoFrame>& frames) {
    if (stream_ == nullptr || frames.empty()) return;
    if (SDL_GetAudioStreamQueued(stream_) > bound_) return;
    SDL_PutAudioStreamData(stream_, frames.data(),
                           static_cast<int>(frames.size() * sizeof(snaggletooth::StereoFrame)));
  }

  // The stream told it arrives at `rate` and played `ratio` times as fast, its
  // pitch with it; the queue's bound stays a quarter of a second of what plays.
  void retune(int rate, float ratio) {
    bound_ = static_cast<int>(static_cast<float>(rate * kBytesPerSample / 4) * ratio);
    if (stream_ == nullptr) return;
    const SDL_AudioSpec spec{.format = SDL_AUDIO_S16, .channels = kChannels, .freq = rate};
    SDL_SetAudioStreamFormat(stream_, &spec, nullptr);
    SDL_SetAudioStreamFrequencyRatio(stream_, ratio);
  }

  // The device closed; `put` then keeps nothing.
  void close() {
    if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
  }
  [[nodiscard]] bool opened() const noexcept { return stream_ != nullptr; }

 private:
  SDL_AudioStream* stream_ = nullptr;
  int bound_ = 0;
};

// The window's picture, the recording and the table, all fed by the frames the
// machine finishes. It is the machine's frame observer, so every one of them arrives
// here as the beam wraps, and the run is held to the console's rate before the next
// begins. Under --gpu-ppu it is the machine's timeline observer instead, told of each
// frame once the device has drawn it, and the window shows the device's texture;
// under --gpu-verify it is both, and compares the two pictures of each frame.
class Player final : public snaggletooth::FrameObserver, public snaggletooth::PpuTimelineObserver {
 public:
  Player(Snes& machine, snaggletooth::Region region, const snaggletooth::disasm::InputScript& script,
         bool scripted, Devices& devices, unsigned scale, Vsync vsync, bool unthrottled,
         Interlace interlace, SdlGpuDevice* gpu, bool gpuVerify, const std::string& title,
         const SessionHooks& hooks)
      : hooks_(hooks),
        machine_(machine),
        deadline_(region),
        clock_(snaggletooth::consoleClock(region)),
        script_(script),
        scripted_(scripted),
        devices_(devices),
        scale_(scale),
        vsync_(vsync),
        unthrottled_(unthrottled),
        weaver_(interlace),
        interlace_(interlace),
        gpu_(gpu),
        gpuVerify_(gpuVerify),
        pacing_{.rate = consoleFrameRate(clock_), .locked = false},
        title_(title) {}

  // The renderer and the texture are destroyed and the GPU device gives the window
  // back; the window itself is the host's.
  ~Player() override {
    // The panel first: it draws through the renderer or the device's window.
    panelHost_.reset();
    if (texture_ != nullptr) SDL_DestroyTexture(texture_);
    if (renderer_ != nullptr) SDL_DestroyRenderer(renderer_);
    if (gpu_ != nullptr) gpu_->releaseWindow();
  }

  Player(const Player&) = delete;
  Player& operator=(const Player&) = delete;

  // Draws into `window`, which the host made at a progressive frame's size times the
  // scale; `show` resizes it to each frame's own shape as frames arrive, so the first
  // interlaced or hi-res frame grows the window to fit. The texture is as large as the
  // largest picture and each frame fills the part it has; the window is always the
  // frame's own pixels times the scale, so the present scales by a whole number and
  // never combs. A window handed over hidden is shown once the renderer is made. Under
  // --gpu-ppu the window is the GPU device's, claimed for its presents, and there is no
  // renderer or texture here. False, with `error` the line the run prints, where the
  // window cannot be drawn into.
  [[nodiscard]] bool open(SDL_Window* window, std::string& error) {
    window_ = window;
    if (gpu_ == nullptr) {
      renderer_ = SDL_CreateRenderer(window_, nullptr);
      if (renderer_ == nullptr) {
        error = std::string("cannot open a window: ") + SDL_GetError();
        return false;
      }
      if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_HIDDEN) != 0u) SDL_ShowWindow(window_);
    }
    windowSize_ = windowSize(kWidth, kShortHeight, scale_);
    // A window opened from a terminal does not take the keyboard on every platform,
    // and a run nobody can press a button on is not a run. Asking for it is one call
    // and costs nothing where it was already focused.
    SDL_RaiseWindow(window_);
    if (gpu_ == nullptr) {
      // Tall enough for a woven interlaced frame, which is twice a field's height; a
      // progressive frame uses the top rows and leaves the rest.
      texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                   static_cast<int>(kTextureWidth), static_cast<int>(kTextureHeight));
      if (texture_ == nullptr) {
        error = std::string("cannot make a texture: ") + SDL_GetError();
        return false;
      }
      SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_NEAREST);
    }
    if (unthrottled_) {
      // Vsync off explicitly, since the SDL_RENDER_VSYNC hint can open a renderer with
      // it on; and the window presented no faster than the panel refreshes, because on
      // macOS the Metal layer hands out a drawable once per refresh whether or not the
      // present is asked to wait for one, so a present past that rate blocks until the
      // next drawable and the run is held to the display by the very wait it asked not
      // to make. The frames between presents are emulated, recorded and counted, and
      // not drawn (`unthrottledShowRate`).
      if (renderer_ != nullptr) SDL_SetRenderVSync(renderer_, 0);
      showEvery_ = FramePace(unthrottledShowRate(consoleFrameRate(clock_), panelRate())).wholeNanos();
    } else {
      holdToPanel();
    }
    if (gpu_ != nullptr) {
      std::string refused;
      if (!gpu_->claim(window_, pacing_.locked && !unthrottled_, refused)) {
        error = "the GPU device cannot present to the window: " + refused;
        return false;
      }
    }
    // A host that draws over the picture has the window's context from the start.
    if (hooks_.overlay && !makeHost(error)) return false;
    started_ = SDL_GetTicksNS();
    lastFrame_ = started_;
    resumed_ = started_;
    firstFrameEnd_ = started_;
    titleAt_ = started_;
    anchor_ = started_;
    return true;
  }

  // The speed the run takes at the next frame's end, where its deadlines are
  // counted from again; `applied` is told the speed once it is taken.
  void setSpeed(Speed speed) { pendingSpeed_ = speed; }
  void setSpeedListener(std::function<void(const Speed&)> applied) { speedApplied_ = std::move(applied); }

  // The window at `scale` times the frame's shape now, and the panel's text with it.
  void setScale(unsigned scale) {
    scale = std::max(scale, 1u);
    if (scale == scale_) return;
    const unsigned width = windowSize_.width / scale_;
    const unsigned height = windowSize_.height / scale_;
    scale_ = scale;
    sizeWindow(windowSize(width, height, scale_));
    if (panelHost_ != nullptr) panelHost_->scaleText(panelTextScale(scale_));
  }

  // The reset button. A run that is read from a script or written to one has no
  // word for it — a script is pads and frames — so there the button is left alone,
  // and the run says so the first time it is pressed.
  void pressReset() {
    if (!scripted_ && scriptAt_.empty()) {
      resetAsked_ = true;
      return;
    }
    if (!resetRefused_) {
      std::cerr << "reset: a recorded run has no word for the reset button; it is left alone\n";
    }
    resetRefused_ = true;
  }

  // Records what the run draws and what each frame costs, into `directory` under
  // `stem`, and the run's buttons to `script`. Without it the run is the window alone.
  // The recording is opened on the first frame, at that frame's shape; a run whose
  // picture changes shape is laid out at its largest as the recording closes.
  void record(const std::filesystem::path& directory, const std::string& stem,
              const std::filesystem::path& script) {
    recordAt_ = directory / (stem + ".avi");
    scriptAt_ = script;
    table_.open(directory / (stem + ".csv"));
    if (table_) {
      table_ << "frame,wall_ns,emulated_ns,master,dots,milli_fps,mean_milli_fps,gpu_ns\n";
    } else {
      std::cerr << "cannot write the table; the run goes on without one\n";
    }
  }

  // Which rate the run is held to, and whether that rate is the panel's.
  [[nodiscard]] Pacing pacing() const noexcept { return pacing_; }

  [[nodiscard]] bool closed() const noexcept { return closed_; }
  // The game is ended as the window's close button ends it.
  void requestClose() noexcept {
    closed_ = true;
    ++closeAsks_;
  }

  // Whether the reset button was pressed since this last said so.
  [[nodiscard]] bool takeReset() noexcept { return std::exchange(resetAsked_, false); }
  // Whether the pause chord was pressed since this last said so.
  [[nodiscard]] bool takePause() noexcept { return std::exchange(pauseAsked_, false); }
  // The requests to close the window system made since this last said so: the
  // window's close button, Command-Q, the dock.
  [[nodiscard]] unsigned takeCloseAsks() noexcept { return std::exchange(closeAsks_, 0u); }

  // Asks the window system to draw the eye to the window until it has the focus.
  void attention() { SDL_FlashWindow(window_, SDL_FLASH_UNTIL_FOCUSED); }

  // Everything the title says after the game's name, asked for each time the
  // title is set, with what the title would say there by itself (the rate, or a
  // stop's phrase), the steady clock, and the characters the title has room for
  // after the name (`titleRoom`). None unless a run disassembles as it plays.
  void setTitleExtra(std::function<std::string(const std::string& lead, std::uint64_t nanos, std::size_t room)> extra) {
    titleExtra_ = std::move(extra);
  }

  // Told each pad as it is presented to the machine, a port at a time, from
  // inside the frame report and at frame zero. None unless a run disassembles
  // as it plays.
  void setPadListener(
      std::function<void(snaggletooth::JoypadPort, const std::optional<snaggletooth::Joypad>&)> listener) {
    padListener_ = std::move(listener);
  }

  // Under --disasm: the panel each stop and the close draw over the picture
  // (`panel.h`), made over the open window. `look` gives the panel at each pass
  // and `act` takes what the person did in it. False with `error` set where Dear
  // ImGui's backends do not start over the window.
  [[nodiscard]] bool openPanel(std::function<PanelModel()> look,
                               std::function<void(const PanelActions&)> act, std::string& error) {
    if (panelHost_ == nullptr && !makeHost(error)) return false;
    panelLook_ = std::move(look);
    panelAct_ = std::move(act);
    return true;
  }

  // The rate the title last showed, `60.1 fps`; empty before the first.
  [[nodiscard]] const std::string& rate() const noexcept { return rate_; }

  // One pass of a stop or of the close, while the machine runs nothing: the events;
  // where a panel is open, the panel drawn over the last picture with the host's
  // overlay under it, presented every pass, and what the person did in it handed
  // on; with none, the last picture presented again with the host's overlay every
  // pass where there is one, and where the window was exposed where there is not; and the title set to `status`
  // beside the game's name when it changed and half a second has passed since it
  // was last set. The first pass after `held` sets it at once.
  void stoppedPass(const std::string& status) {
    panelUp_ = static_cast<bool>(panelLook_);
    pump();
    const bool exposed = std::exchange(exposed_, false);
    const bool overlaid = beginOverlay();
    if (panelUp_) {
      if (!overlaid) panelHost_->begin();
      const PanelActions did = drawPanel(panelLook_(), panelEdits_);
      presentAgain(true);
      panelAct_(did);
    } else if (overlaid || exposed) {
      presentAgain(overlaid);
    }
    const std::uint64_t now = SDL_GetTicksNS();
    if (now - stoppedTitleAt_ >= kNanosPerSecond / 2u) {
      std::string text = title_;
      if (titleExtra_) {
        text += " — " + titleExtra_(status, now, titleRoom());
      } else if (!status.empty()) {
        text += " — " + status;
      }
      if (text != stoppedTitle_) SDL_SetWindowTitle(window_, text.c_str());
      stoppedTitle_ = text;
      stoppedTitleAt_ = now;
    }
  }

  // A stop of `nanos` is over: the pacing, the table's two times and the mean rate
  // are moved past it, so none of them carries it. A stop runs no cycle, so the
  // machine's own time is untouched.
  void held(std::uint64_t nanos) {
    started_ += nanos;
    anchor_ += nanos;
    lastFrame_ += nanos;
    resumed_ += nanos;
    titleAt_ += nanos;
    if (frames_ >= 1u) heldNanos_ += nanos;
    stoppedTitle_.clear();
    stoppedTitleAt_ = 0;
    if (panelUp_) {
      // The panel is gone while the game runs: its fields take the ceilings again at
      // the next stop, and the window's text input and cursor are the game's again.
      panelUp_ = false;
      panelEdits_.seeded = false;
      SDL_StopTextInput(window_);
      SDL_SetCursor(SDL_GetDefaultCursor());
    }
  }
  [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
  // The picture lines over the run, as the machine counted them in each frame
  // report: taken from the frame before, drawn, and the drawn lines that disagreed
  // with the record under the verification mode.
  [[nodiscard]] std::uint64_t linesReused() const noexcept { return linesReused_; }
  [[nodiscard]] std::uint64_t linesDrawn() const noexcept { return linesDrawn_; }
  [[nodiscard]] std::uint64_t mismatches() const noexcept { return mismatches_; }
  // Under --gpu-verify: the frames compared, the frames whose pixels differed, the
  // frames whose shape differed, and the first pixel that differed as frame:line:x.
  [[nodiscard]] std::uint64_t gpuCompared() const noexcept { return gpuCompared_; }
  [[nodiscard]] std::uint64_t gpuDiffered() const noexcept { return gpuDiffered_; }
  [[nodiscard]] std::uint64_t gpuShapesDiffered() const noexcept { return gpuShapesDiffered_; }
  [[nodiscard]] const std::string& gpuFirstDifference() const noexcept { return gpuFirst_; }
  // The rate the run actually held, measured from the end of the first frame: that
  // first one carries opening a window, a device and a cartridge, and a mean that
  // includes it describes the startup rather than the run. The game's stops are not
  // part of it.
  [[nodiscard]] std::uint64_t meanMilliFps() const {
    if (frames_ < 2u) return 0u;
    return milliFps(lastFrame_ - firstFrameEnd_ - heldNanos_, frames_ - 1u);
  }

  void frame(const VideoFrame& picture) override {
    if (gpu_ != nullptr) {
      // Under --gpu-verify the machine's own frame is kept until the timeline report of
      // the same cycle, where the device's picture is compared with it.
      verifyPixels_.assign(picture.pixels.begin(), picture.pixels.end());
      verifyWidth_ = picture.width;
      verifyHeight_ = picture.height;
      verifyField_ = picture.field;
      verifyAt_ = machine_.state().master;
      verifyPending_ = true;
      return;
    }
    const std::uint64_t emulated = SDL_GetTicksNS() - resumed_;
    // A cartridge running interlaced hands over one field a frame; the weaver composes
    // the two into the full-height picture the console's signal carried, the way the
    // run asked for. A progressive run, or --interlace off, passes straight through.
    const bool interlaced = machine_.state().ppu.interlace();
    const Shown shown = weaver_.present(picture.pixels.data(), picture.width,
                                                picture.height, picture.field, interlaced);
    // An unthrottled run, or one at a speed other than the console's, draws the
    // window only once the show interval has passed since it was last drawn; every
    // other run draws every frame.
    const std::uint64_t at = SDL_GetTicksNS();
    if (!thinned() || at - lastShown_ >= showEvery_) {
      show(shown);
      lastShown_ = at;
    }
    endFrame(shown.pixels, shown.width, shown.height, picture.field, emulated, 0u);
  }

  // Under --gpu-ppu: the frame the device has just drawn, shown from its texture. Under
  // --gpu-verify the texture, drawn line for line, is first compared with the machine's
  // frame of the same cycle, and then drawn again under the run's field placement.
  void frame(const snaggletooth::PpuTimeline& timeline) override {
    const std::uint64_t emulated = SDL_GetTicksNS() - resumed_;
    if (gpuVerify_) verify(timeline);
    const snaggletooth::gpu::RowMap rows = gpu_->lastRows();
    const unsigned shownRows = snaggletooth::gpu::rowsUnder(rows, timeline.height);
    const WindowSize want = windowSize(timeline.width, shownRows, scale_);
    if (want != windowSize_) sizeWindow(want);
    const std::uint64_t at = SDL_GetTicksNS();
    if (!thinned() || at - lastShown_ >= showEvery_) {
      const bool overlaid = beginOverlay();
      if (overlaid) overlayOnDevice();
      if (!gpu_->present(timeline.width, shownRows, top_) && !presentRefused_) {
        std::cerr << "the GPU device cannot present: " << SDL_GetError() << "\n";
        presentRefused_ = true;
      }
      if (overlaid) gpu_->setOverlay({}, {});
      lastShown_ = at;
      lastShownWidth_ = timeline.width;
      lastShownRows_ = shownRows;
    }
    // A recording takes the shown picture back from the texture.
    const std::uint8_t* pixels = nullptr;
    if (!recordAt_.empty() && gpu_->readBack(timeline.width, shownRows, shownPixels_)) pixels = shownPixels_.data();
    endFrame(pixels, timeline.width, shownRows, timeline.field, emulated, gpu_->lastDrawNanos());
  }

  // The frame-end work every frame does, whichever side drew it: the line counts, the
  // recording, the wait for the frame's share of the run, the pads, the table and the
  // title. `pixels` is the shown picture, `width` by `height`, or null where there is
  // nothing to record.
  void endFrame(const std::uint8_t* pixels, unsigned width, unsigned height, std::uint8_t field,
                std::uint64_t emulated, std::uint64_t gpuNanos) {
    ++frames_;
    // The finished frame's line counts, valid inside the report.
    const snaggletooth::Snes::LineReuse lines = machine_.lineReuse();
    linesReused_ += lines.reused;
    linesDrawn_ += lines.drawn;
    mismatches_ += lines.mismatches;

    // The recording keeps every frame as the window shows it, woven and all, the ones an
    // unthrottled run leaves undrawn included: what --out keeps is the machine's output.
    const snaggletooth::VideoFrame kept{
        .pixels = std::span<const std::uint8_t>(pixels, pixels == nullptr ? 0u : static_cast<std::size_t>(width) * height * 4u),
        .width = width,
        .height = height,
        .field = field};
    if (!recordAt_.empty() && !recording_ && pixels != nullptr) {
      recording_ = std::make_unique<snaggletooth::video::AviRecording>(
          recordAt_, kept.width, kept.height,
          snaggletooth::video::FrameRate{
              .rate = static_cast<std::uint32_t>(clock_.hertzNumerator),
              .scale = static_cast<std::uint32_t>(clock_.masterCyclesPerFrame *
                                                  clock_.hertzDenominator)});
      if (!recording_->open()) {
        std::cerr << "cannot write the recording; the run goes on without one\n";
        recordAt_.clear();
        recording_.reset();
      }
    }
    if (recording_ && pixels != nullptr) recording_->add(kept);

    // Each frame is held until its share of the run has passed, so a machine that
    // emulates faster than the console runs is watchable. The share is the panel's
    // where the run is held to one and the console's where it is not, and it bounds the
    // rate whether or not the present waits — a panel that will not wait, or a
    // compositor that hands back a present without one, then costs the run its phase
    // rather than its speed. An unthrottled run skips the wait, and the next frame
    // begins as soon as this one is done. A speed asked for since the last frame is
    // taken here, and the frames after this one are owed from here at its rate.
    if (pendingSpeed_) applySpeed(*std::exchange(pendingSpeed_, std::nullopt));
    if (!unthrottled_) {
      const std::uint64_t due = anchor_ + owedAt(frames_ - anchorFrames_);
      const std::uint64_t before = SDL_GetTicksNS();
      if (before < due) {
        SDL_DelayNS(due - before);
      } else if (before - due > kForgivenDebt * interval()) {
        // The run lost real time — the window went away, the machine was descheduled —
        // and it is not getting it back. The origin moves forward by what was lost, so
        // the frames after this one are owed from here. Without that, every deadline is
        // still counted from an origin the run cannot reach any more, every one of them
        // has already gone by, and the machine runs flat out until it catches a schedule
        // that stopped being true — a second of lost time replayed as a second of the
        // game at several times its speed. A run that lost time stays late.
        started_ += before - due;
        anchor_ += before - due;
      }
    }

    // The controllers are read after that wait rather than before it. The report stands
    // at the start of the vertical blank of frame `frames_ - 1`, whose auto-read has not
    // begun, so what is read here is what that frame's auto-read latches the moment this
    // returns; a sample taken ahead of the wait would already be a frame's wait old by
    // then — a frame of delay bought for nothing.
    pump();  // the plugs, the pulls and the keys, before anything reads them
    presentPads(static_cast<std::uint32_t>(frames_ - 1u));  // the frame whose blank begins now takes what is held for it

    const std::uint64_t now = SDL_GetTicksNS();
    if (table_) {
      table_ << frames_ << ',' << (now - lastFrame_) << ',' << emulated << ','
             << machine_.state().master << ',' << (width * height) << ','
             << milliFps(now - lastFrame_, 1u) << ',' << milliFps(now - started_, frames_) << ','
             << gpuNanos << '\n';
    }
    lastFrame_ = now;
    resumed_ = now;
    if (frames_ == 1u) firstFrameEnd_ = now;
    // The rate over the frames since this was last written, rather than over the whole
    // run: a mean since the run began takes half a minute to approach the truth and
    // reads as though the machine were speeding up, which is not what a rate in a
    // window's title is read as.
    if ((frames_ % kTitleFrames) == 0u) {
      const std::string rate = rateText(milliFps(now - titleAt_, frames_ - titleFrames_)) + " fps";
      rate_ = rate;
      const std::string text = title_ + " — " + (titleExtra_ ? titleExtra_(rate, now, titleRoom()) : rate);
      SDL_SetWindowTitle(window_, text.c_str());
      titleAt_ = now;
      titleFrames_ = frames_;
    }
  }

  // Frame zero: the pads present at the start arrive as events on the first pump, so
  // the run knows what is plugged in before the machine takes its first step — and the
  // recorded script says so, rather than opening a frame later than the run it records.
  void beginRun() {
    pump();
    presentPads(0u);
  }

  void finish() {
    if (recording_) recording_->finish();
    if (table_) table_.close();
    if (scriptAt_.empty()) return;
    std::ofstream out(scriptAt_, std::ios::binary);
    const std::string text = snaggletooth::disasm::writeInputScript(recorder_.script());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
  }

 private:
  static constexpr unsigned kWidth = 256u;
  static constexpr unsigned kTextureWidth = 512u;
  static constexpr unsigned kShortHeight = 224u;
  static constexpr unsigned kTallHeight = 239u;
  // The texture holds the largest thing shown: a woven interlaced frame, twice the
  // taller field's height.
  static constexpr unsigned kTextureHeight = 2u * kTallHeight;
  static constexpr std::uint64_t kTitleFrames = 30u;

  // What a title bar keeps for the window's buttons and its margins, and the width
  // of a character of its text, in points. Both are estimates: no window system
  // says how wide a title's text is drawn.
#if defined(__APPLE__)
  static constexpr double kTitleButtonsPoints = 80.0;
  static constexpr double kTitleCharacterPoints = 7.0;
#elif defined(_WIN32)
  static constexpr double kTitleButtonsPoints = 180.0;
  static constexpr double kTitleCharacterPoints = 7.0;
#else
  static constexpr double kTitleButtonsPoints = 160.0;
  static constexpr double kTitleCharacterPoints = 8.0;
#endif

  // The characters the title has room for after the game's name, from the window's
  // width in points: its width in window coordinates, times the pixels a coordinate
  // spans, over the scale the display draws text at.
  [[nodiscard]] std::size_t titleRoom() const {
    int width = 0;
    int height = 0;
    if (!SDL_GetWindowSize(window_, &width, &height)) return 0;
    const float density = SDL_GetWindowPixelDensity(window_);
    const float scale = SDL_GetWindowDisplayScale(window_);
    const double points =
        density > 0.0f && scale > 0.0f ? static_cast<double>(width) * density / scale : static_cast<double>(width);
    return player::titleRoom(points - kTitleButtonsPoints, kTitleCharacterPoints, title_);
  }
  // How far behind the run may fall before its lateness is written off rather than
  // chased. Under this a single short frame settles it, which keeps the run's own
  // average rate honest; over it, the time is gone and pretending otherwise is what
  // makes a moment's interruption into seconds of the game at the wrong speed.
  static constexpr std::uint64_t kForgivenDebt = 2u;

  // What the run is held to, decided once the window is up and the panel it opened on
  // can be asked what it runs at. A panel within a hundredth of the console's rate
  // carries one frame per refresh, so the run takes the panel's rate and the present is
  // asked to wait for one; any other panel, or one that reports no rate at all, leaves
  // the run on the console's own with the present handed straight back.
  void holdToPanel() {
    pacing_ = paceRun(consoleFrameRate(clock_), panelRate(), vsync_);
    if (!pacing_.locked) return;
    panel_.emplace(pacing_.rate);
    if (renderer_ == nullptr) return;  // the GPU device's swapchain waits for the refresh instead
    if (!SDL_SetRenderVSync(renderer_, 1)) {
      // The rate still holds — the frame interval is the panel's either way — and only
      // the phase within a refresh is lost, so the run goes on and says what it lost.
      std::cerr << "the picture will not wait for a refresh: " << SDL_GetError() << "\n";
    }
  }

  // The rate the panel the window is on reports, as the exact ratio; no rate at all
  // where the panel reports none.
  [[nodiscard]] FrameRate panelRate() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    if (mode == nullptr || mode->refresh_rate_numerator <= 0 ||
        mode->refresh_rate_denominator <= 0) {
      return FrameRate{};
    }
    return FrameRate{
        .numerator = static_cast<std::uint64_t>(mode->refresh_rate_numerator),
        .denominator = static_cast<std::uint64_t>(mode->refresh_rate_denominator)};
  }

  // When the Nth frame is owed, and what one frame's interval is: the panel's where the
  // run is held to one, the scaled rate's at a speed other than the console's, and the
  // console's otherwise.
  [[nodiscard]] std::uint64_t owedAt(std::uint64_t frames) const {
    return panel_ ? panel_->owedAt(frames) : deadline_.owedAt(frames);
  }

  [[nodiscard]] std::uint64_t interval() const {
    return panel_ ? panel_->wholeNanos() : deadline_.wholeNanos();
  }

  void show(const Shown& picture) {
    // The window is this frame's own pixels times the scale, so a nearest-neighbor present
    // makes each source pixel a scale-by-scale block. A frame of a new shape — interlace
    // turned on, hi-res entered — resizes the window to fit before it is shown.
    const WindowSize want = windowSize(picture.width, picture.height, scale_);
    if (want != windowSize_) sizeWindow(want);
    const SDL_Rect rows{0, 0, static_cast<int>(picture.width), static_cast<int>(picture.height)};
    SDL_UpdateTexture(texture_, &rows, picture.pixels, static_cast<int>(picture.width * 4u));
    const SDL_FRect source{0.0f, 0.0f, static_cast<float>(picture.width),
                           static_cast<float>(picture.height)};
    const bool overlaid = beginOverlay();
    SDL_RenderClear(renderer_);
    SDL_RenderTexture(renderer_, texture_, &source, pictureRect());
    if (overlaid) panelHost_->end(renderer_);
    SDL_RenderPresent(renderer_);
    lastSource_ = source;
  }

  // The window at the picture's `size`, the host's band above it.
  void sizeWindow(WindowSize size) {
    windowSize_ = size;
    SDL_SetWindowSize(window_, static_cast<int>(size.width), static_cast<int>(size.height + top_));
  }

  // Where the picture is drawn: the whole window, or the part under the host's band.
  [[nodiscard]] const SDL_FRect* pictureRect() {
    if (top_ == 0u) return nullptr;
    pictureRect_ = SDL_FRect{0.0f, static_cast<float>(top_), static_cast<float>(windowSize_.width),
                             static_cast<float>(windowSize_.height)};
    return &pictureRect_;
  }

  // The context over the window, for the disassembly's panel and the host's
  // overlay. False with `error` set where Dear ImGui's backends do not start.
  [[nodiscard]] bool makeHost(std::string& error) {
    try {
      panelHost_ = std::make_unique<PanelHost>(
          window_, renderer_, gpu_ != nullptr ? gpu_->device() : nullptr,
          gpu_ != nullptr ? gpu_->swapchainFormat() : SDL_GPU_TEXTUREFORMAT_INVALID);
    } catch (const std::runtime_error& e) {
      error = e.what();
      return false;
    }
    panelHost_->scaleText(panelTextScale(scale_));
    return true;
  }

  // A frame of the window's context begun and the host's overlay drawn in it, the
  // band it takes at the top of the window kept and the window resized where it
  // changed. False, with nothing begun, where the host draws no overlay.
  [[nodiscard]] bool beginOverlay() {
    if (!hooks_.overlay || panelHost_ == nullptr) return false;
    panelHost_->begin();
    const float band = hooks_.overlay();
    const unsigned top = band > 0.0f ? static_cast<unsigned>(std::lround(band)) : 0u;
    if (top != top_) {
      top_ = top;
      sizeWindow(windowSize_);
    }
    return true;
  }

  // The frame begun drawn over the GPU device's next present.
  void overlayOnDevice() {
    gpu_->setOverlay([this](SDL_GPUCommandBuffer* command) { panelHost_->prepare(command); },
                     [this](SDL_GPUCommandBuffer* command, SDL_GPURenderPass* pass) { panelHost_->draw(command, pass); });
  }

  // Under --gpu-verify: the device's texture, drawn line for line, against the machine's
  // frame of the same cycle — a 512-wide frame column for column, a 256-wide one position
  // for position — then the texture drawn again under the run's field placement.
  void verify(const snaggletooth::PpuTimeline& timeline) {
    if (!verifyPending_ || verifyAt_ != machine_.state().master) return;
    verifyPending_ = false;
    ++gpuCompared_;
    if (verifyWidth_ != timeline.width || verifyHeight_ != timeline.height || verifyField_ != timeline.field) {
      ++gpuShapesDiffered_;
      if (gpuFirst_.empty()) gpuFirst_ = std::to_string(frames_) + ":shape";
    } else if (!gpu_->readBack(timeline.width, timeline.height, verifyGpu_)) {
      ++gpuDiffered_;
      if (gpuFirst_.empty()) gpuFirst_ = std::to_string(frames_) + ":read-back";
    } else {
      bool differed = false;
      for (unsigned row = timeline.firstLine - 1u; row < timeline.height && !differed; ++row) {
        for (unsigned x = 0u; x < timeline.width; ++x) {
          const std::size_t at = (static_cast<std::size_t>(row) * timeline.width + x) * 4u;
          if (!std::equal(verifyPixels_.begin() + static_cast<std::ptrdiff_t>(at),
                          verifyPixels_.begin() + static_cast<std::ptrdiff_t>(at + 4u),
                          verifyGpu_.begin() + static_cast<std::ptrdiff_t>(at))) {
            differed = true;
            if (gpuFirst_.empty()) {
              gpuFirst_ = std::to_string(frames_) + ":" + std::to_string(row + 1u) + ":" + std::to_string(x);
            }
            break;
          }
        }
      }
      if (differed) ++gpuDiffered_;
    }
    const bool interlaced = machine_.state().ppu.interlace();
    if (interlaced && interlace_ != Interlace::Off) {
      gpu_->redraw(snaggletooth::gpu::rowMapFor(placementOf(interlace_), true, timeline.field));
    }
  }

  [[nodiscard]] static snaggletooth::gpu::FieldPlacement placementOf(Interlace mode) noexcept {
    switch (mode) {
      case Interlace::Weave: return snaggletooth::gpu::FieldPlacement::Weave;
      case Interlace::Bob: return snaggletooth::gpu::FieldPlacement::Bob;
      default: return snaggletooth::gpu::FieldPlacement::Field;
    }
  }

  void presentPads(std::uint32_t at) {
    const std::optional<snaggletooth::Joypad> one =
        scripted_ ? script_.padAt(snaggletooth::JoypadPort::One, at)
                  : devices_.port(snaggletooth::JoypadPort::One);
    const std::optional<snaggletooth::Joypad> two =
        scripted_ ? script_.padAt(snaggletooth::JoypadPort::Two, at)
                  : devices_.port(snaggletooth::JoypadPort::Two);
    machine_.setJoypad(snaggletooth::JoypadPort::One, one);
    machine_.setJoypad(snaggletooth::JoypadPort::Two, two);
    if (padListener_) {
      padListener_(snaggletooth::JoypadPort::One, one);
      padListener_(snaggletooth::JoypadPort::Two, two);
    }
    if (!scriptAt_.empty()) recorder_.frame(at, one, two);
  }

  // The last picture presented again, with the frame begun in the window's context
  // over it where `drawn`: the panel, the host's overlay. Over the GPU device that
  // frame is the present's overlay for this one present only, over a black window
  // where no picture has been presented yet — a disassembly's opening stops the
  // game before its first frame.
  void presentAgain(bool drawn) {
    if (gpu_ != nullptr) {
      if (lastShownWidth_ == 0u && !drawn) return;
      if (drawn) overlayOnDevice();
      static_cast<void>(gpu_->present(lastShownWidth_, lastShownRows_, top_));
      gpu_->setOverlay({}, {});
      return;
    }
    SDL_RenderClear(renderer_);
    SDL_RenderTexture(renderer_, texture_, &lastSource_, pictureRect());
    if (drawn) panelHost_->end(renderer_);
    SDL_RenderPresent(renderer_);
  }

  // Every event waiting, the host's first: one the host takes goes no further.
  void pump() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (hooks_.event && hooks_.event(event)) continue;
      if (panelHost_ != nullptr && (panelUp_ || hooks_.overlay)) panelHost_->event(event);
      if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        closed_ = true;
        ++closeAsks_;
      } else if (event.type == SDL_EVENT_WINDOW_EXPOSED) {
        exposed_ = true;
      } else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
        devices_.opened(event.gdevice.which);
      } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
        devices_.closed(event.gdevice.which);
      } else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        const KeyId key = static_cast<KeyId>(event.key.scancode);
        // A chord the host's menu carries is the menu's to act on.
        if (hooks_.menuTakes && hooks_.menuTakes(Devices::chordOf(key, event.key.mod))) continue;
        if (devices_.isReset(key, event.key.mod)) pressReset();
        if (devices_.isPause(key, event.key.mod)) pauseAsked_ = true;
      }
    }
  }

  // A frame is drawn only once the show interval has passed since the last: an
  // unthrottled run, or one at a speed other than the console's.
  [[nodiscard]] bool thinned() const noexcept { return unthrottled_ || scaled_; }

  // The speed asked for, taken at a frame's end: the pacing, the present's wait for
  // the refresh and the show interval set for it, and the deadlines counted from
  // this frame and this moment.
  void applySpeed(const Speed& speed) {
    const FrameRate console = consoleFrameRate(clock_);
    panel_.reset();
    unthrottled_ = speed.unlimited;
    scaled_ = !speed.unlimited && speed.percent != 100u;
    if (!speed.unlimited && speed.percent == 100u) {
      holdToPanel();
      if (renderer_ != nullptr && !pacing_.locked) SDL_SetRenderVSync(renderer_, 0);
      if (gpu_ != nullptr) gpu_->setWaitForRefresh(pacing_.locked);
    } else {
      const FrameRate rate = speed.unlimited ? console : scaledRate(console, speed.percent);
      pacing_ = Pacing{.rate = rate, .locked = false};
      if (scaled_) panel_.emplace(rate);
      if (renderer_ != nullptr) SDL_SetRenderVSync(renderer_, 0);
      if (gpu_ != nullptr) gpu_->setWaitForRefresh(false);
      showEvery_ = FramePace(unthrottledShowRate(rate, panelRate())).wholeNanos();
    }
    anchor_ = SDL_GetTicksNS();
    anchorFrames_ = frames_;
    if (speedApplied_) speedApplied_(speed);
  }

  const SessionHooks& hooks_;
  Snes& machine_;
  snaggletooth::FrameDeadline deadline_;
  snaggletooth::ConsoleClock clock_;
  const snaggletooth::disasm::InputScript& script_;
  bool scripted_;
  Devices& devices_;
  PadRecorder recorder_;
  unsigned scale_;
  Vsync vsync_;
  bool unthrottled_;                        // no frame deadline and no vsync; the window drawn at the panel's rate
  std::uint64_t showEvery_ = 0;             // a thinned run's least interval between presents, ns
  std::uint64_t lastShown_ = 0;             // when the window was last drawn
  FieldWeaver weaver_;              // composes interlaced fields for the screen
  Interlace interlace_;             // how an interlaced run's fields are shown
  SdlGpuDevice* gpu_;               // the GPU PPU's device under --gpu-ppu, else null
  bool gpuVerify_;                          // every frame drawn both ways and compared
  std::vector<std::uint8_t> shownPixels_;   // the device's texture read back for the recording
  std::vector<std::uint8_t> verifyPixels_;  // the machine's frame kept for the comparison
  std::vector<std::uint8_t> verifyGpu_;     // the device's texture read back for it
  unsigned verifyWidth_ = 0;
  unsigned verifyHeight_ = 0;
  std::uint8_t verifyField_ = 0;
  std::uint64_t verifyAt_ = 0;              // the master cycle the kept frame was reported at
  bool verifyPending_ = false;
  std::uint64_t gpuCompared_ = 0;
  std::uint64_t gpuDiffered_ = 0;
  std::uint64_t gpuShapesDiffered_ = 0;
  std::string gpuFirst_;
  bool presentRefused_ = false;             // the device refused a present and the run said so
  Pacing pacing_;                   // the rate the run is held to
  std::optional<FramePace> panel_;  // and its deadlines, where that is the panel's or a scaled rate
  bool scaled_ = false;             // the run plays at a speed other than the console's
  std::optional<Speed> pendingSpeed_;  // a speed asked for, taken at the next frame's end
  std::function<void(const Speed&)> speedApplied_;  // told each speed as it is taken
  std::uint64_t anchor_ = 0;        // the moment the deadlines count from
  std::uint64_t anchorFrames_ = 0;  // and the frames run by then
  std::string title_;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  WindowSize windowSize_{};  // the window's current pixels, resized when the frame's shape changes
  std::filesystem::path recordAt_;  // where the recording goes, once its height is known
  std::filesystem::path scriptAt_;  // where the run's own script goes
  std::unique_ptr<snaggletooth::video::AviRecording> recording_;
  std::ofstream table_;
  std::uint64_t frames_ = 0;
  std::uint64_t linesReused_ = 0;  // picture lines taken from the frame before, over the run
  std::uint64_t linesDrawn_ = 0;   // and drawn dot by dot
  std::uint64_t mismatches_ = 0;   // under the verification mode, drawn lines that disagreed with the record
  std::uint64_t started_ = 0;
  std::uint64_t lastFrame_ = 0;
  std::uint64_t resumed_ = 0;
  std::uint64_t firstFrameEnd_ = 0;  // where the run proper begins, past the startup frame
  std::uint64_t titleAt_ = 0;        // when the title last took a rate
  std::uint64_t titleFrames_ = 0;    // and how many frames had run by then
  bool resetAsked_ = false;    // the reset button was pressed since the machine last took it
  bool resetRefused_ = false;  // and a recorded run has already said it leaves it alone
  bool pauseAsked_ = false;    // the pause chord was pressed since the loop last took it
  bool closed_ = false;
  unsigned closeAsks_ = 0;     // the window system's requests to close, since the close's loop last took them
  bool exposed_ = false;       // the window was exposed since a stop's pass last presented the picture again
  std::unique_ptr<PanelHost> panelHost_;                // under --disasm or the host's overlay, the window's context
  unsigned top_ = 0;              // the host's band above the picture, in the window's pixels
  SDL_FRect pictureRect_{};       // where the picture is drawn under that band
  std::string rate_;              // the rate the title last showed
  std::function<PanelModel()> panelLook_;               // the panel at each pass
  std::function<void(const PanelActions&)> panelAct_;  // what the person did in it, handed on
  PanelEdits panelEdits_;                               // the size fields' text between passes
  bool panelUp_ = false;       // the panel is drawn: a stop's or the close's passes are running
  SDL_FRect lastSource_{};     // the texture's part the window last showed
  unsigned lastShownWidth_ = 0;  // under --gpu-ppu, what the device last presented
  unsigned lastShownRows_ = 0;
  // Everything after the game's name in the title, under --disasm.
  std::function<std::string(const std::string&, std::uint64_t, std::size_t)> titleExtra_;
  // Each pad presented, under --disasm.
  std::function<void(snaggletooth::JoypadPort, const std::optional<snaggletooth::Joypad>&)> padListener_;
  std::string stoppedTitle_;        // the title last set during a stop or the close
  std::uint64_t stoppedTitleAt_ = 0;
  std::uint64_t heldNanos_ = 0;     // the game's stops, past the first frame
};

// ---- the session -------------------------------------------------------------------

GameSession::GameSession(RunOptions options, SessionHooks hooks)
    : options_(std::move(options)), hooks_(std::move(hooks)) {
  speed_ = Speed{.percent = 100u, .unlimited = options_.unthrottled};
}

GameSession::~GameSession() = default;

void GameSession::say(const std::string& line) const {
  if (!options_.quiet) std::cerr << line;
}

std::optional<Refusal> GameSession::prepare() {
  if (prepared_) return std::nullopt;
  prepared_ = true;
  const RunOptions& o = options_;
  std::string inputPath = o.inputPath;
  if (!o.inputDir.empty()) {
    const std::filesystem::path found = disasm::scriptFor(o.inputDir, o.image);
    if (std::filesystem::is_regular_file(found)) {
      inputPath = found.string();
    } else {
      say("no recorded run at " + found.string() +
          " and no default.snaginput beside it; the keyboard and the pads drive it\n");
    }
  }

  scripted_ = !inputPath.empty();
  if (scripted_) {
    std::string text;
    if (!readFile(inputPath, text)) return Refusal{.text = "cannot open " + inputPath + "\n", .code = 1};
    std::string error;
    const std::optional<disasm::InputScript> parsed = disasm::parseInputScript(text, error);
    if (!parsed) return Refusal{.text = inputPath + ": " + error + "\n", .code = 1};
    script_ = *parsed;
    say("replaying " + inputPath + "; the keyboard and the gamepads are idle\n");
  }

  // The configuration is read before the window opens, so one that does not read
  // refuses the run rather than being discovered after a device is up.
  // Where a person's own files are kept. A platform that will not say is not fatal:
  // the run goes ahead on the built-in configuration and keeps no save, which is
  // said plainly rather than discovered when a save does not appear.
  std::string filesError;
  filesRoot_ = userFilesRoot(filesError);
  if (!filesRoot_) {
    say("no user files: " + filesError + " — the run keeps nothing and takes the built-in configuration\n");
  }

  {
    std::string error;
    const std::optional<PadConfig> shipped = parsePadConfig(kDefaultPadConfig, error);
    if (!shipped) return Refusal{.text = "the built-in configuration does not read: " + error + "\n", .code = 1};
    // A mapping of a person's own, kept where their files go, is what the tool runs
    // with when it is handed no --config: the flag first, then that file, then the
    // one built in.
    const std::optional<UserFiles> files =
        filesRoot_ ? std::optional<UserFiles>(UserFiles(*filesRoot_)) : std::nullopt;
    options_.configPath = chooseConfigPath(o.configPath, files ? &*files : nullptr);
    if (o.configPath.empty()) {
      padConfig_ = *shipped;
      if (!scripted_) say("input: the built-in configuration\n");
    } else {
      std::string text;
      if (!readFile(o.configPath, text)) return Refusal{.text = "cannot open " + o.configPath + "\n", .code = 1};
      const std::optional<PadConfig> theirs = parsePadConfig(text, error);
      if (!theirs) return Refusal{.text = o.configPath + ": " + error + "\n", .code = 1};
      padConfig_ = *theirs;
      fillFrom(padConfig_, *shipped);
      if (!scripted_) say("input: " + o.configPath + "\n");
    }
  }

  std::string bytes;
  if (!readFile(o.image, bytes)) return Refusal{.text = "cannot open " + o.image + "\n", .code = 1};
  rom_.assign(bytes.begin(), bytes.end());
  if (const std::optional<CopierHeader> copier = readCopierHeader(rom_)) {
    rom_.erase(rom_.begin(), rom_.begin() + static_cast<std::ptrdiff_t>(kCopierHeaderBytes));
    say("dropped " + describeCopierHeader(*copier, rom_.size()) + "\n");
  }

  // The cartridge says which console it was made for, and a machine of the other
  // region is one its own code refuses to run on.
  region_ = Region::Ntsc;
  const char* why = "the default";
  if (const std::optional<CartridgeHeader> header = parseCartridgeHeader(rom_)) {
    if (header->video == VideoStandard::Pal) {
      region_ = Region::Pal;
      why = "the cartridge";
    } else if (header->video == VideoStandard::Ntsc) {
      why = "the cartridge";
    }
  }
  if (!o.regionName.empty()) {
    region_ = o.regionName == "pal" ? Region::Pal : Region::Ntsc;
    why = "--region";
  }
  clock_ = consoleClock(region_);
  say(std::string(region_ == Region::Pal ? "a 50 Hz machine" : "a 60 Hz machine") + ", by " + why + "\n");
  return std::nullopt;
}

SDL_InitFlags GameSession::subsystems() const noexcept {
  // The audio subsystem is asked for only where the sound is wanted, so a muted run
  // opens no device at all; the gamepad subsystem only where a run is live, so a
  // replay touches no controller.
  return SDL_INIT_VIDEO | (options_.mute ? 0u : SDL_INIT_AUDIO) | (scripted_ ? 0u : SDL_INIT_GAMEPAD);
}

std::optional<Refusal> GameSession::build() {
  if (built_) return std::nullopt;
  if (std::optional<Refusal> refused = prepare()) return refused;
  built_ = true;
  const RunOptions& o = options_;

  devices_ = std::make_unique<Devices>();
  {
    std::string error;
    if (!devices_->configure(padConfig_, o.quiet, error)) {
      return Refusal{.text = (o.configPath.empty() ? std::string("the built-in configuration") : o.configPath) + ": " +
                             error + "\n",
                     .code = 1};
    }
  }

  // The GPU PPU's device, opened before the machine that takes it and outliving the
  // machine and the player; under --gpu-verify the fields are placed line for line so
  // the texture compares with the machine's frame, and woven again for the window.
  if (o.gpuPpu) {
    std::string error;
    if (!gpuDevice_.open(error)) return Refusal{.text = "no GPU device: " + error + "\n", .code = 1};
    gpuDevice_.setPlacement(o.gpuVerify ? gpu::FieldPlacement::Field
                                        : (o.interlace == Interlace::Weave ? gpu::FieldPlacement::Weave
                                           : o.interlace == Interlace::Bob ? gpu::FieldPlacement::Bob
                                                                           : gpu::FieldPlacement::Field));
  }

  SnesConfig machineConfig{.rom = rom_, .region = region_};
  machineConfig.apuThread = o.apuThread;
  machineConfig.ppuThread = o.ppuThread;
  machineConfig.ppuVerify = o.ppuVerify;
  machineConfig.gpuPpu = o.gpuPpu ? &gpuDevice_ : nullptr;
  try {
    machine_.emplace(machineConfig);
  } catch (const std::exception& e) {
    return Refusal{.text = std::string("the machine cannot be built: ") + e.what() + "\n", .code = 1};
  }
  Snes& machine = *machine_;

  // A cartridge with a battery keeps what it writes. The file goes in with the rest
  // of a person's files, under the name other emulators read, and it is put into the
  // machine before the first instruction — after that the machine says when it
  // changed and this writes it.
  if (filesRoot_ && !machine.state().sram.empty()) {
    save_.emplace(UserFiles(*filesRoot_), UserFiles::saveNameFor(o.image));
    SnesState state = machine.state();
    std::size_t found = 0;
    std::size_t declared = 0;
    switch (save_->loadInto(state.sram, found, declared)) {
      case CartridgeSave::Load::Loaded:
        machine.restore(state);
        say("save: " + save_->name() + "\n");
        break;
      case CartridgeSave::Load::NoFile:
        say("save: " + save_->name() + ", new\n");
        break;
      case CartridgeSave::Load::WrongSize:
        // Someone else's save, or a broken one. The cartridge boots on its own
        // power-on RAM and this run keeps nothing, so nothing of theirs is lost.
        std::cerr << "save: " << save_->name() << " holds " << found << " bytes and this cartridge "
                  << "keeps " << declared << "; it is left alone and this run keeps nothing\n";
        save_.reset();
        break;
    }
  }
  if (save_) machine.setSaveObserver(&*save_);

  // The disassembly beside the game, bound to the machine at power-on, before the
  // window opens: a directory whose tree was written for another image refuses the
  // run here.
  if (!o.disasmDir.empty()) {
    bool found = false;
    std::size_t entries = 0;
    std::size_t files = 0;
    std::string error;
    if (!LiveDisassembly::readable(rom_, o.disasmDir, found, entries, files, error)) {
      return Refusal{.text = error + "\n", .code = 1};
    }
    LiveOptions liveOptions = o.liveOptions;
    // The two commands are beside the program unless the host names their directory.
    if (liveOptions.commands.empty()) {
      const char* const base = SDL_GetBasePath();
      liveOptions.commands = base != nullptr ? std::filesystem::path(base) : std::filesystem::path();
    }
    liveOptions.image = o.image;
    const std::filesystem::path buffer = liveOptions.bufferDirectory.empty()
                                             ? std::filesystem::path(o.disasmDir) / "buffer"
                                             : liveOptions.bufferDirectory;
    const bool quiet = o.quiet;
    const auto sayLine = [quiet](const std::string& line) {
      if (!quiet) std::cerr << (line + "\n");
    };
    const auto always = [](const std::string& line) { std::cerr << (line + "\n"); };
    try {
      live_.emplace(machine, rom_, o.disasmDir, liveOptions,
                    LiveHooks{.say = sayLine, .always = always, .run = runCommand, .step = {}});
    } catch (const std::exception& e) {
      return Refusal{.text = std::string("the disassembly cannot be bound: ") + e.what() + "\n", .code = 1};
    }
    sayLine("disassembling into " + o.disasmDir + " on " + std::to_string(live_->status().buffer.threads) +
            " threads; the buffer takes up to " + sizeText(liveOptions.memoryBytes) + " of RAM and " +
            sizeText(liveOptions.diskBytes) + " of files under " + buffer.string());
    if (found) {
      sayLine("read " + std::to_string(entries) + " entries and " + std::to_string(files) + " files from " +
              (std::filesystem::path(o.disasmDir) / "project.snagifest").string());
    }
    live_->start();
  }
  stem_ = std::filesystem::path(o.image).stem().string();
  return std::nullopt;
}

SDL_WindowFlags GameSession::windowFlags() const noexcept {
  return options_.gpuPpu ? SDL_WindowFlags{0} : SDL_WINDOW_HIDDEN;
}

std::optional<Refusal> GameSession::open(SDL_Window* window) {
  if (std::optional<Refusal> refused = build()) return refused;
  const RunOptions& o = options_;
  Snes& machine = *machine_;
  if (hooks_.keyboardNeedsFocus) devices_->needFocus(window);

  player_ = std::make_unique<Player>(machine, region_, script_, scripted_, *devices_, o.scale, o.vsync, o.unthrottled,
                                     o.interlace, o.gpuPpu ? &gpuDevice_ : nullptr, o.gpuVerify, stem_, hooks_);
  Player& player = *player_;
  {
    std::string error;
    if (!player.open(window, error)) {
      player_.reset();
      return Refusal{.text = error + "\n", .code = 1};
    }
  }
  // Under --disasm the title also carries the buffer's RAM and files, the close's
  // progress, and a spinner that turns while the work moves, a page at a time where
  // the window is too narrow for all of it.
  if (live_) {
    LiveDisassembly& live = *live_;
    player.setTitleExtra([&live, title = LiveTitle{}](const std::string& lead, std::uint64_t now,
                                                       std::size_t room) mutable {
      return title.text(lead, live.status(), now, room);
    });
    // Each pad the player presents, told to the run for the values it runs from the play.
    player.setPadListener([&live](JoypadPort port, const std::optional<Joypad>& pad) { live.joypad(port, pad); });
    // The panel over a stopped game and the close, which calls what the pause chord
    // and the flags reach: the chord's toggle, the pause settings and the ceilings.
    std::string error;
    const std::string chord = devices_->pauseChordText();
    // The close's meter counts from the most the buffer held once the close
    // began, which the panel's closure keeps from one pass to the next.
    if (!player.openPanel(
            [&live, chord, note = hooks_.closingNote, closeMost = std::uint64_t{0}]() mutable {
              const LiveStatus status = live.status();
              if (status.closing) closeMost = std::max(closeMost, status.buffer.held);
              return panelOf(status, chord, closeMost, note.empty() ? std::string_view(kExitNote) : note);
            },
            [&live](const PanelActions& did) {
              if (did.toggle) live.togglePause();
              if (did.pause) live.setPauseSettings(*did.pause);
              if (did.limits) live.setLimits(did.limits->memoryBytes, did.limits->diskBytes, did.limits->snapshotBytes);
            },
            error)) {
      std::cerr << ("the panel cannot be drawn over the window: " + error +
                    "; the title says what the buffer holds\n");
    }
  }
  // Which of the two arrangements the run took, before anything else it does: a run
  // that feels wrong is asked this first, and nobody should have to guess at it.
  const Pacing pacing = player.pacing();
  if (!o.quiet) {
    if (o.unthrottled) {
      std::cerr << "unthrottled: no frame pacing, no vsync\n";
    } else {
      std::cerr << (pacing.locked ? "held to the display at " : "the console's own ") << rateText(milliFps(pacing.rate))
                << " Hz\n";
    }
    if (o.apuThread) std::cerr << "the audio unit on its own thread\n";
    if (o.ppuThread) std::cerr << "the picture on its own thread\n";
    if (o.ppuVerify) std::cerr << "every line drawn and checked against the frame before\n";
    if (o.gpuPpu) {
      std::cerr << "the picture drawn on the GPU (" << gpuDevice_.formatName() << ", " << gpuDevice_.driverName()
                << "), presented " << gpuDevice_.presentModeName() << "\n";
    }
    if (o.gpuVerify) std::cerr << "every frame drawn on the GPU and on the CPU and compared\n";
  }
  if (!o.outDir.empty()) {
    std::filesystem::create_directories(o.outDir);
    // The script takes the name every replay looks for, so the directory replays the run.
    player.record(o.outDir, stem_, disasm::scriptPathFor(o.outDir, o.image));
  }
  // The frame observer draws the picture on the CPU, so a run on the GPU sets none
  // unless it is verifying; the timeline observer is how the GPU run is told its frames.
  if (!o.gpuPpu || o.gpuVerify) machine.setFrameObserver(&player);
  if (o.gpuPpu) machine.setPpuTimelineObserver(&player);
  // A replay touches no controller.
  if (hooks_.takeConnectedPads && !scripted_) {
    int count = 0;
    if (SDL_JoystickID* const connected = SDL_GetGamepads(&count)) {
      for (int i = 0; i < count; ++i) devices_->opened(connected[i]);
      SDL_free(connected);
    }
  }
  player.beginRun();

  speakers_ = std::make_unique<Sound>();
  // The device is told the rate the run delivers at rather than the rate the DSP makes:
  // a run held to a panel slower than the console makes its samples that fraction
  // slower too, and a device consuming the DSP's own rate would run dry every few
  // minutes. What is written to a file is untouched — a recording is the machine's
  // output at its own rate, whatever the panel showing it runs at.
  soundRate_ = pacedSampleRate(kSampleRate, consoleFrameRate(clock_), pacing.rate);
  if (!o.mute) speakers_->open(soundRate_);
  // A speed taken at a frame's end retunes the sound: at the console's speed it
  // arrives at the rate the pacing gives, as above; at any other it arrives at the
  // DSP's own rate and is played at the speed's share of it.
  player.setSpeedListener([this](const Speed& speed) {
    soundRate_ = !speed.unlimited && speed.percent == 100u
                     ? pacedSampleRate(kSampleRate, consoleFrameRate(clock_), player_->pacing().rate)
                     : kSampleRate;
    soundRatio_ = speed.unlimited ? 1.0f : static_cast<float>(speed.percent) / 100.0f;
    speakers_->retune(soundRate_, soundRatio_);
  });

  // How much the machine is run between drains of its sound: a quarter of a frame,
  // so the queue stays short without the loop spinning.
  chunk_ = clock_.masterCyclesPerFrame / 4u;
  const std::uint64_t masterPerSecond = clock_.hertzNumerator / clock_.hertzDenominator;
  // The sound is kept only where it is going to be written out; a run nobody asked
  // to record hands each chunk to the speakers and lets it go.
  recording_ = !o.outDir.empty();
  bound_ = o.seconds * masterPerSecond;
  return std::nullopt;
}

bool GameSession::closeAsked() {
  // A request to close from outside the window, counted under --disasm, is taken
  // once and kept, so the one that ends the loop is the one that starts the close.
  if (!closeRequested_ && requests_ != nullptr && requests_->take() != 0u) {
    closeRequested_ = true;
  }
  return closeRequested_;
}

bool GameSession::step() {
  Snes& machine = *machine_;
  Player& player = *player_;
  if (player.closed() || closeAsked() || (bound_ != 0u && beforeResets_ + machine.state().master >= bound_)) {
    return false;
  }
  machine.run(chunk_);
  const std::vector<StereoFrame> produced = machine.takeFrames();
  speakers_->put(produced);
  if (recording_) sound_.insert(sound_.end(), produced.begin(), produced.end());
  // The game stops here, between two runs of the machine, as the reset is taken:
  // at the buffer's ceilings, or by the pause chord. A stop runs no cycle.
  if (live_) {
    LiveDisassembly& live = *live_;
    // The chord, or the host's `pause` or `resume`, each a toggle as the chord is.
    const auto toggled = [&player, this] {
      const bool chord = player.takePause();
      return std::exchange(toggleAsked_, false) || chord;
    };
    if (toggled()) live.togglePause();
    Stopped stop = live.afterRun(SDL_GetTicksNS());
    if (stop != Stopped::No) {
      const std::uint64_t began = SDL_GetTicksNS();
      if (stop == Stopped::AtLimit) player.attention();
      while (stop != Stopped::No && !player.closed() && !closeAsked()) {
        player.stoppedPass(live.statusText());
        if (hooks_.idle) hooks_.idle();
        if (toggled()) live.togglePause();
        SDL_DelayNS(20'000'000u);
        stop = live.whileStopped(SDL_GetTicksNS());
      }
      player.held(SDL_GetTicksNS() - began);
    }
  } else {
    if (player.takePause()) {
      if (hooks_.pauseAnyGame) {
        pausedByHand_ = !pausedByHand_;
      } else if (!std::exchange(pauseRefused_, true)) {
        std::cerr << "pause: this run disassembles nothing, so there is nothing to wait for; the game goes on\n";
      }
    }
    // The host's pause: the game stops here, between two runs of the machine, as a
    // disassembly's stop does, until the host resumes it or the chord does.
    if (pausedByHand_) {
      const std::uint64_t began = SDL_GetTicksNS();
      while (pausedByHand_ && !player.closed() && !closeAsked()) {
        player.stoppedPass("Paused");
        if (hooks_.idle) hooks_.idle();
        if (player.takePause() && hooks_.pauseAnyGame) pausedByHand_ = false;
        SDL_DelayNS(20'000'000u);
      }
      player.held(SDL_GetTicksNS() - began);
    }
  }
  // The button is taken here, between two runs of the machine: the events are
  // pumped from inside one, where the machine is part-way through a cycle.
  if (player.takeReset()) {
    beforeResets_ += machine.state().master;
    if (live_) {
      live_->reset();
    } else {
      machine.reset();
    }
  }
  if (hooks_.idle) hooks_.idle();
  return true;
}

void GameSession::requestStop() {
  if (player_) player_->requestClose();
}

void GameSession::pause() {
  if (live_) {
    if (live_->status().stopped == Stopped::No) toggleAsked_ = true;
  } else {
    pausedByHand_ = true;
  }
}

void GameSession::resume() {
  if (live_) {
    if (live_->status().stopped != Stopped::No) toggleAsked_ = true;
  } else {
    pausedByHand_ = false;
  }
}

bool GameSession::paused() const {
  return live_ ? live_->status().stopped != Stopped::No : pausedByHand_;
}

void GameSession::reset() {
  if (player_) player_->pressReset();
}

void GameSession::setSpeed(Speed speed) {
  if (speed == speed_) return;
  speed_ = speed;
  if (player_) player_->setSpeed(speed);
}

void GameSession::setMute(bool mute) {
  options_.mute = mute;
  if (!speakers_) return;
  if (mute) {
    speakers_->close();
  } else if (!speakers_->opened()) {
    speakers_->open(soundRate_);
    speakers_->retune(soundRate_, soundRatio_);
  }
}

void GameSession::setScale(unsigned scale) {
  options_.scale = std::max(scale, 1u);
  if (player_) player_->setScale(options_.scale);
}

SessionStatus GameSession::status() const {
  SessionStatus status{.disassembling = live_.has_value(), .running = false, .resumable = false, .closing = closing_};
  if (live_) {
    const LiveStatus look = live_->status();
    const bool stopped = look.stopped != Stopped::No;
    status.running = !stopped && !closing_;
    status.resumable = stopped && !closing_ && panelOf(look, {}).canResume;
  } else {
    status.running = !pausedByHand_ && !closing_;
    status.resumable = pausedByHand_ && !closing_;
  }
  return status;
}

HotkeyMap GameSession::hotkeys() const {
  return devices_ ? devices_->hotkeys() : HotkeyMap{};
}

std::optional<LiveStatus> GameSession::disassembly() const {
  if (!live_) return std::nullopt;
  return live_->status();
}

std::string GameSession::disassemblyText() const { return live_ ? live_->statusText() : std::string(); }

std::string GameSession::rate() const { return player_ ? player_->rate() : std::string(); }

int GameSession::close() {
  closing_ = true;
  const RunOptions& o = options_;
  Snes& machine = *machine_;
  Player& player = *player_;
  machine.setFrameObserver(nullptr);
  machine.setPpuTimelineObserver(nullptr);
  player.finish();

  // Whatever the last frames left in the save window, on its way out: the machine
  // reports at a frame's end and a window closes whenever a person closes it, so
  // the run settles the file itself rather than losing the moments after the last
  // report. It writes nothing when nothing moved.
  if (save_) {
    machine.setSaveObserver(nullptr);
    save_->changed(machine.state().sram);
    if (!save_->error().empty()) {
      std::cerr << "save: " << save_->error() << "\n";
    } else if (save_->wrote()) {
      say("save: kept in " + save_->name() + "\n");
    }
  }

  if (recording_) {
    const std::vector<std::uint8_t> wav = spc::writeWav(sound_, static_cast<std::uint32_t>(kSampleRate));
    const std::filesystem::path path = std::filesystem::path(o.outDir) / (stem_ + ".wav");
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
  }

  // The close of a run that disassembles as it plays: the buffer played to its
  // end, the last tree written and the two commands run, the window up and
  // answering every request to close until the work is done.
  bool treeWritten = true;
  if (live_) {
    LiveDisassembly& live = *live_;
    const auto always = [](const std::string& line) { std::cerr << (line + "\n"); };
    say("finishing the disassembly: " + sizeText(live.status().buffer.held) + " to play, then the last tree\n");
    live.beginClose();
    // The window's request that ended the loop is the one that started the close.
    static_cast<void>(player.takeCloseAsks());
    const std::string how = howToEndThePlayer();
    bool systemSaid = false;
    while (!live.closed()) {
      // The title says the close's progress itself (`LiveTitle`).
      player.stoppedPass({});
      if (hooks_.idle) hooks_.idle();
      unsigned asks = player.takeCloseAsks() + (requests_ != nullptr ? requests_->take() : 0u);
      for (; asks != 0u; --asks) live.closeAsked(how);
      if (requests_ != nullptr && requests_->systemIsClosing() && !std::exchange(systemSaid, true)) {
        always("Windows is closing the player and ends it in a few seconds whatever it does; the tree holds what "
               "was written before");
      }
      SDL_DelayNS(20'000'000u);
    }
    if (requests_ != nullptr) requests_->done();
    std::string error;
    if (!live.closingTree(error)) {
      always("the tree was not written: " + error);
      treeWritten = false;
    }
    // What the session cost the buffer, so a run that leaves RAM for the files shows.
    say("disassembly: " + sessionText(live.status()) + "\n");
  }

  if (!o.quiet) {
    std::cerr << player.frames() << " frames at " << rateText(player.meanMilliFps()) << " fps\n";
    // How the picture lines were drawn over the run: taken from the frame before or
    // drawn, and under --ppu-verify how many drawn lines disagreed with the record.
    const std::uint64_t lines = player.linesReused() + player.linesDrawn();
    std::cerr << "lines: " << player.linesReused() << " taken from the frame before, " << player.linesDrawn()
              << " drawn";
    if (lines != 0u) std::cerr << " (" << (player.linesReused() * 1000u / lines + 5u) / 10u << " % taken)";
    if (o.ppuVerify) std::cerr << ", " << player.mismatches() << " mismatches";
    std::cerr << "\n";
    // What the GPU cost a frame, and under --gpu-verify what the comparison found.
    if (o.gpuPpu && gpuDevice_.drawCount() != 0u) {
      std::cerr << "gpu: " << (gpuDevice_.drawNanos() / gpuDevice_.drawCount() + 500u) / 1000u
                << " µs a frame to upload and draw (" << (gpuDevice_.drawNanosLeast() + 500u) / 1000u << "–"
                << (gpuDevice_.drawNanosMost() + 500u) / 1000u << ")\n";
    }
    if (o.gpuVerify) {
      std::cerr << "gpu-verify: " << player.gpuCompared() << " frames, " << player.gpuDiffered() << " differed, "
                << player.gpuShapesDiffered() << " shapes differed, first at "
                << (player.gpuFirstDifference().empty() ? "-" : player.gpuFirstDifference()) << "\n";
    }
  }
  // The sound device first, then the picture's renderer and panel: the window is
  // the host's from here.
  speakers_.reset();
  player_.reset();
  return treeWritten ? 0 : 1;
}

}  // namespace snaggletooth::player
