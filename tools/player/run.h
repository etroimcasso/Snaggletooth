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
// so.
//
// The window's size is one of two things. With no `SessionHooks::fit` the window
// is each frame's own texels times the scale, resized as the frame's shape
// changes, and the picture is copied to the whole of it. With a fit the picture is
// fitted to the window, whatever size the window is: it keeps the console's shape,
// 256 pixels to the picture's lines at the pixel shape asked for, centered, black
// around it, each output pixel showing the texels it covers by area (`fit.h`). The
// window then follows a preset, the picture times a whole multiple, until the
// person gives it a size of their own, and full screen is the same fit to the
// screen. A host that lets the person size the window makes it resizable and at
// the display's own pixels, and sets a fit:
//
//   player::SessionHooks hooks;
//   hooks.fit = player::Fit{
//       .shape = player::PixelShape::Television, .interfaceScale = 1.0f, .followsScale = true, .follow = std::nullopt};
//   player::GameSession session(options, hooks);
//   ...
//   SDL_Window* window = SDL_CreateWindow(title, width, height, session.windowFlags() | SDL_WINDOW_RESIZABLE |
//                                                                   SDL_WINDOW_HIGH_PIXEL_DENSITY);
//   if (auto refused = session.open(window)) return refuse(*refused);
//   session.setScale(4u);                                   // the preset 4x
//   session.setPixelShape(player::PixelShape::Square);      // from the next present
//   if (!session.preset()) { /* the person sized the window */ }
//
// The fitted picture is drawn on the GPU: under `--gpu-ppu` in the GPU device's
// present, and otherwise through SDL's `gpu` renderer over a device the session
// opens for it. Where no such device opens, the picture is drawn through SDL's
// default renderer with its pixel-art filter, and the run says so.
//
// Every call is made on the thread that made the window.
//
// With `RunOptions::emulationThread` (`--emulation-thread`) the machine, its
// sound and its recording run on a thread of the session's own from the end of
// `open` until `close` has joined it, so the game plays on while the system holds
// the window's thread: a menu held open, a window dragged, an alert up. The
// session's calls stay the window's thread's. `step` is then one pass of the
// window, which a host makes in the same loop:
//
//   while (session.step()) {
//   }
//
// and a host whose own code runs on the window's thread from inside a loop of the
// system's — a timer in a menu's tracking loop, an event watcher called during a
// move or a resize — calls `whileHeld` there, which shows the game's newest
// picture. The recording, the sound's file, the script and a disassembly's tree
// are the same bytes with the thread and without it.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "SDL3/SDL_events.h"
#include "SDL3/SDL_gamepad.h"
#include "SDL3/SDL_init.h"
#include "SDL3/SDL_video.h"
#include "player/close_requests.h"
#include "player/fit.h"
#include "player/frame_port.h"
#include "player/live_disasm.h"
#include "player/pad_config.h"
#include "player/run_options.h"
#include "player/sdl_gpu_device.h"
#include "player/state_file.h"
#include "player/user_files.h"
#include "rom/input_script.h"
#include "snaggletooth/apu/dsp.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

class Devices;
class Sound;
class Player;
class GameLoop;
class PostedPort;
class EmulationThread;
struct PostedPicture;

// The picture fitted to the window (`SessionHooks::fit`): what the session opens
// with.
struct Fit {
  // The shape a pixel is shown at, until `GameSession::setPixelShape`.
  PixelShape shape = PixelShape::Square;
  // The size of what is drawn over the game in its window, the disassembly's
  // panel and the host's overlay, as a factor of Dear ImGui's own size in the
  // window's points, until `GameSession::setInterfaceScale`.
  float interfaceScale = 1.0f;
  // The window opens held to `RunOptions::scale` as a preset. Off, it is left at
  // the size the host made it, as a size of the person's.
  bool followsScale = true;
  // What the window is held to as the session opens, in `followsScale`'s place: a
  // window that carries on from a session before (`GameSession::windowFollow`) or
  // from the host's own drawing keeps its preset, its size of the person's and its
  // full screen. The window is in full screen where this says it is.
  std::optional<WindowFollow> follow;
};

