#include "player/run.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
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
#include "player/emulation_thread.h"
#include "player/fit.h"
#include "player/fit_gpu.h"
#include "player/frame_port.h"
#include "player/game_loop.h"
#include "player/interlace.h"
#include "player/pads.h"
#include "player/panel.h"
#include "player/panel_sdl.h"
#include "player/pause.h"
#include "player/sha1.h"
#include "player/sound_follow.h"
#include "player/state_file.h"
#include "player/thread_schedule.h"
#include "snaggletooth/snes/cartridge.h"
#include "spc/wav_writer.h"

namespace snaggletooth::player {
namespace {

// The DSP's own rate and shape, which the playback device is asked for directly so
// nothing resamples what the machine made.
constexpr int kSampleRate = 32000;
constexpr int kChannels = 2;
constexpr int kBytesPerSample = kChannels * static_cast<int>(sizeof(std::int16_t));

// A rate the tool holds as a ratio, in the thousandths of a frame a second a measured
// one is reported in, so the rate a run is held to and the rate it achieves read alike.
[[nodiscard]] std::uint64_t milliFps(FrameRate rate) {
  if (!isRate(rate)) return 0u;
  return (rate.numerator * 1000u + rate.denominator / 2u) / rate.denominator;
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

}  // namespace

PadFamily padFamilyOf(SDL_GamepadType type) {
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

FaceLabels faceLabelsOf(SDL_Gamepad* pad) {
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

PadInput padInputOf(SDL_Gamepad* pad) {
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

  // A new mapping for the devices already open: the keyboard and the hotkeys
  // resolved again, each pad resolved again with the family and letters it was
  // opened with, and every controller seated again in the order it arrived, each
  // by its new choice. Nothing changes where the keyboard or the hotkeys do not
  // resolve.
  [[nodiscard]] bool reconfigure(const PadConfig& config, std::string& error) {
    const std::optional<KeyboardMap> keys = resolveKeyboard(config, keyIdFor, error);
    if (!keys) return false;
    const std::optional<HotkeyMap> hotkeys = resolveHotkeys(config, *keys, thisKeyboard(), keyIdFor, error);
    if (!hotkeys) return false;
    const std::lock_guard lock(mutex_);
    config_ = config;
    keyboard_ = *keys;
    hotkeys_ = *hotkeys;
    PortAssignment seated;
    seated.setKinds(ports_.kinds());
    for (Pad& pad : pads_) {
      pad.map = resolve(config_, pad.family, pad.labels);
      (void)seated.plug(static_cast<int>(pad.id), pad.map.port);
    }
    ports_ = seated;
    return true;
  }

  // The hotkey `key`, pressed with `held`, is a chord of, the first in
  // `allHotkeys` order; nothing where it is none. Left and right of a modifier are
  // one, and the locks are no part of a chord.
  [[nodiscard]] std::optional<Hotkey> hotkeyPressed(KeyId key, SDL_Keymod held) const {
    for (const Hotkey hotkey : allHotkeys()) {
      if (pressed(hotkeys_.of(hotkey), key, modifiersOf(held))) return hotkey;
    }
    return std::nullopt;
  }
  // The pause chord as the person presses it, for the panel: the first one the
  // configuration gives, its modifiers and its key as the keyboard names them —
  // `Cmd+P` on a Mac, `Ctrl+P` elsewhere by default. Empty where none is given.
  [[nodiscard]] std::string pauseChordText() const {
    const std::vector<Chord>& pause = hotkeys_.of(Hotkey::Pause);
    if (pause.empty()) return {};
    return chordText(pause.front());
  }
  [[nodiscard]] const HotkeyMap& hotkeys() const noexcept { return hotkeys_; }
  // `key` pressed with `held`, as a chord.
  [[nodiscard]] static Chord chordOf(KeyId key, SDL_Keymod held) { return Chord{.modifiers = modifiersOf(held), .key = key}; }

  // The keyboard drives its port only while `window` has the keyboard focus; with
  // none, while any of the application's windows has it. Set before the game runs.
  void needFocus(SDL_Window* window) {
    focus_ = window;
    focused_.store(SDL_GetKeyboardFocus() == window);
  }
  // The window `id` gained or lost the keyboard, as the window's events say: the
  // thread at the sample point reads whether `focus_` has it from here.
  void keyboardFocus(SDL_WindowID id, bool has) {
    if (focus_ != nullptr && SDL_GetWindowID(focus_) == id) focused_.store(has);
  }

  [[nodiscard]] std::array<PortSetting, 2> kinds() const {
    const std::lock_guard lock(mutex_);
    return ports_.kinds();
  }

  void opened(SDL_JoystickID id) {
    // A pad taken already, connected before the game opened, is not taken twice.
    {
      const std::lock_guard lock(mutex_);
      for (const Pad& pad : pads_) {
        if (pad.id == id) return;
      }
    }
    // The device is opened with the lock let go: opening one can take a good part
    // of a second, and the ports are read on the machine's thread meanwhile.
    SDL_Gamepad* handle = SDL_OpenGamepad(id);
    if (handle == nullptr) {
      std::cerr << "a controller could not be opened: " << SDL_GetError() << "\n";
      return;
    }
    const PadFamily family = padFamilyOf(SDL_GetGamepadType(handle));
    const FaceLabels labels = faceLabelsOf(handle);
    const char* name = SDL_GetGamepadName(handle);
    std::optional<Socket> socket;
    GamepadMap map;
    {
      const std::lock_guard lock(mutex_);
      map = resolve(config_, family, labels);
      // A pad with no socket free is kept, idle, and takes one when the ports' kinds
      // next change (`setKinds`).
      socket = ports_.plug(static_cast<int>(id), map.port);
      pads_.push_back(Pad{.id = id, .handle = handle, .family = family, .labels = labels, .map = map});
    }
    if (!quiet_) {
      std::cerr << seatText(socket, map.port) << "a " << padFamilyName(family) << " pad"
                << (name != nullptr ? std::string(", ") + name : std::string()) << "\n";
      if (map.unprintedLabel) {
        std::cerr << "  its configuration names a letter this pad does not print;"
                     " nothing is held by it\n";
      }
    }
  }

  // What each port is set to hold (`PortAssignment::setKinds`): every pad is seated
  // again in the order it arrived. A keyboard on a socket of a port that holds no
  // multitap drives nothing, which is said.
  void setKinds(std::array<PortSetting, 2> kinds) {
    const std::lock_guard lock(mutex_);
    ports_.setKinds(kinds);
    const Socket keys = keyboard_.port;
    if (!quiet_ && keys.slot != 0 && kinds[static_cast<std::size_t>(keys.port)] != PortSetting::Multitap) {
      std::cerr << absentText(keys) << "the keyboard\n";
    }
  }

  void closed(SDL_JoystickID id) {
    // The pad leaves the list under the lock and its device is closed after, so a
    // read of the ports on the machine's thread never holds a handle being closed.
    SDL_Gamepad* handle = nullptr;
    std::optional<Socket> socket;
    {
      const std::lock_guard lock(mutex_);
      for (std::size_t i = 0; i < pads_.size(); ++i) {
        if (pads_[i].id != id) continue;
        socket = ports_.socketOf(static_cast<int>(id));
        handle = pads_[i].handle;
        pads_.erase(pads_.begin() + static_cast<std::ptrdiff_t>(i));
        break;
      }
      ports_.unplug(static_cast<int>(id));
    }
    if (handle != nullptr) SDL_CloseGamepad(handle);
    if (socket && !quiet_) std::cerr << placeText(*socket) << ": the pad was pulled out\n";
  }

  // What a port holds now, by the kind it is set to (`portState`): in each socket
  // the keyboard where it is on that socket and every pad seated there, their
  // buttons added. A port set to `Automatic` with neither is empty, which a
  // program reads as an empty port rather than as a controller holding nothing.
  // Read on the thread at the sample point, which is the machine's where it has
  // one of its own; SDL reads a pad's buttons and the keyboard's keys from any
  // thread.
  [[nodiscard]] disasm::PortState port(snaggletooth::JoypadPort which) {
    const std::lock_guard lock(mutex_);
    std::array<std::optional<snaggletooth::Joypad>, 4> seated{};
    for (std::uint8_t slot = 0; slot < seated.size(); ++slot) {
      const Socket here{.port = which, .slot = slot};
      std::optional<snaggletooth::Joypad>& pad = seated[slot];
      if (keyboard_.port == here) pad = keysDown();
      for (const Pad& one : pads_) {
        if (ports_.socketOf(static_cast<int>(one.id)) != here) continue;
        const snaggletooth::Joypad from = padFromGamepad(padInputOf(one.handle), one.map);
        pad = pad ? either(*pad, from) : from;
      }
    }
    return portState(ports_.kinds()[static_cast<std::size_t>(which)], seated);
  }

 private:
  struct Pad {
    SDL_JoystickID id;
    SDL_Gamepad* handle;
    PadFamily family;
    FaceLabels labels;
    GamepadMap map;
  };

  // A place as the status lines name it: `port 1`, or `port 2, socket b`.
  [[nodiscard]] static std::string placeText(Socket socket) {
    std::string text = socket.port == snaggletooth::JoypadPort::One ? "port 1" : "port 2";
    if (socket.slot != 0) text += std::string(", socket ") + static_cast<char>('a' + socket.slot);
    return text;
  }
  // The line's opening for a socket named where its port holds no multitap.
  [[nodiscard]] static std::string absentText(Socket socket) {
    return "socket " + socketName(socket) + " is not there, port " +
           (socket.port == snaggletooth::JoypadPort::One ? "1" : "2") + " holds no multitap: ";
  }
  // The opening of a pad's line: where it was seated, or why it is idle.
  [[nodiscard]] std::string seatText(const std::optional<Socket>& socket, PortChoice wanted) const {
    if (socket) return placeText(*socket) + ": ";
    const std::optional<Socket> pinned = pinnedSocket(wanted);
    if (pinned && pinned->slot != 0 && ports_.kinds()[static_cast<std::size_t>(pinned->port)] != PortSetting::Multitap) {
      return absentText(*pinned);
    }
    return "no free socket: ";
  }

  [[nodiscard]] static std::uint8_t modifiersOf(SDL_Keymod held) {
    unsigned modifiers = 0;
    if ((held & SDL_KMOD_GUI) != 0) modifiers |= kModifierCmd;
    if ((held & SDL_KMOD_CTRL) != 0) modifiers |= kModifierCtrl;
    if ((held & SDL_KMOD_ALT) != 0) modifiers |= kModifierAlt;
    if ((held & SDL_KMOD_SHIFT) != 0) modifiers |= kModifierShift;
    return static_cast<std::uint8_t>(modifiers);
  }

  // The buttons the keyboard holds now. A key held with Control, Shift, Alt or
  // Command is another key than the key alone and holds no button, unless the
  // mapping gives that modifier key to a button itself (`padFromKeyboard`).
  [[nodiscard]] snaggletooth::Joypad keysDown() const {
    static constexpr KeyId kModifiers[] = {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_LSHIFT,
                                           SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LALT, SDL_SCANCODE_RALT,
                                           SDL_SCANCODE_LGUI, SDL_SCANCODE_RGUI};
    std::vector<KeyId> down;
    if (focus_ == nullptr || focused_.load()) {
      int count = 0;
      const bool* state = SDL_GetKeyboardState(&count);
      for (int code = 0; code < count; ++code) {
        if (state[code]) down.push_back(static_cast<KeyId>(code));
      }
    }
    return padFromKeyboard(down, keyboard_, kModifiers);
  }

  // The ports are read on the thread at the sample point while the plugs, the
  // pulls, the kinds and a new mapping arrive on the window's: the lock makes
  // each whole against the others.
  mutable std::mutex mutex_;
  PadConfig config_;
  SDL_Window* focus_ = nullptr;  // the window that must have the keyboard for it to drive a pad; null for any
  std::atomic<bool> focused_{true};  // and whether it has it, as the window's events last said
  KeyboardMap keyboard_;
  HotkeyMap hotkeys_;
  PortAssignment ports_;
  std::vector<Pad> pads_;
  bool quiet_ = false;
};

// The default playback device, taking the DSP's frames as they are made. A tool
// that could not open one still runs — the machine is the point and the picture is
// still there — so every method is safe on a sink that never opened. `put` and
// `retune` are called on the thread the machine is stepped on and the rest on the
// window's, which are two threads where the machine has its own; each call is made
// whole under one lock.
//
// The device plays within half a percent of the rate it is told, as the queue asks
// (`SoundFollow`): the queue is held two and a half frames ahead of the speakers, so
// the run's pace and the device's crystal never drift apart.
class Sound {
 public:
  // `rate` is the rate the run delivers samples at as it opens — the DSP's own where
  // the run is held to the console, a shade under it where the run is held to a
  // slower panel. `frameNanos` is the console's frame, which the queue's level is
  // counted in.
  Sound(int rate, std::uint64_t frameNanos)
      : rate_(rate), frameNanos_(frameNanos), follow_(followTargetBytes(rate, frameNanos, 1.0f)) {}

  ~Sound() {
    if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
  }

  Sound(const Sound&) = delete;
  Sound& operator=(const Sound&) = delete;

  // Opens the device and starts it, telling it the rate the run delivers samples at.
  // Says why it could not rather than failing the run.
  void open() {
    const std::lock_guard lock(mutex_);
    start();
  }

  // Opens the device again at the rate and the speed `retune` last gave.
  void reopen() {
    const std::lock_guard lock(mutex_);
    start();
    tune();
  }

  // The frames the machine has just made, handed to the device — unless the sound
  // already queued has run far enough ahead of the speakers that keeping this chunk
  // would only add to the delay. What was queued before the chunk moves the ratio
  // the device plays at.
  void put(const std::vector<snaggletooth::StereoFrame>& frames) {
    const std::lock_guard lock(mutex_);
    if (stream_ == nullptr || frames.empty()) return;
    const int queued = SDL_GetAudioStreamQueued(stream_);
    if (queued > bound_) return;
    if (queued >= 0) {
      const float follow = follow_.ratio(queued);
      if (std::fabs(follow - applied_) > kRatioStep) {
        SDL_SetAudioStreamFrequencyRatio(stream_, ratio_ * follow);
        applied_ = follow;
      }
    }
    SDL_PutAudioStreamData(stream_, frames.data(),
                           static_cast<int>(frames.size() * sizeof(snaggletooth::StereoFrame)));
  }

  // The stream told it arrives at `rate` and played `ratio` times as fast, its
  // pitch with it; the queue's bound stays a quarter of a second of what plays. A
  // device that is closed takes both when it is next opened (`reopen`).
  void retune(int rate, float ratio) {
    const std::lock_guard lock(mutex_);
    rate_ = rate;
    ratio_ = ratio;
    tune();
  }

  // The device closed; `put` then keeps nothing.
  void close() {
    const std::lock_guard lock(mutex_);
    if (stream_ != nullptr) SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
  }
  [[nodiscard]] bool opened() const {
    const std::lock_guard lock(mutex_);
    return stream_ != nullptr;
  }

 private:
  void start() {
    // How far the sound may run ahead of the speakers before a chunk is left out: a
    // quarter of a second, which is latency a person notices. The machine is paced to a
    // frame interval and the device consumes at its own crystal, so the two drift apart
    // slowly; dropping a chunk costs a tenth of a frame of sound and puts the queue back
    // where it belongs.
    bound_ = rate_ * kBytesPerSample / 4;
    follow_.setTarget(followTargetBytes(rate_, frameNanos_, 1.0f));
    follow_.reset();
    applied_ = 1.0f;
    const SDL_AudioSpec spec{.format = SDL_AUDIO_S16, .channels = kChannels, .freq = rate_};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream_ == nullptr) {
      std::cerr << "no sound: " << SDL_GetError() << "\n";
      return;
    }
    SDL_ResumeAudioStreamDevice(stream_);
  }

  void tune() {
    bound_ = static_cast<int>(static_cast<float>(rate_ * kBytesPerSample / 4) * ratio_);
    follow_.setTarget(followTargetBytes(rate_, frameNanos_, ratio_));
    if (stream_ == nullptr) return;
    const SDL_AudioSpec spec{.format = SDL_AUDIO_S16, .channels = kChannels, .freq = rate_};
    SDL_SetAudioStreamFormat(stream_, &spec, nullptr);
    SDL_SetAudioStreamFrequencyRatio(stream_, ratio_ * applied_);
  }

  // The least change of the followed ratio that is passed to the device.
  static constexpr float kRatioStep = 0.00001f;

  mutable std::mutex mutex_;
  SDL_AudioStream* stream_ = nullptr;
  int bound_ = 0;
  int rate_;            // the rate the stream arrives at
  float ratio_ = 1.0f;  // and the speed it is played at over that
  std::uint64_t frameNanos_;  // the console's frame
  SoundFollow follow_;        // the ratio the queue's level asks for
  float applied_ = 1.0f;      // and the one the device plays at, over `ratio_`
};

// The window's side of a run: the picture presented, the events, the keyboard and
// the pads, the title, the panel over a stopped game, and what the person asked
// for since the game's side last looked. Each call does its work at once, on the
// thread that calls it, which is the thread that made the window. A game stepped
// on that thread (`game_loop.h`) is given this as its port. A game on a thread of
// its own is given a `PostedPort` (`emulation_thread.h`), and the session makes
// these calls from the window's thread with what that port holds. Under --gpu-ppu
// the window is the GPU device's, and a frame is presented from the device's
// texture. With a fit (`SessionHooks::fit`) the picture is fitted to the window at
// each present and the window follows a `WindowFollow`.
class Player final : public FramePort {
 public:
  // `recorded` is a run read from a script or written to one.
  Player(snaggletooth::Region region, bool recorded, Devices& devices, unsigned scale, Vsync vsync, bool unthrottled,
         SdlGpuDevice* gpu, const std::string& title, const SessionHooks& hooks)
      : hooks_(hooks),
        region_(region),
        clock_(snaggletooth::consoleClock(region)),
        fitted_(hooks.fit.has_value()),
        shape_(hooks.fit ? hooks.fit->shape : PixelShape::Square),
        interfaceScale_(hooks.fit ? hooks.fit->interfaceScale : 1.0f),
        recorded_(recorded),
        devices_(devices),
        scale_(scale),
        vsync_(vsync),
        unthrottled_(unthrottled),
        gpu_(gpu),
        title_(title) {}

  // The renderer and the texture are destroyed and the GPU device gives the window
  // back; the window itself is the host's. With a fit the fitted draw goes before
  // what it draws through, and a device the session opened for the renderer goes
  // after the renderer.
  ~Player() override {
    // The panel first: it draws through the renderer or the device's window.
    panelHost_.reset();
    fitState_.reset();
    if (texture_ != nullptr) SDL_DestroyTexture(texture_);
    if (renderer_ != nullptr) SDL_DestroyRenderer(renderer_);
    if (fitDevice_ != nullptr) SDL_DestroyGPUDevice(fitDevice_);
    if (gpu_ != nullptr) {
      gpu_->setPicture({});
      fitPipeline_.reset();
      gpu_->releaseWindow();
    }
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
  //
  // With a fit the window is the host's size or the preset's (`Fit::followsScale`),
  // or held as `Fit::follow` holds it, and stays whatever size it is given; each present fits the picture to it. The
  // renderer is SDL's `gpu` renderer over a device opened here, drawing through the
  // fitted draw's render state, or under --gpu-ppu the device's present draws
  // through the fitted draw's pipeline. Where the device, that renderer or the
  // state is not made, the renderer is SDL's default one with its pixel-art filter
  // on the texture, and the run says so.
  [[nodiscard]] bool open(SDL_Window* window, std::string& error) {
    window_ = window;
    if (gpu_ == nullptr) {
      if (fitted_) openFitRenderer();
      if (renderer_ == nullptr) renderer_ = SDL_CreateRenderer(window_, nullptr);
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
      SDL_SetTextureScaleMode(texture_, fitted_ && !fitState_ ? SDL_SCALEMODE_PIXELART : SDL_SCALEMODE_NEAREST);
      // A fitted picture is drawn whole and opaque, with nothing mixed under it.
      if (fitted_) SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_NONE);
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
      const FrameRate console = consoleFrameRate(clock_);
      opened_ = SpeedPlan{.pacing = Pacing{.rate = console, .locked = false},
                          .paced = std::nullopt,
                          .showEvery = FramePace(unthrottledShowRate(console, panelRate())).wholeNanos(),
                          .unthrottled = true,
                          .scaled = false};
    } else {
      opened_ = holdToPanel();
    }
    if (gpu_ != nullptr) {
      std::string refused;
      if (!gpu_->claim(window_, opened_.pacing.locked && !unthrottled_, refused)) {
        error = "the GPU device cannot present to the window: " + refused;
        return false;
      }
      if (fitted_) {
        // The device's present draws the picture through the fitted draw's pipeline,
        // at the pixel shape as it stands at that present.
        fitPipeline_ = std::make_unique<FitPipeline>(gpu_->device());
        gpu_->setPicture([this](const PresentPicture& present) {
          const bool drawn = fitPipeline_->draw(present.command, present.swapchain, present.format,
                                                present.swapchainWidth, present.swapchainHeight, present.texture,
                                                present.width, present.rows, present.top, aspect());
          if (!drawn && !fitRefused_) {
            std::cerr << "the GPU device cannot draw the fitted picture: " << fitPipeline_->error() << "\n";
            fitRefused_ = true;
          }
          return drawn;
        });
      }
    }
    if (fitted_) {
      if (hooks_.fit->follow) {
        follow_ = *hooks_.fit->follow;
      } else if (hooks_.fit->followsScale) {
        setWindowSize(follow_.choose(scale_, lines_, aspect(), 0u));
      } else {
        int width = 0;
        int height = 0;
        if (SDL_GetWindowSize(window_, &width, &height) && width > 0 && height > 0) {
          follow_.asked = WindowSize{.width = static_cast<unsigned>(width), .height = static_cast<unsigned>(height)};
        }
      }
    }
    // A host that draws over the picture has the window's context from the start.
    if (hooks_.overlay && !makeHost(error)) return false;
    return true;
  }

  // What the run opened with: the rate it is held to, whether the present waits
  // for a refresh, and the show interval of a run that opened unthrottled.
  [[nodiscard]] const SpeedPlan& opened() const noexcept { return opened_; }

  // The window at `scale` times the frame's shape now, and the panel's text with it.
  // With a fit, the preset `scale` chosen: the window at the picture times `scale`
  // now, or once full screen ends, and the panel's text left as it is.
  void setScale(unsigned scale) {
    scale = std::max(scale, 1u);
    if (fitted_) {
      scale_ = scale;
      const WindowSize size = follow_.choose(scale_, lines_, aspect(), bandInPoints());
      if (!follow_.fullScreen) setWindowSize(size);
      return;
    }
    if (scale == scale_) return;
    const unsigned width = windowSize_.width / scale_;
    const unsigned height = windowSize_.height / scale_;
    scale_ = scale;
    sizeWindow(windowSize(width, height, scale_));
    if (panelHost_ != nullptr) panelHost_->scaleText(panelTextScale(scale_));
  }

  // With a fit: the pixel shape from the next present, a window at a preset given
  // the new shape's size, and a stop's next pass told to present the picture again.
  void setPixelShape(PixelShape shape) {
    if (!fitted_ || shape == shape_) return;
    shape_ = shape;
    follow();
    exposed_ = true;
  }

  // With a fit: what is drawn over the game sized `factor` times Dear ImGui's own.
  void setInterfaceScale(float factor) {
    if (!fitted_) return;
    interfaceScale_ = factor;
    if (panelHost_ != nullptr) panelHost_->scaleText(interfaceScale_);
  }

  // The multiple the window is held to: with a fit the preset standing, or nothing
  // once the person sized the window; without one the scale.
  [[nodiscard]] std::optional<unsigned> preset() const noexcept {
    return fitted_ ? follow_.preset : std::optional<unsigned>(scale_);
  }

  // With a fit, what the window is held to.
  [[nodiscard]] std::optional<WindowFollow> windowFollow() const noexcept {
    return fitted_ ? std::optional<WindowFollow>(follow_) : std::nullopt;
  }

  // With a fit, from inside a loop of the system's that holds the window's thread:
  // the last picture presented again where the window's pixels are not the size of
  // the last present, with the host's overlay and a stop's panel over it as a
  // stop's pass draws them. No event reaches that drawing, and what it answers is
  // dropped. SDL's `gpu` renderer draws into a buffer the size of the present
  // before, so a new size is presented twice, the second time into a buffer of
  // that size.
  void presentIfResized() {
    if (!fitted_) return;
    int width = 0;
    int height = 0;
    if (!SDL_GetWindowSizeInPixels(window_, &width, &height)) return;
    if (width == presentedWidth_ && height == presentedHeight_ && presentedSettled_) return;
    const bool overlaid = beginOverlay();
    if (panelUp_ && panelLook_) {
      if (!overlaid) panelHost_->begin();
      static_cast<void>(drawPanel(panelLook_(), panelEdits_));
      presentAgain(true);
    } else {
      presentAgain(overlaid);
    }
  }

  // The reset button. A run that is read from a script or written to one has no
  // word for it — a script is pads and frames — so there the button is left alone,
  // and the run says so the first time it is pressed.
  void pressReset() {
    if (!recorded_) {
      resetAsked_ = true;
      return;
    }
    if (!resetRefused_) {
      std::cerr << "reset: a recorded run has no word for the reset button; it is left alone\n";
    }
    resetRefused_ = true;
  }

  // The state's hotkeys — Save State, Load State, a slot, the next slot and the
  // previous one — pressed since the session last took one, oldest first.
  [[nodiscard]] std::optional<Hotkey> takeHotkeyAsked() {
    if (hotkeysAsked_.empty()) return std::nullopt;
    const Hotkey hotkey = hotkeysAsked_.front();
    hotkeysAsked_.pop_front();
    return hotkey;
  }
  // A save or a load for the game's side, which takes one a step (`takeStateRequest`).
  void askState(StateRequest request) { stateAsked_.push_back(std::move(request)); }
  // What the game's side did with a request, oldest first, once each.
  [[nodiscard]] std::optional<StateOutcome> takeStateOutcome() {
    if (stateDone_.empty()) return std::nullopt;
    StateOutcome outcome = std::move(stateDone_.front());
    stateDone_.pop_front();
    return outcome;
  }
  // Called at each `idle`, before the host's: the session's work between two runs.
  void setBetweenRuns(std::function<void()> work) { betweenRuns_ = std::move(work); }

  // `text` over the picture, at the bottom left, for two seconds from now: drawn at
  // every present, every pass of a stop and every present made again, over the
  // host's overlay and the panel (`drawNotice`). A notice set while one stands
  // takes its place and its two seconds. Where no context can be made over the
  // window the run says so once, and the notice is not drawn.
  void notice(std::string text) {
    notice_ = std::move(text);
    noticeUntil_ = static_cast<std::uint64_t>(SDL_GetTicksNS()) + kNoticeNanos;
    exposed_ = true;  // a stop's next pass shows it
  }

  // The game is ended as the window's close button ends it.
  void requestClose() noexcept {
    closed_ = true;
    ++closeAsks_;
  }
  // Asked by `closing` where the window itself was not closed: whether a request
  // to close arrived from outside the window.
  void setOutsideClose(std::function<bool()> asked) { outsideClose_ = std::move(asked); }
  // The requests to close the window system made since this last said so: the
  // window's close button, Command-Q, the dock.
  [[nodiscard]] unsigned takeCloseAsks() noexcept { return std::exchange(closeAsks_, 0u); }

  // The host asks a disassembly to stop or to resume, as the chord does.
  void askToggle() noexcept { toggleAsked_ = true; }
  // The host asks for a speed, which the game's side takes between two runs.
  void askSpeed(const Speed& speed) { speedAsked_ = speed; }

  // Every event waiting taken, as `pads` and `stopped` take them, and what each
  // port holds now with no event taken: the two halves of `pads`, for a game on
  // a thread of its own, whose window takes the events on its passes and whose
  // thread reads the ports at its sample points (`PostedSetup::readPads`).
  void takeEvents() { pump(); }
  [[nodiscard]] PortsHeld portsHeld() {
    // Port one is read before port two: a braced list's elements are worked in order.
    return PortsHeld{.one = devices_.port(snaggletooth::JoypadPort::One),
                     .two = devices_.port(snaggletooth::JoypadPort::Two)};
  }
  // An event of this type is dropped as it is polled, before the host is handed
  // it: the one the game's thread wakes the window with.
  void drop(Uint32 type) noexcept { dropped_ = type; }

  // Everything the title says after the game's name, asked for each time the
  // title is set, with what the title would say there by itself (the rate, or a
  // stop's phrase), the steady clock, and the characters the title has room for
  // after the name (`titleRoom`). None unless a run disassembles as it plays.
  void setTitleExtra(std::function<std::string(const std::string& lead, std::uint64_t nanos, std::size_t room)> extra) {
    titleExtra_ = std::move(extra);
  }

  // Under --disasm: the panel each stop and the close draw over the picture
  // (`panel.h`), made over the open window. `look` gives the panel at each pass,
  // and `takePanel` answers what the person did in it. False with `error` set
  // where Dear ImGui's backends do not start over the window.
  [[nodiscard]] bool openPanel(std::function<PanelModel()> look, std::string& error) {
    if (panelHost_ == nullptr && !makeHost(error)) return false;
    panelLook_ = std::move(look);
    return true;
  }

  // The rate the title last showed, `60.1 fps`; empty before the first.
  [[nodiscard]] const std::string& shownRate() const noexcept { return rate_; }

  // ---- FramePort, from inside a frame report ----

  void show(const Shown& picture) override {
    // The window is this frame's own pixels times the scale, so a nearest-neighbor present
    // makes each source pixel a scale-by-scale block. A frame of a new shape — interlace
    // turned on, hi-res entered — resizes the window to fit before it is shown. With a
    // fit the window keeps its size and the picture is fitted to it.
    shape(picture.width, picture.height);
    const SDL_Rect rows{0, 0, static_cast<int>(picture.width), static_cast<int>(picture.height)};
    SDL_UpdateTexture(texture_, &rows, picture.pixels, static_cast<int>(picture.width * 4u));
    const SDL_FRect source{0.0f, 0.0f, static_cast<float>(picture.width),
                           static_cast<float>(picture.height)};
    const bool overlaid = beginOverlay();
    if (fitted_) {
      drawFitted(source);
    } else {
      SDL_RenderClear(renderer_);
      SDL_RenderTexture(renderer_, texture_, &source, pictureRect());
    }
    if (overlaid) {
      drawNoticeLast();
      panelHost_->end(renderer_);
    }
    SDL_RenderPresent(renderer_);
    lastSource_ = source;
    notePresented();
  }

  // With a fit the frame's lines are taken, and a window at a preset is given the
  // size they ask for.
  void shape(unsigned width, unsigned rows) override {
    if (fitted_) {
      if (rows != 0u) lines_ = pictureLines(rows);
      follow();
      return;
    }
    const WindowSize want = windowSize(width, rows, scale_);
    if (want != windowSize_) sizeWindow(want);
  }

  void showDevice(unsigned width, unsigned rows) override {
    const bool overlaid = beginOverlay();
    if (overlaid) {
      drawNoticeLast();
      overlayOnDevice();
    }
    if (!gpu_->present(width, rows, top_) && !presentRefused_) {
      std::cerr << "the GPU device cannot present: " << SDL_GetError() << "\n";
      presentRefused_ = true;
    }
    if (overlaid) gpu_->setOverlay({}, {});
    lastShownWidth_ = width;
    lastShownRows_ = rows;
    notePresented();
  }

  // The pacing, the present's wait for the refresh and the show interval set for
  // `speed`.
  [[nodiscard]] SpeedPlan takeSpeed(const Speed& speed) override {
    if (!speed.unlimited && speed.percent == 100u) {
      const SpeedPlan plan = holdToPanel();
      if (renderer_ != nullptr && !plan.pacing.locked) SDL_SetRenderVSync(renderer_, 0);
      if (gpu_ != nullptr) gpu_->setWaitForRefresh(plan.pacing.locked);
      return plan;
    }
    const FrameRate console = consoleFrameRate(clock_);
    const bool scaled = !speed.unlimited;
    const FrameRate held = speed.unlimited ? console : scaledRate(console, speed.percent);
    if (renderer_ != nullptr) SDL_SetRenderVSync(renderer_, 0);
    if (gpu_ != nullptr) gpu_->setWaitForRefresh(false);
    return SpeedPlan{.pacing = Pacing{.rate = held, .locked = false},
                     .paced = scaled ? std::optional<FrameRate>(held) : std::nullopt,
                     .showEvery = FramePace(unthrottledShowRate(held, panelRate())).wholeNanos(),
                     .unthrottled = speed.unlimited,
                     .scaled = scaled};
  }

  // The plugs, the pulls and the keys are taken before anything reads them.
  [[nodiscard]] PortsHeld pads(std::uint32_t, bool live) override {
    pump();
    if (!live) return PortsHeld{};
    return portsHeld();
  }

  void rate(const std::string& text, std::uint64_t nanos) override {
    rate_ = text;
    const std::string title = title_ + " — " + (titleExtra_ ? titleExtra_(text, nanos, titleRoom()) : text);
    SDL_SetWindowTitle(window_, title.c_str());
  }

  // ---- FramePort, between two runs of the machine ----

  [[nodiscard]] bool closing() override { return closed_ || (outsideClose_ && outsideClose_()); }
  [[nodiscard]] bool takePause() override { return std::exchange(pauseAsked_, false); }
  [[nodiscard]] bool takeToggle() override { return std::exchange(toggleAsked_, false); }
  [[nodiscard]] bool handPaused() override { return handPaused_; }
  void setHandPaused(bool paused) override { handPaused_ = paused; }
  [[nodiscard]] bool takeReset() override { return std::exchange(resetAsked_, false); }
  [[nodiscard]] std::optional<Speed> takeSpeedAsked() override { return std::exchange(speedAsked_, std::nullopt); }
  [[nodiscard]] std::optional<PanelActions> takePanel() override { return std::exchange(panelDid_, std::nullopt); }
  [[nodiscard]] std::optional<StateRequest> takeStateRequest() override {
    if (stateAsked_.empty()) return std::nullopt;
    StateRequest request = std::move(stateAsked_.front());
    stateAsked_.pop_front();
    return request;
  }
  void stateDone(StateOutcome outcome) override { stateDone_.push_back(std::move(outcome)); }
  // The session's work between two runs first, then the host's.
  void idle() override {
    if (betweenRuns_) betweenRuns_();
    if (hooks_.idle) hooks_.idle();
  }

  // ---- FramePort, a stop ----

  // Asks the window system to draw the eye to the window until it has the focus.
  void attention() override { SDL_FlashWindow(window_, SDL_FLASH_UNTIL_FOCUSED); }

  // One pass of a stop or of the close, while the machine runs nothing: the events;
  // where a panel is open, the panel drawn over the last picture with the host's
  // overlay under it, presented every pass, and what the person did in it kept for
  // `takePanel`; with none, the last picture presented again with the host's overlay
  // every pass where there is one, and where the window was exposed where there is
  // not; and the title set to `status` beside the game's name when it changed and
  // half a second has passed since it was last set. The first pass after `resumed`
  // sets it at once.
  void stopped(const std::string& status) override {
    panelUp_ = static_cast<bool>(panelLook_);
    pump();
    const bool exposed = std::exchange(exposed_, false);
    const bool overlaid = beginOverlay();
    if (panelUp_) {
      if (!overlaid) panelHost_->begin();
      const PanelActions did = drawPanel(panelLook_(), panelEdits_);
      presentAgain(true);
      panelDid_ = did;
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

  // A stop is over: the next stop's first pass sets the title at once, and the
  // panel is gone.
  void resumed(std::uint64_t) override {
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

 private:
  static constexpr unsigned kWidth = 256u;
  static constexpr unsigned kTextureWidth = 512u;
  static constexpr unsigned kShortHeight = 224u;
  static constexpr unsigned kTallHeight = 239u;
  // The texture holds the largest thing shown: a woven interlaced frame, twice the
  // taller field's height.
  static constexpr unsigned kTextureHeight = 2u * kTallHeight;
  // How long a notice stands.
  static constexpr std::uint64_t kNoticeNanos = 2'000'000'000u;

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

  // What the run is held to, decided once the window is up and the panel it opened on
  // can be asked what it runs at. A panel within a hundredth of the console's rate
  // carries one frame per refresh, so the run takes the panel's rate and the present is
  // asked to wait for one; any other panel, or one that reports no rate at all, leaves
  // the run on the console's own with the present handed straight back.
  [[nodiscard]] SpeedPlan holdToPanel() {
    SpeedPlan plan;
    plan.pacing = paceRun(consoleFrameRate(clock_), panelRate(), vsync_);
    if (!plan.pacing.locked) return plan;
    plan.paced = plan.pacing.rate;
    if (renderer_ == nullptr) return plan;  // the GPU device's swapchain waits for the refresh instead
    if (!SDL_SetRenderVSync(renderer_, 1)) {
      // The rate still holds — the frame interval is the panel's either way — and only
      // the phase within a refresh is lost, so the run goes on and says what it lost.
      std::cerr << "the picture will not wait for a refresh: " << SDL_GetError() << "\n";
    }
    return plan;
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

  // ---- with a fit ----

  // The pixel's aspect at the shape as it stands.
  [[nodiscard]] PixelAspect aspect() const noexcept { return pixelAspect(shape_, region_); }

  // The host's band in the window's own coordinates: its rows in pixels over the
  // pixels the window has to a coordinate.
  [[nodiscard]] unsigned bandInPoints() const {
    if (top_ == 0u) return 0u;
    const float density = SDL_GetWindowPixelDensity(window_);
    if (density <= 0.0f) return top_;
    return static_cast<unsigned>(std::lround(static_cast<float>(top_) / density));
  }

  void setWindowSize(WindowSize size) {
    SDL_SetWindowSize(window_, static_cast<int>(size.width), static_cast<int>(size.height));
  }

  // A window at a preset given the size the picture's lines, the pixel shape and
  // the band ask for now, where that is not the size it was last given.
  void follow() {
    if (const std::optional<WindowSize> size = follow_.shaped(lines_, aspect(), bandInPoints())) setWindowSize(*size);
  }

  // A resize, a change of the window's pixels, and full screen begun or ended, each
  // of the game's window, taken into what the window follows; a stop's next pass
  // presents the picture again at the new size. A resize reported while the window
  // system has the window in full screen is the screen's size and is left alone.
  void followWindow(const SDL_Event& event) {
    if (event.type < SDL_EVENT_WINDOW_FIRST || event.type > SDL_EVENT_WINDOW_LAST) return;
    if (event.window.windowID != SDL_GetWindowID(window_)) return;
    if (event.type == SDL_EVENT_WINDOW_RESIZED) {
      if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) == 0u && event.window.data1 > 0 &&
          event.window.data2 > 0) {
        follow_.resized(WindowSize{.width = static_cast<unsigned>(event.window.data1),
                                   .height = static_cast<unsigned>(event.window.data2)});
      }
    } else if (event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN) {
      follow_.entered();
    } else if (event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN) {
      if (const std::optional<WindowSize> size = follow_.left(lines_, aspect(), bandInPoints())) setWindowSize(*size);
    } else if (event.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
      return;
    }
    exposed_ = true;
  }

  // The picture drawn on the CPU has a GPU device opened for it, SDL's `gpu`
  // renderer made over the device, and the fitted draw's render state made over
  // the renderer. Where any of the three is not made, each is released, and the
  // caller makes SDL's default renderer; the run says why, whatever --quiet says.
  void openFitRenderer() {
    std::string reason;
    fitDevice_ = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB, false, nullptr);
    if (fitDevice_ == nullptr) {
      reason = SDL_GetError();
    } else {
      renderer_ = SDL_CreateGPURenderer(fitDevice_, window_);
      if (renderer_ == nullptr) reason = SDL_GetError();
    }
    if (renderer_ != nullptr) fitState_ = FitState::make(renderer_, reason);
    if (fitState_) return;
    if (renderer_ != nullptr) SDL_DestroyRenderer(renderer_);
    renderer_ = nullptr;
    if (fitDevice_ != nullptr) SDL_DestroyGPUDevice(fitDevice_);
    fitDevice_ = nullptr;
    std::cerr << "no GPU device for the picture: " << reason << "; drawn with SDL's pixel-art filter\n";
  }

  // The renderer's output cleared to black and the texture's part `source` drawn
  // in the fit rectangle under the host's band: through the fitted draw's render
  // state, or with the texture's pixel-art filter where there is none.
  void drawFitted(const SDL_FRect& source) {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, SDL_ALPHA_OPAQUE);
    SDL_RenderClear(renderer_);
    int width = 0;
    int height = 0;
    if (!SDL_GetCurrentRenderOutputSize(renderer_, &width, &height) || width <= 0 || height <= 0) return;
    const unsigned pictureWidth = static_cast<unsigned>(source.w);
    const unsigned pictureRows = static_cast<unsigned>(source.h);
    if (pictureWidth == 0u || pictureRows == 0u) return;
    const unsigned outputWidth = static_cast<unsigned>(width);
    const unsigned outputHeight = static_cast<unsigned>(height);
    if (fitState_) {
      fitState_->draw(texture_, pictureWidth, pictureRows, outputWidth, outputHeight, top_, aspect());
      return;
    }
    const FitRect rect = fitRect(outputWidth, outputHeight, top_, pictureLines(pictureRows), aspect());
    if (rect.width == 0u || rect.height == 0u) return;
    const SDL_FRect to{static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
                       static_cast<float>(rect.height)};
    SDL_RenderTexture(renderer_, texture_, &source, &to);
  }

  // With a fit: the window's pixels as a present was made, and whether the present
  // before it was made at the same size.
  void notePresented() {
    if (!fitted_) return;
    int width = 0;
    int height = 0;
    if (!SDL_GetWindowSizeInPixels(window_, &width, &height)) return;
    presentedSettled_ = width == presentedWidth_ && height == presentedHeight_;
    presentedWidth_ = width;
    presentedHeight_ = height;
  }

  // The context over the window, for the disassembly's panel and the host's
  // overlay. False with `error` set where Dear ImGui's backends do not start. With
  // a fit its text is sized in the window's points at the interface's scale, and
  // otherwise by the window's scale.
  [[nodiscard]] bool makeHost(std::string& error) {
    try {
      panelHost_ = std::make_unique<PanelHost>(
          window_, renderer_, gpu_ != nullptr ? gpu_->device() : nullptr,
          gpu_ != nullptr ? gpu_->swapchainFormat() : SDL_GPU_TEXTUREFORMAT_INVALID);
    } catch (const std::runtime_error& e) {
      error = e.what();
      return false;
    }
    if (fitted_) {
      panelHost_->sizeInPoints();
      panelHost_->scaleText(interfaceScale_);
    } else {
      panelHost_->scaleText(panelTextScale(scale_));
    }
    return true;
  }

  // A frame of the window's context begun and the host's overlay drawn in it, the
  // band it takes at the top of the window kept and the window resized where it
  // changed; or begun for the notice where one stands, the context made over the
  // window at its first need. False, with nothing begun, where the host draws no
  // overlay and no notice stands.
  [[nodiscard]] bool beginOverlay() {
    noticeFrame_ = noticeStands();
    if (!hooks_.overlay && !noticeFrame_) return false;
    if (panelHost_ == nullptr && (hooks_.overlay || noticeRefused_ || !makeNoticeHost())) {
      noticeFrame_ = false;
      return false;
    }
    panelHost_->begin();
    if (!hooks_.overlay) return true;
    const float band = hooks_.overlay();
    const unsigned top = band > 0.0f ? static_cast<unsigned>(std::lround(band)) : 0u;
    if (top != top_) {
      top_ = top;
      if (fitted_) {
        follow();
      } else {
        sizeWindow(windowSize_);
      }
    }
    return true;
  }

  // Whether a notice stands. One whose two seconds have passed is gone, and a
  // stop's next pass presents the picture again without it.
  [[nodiscard]] bool noticeStands() {
    if (noticeUntil_ == 0u) return false;
    if (static_cast<std::uint64_t>(SDL_GetTicksNS()) < noticeUntil_) return true;
    noticeUntil_ = 0;
    exposed_ = true;
    return false;
  }

  // The window's context made for a notice; false, said once, where it cannot be.
  [[nodiscard]] bool makeNoticeHost() {
    std::string error;
    if (makeHost(error)) return true;
    std::cerr << "the notice cannot be drawn over the window: " << error << "\n";
    noticeRefused_ = true;
    return false;
  }

  // The notice drawn last in the frame begun, over the host's overlay and the
  // panel, where `beginOverlay` began the frame with one standing.
  void drawNoticeLast() {
    if (noticeFrame_) drawNotice(notice_);
  }

  // The frame begun drawn over the GPU device's next present.
  void overlayOnDevice() {
    gpu_->setOverlay([this](SDL_GPUCommandBuffer* command) { panelHost_->prepare(command); },
                     [this](SDL_GPUCommandBuffer* command, SDL_GPURenderPass* pass) { panelHost_->draw(command, pass); });
  }

  // The last picture presented again, with the frame begun in the window's context
  // over it where `drawn`: the panel, the host's overlay. Over the GPU device that
  // frame is the present's overlay for this one present only, over a black window
  // where no picture has been presented yet — a disassembly's opening stops the
  // game before its first frame.
  void presentAgain(bool drawn) {
    if (drawn) drawNoticeLast();
    if (gpu_ != nullptr) {
      if (lastShownWidth_ == 0u && !drawn) return;
      if (drawn) overlayOnDevice();
      static_cast<void>(gpu_->present(lastShownWidth_, lastShownRows_, top_));
      gpu_->setOverlay({}, {});
      notePresented();
      return;
    }
    if (fitted_) {
      drawFitted(lastSource_);
    } else {
      SDL_RenderClear(renderer_);
      SDL_RenderTexture(renderer_, texture_, &lastSource_, pictureRect());
    }
    if (drawn) panelHost_->end(renderer_);
    SDL_RenderPresent(renderer_);
    notePresented();
  }

  // Every event waiting, the host's first: one the host takes goes no further.
  void pump() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (dropped_ != 0u && event.type == dropped_) continue;
      // Whether the game's window has the keyboard, for the thread that reads it.
      if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        devices_.keyboardFocus(event.window.windowID, event.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
      }
      if (hooks_.event && hooks_.event(event)) continue;
      if (panelHost_ != nullptr && (panelUp_ || hooks_.overlay)) panelHost_->event(event);
      if (fitted_) followWindow(event);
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
        const std::optional<Hotkey> hotkey = devices_.hotkeyPressed(key, event.key.mod);
        if (hotkey == Hotkey::Reset) {
          pressReset();
        } else if (hotkey == Hotkey::Pause) {
          pauseAsked_ = true;
        } else if (hotkey) {
          hotkeysAsked_.push_back(*hotkey);
        }
      }
    }
  }

