#pragma once

// A game run in a window the host made: the cartridge, the machine, its sound,
// the keyboard and the pads, the pacing, the recording, the disassembly beside
// the game, and the window's picture, title and panel. snes_player is a host of
// one session; a host that runs one game after another runs a session for each.
//
// A session opens in three stages, so a host can keep the work that needs no
// SDL ahead of SDL and the work that needs no window ahead of the window:
//
//   player::GameSession session(options, {});
//   if (auto refused = session.prepare()) return refuse(*refused);  // no SDL needed
//   SDL_Init(session.subsystems());
//   if (auto refused = session.build()) return refuse(*refused);    // no window needed
//   SDL_Window* window = SDL_CreateWindow(title, width, height, session.windowFlags());
//   if (auto refused = session.open(window)) return refuse(*refused);
//   while (session.step()) {
//   }
//   const int code = session.close();
//   SDL_DestroyWindow(window);
//
// `open` runs whichever of `prepare` and `build` has not run. A refusal carries
// the line the run prints for it and exit code 1, and the host destroys a
// refused session rather than opening it again.
//
// The window is the host's. A session draws into it through an SDL renderer it
// makes over the window, or through the GPU device it claims the window for
// under `--gpu-ppu`, and gives both back when `close` returns or the session is
// destroyed, so the window outlives the session. A window handed over hidden is
// shown once the renderer is made, which is how a host keeps the window from
// flashing while the renderer settles; `windowFlags` answers the flags that do
// so. The window is resized to each frame's shape times the scale.
//
// Every call is made on the thread that made the window.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "SDL3/SDL_events.h"
#include "SDL3/SDL_init.h"
#include "SDL3/SDL_video.h"
#include "player/close_requests.h"
#include "player/live_disasm.h"
#include "player/pad_config.h"
#include "player/run_options.h"
#include "player/sdl_gpu_device.h"
#include "player/user_files.h"
#include "rom/input_script.h"
#include "snaggletooth/apu/dsp.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

class Devices;
class Sound;
class Player;

// What a host adds to a session; every member is optional, and a session with
// none runs as snes_player runs.
struct SessionHooks {
  // Handed every event the session polls, first; true when the host took the
  // event, which the session then leaves alone.
  std::function<bool(const SDL_Event&)> event;
  // Called once each pass of `step`, and once each pass while the game is
  // stopped or closing, for a window of the host's own.
  std::function<void()> idle;
  // The keyboard drives the pads only while the game's window has the keyboard
  // focus (`SDL_GetKeyboardFocus`). Off, the keyboard drives them whichever of
  // the application's windows has it.
  bool keyboardNeedsFocus = false;
  // The session acts on no reset or pause chord of the mapping's `[hotkeys]`;
  // the host's menu does.
  bool menuTakesHotkeys = false;
};

// Where the platform keeps a person's files: SNAGGLETOOTH_USER_FILES where it is
// set and not empty, and SDL_GetPrefPath's answer otherwise. Nothing, with
// `error` set, where the platform does not say. Needs no SDL subsystem.
[[nodiscard]] std::optional<std::filesystem::path> userFilesRoot(std::string& error);

class GameSession {
 public:
  GameSession(RunOptions options, SessionHooks hooks);
  ~GameSession();
  GameSession(const GameSession&) = delete;
  GameSession& operator=(const GameSession&) = delete;

  // The recorded script, the user files, the controller mapping, the image and
  // its copier header, and the region, each said in a status line as it is
  // taken. Needs no SDL subsystem.
  [[nodiscard]] std::optional<Refusal> prepare();
  // The SDL subsystems the run uses: video; audio unless `--mute`; gamepads
  // unless a script drives the run. Read after `prepare`.
  [[nodiscard]] SDL_InitFlags subsystems() const noexcept;
  // The keyboard's mapping, the GPU device under `--gpu-ppu`, the machine, the
  // cartridge's save, and the disassembly beside the game, started. Needs the
  // subsystems `subsystems` names.
  [[nodiscard]] std::optional<Refusal> build();
  // The flags a host makes the window with: hidden where the session draws
  // through a renderer, which shows the window once it is made; none under
  // `--gpu-ppu`.
  [[nodiscard]] SDL_WindowFlags windowFlags() const noexcept;
  // The picture in `window`, the panel and the title under `--disasm`, the
  // status lines, the recording, and the sound.
  [[nodiscard]] std::optional<Refusal> open(SDL_Window* window);

  // One run of a quarter of a frame and what follows it: the sound handed on,
  // the disassembly's stop played out where the game stopped, the reset button
  // taken. False, with nothing run, once the window was closed, a request to
  // close arrived, `requestStop` was called or `--seconds` of game time were
  // spent.
  [[nodiscard]] bool step();
  // The save's last write, the sound's file, the disassembly's close and the
  // run's closing lines; the renderer, the panel and the sound device are
  // given back. Answers the run's exit code: 0, or 1 where the disassembly's
  // last tree was not written.
  [[nodiscard]] int close();

  // Ends the game as the window's close button does: the next `step` answers
  // false, and under `--disasm` `close` plays out the buffer and writes the
  // last tree.
  void requestStop();

  // Where the host counts the requests to close that arrive from outside the
  // window, or null for none; set before the first `step`. A request ends the
  // game as the window's close button does, and each one that arrives while the
  // disassembly closes is answered.
  void setCloseRequests(CloseRequests* requests) noexcept { requests_ = requests; }

 private:
  // A run's closing lines and its status lines go to standard error under the
  // run's `--quiet`, a failure's whatever it says.
  void say(const std::string& line) const;
  [[nodiscard]] bool closeAsked();

  RunOptions options_;
  SessionHooks hooks_;
  CloseRequests* requests_ = nullptr;
  bool prepared_ = false;
  bool built_ = false;

  disasm::InputScript script_;
  bool scripted_ = false;
  std::optional<std::filesystem::path> filesRoot_;
  PadConfig padConfig_;
  std::vector<std::uint8_t> rom_;
  Region region_ = Region::Ntsc;
  ConsoleClock clock_{};
  std::unique_ptr<Devices> devices_;
  SdlGpuDevice gpuDevice_;
  std::optional<Snes> machine_;
  std::optional<CartridgeSave> save_;
  std::optional<LiveDisassembly> live_;
  std::string stem_;  // the image's file name without its extension: the window's title and the recording's name
  std::unique_ptr<Player> player_;
  std::unique_ptr<Sound> speakers_;

  std::uint64_t chunk_ = 0;  // the master cycles run between drains of the sound
  std::uint64_t bound_ = 0;  // the master cycles `--seconds` allows; 0 is no bound
  bool recording_ = false;   // `--out` was given, so the sound is kept for its file
  std::vector<StereoFrame> sound_;
  std::uint64_t beforeResets_ = 0;  // the master cycles run before the last reset
  bool closeRequested_ = false;     // a request to close from outside the window was taken
  bool pauseRefused_ = false;       // a run that disassembles nothing has said what the pause chord does
};

}  // namespace snaggletooth::player