// What a host adds to a session; every member is optional, and a session with
// none runs as snes_player runs.
struct SessionHooks {
  // Handed every event the session polls, first; true when the host took the
  // event, which the session then leaves alone. The event the game's own thread
  // wakes the session with is the session's and is handed to nobody.
  std::function<bool(const SDL_Event&)> event;
  // Called once each pass of `step`, and once each pass while the game is
  // stopped or closing, for a window of the host's own.
  std::function<void()> idle;
  // The keyboard drives the pads only while the game's window has the keyboard
  // focus, as the window's focus events say. Off, the keyboard drives them
  // whichever of the application's windows has it.
  bool keyboardNeedsFocus = false;
  // Asked of any chord of the mapping's `[hotkeys]` as it is pressed: true where
  // the host's menu carries the chord and acts on it, and the session then acts on
  // it not at all. Empty, the session acts on every chord.
  std::function<bool(const Chord&)> menuTakes;
  // The pause chord pauses a game that disassembles nothing as `pause` does.
  // Off, such a game goes on and says once that it does.
  bool pauseAnyGame = false;
  // Every gamepad already connected when the game opens is taken then, each on the
  // lowest port free. A host that started SDL's gamepad subsystem before the
  // session existed has had their arrival announced to it instead; off, the
  // session takes each pad as its arrival reaches the session.
  bool takeConnectedPads = false;
  // Drawn with Dear ImGui over the picture at every present, in the game window's
  // own context, which takes every event of the window: a host's windows inside
  // the game's. Called inside the frame, before the disassembly's panel where it
  // is up, so the panel lies over what it draws. Answers the band at the top of
  // the window, in the window's pixels, that the picture leaves to it — a menu bar
  // drawn there — or 0; the window grows by the band and the picture is drawn
  // under it. Empty, the session draws nothing of the host's and makes no
  // context for it.
  std::function<float()> overlay;
  // The close panel's last line, what happens once the disassembly's close is
  // done; empty keeps `The application will exit when done.`
  std::string closingNote;
  // The picture fitted to the window, whatever size the window is, and the window
  // held to a preset until the person sizes it. Empty, the window is each frame's
  // own texels times the scale and the picture fills it.
  std::optional<Fit> fit;
  // Shown where a saved state can't be saved or loaded and the person has to act:
  // the disk refused, or the file is not a state of this game on this console.
  // `title` is the notice's own text, `The State Can't Be Saved` or `The State
  // Can't Be Loaded`, and `text` the sentence that says why. Empty, the session
  // says it on standard error alone.
  std::function<void(const std::string& title, const std::string& text)> alert;
};

// Where a session's game stands, for a host's menu.
struct SessionStatus {
  bool disassembling = false;  // the game is disassembled as it is played (`--disasm`)
  bool running = false;        // the machine runs: nothing has stopped it and the close has not begun
  // The game is stopped and Resume answers: a pause by hand; a stop of the
  // disassembly's that its panel offers to resume (`PanelModel::canResume`); the
  // disassembly's opening, which Resume plays on through.
  bool resumable = false;
  bool closing = false;  // `close` is running
  // Load State answers: the run neither disassembles as it plays nor reads a
  // script or writes one.
  bool loadsStates = false;
};

// The mapping's hotkeys as a run would take them: `configPath`,
// else the user files' own mapping, else the built-in one, each filled from the
// built-in one as a run fills it, with every key resolved through SDL's names.
// Nothing, with `error` set, where the mapping does not read. Needs no SDL
// subsystem.
[[nodiscard]] std::optional<HotkeyMap> hotkeysFor(const std::string& configPath, std::string& error);

// A chord as the person presses it: its modifiers and its key as the keyboard
// names them, `Cmd+P` on a Mac and `Ctrl+P` elsewhere.
[[nodiscard]] std::string chordText(const Chord& chord);