  const SessionHooks& hooks_;
  snaggletooth::Region region_;
  snaggletooth::ConsoleClock clock_;
  // With a fit (`SessionHooks::fit`): the picture is fitted to the window.
  bool fitted_;
  PixelShape shape_;                // the pixel shape the picture is fitted at
  float interfaceScale_;            // what is drawn over the game, as a factor of Dear ImGui's own size
  WindowFollow follow_;             // what the window is held to
  unsigned lines_ = kShortHeight;   // the picture's lines at the last frame shaped
  SDL_GPUDevice* fitDevice_ = nullptr;        // the device the `gpu` renderer draws through, opened here
  std::unique_ptr<FitState> fitState_;        // the fitted draw through that renderer
  std::unique_ptr<FitPipeline> fitPipeline_;  // under --gpu-ppu, the fitted draw in the device's present
  bool fitRefused_ = false;         // the pipeline was refused and the run said so
  int presentedWidth_ = 0;          // the window's pixels at the last present
  int presentedHeight_ = 0;
  bool presentedSettled_ = false;   // and the present before it was at that size too
  bool recorded_;                   // the run is read from a script or written to one
  Devices& devices_;
  unsigned scale_;
  Vsync vsync_;
  bool unthrottled_;                // the run opened with no frame deadline and no vsync
  SdlGpuDevice* gpu_;               // the GPU PPU's device under --gpu-ppu, else null
  bool presentRefused_ = false;     // the device refused a present and the run said so
  SpeedPlan opened_;                // what the run opened with
  std::string title_;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  WindowSize windowSize_{};  // the window's current pixels, resized when the frame's shape changes
  bool resetAsked_ = false;    // the reset button was pressed since the game's side last took it
  bool resetRefused_ = false;  // and a recorded run has already said it leaves it alone
  bool pauseAsked_ = false;    // the pause chord was pressed since the game's side last took it
  bool toggleAsked_ = false;   // the host asked a disassembly to stop or resume since it was last taken
  bool handPaused_ = false;    // a game that disassembles nothing is stopped by hand
  std::optional<Speed> speedAsked_;  // the speed the host asked for since the game's side last took one
  Uint32 dropped_ = 0;         // the event type polled and dropped, or 0 for none
  bool closed_ = false;
  unsigned closeAsks_ = 0;     // the window system's requests to close, since the close's loop last took them
  std::function<bool()> outsideClose_;  // whether a request to close arrived from outside the window
  bool exposed_ = false;       // the window was exposed since a stop's pass last presented the picture again
  std::unique_ptr<PanelHost> panelHost_;                // under --disasm or the host's overlay, the window's context
  unsigned top_ = 0;              // the host's band above the picture, in the window's pixels
  SDL_FRect pictureRect_{};       // where the picture is drawn under that band
  std::string rate_;              // the rate the title last showed
  std::function<PanelModel()> panelLook_;               // the panel at each pass
  std::optional<PanelActions> panelDid_;                // what the person did in it at the last pass, until taken
  PanelEdits panelEdits_;                               // the size fields' text between passes
  bool panelUp_ = false;       // the panel is drawn: a stop's or the close's passes are running
  SDL_FRect lastSource_{};     // the texture's part the window last showed
  unsigned lastShownWidth_ = 0;  // under --gpu-ppu, what the device last presented
  unsigned lastShownRows_ = 0;
  // Everything after the game's name in the title, under --disasm.
  std::function<std::string(const std::string&, std::uint64_t, std::size_t)> titleExtra_;
  std::string stoppedTitle_;        // the title last set during a stop or the close
  std::uint64_t stoppedTitleAt_ = 0;
  std::deque<Hotkey> hotkeysAsked_;        // the state's hotkeys pressed, oldest first, until the session takes them
  std::deque<StateRequest> stateAsked_;    // the saves and loads asked, oldest first, until the game takes them
  std::deque<StateOutcome> stateDone_;     // and what became of each, until the session takes it
  std::function<void()> betweenRuns_;      // the session's work at each `idle`
  std::string notice_;                     // the notice standing over the picture
  std::uint64_t noticeUntil_ = 0;          // and when it goes; 0 for none
  bool noticeFrame_ = false;               // the frame begun is to draw the notice
  bool noticeRefused_ = false;             // no context could be made for the notice, and the run said so
};

