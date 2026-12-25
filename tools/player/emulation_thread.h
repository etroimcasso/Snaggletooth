#pragma once

// A game stepped on a thread of its own, so it plays on while the system holds
// the thread its window is on: a menu held open, a window's edge dragged, an
// alert up. The machine, its sound and its recording run on that thread; the
// window, the events and the devices stay on the window's thread.
//
// `PostedPort` is the `FramePort` (`frame_port.h`) the game's side is given.
// What the game asks of its window is kept here until the window's thread takes
// it, and what the window answers and asks is kept here until the game takes
// it. `EmulationThread` is the thread that steps the game. Neither calls into a
// windowing library.
//
//   player::PostedSetup posted;
//   posted.plan = opened;                  // what the window opened with
//   posted.wake = wakeTheWindow;
//   posted.readPads = heldNow;             // read at each sample point
//   player::PostedPort port(posted);
//   player::GameLoop game(machine, port, clock, setup);
//   machine.setFrameObserver(&game);
//   game.beginRun();                       // frame zero's pads, read here
//   player::EmulationThread thread(game, port);
//   thread.start();
//   player::PostedPicture picture;
//   while (!port.ended()) {                // the window's thread
//     waitForAnEvent();                    // which `wake` ends
//     port.beginPass();
//     if (port.takePicture(picture)) {
//       present(picture);
//       port.presented(picture.sequence, now());  // the run's clock
//     }
//     if (closeButtonPressed()) port.close();
//   }
//   thread.join();
//   machine.setFrameObserver(nullptr);
//   game.finish();
//
// Which thread makes which call: the `FramePort` calls are the game's thread's,
// and `GameLoop::beginRun` makes one, `pads`, on the window's thread before
// `EmulationThread::start`. Every other call of `PostedPort` is the window's
// thread's, and so is every call of `EmulationThread`, with two exceptions:
// `handPaused` and `setHandPaused` are either thread's, and `end` is the game's
// thread's, called as its loop ends.
//
// The picture crosses newest first. A picture shown while an earlier one waits
// to be taken replaces it, and the window presents the one it takes. A run held
// to its display (`Pacing::locked`) waits in each show until the window reports
// that picture presented, as a run on the window's thread waits in its present
// for the display, and never past the frame's own deadline (`presentWithin`),
// so a display that presents late or seldom never holds the run under its rate;
// where no report comes within the wait, that show goes on, and no show waits
// again until a present is next reported. A run not held to its display never
// waits. Each report carries the time it was made, and the game takes the newest
// at its frame's end: a window presenting on time sets where in a refresh the
// frames land, and one that reports nothing leaves the schedule where it is.
//
// The pads do not cross. At each frame's sample point the game's thread reads
// what each port holds itself, through `PostedSetup::readPads`, as a run on the
// window's thread reads its devices there; nothing is asked of the window and
// nothing is waited for. A run a script drives reads nothing.
//
// The window's requests are taken by the game between two runs of the machine.
// A close stays. A chord, a toggle or a reset asked twice before it is taken is
// taken once. The newest speed posted is the one taken. What the person did in
// the panel is taken one drawing a pass of the stop, in the order posted. A save
// or a load of the state is taken one a step, in the order asked, and what became
// of each crosses back the same way, waking the window as a picture does; the
// files are read and written on the window's thread, and the game's thread only
// copies the state out or puts one in.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "player/display.h"
#include "player/frame_port.h"
#include "player/game_loop.h"
#include "player/interlace.h"
#include "player/panel.h"

