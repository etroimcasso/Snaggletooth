#pragma once

// What a running game asks of the window it is shown in and of the devices that
// drive it. The game's side (`game_loop.h`) runs the machine, weaves and records
// its pictures, holds its frames to their deadlines and reads its script, and
// calls into no windowing library. Each thing it needs from one is a call here:
// a picture to present, the pads at a frame's sample point, a speed taken, the
// rate for the title, what the person asked for since it last looked, a state
// to save or to load and what became of it, and the passes of a stop.
//
//   class Window final : public player::FramePort {
//     void show(const player::Shown& picture) override { present(picture); }
//     player::PortsHeld pads(std::uint32_t, bool live) override {
//       pumpEvents();
//       return live ? player::PortsHeld{.one = held(JoypadPort::One), .two = held(JoypadPort::Two)}
//                   : player::PortsHeld{};
//     }
//     ...
//   };
//
//   Window window;
//   player::GameLoop game(machine, window, clock, setup);
//   machine.setFrameObserver(&game);
//   game.beginRun();
//   while (game.step()) {
//   }
//
// Every call arrives on the thread the game's side is stepped on. `shape`,
// `presentWithin`, `show` or `showDevice`, `takeSpeed`, `takePresent`, `pads` and
// `rate` arrive from inside the machine's frame report, in that order within a
// frame, and `pads` once more
// from `GameLoop::beginRun`; the others arrive from `GameLoop::step`, between
// two runs of the machine.
//
// A window on the thread the game is stepped on does each call's work as it
// arrives. A window on another thread is reached through `PostedPort`
// (`emulation_thread.h`), which keeps what the game posts until the window
// takes it and hands the game what the window last answered.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "player/display.h"
#include "player/interlace.h"
#include "player/panel.h"
#include "player/pads.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

// What a run paces by once the window has taken a speed.
struct SpeedPlan {
  // The rate the run is held to, and whether that rate is the panel's, where the
  // present waits for a refresh.
  Pacing pacing;
  // The rate the frames' deadlines are counted at where that is not the
  // console's own: the panel's for a run held to it, the scaled rate at a speed
  // other than a hundred percent. Nothing leaves the deadlines the console's.
  std::optional<FrameRate> paced;
  // The least nanoseconds between two presents of a run that draws no faster
  // than its panel refreshes: one with `unthrottled` or `scaled` set. Read for
  // no other run.
  std::uint64_t showEvery = 0;
  bool unthrottled = false;  // no frame waits for its deadline
  bool scaled = false;       // the run plays at a speed other than the console's
};

// A show the window presented: its number among the run's shows, the first being
// 1, and the run's clock when the window reported it.
struct Present {
  std::uint64_t sequence = 0;
  std::uint64_t nanos = 0;
};

enum class StateAction : std::uint8_t { Save, Load };

// What the window asks the game's side to do with the machine's state, taken
// between two runs of the machine. The window reads and writes the file; the game's
// side copies the state out or puts one in.
struct StateRequest {
  StateAction action = StateAction::Save;
  unsigned slot = 1;
  std::shared_ptr<const SnesState> state;  // Load: the state the window read and decoded
};

// What the game's side did with a request.
struct StateOutcome {
  StateAction action = StateAction::Save;
  unsigned slot = 1;
  bool done = false;
  std::vector<std::uint8_t> bytes;  // Save: the machine's state as bytes (`SnesState::asBytes`)
  std::string why;                  // Load, not done: why `Snes::restore` refused the state
};

class FramePort {
 public:
  virtual ~FramePort() = default;

  // ---- from inside a frame report ----