// ---- the session -------------------------------------------------------------------

namespace {

// The longest one pass of the window waits for an event while the game runs on a
// thread of its own.
constexpr Sint32 kPassMillis = 20;

// The event the game's thread wakes the window's with, registered once a process;
// 0 where SDL has none left to give, and the window then looks every pass.
[[nodiscard]] Uint32 wakeEvent() {
  static const Uint32 type = SDL_RegisterEvents(1);
  return type;
}

// Whether the person did anything in a drawing of the panel.
[[nodiscard]] bool didAnything(const PanelActions& did) { return did.toggle || did.pause || did.limits; }

}  // namespace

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
    filesError_ = "no user files: " + filesError;
    say(filesError_ + " — the run keeps nothing and takes the built-in configuration\n");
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
    // A port set to anything but `automatic` is said, after the mapping.
    for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
      const PortSetting kind = o.ports[static_cast<std::size_t>(port)];
      if (scripted_ || kind == PortSetting::Automatic) continue;
      say(std::string(port == JoypadPort::One ? "port 1: " : "port 2: ") +
          (kind == PortSetting::Controller ? "a controller"
           : kind == PortSetting::Multitap ? "a multitap"
                                           : "nothing") +
          "\n");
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
  devices_->setKinds(o.ports);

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

  // A saved state is of this game, by its image past the copier header `prepare`
  // dropped, on this region's console.
  identity_ = StateIdentity{.game = sha1(rom_), .region = region_};

  SnesConfig machineConfig{.rom = rom_, .region = region_};
  machineConfig.apuThread = o.apuThread;
  machineConfig.ppuThread = o.ppuThread;
  machineConfig.ppuVerify = o.ppuVerify;
  machineConfig.gpuPpu = o.gpuPpu ? &gpuDevice_ : nullptr;
  // The machine's own threads are scheduled as the thread that calls it is: the
  // calling thread waits for them inside a frame, so one left waiting for a core
  // holds the frame.
  machineConfig.threadStart = [interval = FramePace(consoleFrameRate(clock_)).wholeNanos()] {
    static_cast<void>(scheduleAsGame(interval));
  };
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

  // A run read from a script or written to one leaves the reset button alone.
  player_ = std::make_unique<Player>(region_, scripted_ || !o.outDir.empty(), *devices_, o.scale, o.vsync,
                                     o.unthrottled, o.gpuPpu ? &gpuDevice_ : nullptr, stem_, hooks_);
  Player& player = *player_;
  {
    std::string error;
    if (!player.open(window, error)) {
      player_.reset();
      return Refusal{.text = error + "\n", .code = 1};
    }
  }
  player.setOutsideClose([this] { return closeAsked(); });
  player.setBetweenRuns([this] { serviceStates(); });
  // With the machine on its own thread the game's side is given a port that posts,
  // and each post wakes this thread with one event unless one is already waiting.
  // The game's thread reads the controllers and the keyboard itself at each
  // sample point, as the run on this thread does: the pads' state as SDL reads
  // it then (`SDL_UpdateGamepads`), and the keys as this thread last heard them.
  if (o.emulationThread) {
    const Uint32 wake = wakeEvent();
    player.drop(wake);
    posted_ = std::make_unique<PostedPort>(PostedSetup{.plan = player.opened(),
                                                       .wake =
                                                           [wake] {
                                                             if (wake == 0u) return;
                                                             SDL_Event event{};
                                                             event.type = wake;
                                                             SDL_PushEvent(&event);
                                                           },
                                                       .readPads =
                                                           [this] {
                                                             SDL_UpdateGamepads();
                                                             return player_->portsHeld();
                                                           },
                                                       .showWaitNanos = 0u});
    picture_ = std::make_unique<PostedPicture>();
  }
  // The game's side, over the window as its port or over the port that posts: its
  // clock is SDL's, and its sound goes to the speakers, which are opened below.
  loop_ = std::make_unique<GameLoop>(
      machine, posted_ ? static_cast<FramePort&>(*posted_) : static_cast<FramePort&>(player),
      GameClock{.now = [] { return static_cast<std::uint64_t>(SDL_GetTicksNS()); },
                .sleep = [](std::uint64_t nanos) { SDL_DelayNS(nanos); }},
      GameSetup{.region = region_,
                .script = scripted_ ? &script_ : nullptr,
                .interlace = o.interlace,
                .device = o.gpuPpu ? &gpuDevice_ : nullptr,
                .gpuVerify = o.gpuVerify,
                .live = live_ ? &*live_ : nullptr,
                .pauseAnyGame = hooks_.pauseAnyGame,
                .seconds = o.seconds,
                .plan = player.opened(),
                .sound = [this](const std::vector<StereoFrame>& frames) { speakers_->put(frames); }});
  GameLoop& loop = *loop_;
  // Under --disasm the title also carries the buffer's RAM and files, the close's
  // progress, and a spinner that turns while the work moves, a page at a time where
  // the window is too narrow for all of it.
  if (live_) {
    LiveDisassembly& live = *live_;
    player.setTitleExtra([&live, title = LiveTitle{}](const std::string& lead, std::uint64_t now,
                                                       std::size_t room) mutable {
      return title.text(lead, live.status(), now, room);
    });
    // The panel over a stopped game and the close. What the person does in it
    // reaches what the pause chord and the flags reach: the chord's toggle, the
    // pause settings and the ceilings (`GameLoop::apply`).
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
            error)) {
      std::cerr << ("the panel cannot be drawn over the window: " + error +
                    "; the title says what the buffer holds\n");
    }
  }
  // Which of the two arrangements the run took, before anything else it does: a run
  // that feels wrong is asked this first, and nobody should have to guess at it.
  const Pacing pacing = loop.pacing();
  if (!o.quiet) {
    if (o.unthrottled) {
      std::cerr << "unthrottled: no frame pacing, no vsync\n";
    } else {
      std::cerr << (pacing.locked ? "held to the display at " : "the console's own ") << rateText(milliFps(pacing.rate))
                << " Hz\n";
    }
    if (o.apuThread) std::cerr << "the audio unit on its own thread\n";
    if (o.ppuThread) std::cerr << "the picture on its own thread\n";
    if (o.emulationThread) std::cerr << "the machine on its own thread\n";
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
    loop.record(o.outDir, stem_, disasm::scriptPathFor(o.outDir, o.image));
  }
  // The frame observer draws the picture on the CPU, so a run on the GPU sets none
  // unless it is verifying; the timeline observer is how the GPU run is told its frames.
  if (!o.gpuPpu || o.gpuVerify) machine.setFrameObserver(&loop);
  if (o.gpuPpu) machine.setPpuTimelineObserver(&loop);
  // A replay touches no controller.
  if (hooks_.takeConnectedPads && !scripted_) {
    int count = 0;
    if (SDL_JoystickID* const connected = SDL_GetGamepads(&count)) {
      for (int i = 0; i < count; ++i) devices_->opened(connected[i]);
      SDL_free(connected);
    }
  }
  // Frame zero's pads are read on this thread in both forms: with the machine on
  // its own thread the plugs and the pulls are taken here first, and `beginRun`
  // reads the ports through the port's `readPads`.
  if (posted_) player.takeEvents();
  loop.beginRun();

  // The device is told the rate the run delivers at rather than the rate the DSP makes:
  // a run held to a panel slower than the console makes its samples that fraction
  // slower too, and a device consuming the DSP's own rate would run dry every few
  // minutes. What is written to a file is untouched — a recording is the machine's
  // output at its own rate, whatever the panel showing it runs at.
  speakers_ = std::make_unique<Sound>(pacedSampleRate(kSampleRate, consoleFrameRate(clock_), pacing.rate),
                                      FramePace(consoleFrameRate(clock_)).wholeNanos());
  if (!o.mute) speakers_->open();
  // A speed taken at a frame's end retunes the sound: at the console's speed it
  // arrives at the rate the pacing gives, as above; at any other it arrives at the
  // DSP's own rate and is played at the speed's share of it.
  loop.setSpeedListener([this](const Speed& speed) {
    const int rate = !speed.unlimited && speed.percent == 100u
                         ? pacedSampleRate(kSampleRate, consoleFrameRate(clock_), loop_->pacing().rate)
                         : kSampleRate;
    speakers_->retune(rate, speed.unlimited ? 1.0f : static_cast<float>(speed.percent) / 100.0f);
  });
  // The thread last: from here the machine, its sound and its recording are its own
  // until `close` has joined it.
  if (posted_) {
    // The game's thread is scheduled as a thread due every console frame
    // (`scheduleAsGame`), whatever speed the run plays at.
    thread_ = std::make_unique<EmulationThread>(
        loop, *posted_,
        [interval = FramePace(consoleFrameRate(clock_)).wholeNanos()] { static_cast<void>(scheduleAsGame(interval)); });
    thread_->start();
  }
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
  if (!posted_) return loop_->step();
  // The machine has its own thread, and this is one pass of the window: the wait
  // ends with the first event, the game's wake among them.
  Player& player = *player_;
  PostedPort& posted = *posted_;
  static_cast<void>(SDL_WaitEventTimeout(nullptr, kPassMillis));
  posted.beginPass();
  player.takeEvents();
  static_cast<void>(showPosted());
  // The rate is posted from a frame's end and a stop from after the frame's run, so
  // the title a stop sets is set after the rate's.
  if (const std::optional<PostedRate> told = posted.takeRate()) player.rate(told->text, told->nanos);
  if (posted.takeAttention()) player.attention();
  if (const std::optional<std::uint64_t> held = posted.takeResumed()) player.resumed(*held);
  if (const std::optional<std::string> stop = posted.stopStatus()) {
    player.stopped(*stop);
    if (const std::optional<PanelActions> did = player.takePanel(); did && didAnything(*did)) posted.postPanel(*did);
  }
  // What a chord, the window or the host asked for, for the game to take between
  // two runs of its machine.
  if (player.closing()) posted.close();
  if (player.takePause()) posted.askPause();
  if (player.takeToggle()) posted.askToggle();
  if (player.takeReset()) posted.askReset();
  player.idle();
  return !posted.ended();
}