namespace snaggletooth::player {

// A picture the game showed, as the window takes it.
struct PostedPicture {
  std::vector<std::uint8_t> pixels;  // width * height * 4 bytes, RGBA, top line first
  unsigned width = 0;
  unsigned height = 0;
  std::uint64_t sequence = 0;  // which of the run's shows it is, the first being 1
};

// Under --gpu-ppu, the part of the device's texture the game asked to be
// presented (`FramePort::showDevice`).
struct PostedDevice {
  unsigned width = 0;
  unsigned rows = 0;
  std::uint64_t sequence = 0;  // which of the run's shows it is, the first being 1
};

// Under --gpu-ppu, the shape of the frame the device last drew (`FramePort::shape`).
struct PostedShape {
  unsigned width = 0;
  unsigned rows = 0;
};

// The rate the game last told (`FramePort::rate`).
struct PostedRate {
  std::string text;
  std::uint64_t nanos = 0;
};

struct PostedSetup {
  // What the window opened with. A run it holds to the display waits for its
  // presents.
  SpeedPlan plan;
  // Called on the game's thread after a post, where the window has not begun a
  // pass (`beginPass`) since the last call: however many posts are waiting, the
  // window is woken once. May be empty.
  std::function<void()> wake;
  // What each port holds at this moment: nothing, a pad, or a multitap and its
  // four sockets. Called at each sample point of a run its devices drive, on the
  // game's thread once it runs and on the window's for frame zero
  // (`GameLoop::beginRun`). Empty: every port holds nothing.
  std::function<PortsHeld()> readPads;
  // The longest a show waits for its present; 0 is two frame intervals of the
  // rate the run is held to.
  std::uint64_t showWaitNanos = 0;
};

class PostedPort final : public FramePort {
 public:
  explicit PostedPort(PostedSetup setup);
  ~PostedPort() override;
  PostedPort(const PostedPort&) = delete;
  PostedPort& operator=(const PostedPort&) = delete;

  // ---- the window's thread: what the game posted ----

  // The window is about to take what is posted; the post after this wakes it.
  void beginPass();
  // The newest picture shown since the last one taken: `into` takes its pixels
  // and gives its own buffer back for a later picture. False, with `into`
  // untouched, where none is new.
  [[nodiscard]] bool takePicture(PostedPicture& into);
  // Under --gpu-ppu: the newest show since the last one taken, and the shape
  // where it changed since it was last taken.
  [[nodiscard]] std::optional<PostedDevice> takeDevice();
  [[nodiscard]] std::optional<PostedShape> takeShape();
  // The window presented show `sequence`, or a later one, and reported it at
  // `nanos` by the run's clock: a show waiting for it goes on, the shows after it
  // wait for theirs, and the game takes the newest report at its frame's end
  // (`takePresent`).
  void presented(std::uint64_t sequence, std::uint64_t nanos);
  // The rate told since the last one taken.
  [[nodiscard]] std::optional<PostedRate> takeRate();
  // Whether the game asked for the eye since this last said so (`attention`).
  [[nodiscard]] bool takeAttention();
  // The status of the stop being played out, as its last pass gave it; nothing
  // while the game runs.
  [[nodiscard]] std::optional<std::string> stopStatus() const;
  // The nanoseconds the stop that last ended was held, once.
  [[nodiscard]] std::optional<std::uint64_t> takeResumed();
  // The oldest outcome of a request to save or load the state not yet taken, once.
  [[nodiscard]] std::optional<StateOutcome> takeStateOutcome();
  // Whether the game's loop has ended: `GameLoop::step` answered false.
  [[nodiscard]] bool ended() const;
  // The shows whose wait ended with no present reported.
  [[nodiscard]] std::uint64_t showsUnpresented() const;

  // ---- the window's thread: what the game takes between two runs ----

  // The game is to end. Every wait the game's thread is in ends, and none
  // begins.
  void close();
  void askPause();   // the pause chord
  void askToggle();  // the host's stop or resume of a disassembly
  void askReset();   // the reset button
  // A save or a load of the machine's state; each is taken by one step, in the
  // order asked, and its outcome waits for `takeStateOutcome`.
  void askState(StateRequest request);
  // What the person did in the panel in one drawing of it; each is taken by one
  // pass of the stop, in the order posted.
  void postPanel(const PanelActions& did);
  // A speed, with what the window set for it and the run paces by once it is
  // taken. One posted before the last was taken replaces it.
  void postSpeed(const Speed& speed, const SpeedPlan& plan);

  // ---- the thread's start and end, which `EmulationThread` calls ----

  // The game's thread is about to start: from here a show and a sample point
  // wait as described above. Before it, neither waits.
  void begin();
  // The game's loop has ended, said on the game's thread: `ended` answers true,
  // and no show or sample point waits again.
  void end();

  // ---- FramePort, on the game's thread ----