  // The frame's picture, woven, to present. `picture.pixels` is valid for the
  // call. A run that draws no faster than its panel refreshes leaves out the
  // frames that fall inside the interval.
  virtual void show(const Shown& picture) = 0;
  // Under --gpu-ppu: the shape of the frame the device has just drawn, `width`
  // texels by `rows`, told every frame whether or not the frame is presented,
  // for a window that is sized to its picture.
  virtual void shape(unsigned width, unsigned rows) = 0;
  // Under --gpu-ppu: the top-left `width` by `rows` texels of the device's
  // texture to present, in place of `show`.
  virtual void showDevice(unsigned width, unsigned rows) = 0;
  // Told before each `show` and `showDevice`: the nanoseconds left until the frame
  // is due by the run's clock, 0 where it is already due. A port that waits for its
  // present waits no longer than this, so the display never holds the run under its
  // rate; a port that does not wait leaves it.
  virtual void presentWithin(std::uint64_t nanos) { static_cast<void>(nanos); }
  // At a frame's end: the newest present the window reported since the last one
  // taken, or nothing. A run held to its display moves its schedule toward it
  // (`GameLoop`); nothing waits for it. A port whose present is made on the game's
  // own thread, and waits for the display there, answers nothing.
  [[nodiscard]] virtual std::optional<Present> takePresent() { return std::nullopt; }
  // A speed asked for (`takeSpeedAsked`), taken at this frame's end: the window
  // sets its present for it and answers what the run paces by from here.
  [[nodiscard]] virtual SpeedPlan takeSpeed(const Speed& speed) = 0;
  // The sample point of frame `frame`, after the frame's wait: with `live` the
  // answer is what each port holds at this moment, read from the devices here:
  // nothing, a pad, or a multitap and its four sockets (`PortsHeld`). A run
  // driven by a script passes `live` false and reads no part of the answer.
  [[nodiscard]] virtual PortsHeld pads(std::uint32_t frame, bool live) = 0;
  // Every thirtieth frame: the rate over those thirty as `60.098 fps`, and the
  // clock's reading it was worked out at.
  virtual void rate(const std::string& text, std::uint64_t nanos) = 0;

  // ---- between two runs of the machine ----

  // Whether the game is to end: the window was closed or a request to close
  // arrived. Once true it stays true.
  [[nodiscard]] virtual bool closing() = 0;
  // Whether the pause chord was pressed since this last said so.
  [[nodiscard]] virtual bool takePause() = 0;
  // Whether the host asked a disassembly to stop or to resume since this last
  // said so.
  [[nodiscard]] virtual bool takeToggle() = 0;
  // Whether a game that disassembles nothing is stopped by hand, and the chord's
  // answer to it.
  [[nodiscard]] virtual bool handPaused() = 0;
  virtual void setHandPaused(bool paused) = 0;
  // Whether the reset button was pressed since this last said so.
  [[nodiscard]] virtual bool takeReset() = 0;
  // The speed the host asked for since this last said so, or nothing: the run
  // takes it at the next frame's end (`takeSpeed`).
  [[nodiscard]] virtual std::optional<Speed> takeSpeedAsked() = 0;
  // What the person did in the panel at the last `stopped`, once; nothing where
  // no panel was drawn.
  [[nodiscard]] virtual std::optional<PanelActions> takePanel() = 0;
  // The oldest request to save or load the machine's state not yet taken, or
  // nothing; one is taken each step, in the order the window made them.
  [[nodiscard]] virtual std::optional<StateRequest> takeStateRequest() = 0;
  // What the game's side did with the request it took, for the window to write or
  // to say.
  virtual void stateDone(StateOutcome outcome) = 0;
  // Once each pass of `GameLoop::step` and of a stop, for whatever else the
  // window's side does between runs.
  virtual void idle() = 0;

  // ---- a stop ----

  // The game stopped at the disassembly's ceilings: the window draws the eye.
  virtual void attention() = 0;
  // One pass of a stop, of which there is one every 20 ms until it ends: the
  // events taken, the last picture and the panel drawn, and `status` beside the
  // game's name in the title.
  virtual void stopped(const std::string& status) = 0;
  // The stop is over, `heldNanos` after it began.
  virtual void resumed(std::uint64_t heldNanos) = 0;
};

}  // namespace snaggletooth::player