bool GameSession::showPosted() {
  Player& player = *player_;
  PostedPort& posted = *posted_;
  bool shown = false;
  if (const std::optional<PostedShape> shape = posted.takeShape()) player.shape(shape->width, shape->rows);
  if (posted.takePicture(*picture_)) {
    player.show(Shown{.pixels = picture_->pixels.data(), .width = picture_->width, .height = picture_->height});
    posted.presented(picture_->sequence, static_cast<std::uint64_t>(SDL_GetTicksNS()));
    shown = true;
  }
  if (const std::optional<PostedDevice> device = posted.takeDevice()) {
    player.showDevice(device->width, device->rows);
    posted.presented(device->sequence, static_cast<std::uint64_t>(SDL_GetTicksNS()));
    shown = true;
  }
  return shown;
}

void GameSession::whileHeld() {
  if (!thread_) return;
  // No event is polled here: the system's loop has the events, and the game's
  // thread reads the controllers itself. With a fit, a window resized with no new
  // picture has its last one presented again at the new size.
  if (!showPosted()) player_->presentIfResized();
}

void GameSession::requestStop() {
  if (player_) player_->requestClose();
}

FramePort& GameSession::port() const {
  return posted_ ? static_cast<FramePort&>(*posted_) : static_cast<FramePort&>(*player_);
}