  void show(const Shown& picture) override;
  void shape(unsigned width, unsigned rows) override;
  void showDevice(unsigned width, unsigned rows) override;
  // The next show waits for its present no longer than `nanos`, nor than
  // `PostedSetup::showWaitNanos`; a wait cut short by this leaves the waits on.
  void presentWithin(std::uint64_t nanos) override;
  // The newest present reported since the last taken, once.
  [[nodiscard]] std::optional<Present> takePresent() override;
  [[nodiscard]] SpeedPlan takeSpeed(const Speed& speed) override;
  [[nodiscard]] PortsHeld pads(std::uint32_t frame, bool live) override;
  void rate(const std::string& text, std::uint64_t nanos) override;
  [[nodiscard]] bool closing() override;
  [[nodiscard]] bool takePause() override;
  [[nodiscard]] bool takeToggle() override;
  [[nodiscard]] bool handPaused() override;
  void setHandPaused(bool paused) override;
  [[nodiscard]] bool takeReset() override;
  [[nodiscard]] std::optional<Speed> takeSpeedAsked() override;
  [[nodiscard]] std::optional<PanelActions> takePanel() override;
  [[nodiscard]] std::optional<StateRequest> takeStateRequest() override;
  // Keeps the outcome for `takeStateOutcome` and wakes the window.
  void stateDone(StateOutcome outcome) override;
  // Nothing: the window's thread makes its own passes.
  void idle() override;
  void attention() override;
  // Posts `status` and returns; the window draws the stop on its own passes.
  void stopped(const std::string& status) override;
  void resumed(std::uint64_t heldNanos) override;

 private:
  // The window woken unless a wake is outstanding; called with `lock` held,
  // which it lets go of before the call.
  void wake(std::unique_lock<std::mutex>& lock);
  // The wait of show `sequence` for its present.
  void awaitPresent(std::uint64_t sequence);

  const PostedSetup setup_;
  std::optional<std::uint64_t> within_;  // the time the next show has until its frame is due
  mutable std::mutex mutex_;
  std::condition_variable changed_;  // a present or the close arrived

  std::vector<std::uint8_t> drawing_;  // the game's own buffer, filled outside the lock
  PostedPicture ready_;                // the newest picture shown
  bool pictureNew_ = false;
  PostedDevice device_;
  bool deviceNew_ = false;
  PostedShape shape_;
  bool shapeNew_ = false;
  std::uint64_t shows_ = 0;      // the shows made
  std::uint64_t presented_ = 0;  // the newest show the window reported presented
  std::optional<Present> present_;  // and its report, until the game takes it
  bool presentsCome_ = true;     // no show's wait has run out since the last report
  std::uint64_t unpresented_ = 0;

  std::optional<PostedRate> rate_;
  bool attention_ = false;
  std::optional<std::string> stopStatus_;
  std::optional<std::uint64_t> resumed_;
  bool woken_ = false;   // a wake is outstanding
  bool running_ = false; // between `begin` and `end`
  bool ended_ = false;

  bool closed_ = false;
  bool pauseAsked_ = false;
  bool toggleAsked_ = false;
  bool resetAsked_ = false;
  bool handPaused_ = false;
  std::deque<PanelActions> panel_;
  std::deque<StateRequest> stateAsked_;   // the saves and loads asked, oldest first
  std::deque<StateOutcome> stateDone_;    // and what became of each, until the window takes it
  std::optional<Speed> speedAsked_;
  SpeedPlan speedPlan_;  // the plan posted with `speedAsked_`, then with the speed last taken
  SpeedPlan plan_;       // what the run paces by now
};

// The thread a game is stepped on: `GameLoop::step` until it answers false,
// which it does once the port says the game is closing or the run's `seconds`
// are spent.
//
// `atStart` is called on the thread before its first step, for a host that sets
// how the thread is scheduled (`scheduleAsGame`); it may be empty. Every other call is made on
// the thread that made this.
class EmulationThread {
 public:
  // `game` and `port` outlive this, and `port` is the port `game` was made over.
  EmulationThread(GameLoop& game, PostedPort& port, std::function<void()> atStart = {});
  // `stop` and `join`, where the thread was started.
  ~EmulationThread();
  EmulationThread(const EmulationThread&) = delete;
  EmulationThread& operator=(const EmulationThread&) = delete;

  // Starts the thread. Called once, after `GameLoop::beginRun`.
  void start();
  // Asks the game to end (`PostedPort::close`): the step in progress finishes
  // its run of the machine, a stop being played out ends, and the next `step`
  // answers false.
  void stop();
  // Returns once the thread has ended; `port.ended()` is true from then.
  void join();

 private:
  GameLoop& game_;
  PostedPort& port_;
  std::function<void()> atStart_;
  std::thread thread_;
};

}  // namespace snaggletooth::player