// A gamepad SDL opened, read as a run reads it: its family by SDL's type for it,
// the letters it prints at the four face positions (south, east, west, north;
// `FaceLabel::None` where it prints a symbol or nothing), and where each of its
// buttons and axes stands now, an axis from -1 to 1 and a trigger from 0 to 1.
// The pad's state is what SDL last read (`SDL_UpdateGamepads`, or the event loop).
// A host that shows what a pad presses reads it through these, so a press it
// binds is the press a game takes:
//
//   SDL_Gamepad* pad = SDL_OpenGamepad(id);
//   const player::GamepadMap map = player::resolve(config, player::padFamilyOf(SDL_GetGamepadType(pad)),
//                                                  player::faceLabelsOf(pad));
//   const Joypad held = player::padFromGamepad(player::padInputOf(pad), map);
[[nodiscard]] PadFamily padFamilyOf(SDL_GamepadType type);
[[nodiscard]] FaceLabels faceLabelsOf(SDL_Gamepad* pad);
[[nodiscard]] PadInput padInputOf(SDL_Gamepad* pad);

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
  //
  // With the machine on its own thread, one pass of the window instead: a wait
  // of up to 20 ms for an event, which the game's thread ends when it has
  // something for the window; every event taken; the game's newest picture
  // presented where one is new; the rate in the title; a stop's panel and title
  // drawn while one is played out; and what the person and the host asked for
  // handed to the game. The pads are no part of a pass: the game's thread reads
  // the controllers and the keyboard itself at each sample point. False once
  // the game's thread has ended, for the reasons above.
  [[nodiscard]] bool step();
  // For a host to call on the window's thread from inside a loop of the system's
  // that holds it. No event is polled. The game's newest picture is presented
  // where one is new. With a fit, where none is new and the window's pixels are
  // not the size of the last present, the last picture is presented again, so a
  // stopped game's picture follows a dragged edge. The game's thread reads the
  // controllers throughout, and the keyboard as SDL last heard it, so a host
  // resets it (`SDL_ResetKeyboard`) as such a loop begins where SDL does not: a
  // key held then drives the game again once it is pressed again. Nothing where
  // the machine has no thread of its own.
  void whileHeld();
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

  // ---- a host's controls, each made between `open` and the end of `close` ----
  //
  // A call from inside the `event` hook is taken between two runs of the machine,
  // as a chord is. With the machine on its own thread each is handed to that
  // thread and taken there between two runs, and `paused`, `status`, `rate` and
  // `disassembly` answer what that thread last made known.

  // Stops a running game, as the pause chord does under `--disasm`; a game that
  // disassembles nothing stops between two runs of the machine, the last picture
  // shown, the title reading `<game> — Paused`, until `resume`. No cycle runs
  // while it is stopped, and the pacing is moved past the stop when it ends.
  void pause();
  // Resumes a game `pause` stopped, or asks the disassembly to resume a stop of
  // its own, which it grants as its panel's Resume is granted; through the
  // disassembly's opening the game plays on.
  void resume();
  [[nodiscard]] bool paused() const;
  // The console's reset button, as its chord presses it: a run read from a
  // script or written to one leaves it alone and says so the first time.
  void reset();
  // The run's speed from the next frame on: its deadlines count from that
  // frame and that moment (`Speed`). 100 percent paces the run as it opened,
  // held to the panel where the panel allows it. With the machine on its own
  // thread the present's wait for the display is set as this is called.
  void setSpeed(Speed speed);
  [[nodiscard]] Speed speed() const noexcept { return speed_; }
  // The sound stopped at once, its device closed, or opened again.
  void setMute(bool mute);
  // What is in a controller port from the next sample point on, as `--port1` and
  // `--port2` set it at the start: every pad is seated again in the order it
  // arrived (`PortAssignment::setKinds`). Made on the window's thread, where the
  // controllers are opened and closed; a run read from a script leaves its ports
  // to the script.
  //
  //   session.setPortKind(JoypadPort::Two, player::PortSetting::Multitap);
  void setPortKind(JoypadPort port, PortSetting kind);
  // The controller mapping from the next sample point on, in place of the one the
  // run opened with: the keyboard's keys and the hotkeys resolved again, each pad
  // open resolved again with its family and letters, and every pad seated again
  // in the order it arrived, each by its new `port`. False, with `error` naming
  // the key, and nothing changed, where the keyboard's keys or the hotkeys do not
  // resolve. Made on the window's thread, where the controllers are opened and
  // closed. A host hands the mapping filled as a run fills it (`fillFrom`):
  //
  //   player::PadConfig config = edited;
  //   player::fillFrom(config, builtIn);
  //   std::string error;
  //   if (!session.setMapping(config, error)) alert(error);
  [[nodiscard]] bool setMapping(const PadConfig& config, std::string& error);
  // The window at `scale` times the frame's own shape, at once; 0 reads as 1.
  // With a fit, the preset `scale` chosen: the window at the picture times
  // `scale` at the pixel shape, held to it from then on, and in full screen at
  // that size once full screen ends.
  void setScale(unsigned scale);
  // With a fit, the pixel shape from the next present; a window at a preset takes
  // the new shape's size at once. Nothing without a fit.
  void setPixelShape(PixelShape shape);
  // With a fit, the size of what is drawn over the game as `factor` times Dear
  // ImGui's own (`Fit::interfaceScale`), from the next frame drawn. Nothing
  // without a fit.
  void setInterfaceScale(float factor);
  // The multiple the window is held to: with a fit the preset standing, or
  // nothing once the person sized the window; without one the scale. Nothing
  // before `open`.
  [[nodiscard]] std::optional<unsigned> preset() const;
  // With a fit, what the window is held to as it stands, for a host that keeps the
  // window past the session and hands it to the next (`Fit::follow`). Nothing
  // without a fit or before `open`.
  [[nodiscard]] std::optional<WindowFollow> windowFollow() const;
  // The machine's state saved to the slot standing, in
  // `states/<cartridge>/<slot>.snagstate` among the user files
  // (`UserFiles::stateNameFor`), the file written whole once the game's side has
  // copied the state out between two runs of the machine. The notice says `State
  // Saved in Slot 3`; a disk that refuses, or no user files, is `The State Can't
  // Be Saved`, the reason on standard error and through `SessionHooks::alert`.
  // Taken in every run, a disassembly's and a recorded one's too.
  void saveState();
  // The machine put in the state kept in the slot standing, between two runs of
  // the machine; the notice says `State Loaded from Slot 3`. The machine is left
  // alone, and the notice says why, for a slot with nothing kept (`Slot 3 Is
  // Empty`), a file that is not a state of this game on this console (`The State
  // Can't Be Loaded`, the reason through `SessionHooks::alert`), a run that
  // disassembles as it plays (`Load State Is Off While Disassembling`), and a run
  // read from a script or written to one (`Load State Is Off in a Recorded Run`);
  // the last two say so on standard error the first time. `--seconds` counts on
  // across a load.
  //
  //   session.setStateSlot(3);   // `Slot 3 — Empty`
  //   session.saveState();       // `State Saved in Slot 3`
  //   session.loadState();       // `State Loaded from Slot 3`
  void loadState();
  // The slot standing, 1 to kStateSlots; the notice says the slot and whether a
  // state is kept in it, `Slot 3 — Saved` or `Slot 3 — Empty`, unless `said` is
  // false. A slot outside 1 to kStateSlots is taken as it is given; the menus and
  // the hotkeys give 1 to 10.
  void setStateSlot(unsigned slot, bool said = true);
  // The slot `by` from the one standing, +1 or -1, from 10 to 1 and from 1 to 10,
  // said as `setStateSlot` says it.
  void stepStateSlot(int by);
  [[nodiscard]] unsigned stateSlot() const noexcept { return stateSlot_; }
  // Whether a state is kept in `slot`: its file is there.
  [[nodiscard]] bool stateKept(unsigned slot) const;

  [[nodiscard]] SessionStatus status() const;
  // The resolved hotkeys of the run's mapping; empty before `build`.
  [[nodiscard]] HotkeyMap hotkeys() const;
  // One look at the disassembly beside the game, and its status as one phrase
  // (`LiveDisassembly::status`, `statusText`); nothing without `--disasm`.
  [[nodiscard]] std::optional<LiveStatus> disassembly() const;
  [[nodiscard]] std::string disassemblyText() const;
  // The rate the title last showed, `60.1 fps`; empty before the first.
  [[nodiscard]] std::string rate() const;

 private:
  // A run's closing lines and its status lines go to standard error under the
  // run's `--quiet`, a failure's whatever it says.
  void say(const std::string& line) const;
  [[nodiscard]] bool closeAsked();
  // With the machine on its own thread: the shape, the newest picture and the
  // device's newest frame the game posted, each taken, shown in the window and
  // reported presented. True where a picture or a device's frame was shown.
  bool showPosted();
  // The port the game's side was made over: the window, or the port that posts.
  [[nodiscard]] FramePort& port() const;
  // Between two runs of the machine, on the window's thread: the state's hotkeys
  // pressed since the last look acted on in order, then what the game's side did
  // with each save and load written or said.
  void serviceStates();
  // A save's bytes written to its slot's file, or a load's outcome said.
  void finishState(const StateOutcome& outcome);
  // A save or a load that can't go on: `title` as the notice, `why` on standard
  // error and with `title` through `SessionHooks::alert`.
  void stateRefused(const std::string& title, const std::string& why);
  // A request handed to the game's side, through the port it was made over.
  void askState(StateRequest request);
  // The run reads a script or writes one.
  [[nodiscard]] bool recorded() const noexcept { return scripted_ || !options_.outDir.empty(); }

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
  std::unique_ptr<Player> player_;   // the window's side: the picture, the events, the pads, the title, the panel
  std::unique_ptr<PostedPort> posted_;      // with the machine on its own thread, the port between the two sides
  std::unique_ptr<PostedPicture> picture_;  // and the picture last taken from it
  std::unique_ptr<GameLoop> loop_;   // the game's side, over `player_` or `posted_` as its port (`game_loop.h`)
  std::unique_ptr<Sound> speakers_;
  // The thread the game's side is stepped on, from the end of `open` until `close`
  // has joined it. Declared after everything it reaches, so it has ended before
  // any of that is destroyed.
  std::unique_ptr<EmulationThread> thread_;

  bool closeRequested_ = false;     // a request to close from outside the window was taken
  bool closing_ = false;            // `close` has begun
  Speed speed_;                     // the speed asked for

  std::string filesError_;          // why the platform would not say where a person's files go
  StateIdentity identity_;          // the game and the region a state of this run belongs to
  unsigned stateSlot_ = 1;          // the slot standing
  bool loadRefusalSaid_ = false;    // a disassembly or a recorded run has said it leaves Load State alone
};

}  // namespace snaggletooth::player