void GameSession::pause() {
  if (!player_) return;
  if (live_) {
    if (live_->status().stopped == Stopped::No) player_->askToggle();
  } else {
    port().setHandPaused(true);
  }
}

void GameSession::resume() {
  if (!player_) return;
  if (live_) {
    if (live_->status().stopped != Stopped::No) player_->askToggle();
  } else {
    port().setHandPaused(false);
  }
}

bool GameSession::paused() const {
  return live_ ? live_->status().stopped != Stopped::No : (player_ && port().handPaused());
}

void GameSession::reset() {
  if (player_) player_->pressReset();
}

void GameSession::askState(StateRequest request) {
  if (posted_) {
    posted_->askState(std::move(request));
  } else {
    player_->askState(std::move(request));
  }
}

void GameSession::stateRefused(const std::string& title, const std::string& why) {
  player_->notice(title);
  std::cerr << "state: " << why << "\n";
  if (hooks_.alert) hooks_.alert(title, why);
}

void GameSession::saveState() {
  if (!player_ || closing_) return;
  if (!filesRoot_) {
    stateRefused("The State Can't Be Saved", filesError_);
    return;
  }
  askState(StateRequest{.action = StateAction::Save, .slot = stateSlot_, .state = nullptr});
}

void GameSession::loadState() {
  if (!player_ || closing_) return;
  const unsigned slot = stateSlot_;
  // A disassembly replays the machine it was bound to from power-on, and a
  // recorded run is pads and frames: a state put in would make either a run that
  // was never played.
  if (live_ || recorded()) {
    player_->notice(live_ ? "Load State Is Off While Disassembling" : "Load State Is Off in a Recorded Run");
    if (!std::exchange(loadRefusalSaid_, true)) {
      std::cerr << (live_ ? "load state: a disassembly keeps the run as it was played; it is left alone\n"
                          : "load state: a recorded run has no word for it; it is left alone\n");
    }
    return;
  }
  if (!filesRoot_) {
    stateRefused("The State Can't Be Loaded", filesError_);
    return;
  }
  std::optional<std::vector<std::uint8_t>> bytes;
  try {
    bytes = UserFiles(*filesRoot_).read(UserFiles::stateNameFor(options_.image, slot));
  } catch (const std::exception& e) {
    stateRefused("The State Can't Be Loaded", e.what());
    return;
  }
  const std::string number = std::to_string(slot);
  if (!bytes) {
    player_->notice("Slot " + number + " Is Empty");
    say("state: slot " + number + " is empty\n");
    return;
  }
  auto state = std::make_shared<SnesState>();
  StateRefusal why = StateRefusal::None;
  if (!readStateFile(*bytes, identity_, *state, why)) {
    stateRefused("The State Can't Be Loaded", refusalText(why, stateFileRegion(*bytes)));
    return;
  }
  askState(StateRequest{.action = StateAction::Load, .slot = slot, .state = std::move(state)});
}

void GameSession::setStateSlot(unsigned slot, bool said) {
  stateSlot_ = slot;
  if (!said || !player_) return;
  const std::string number = std::to_string(slot);
  const bool kept = stateKept(slot);
  player_->notice("Slot " + number + (kept ? " — Saved" : " — Empty"));
  say("state: slot " + number + (kept ? ", saved\n" : ", empty\n"));
}

void GameSession::stepStateSlot(int by) {
  const int slots = static_cast<int>(kStateSlots);
  const int from = static_cast<int>(std::clamp(stateSlot_, 1u, kStateSlots)) - 1;
  setStateSlot(static_cast<unsigned>(((from + by) % slots + slots) % slots + 1));
}

bool GameSession::stateKept(unsigned slot) const {
  if (!filesRoot_) return false;
  try {
    return UserFiles(*filesRoot_).exists(UserFiles::stateNameFor(options_.image, slot));
  } catch (const std::exception&) {
    return false;
  }
}

void GameSession::serviceStates() {
  if (!player_) return;
  while (const std::optional<Hotkey> hotkey = player_->takeHotkeyAsked()) {
    if (const std::optional<unsigned> slot = slotOf(*hotkey)) {
      setStateSlot(*slot);
    } else if (*hotkey == Hotkey::SaveState) {
      saveState();
    } else if (*hotkey == Hotkey::LoadState) {
      loadState();
    } else if (*hotkey == Hotkey::NextSlot) {
      stepStateSlot(1);
    } else if (*hotkey == Hotkey::PreviousSlot) {
      stepStateSlot(-1);
    }
  }
  while (const std::optional<StateOutcome> outcome =
             posted_ ? posted_->takeStateOutcome() : player_->takeStateOutcome()) {
    finishState(*outcome);
  }
}

void GameSession::finishState(const StateOutcome& outcome) {
  const std::string number = std::to_string(outcome.slot);
  if (outcome.action == StateAction::Load) {
    if (!outcome.done) {
      stateRefused("The State Can't Be Loaded", outcome.why);
      return;
    }
    player_->notice("State Loaded from Slot " + number);
    say("state: loaded from " + UserFiles::stateNameFor(options_.image, outcome.slot) + "\n");
    return;
  }
  try {
    const std::string name = UserFiles::stateNameFor(options_.image, outcome.slot);
    UserFiles(*filesRoot_).write(name, writeStateFile(identity_, outcome.bytes));
    player_->notice("State Saved in Slot " + number);
    say("state: saved in " + name + "\n");
  } catch (const std::exception& e) {
    stateRefused("The State Can't Be Saved", e.what());
  }
}

void GameSession::setSpeed(Speed speed) {
  if (speed == speed_) return;
  speed_ = speed;
  if (!loop_) return;
  // The window's present is set for the speed on this thread. A game on this
  // thread has it set as the speed is taken, at a frame's end; a game on its own
  // thread has it set here, and is posted what to pace by.
  if (posted_) {
    posted_->postSpeed(speed, player_->takeSpeed(speed));
  } else {
    player_->askSpeed(speed);
  }
}

void GameSession::setMute(bool mute) {
  options_.mute = mute;
  if (!speakers_) return;
  if (mute) {
    speakers_->close();
  } else if (!speakers_->opened()) {
    speakers_->reopen();
  }
}

void GameSession::setPortKind(JoypadPort port, PortSetting kind) {
  options_.ports[static_cast<std::size_t>(port)] = kind;
  if (!devices_) return;
  std::array<PortSetting, 2> kinds = devices_->kinds();
  kinds[static_cast<std::size_t>(port)] = kind;
  devices_->setKinds(kinds);
}

bool GameSession::setMapping(const PadConfig& config, std::string& error) {
  if (!devices_) {
    padConfig_ = config;
    return true;
  }
  if (!devices_->reconfigure(config, error)) return false;
  padConfig_ = config;
  return true;
}

void GameSession::setScale(unsigned scale) {
  options_.scale = std::max(scale, 1u);
  if (player_) player_->setScale(options_.scale);
}

void GameSession::setPixelShape(PixelShape shape) {
  if (player_) player_->setPixelShape(shape);
}

void GameSession::setInterfaceScale(float factor) {
  if (player_) player_->setInterfaceScale(factor);
}

std::optional<unsigned> GameSession::preset() const {
  return player_ ? player_->preset() : std::nullopt;
}

std::optional<WindowFollow> GameSession::windowFollow() const {
  return player_ ? player_->windowFollow() : std::nullopt;
}

SessionStatus GameSession::status() const {
  SessionStatus status{.disassembling = live_.has_value(),
                       .running = false,
                       .resumable = false,
                       .closing = closing_,
                       .loadsStates = !live_ && !recorded()};
  if (live_) {
    const LiveStatus look = live_->status();
    const bool stopped = look.stopped != Stopped::No;
    status.running = !stopped && !closing_;
    status.resumable = stopped && !closing_ && panelOf(look, {}).canResume;
  } else {
    const bool byHand = player_ && port().handPaused();
    status.running = !byHand && !closing_;
    status.resumable = byHand && !closing_;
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

std::string GameSession::rate() const { return player_ ? player_->shownRate() : std::string(); }

int GameSession::close() {
  closing_ = true;
  const RunOptions& o = options_;
  Snes& machine = *machine_;
  Player& player = *player_;
  GameLoop& loop = *loop_;
  // The game's thread first: once it has ended, every call below is this thread's,
  // as it is for a game that never had one. What it posted last is taken here.
  if (thread_) {
    thread_->stop();
    thread_->join();
    thread_.reset();
    static_cast<void>(showPosted());
    if (const std::optional<std::uint64_t> held = posted_->takeResumed()) player.resumed(*held);
    // A save the game's side took before it ended is written.
    while (const std::optional<StateOutcome> outcome = posted_->takeStateOutcome()) finishState(*outcome);
  }
  machine.setFrameObserver(nullptr);
  machine.setPpuTimelineObserver(nullptr);
  loop.finish();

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

  if (!o.outDir.empty()) {
    const std::vector<std::uint8_t> wav = spc::writeWav(loop.sound(), static_cast<std::uint32_t>(kSampleRate));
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
      player.stopped({});
      if (const std::optional<PanelActions> did = player.takePanel()) loop.apply(*did);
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
    std::cerr << loop.frames() << " frames at " << rateText(loop.meanMilliFps()) << " fps\n";
    // How the picture lines were drawn over the run: every one on the GPU, where the
    // machine draws on it with no frame observer and is not verifying its lines;
    // otherwise taken from the frame before or drawn, and under --ppu-verify how many
    // drawn lines disagreed with the record.
    if (o.gpuPpu && !o.gpuVerify && !o.ppuVerify) {
      std::cerr << "lines: every picture line drawn on the GPU\n";
    } else {
      const std::uint64_t lines = loop.linesReused() + loop.linesDrawn();
      std::cerr << "lines: " << loop.linesReused() << " taken from the frame before, " << loop.linesDrawn()
                << " drawn";
      if (lines != 0u) std::cerr << " (" << (loop.linesReused() * 1000u / lines + 5u) / 10u << " % taken)";
      if (o.ppuVerify) std::cerr << ", " << loop.mismatches() << " mismatches";
      std::cerr << "\n";
    }
    // What the GPU cost a frame, and under --gpu-verify what the comparison found.
    if (o.gpuPpu && gpuDevice_.drawCount() != 0u) {
      std::cerr << "gpu: " << (gpuDevice_.drawNanos() / gpuDevice_.drawCount() + 500u) / 1000u
                << " µs a frame to upload and draw (" << (gpuDevice_.drawNanosLeast() + 500u) / 1000u << "–"
                << (gpuDevice_.drawNanosMost() + 500u) / 1000u << ")\n";
    }
    if (o.gpuVerify) {
      std::cerr << "gpu-verify: " << loop.gpuCompared() << " frames, " << loop.gpuDiffered() << " differed, "
                << loop.gpuShapesDiffered() << " shapes differed, first at "
                << (loop.gpuFirstDifference().empty() ? "-" : loop.gpuFirstDifference()) << "\n";
    }
  }
  // The sound device first, then the recording and the picture's renderer and
  // panel: the window is the host's from here.
  speakers_.reset();
  loop_.reset();
  player_.reset();
  return treeWritten ? 0 : 1;
}

}  // namespace snaggletooth::player
