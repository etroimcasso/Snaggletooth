#pragma once

// The game's side of a run: the machine stepped a quarter of a frame at a time,
// its sound handed on, each finished frame woven, recorded and held to its
// deadline, the pads presented at each frame's sample point, a disassembly's
// stops and a pause by hand played out, the reset button taken, the machine's
// state saved and loaded, and `--seconds` counted. It calls into no windowing library: the window and the devices are a
// `FramePort` (`frame_port.h`), the clock and the wait are two functions handed
// in, and the sound goes to a function handed in.
//
//   player::GameSetup setup;
//   setup.region = region;
//   setup.plan = plan;                       // what the window opened with
//   setup.sound = [&](const std::vector<StereoFrame>& frames) { speakers.put(frames); };
//   player::GameLoop game(machine, port, player::GameClock{.now = now, .sleep = sleep}, setup);
//   game.record(directory, stem, directory / (stem + ".snaginput"));  // for a run that is kept
//   machine.setFrameObserver(&game);         // or setPpuTimelineObserver under --gpu-ppu
//   game.beginRun();
//   while (game.step()) {
//   }
//   machine.setFrameObserver(nullptr);
//   game.finish();
//
// It is the machine's frame observer, so every frame arrives here as the beam
// wraps and the run is held to its rate before the next begins. Under --gpu-ppu
// it is the machine's timeline observer instead, told of each frame once the
// device has drawn it; under --gpu-verify it is both, and compares the two
// pictures of each frame.
//
// Every call is made by one thread at a time, and the port's calls arrive on
// the thread that calls `step`. A run on the window's thread makes every call
// there. A run with a thread of its own (`emulation_thread.h`) is made, recorded
// and begun on the window's thread, stepped on its own, and finished on the
// window's once that thread has ended.

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "player/device_picture.h"
#include "player/display.h"
#include "player/frame_port.h"
#include "player/interlace.h"
#include "player/live_disasm.h"
#include "player/pads.h"
#include "rom/input_script.h"
#include "snaggletooth/apu/dsp.h"
#include "snaggletooth/snes/ppu_timeline.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"
#include "video/avi_writer.h"

namespace snaggletooth::player {

// A rate in thousandths of a frame a second as text: 60098 reads `60.098`.
[[nodiscard]] std::string rateText(std::uint64_t milliFps);

// The run's clock: `now` reads a steady clock in nanoseconds and `sleep` waits
// that many. A run in a window hands SDL's; a case hands a clock it counts.
struct GameClock {
  std::function<std::uint64_t()> now;
  std::function<void(std::uint64_t)> sleep;
};

struct GameSetup {
  Region region = Region::Ntsc;
  // The recorded run that drives the pads, which outlives the loop, or null for
  // a run the port's devices drive.
  const disasm::InputScript* script = nullptr;
  Interlace interlace = Interlace::Weave;
  // The GPU device's picture under --gpu-ppu, which outlives the loop, or null.
  DevicePicture* device = nullptr;
  bool gpuVerify = false;  // every frame drawn both ways and compared
  // The disassembly beside the game, which outlives the loop, or null.
  LiveDisassembly* live = nullptr;
  // The pause chord stops a game that disassembles nothing. Off, such a game
  // goes on and says once that it does.
  bool pauseAnyGame = false;
  // The seconds of the machine's own time the run lasts; 0 is no bound.
  std::uint64_t seconds = 0;
  // What the window opened with (`SpeedPlan`).
  SpeedPlan plan;
  // Handed each chunk of sound as the machine makes it; may be empty.
  std::function<void(const std::vector<StereoFrame>&)> sound;
};

class GameLoop final : public FrameObserver, public PpuTimelineObserver {
 public:
  // The run's times are counted from `clock.now()` as this is made. `machine`
  // and `port` outlive it.
  GameLoop(Snes& machine, FramePort& port, GameClock clock, GameSetup setup);
  ~GameLoop() override;
  GameLoop(const GameLoop&) = delete;
  GameLoop& operator=(const GameLoop&) = delete;

  // Records what the run draws to `<stem>.avi` and what each frame costs to
  // `<stem>.csv`, both in `directory`, and the run's buttons to `script`; the
  // sound is kept for `sound()`. Called before `beginRun`. The recording is
  // opened on the first frame, at that frame's shape; a run whose picture
  // changes shape is laid out at its largest as the recording closes. A table
  // or a recording that cannot be written is said on standard error and the
  // run goes on without it.
  void record(const std::filesystem::path& directory, const std::string& stem, const std::filesystem::path& script);

  // `applied` is told each speed once the run has taken it: a speed the port
  // hands `step` (`FramePort::takeSpeedAsked`) is taken at the next frame's end,
  // where the run's deadlines are counted from again.
  void setSpeedListener(std::function<void(const Speed&)> applied) { speedApplied_ = std::move(applied); }

  // Frame zero: the events waiting are taken and the pads held at the start are
  // presented, so the machine has them before its first step and a recorded
  // script opens on the frame the run does.
  void beginRun();

  // A speed the port holds taken, then one run of a quarter of a frame and what
  // follows it: the sound handed on;
  // under a disassembly a stop played out, a pass every 20 ms, until it ends or
  // the port says the game is closing; with none, a pause by hand played out
  // the same way; the reset button taken; then one request to save or load the
  // machine's state (`FramePort::takeStateRequest`), answered through
  // `FramePort::stateDone`. A stop runs no cycle, and the deadlines, the table's
  // times and the mean rate are moved past it. False, with nothing run, once the
  // port says the game is closing or the machine has run its `seconds`: the
  // cycles it ran in this run, counted on across a reset and across a load.
  [[nodiscard]] bool step();

  // What the person did in the panel, applied to the disassembly: the toggle,
  // the pause settings and the ceilings. For the close's passes, which the
  // window's side runs once `step` has answered false.
  void apply(const PanelActions& did);

  // The recording and the table closed and the run's own script written.
  void finish();

  // Which rate the run is held to, and whether that rate is the panel's.
  [[nodiscard]] Pacing pacing() const noexcept { return pacing_; }
  // The sound of the whole run, where `record` asked for it.
  [[nodiscard]] const std::vector<StereoFrame>& sound() const noexcept { return kept_; }
  [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
  // The picture lines over the run, as the machine counted them in each frame
  // report: taken from the frame before, drawn, and the drawn lines that
  // disagreed with the record under the verification mode.
  [[nodiscard]] std::uint64_t linesReused() const noexcept { return linesReused_; }
  [[nodiscard]] std::uint64_t linesDrawn() const noexcept { return linesDrawn_; }
  [[nodiscard]] std::uint64_t mismatches() const noexcept { return mismatches_; }
  // Under --gpu-verify: the frames compared, the frames whose pixels differed,
  // the frames whose shape differed, and the first pixel that differed as
  // frame:line:x.
  [[nodiscard]] std::uint64_t gpuCompared() const noexcept { return gpuCompared_; }
  [[nodiscard]] std::uint64_t gpuDiffered() const noexcept { return gpuDiffered_; }
  [[nodiscard]] std::uint64_t gpuShapesDiffered() const noexcept { return gpuShapesDiffered_; }
  [[nodiscard]] const std::string& gpuFirstDifference() const noexcept { return gpuFirst_; }
  // The rate the run held, in thousandths of a frame a second, measured from the
  // end of the first frame: that one carries opening a window, a device and a
  // cartridge, and a mean that includes it describes the startup. The game's
  // stops are no part of it.
  [[nodiscard]] std::uint64_t meanMilliFps() const;

  // The machine's reports.
  void frame(const VideoFrame& picture) override;
  void frame(const PpuTimeline& timeline) override;

 private:
  static constexpr std::uint64_t kTitleFrames = 30u;
  // How far behind the run may fall before its lateness is written off rather
  // than chased, in frame intervals. Under this a single short frame settles it,
  // which keeps the run's own average rate honest; over it, the time is gone and
  // chasing it plays seconds of the game at the wrong speed.
  static constexpr std::uint64_t kForgivenDebt = 2u;
  // The wait between two passes of a stop.
  static constexpr std::uint64_t kStopPassNanos = 20'000'000u;
  // The shows whose clock is kept, so a present reported this many shows late is
  // still read against its own show.
  static constexpr std::uint64_t kShownKept = 16u;
  // A run held to its display moves its schedule a sixteenth of how far a present
  // stood from half a frame after its show, and never more than a four-hundredth of
  // a frame in one frame: the run keeps within a quarter of a percent of its own
  // clock, inside what the sound's ratio follows (`SoundFollow`), so a window that
  // presents late never slows the machine past what its sound can take.
  static constexpr std::int64_t kNudgeGain = 16;
  static constexpr std::uint64_t kNudgeBound = 400u;

  // The frame-end work every frame does, whichever side drew it: the line
  // counts, the recording, a speed taken, the wait for the frame's share of the
  // run, the pads, the table and the rate. `pixels` is the shown picture,
  // `width` by `height`, or null where there is nothing to record.
  void endFrame(const std::uint8_t* pixels, unsigned width, unsigned height, std::uint8_t field,
                std::uint64_t emulated, std::uint64_t gpuNanos);
  // The pads of frame `at` presented to the machine, told to the disassembly
  // and written to the run's own script.
  void presentPads(std::uint32_t at);
  // Under --gpu-verify: the device's texture, drawn line for line, against the
  // machine's frame of the same cycle, then the texture drawn again under the
  // run's field placement.
  void verify(const PpuTimeline& timeline);
  // A run held to its display follows it: the newest present the port reports
  // moves the frames' deadlines a bounded step toward showing each frame half a
  // frame ahead of the refresh that presents it. A run not held to its display, an
  // unthrottled one and one at another speed take no present.
  void follow();
  // The window's plan taken as what the run paces by.
  void pace(const SpeedPlan& plan);
  // A stop of `nanos` is over: every time the run counts from is moved past it
  // and the port is told.
  void resume(std::uint64_t nanos);
  // When the Nth frame is owed, and one frame's interval: the paced rate's where
  // the plan gave one, and the console's otherwise.
  [[nodiscard]] std::uint64_t owedAt(std::uint64_t frames) const;
  [[nodiscard]] std::uint64_t interval() const;
  // The nanoseconds from `now` until the frame being shown is due, 0 where it is
  // already due or the run is unthrottled: the longest its present is waited for
  // (`FramePort::presentWithin`).
  [[nodiscard]] std::uint64_t untilDue(std::uint64_t now) const;
  // A frame is shown only once the show interval has passed since the last: an
  // unthrottled run, or one at a speed other than the console's.
  [[nodiscard]] bool thinned() const noexcept { return unthrottled_ || scaled_; }

  Snes& machine_;
  FramePort& port_;
  GameClock clock_;
  FrameDeadline deadline_;
  ConsoleClock console_;
  const disasm::InputScript* script_;  // the recorded run that drives the pads, or null
  PadRecorder recorder_;
  FieldWeaver weaver_;    // composes interlaced fields for the screen
  Interlace interlace_;   // how an interlaced run's fields are shown
  DevicePicture* device_;  // the GPU device's picture under --gpu-ppu, else null
  bool gpuVerify_;
  LiveDisassembly* live_;
  bool pauseAnyGame_;
  std::function<void(const std::vector<StereoFrame>&)> sound_;

  std::uint64_t chunk_ = 0;         // the master cycles run between drains of the sound
  std::uint64_t bound_ = 0;         // the master cycles `seconds` allows; 0 is no bound
  // What the bound adds to the machine's master count: the cycles run before the
  // last reset, and the count a load moved the machine off.
  std::int64_t masterOffset_ = 0;
  bool keepSound_ = false;          // the sound is kept for `sound()`
  std::vector<StereoFrame> kept_;
  bool pauseRefused_ = false;       // a run that disassembles nothing has said what the pause chord does

  Pacing pacing_;                    // the rate the run is held to
  std::optional<FramePace> panel_;   // and its deadlines, where that is the panel's or a scaled rate
  bool unthrottled_ = false;         // no frame waits for its deadline
  bool scaled_ = false;              // the run plays at a speed other than the console's
  std::uint64_t showEvery_ = 0;      // a thinned run's least interval between presents, ns
  std::uint64_t lastShown_ = 0;      // when the picture was last shown
  std::uint64_t shows_ = 0;          // the shows made, numbered as the port numbers them
  std::array<std::uint64_t, kShownKept> shownAt_{};  // when each of the last shows was made, by number
  std::optional<Speed> pendingSpeed_;               // a speed asked for, taken at the next frame's end
  std::function<void(const Speed&)> speedApplied_;  // told each speed as it is taken
  std::uint64_t anchor_ = 0;         // the moment the deadlines count from
  std::uint64_t anchorFrames_ = 0;   // and the frames run by then

  std::vector<std::uint8_t> shownPixels_;   // the device's texture read back for the recording
  std::vector<std::uint8_t> verifyPixels_;  // the machine's frame kept for the comparison
  std::vector<std::uint8_t> verifyGpu_;     // the device's texture read back for it
  unsigned verifyWidth_ = 0;
  unsigned verifyHeight_ = 0;
  std::uint8_t verifyField_ = 0;
  std::uint64_t verifyAt_ = 0;  // the master cycle the kept frame was reported at
  bool verifyPending_ = false;
  std::uint64_t gpuCompared_ = 0;
  std::uint64_t gpuDiffered_ = 0;
  std::uint64_t gpuShapesDiffered_ = 0;
  std::string gpuFirst_;

  std::filesystem::path recordAt_;  // where the recording goes, once its height is known
  std::filesystem::path scriptAt_;  // where the run's own script goes
  std::unique_ptr<video::AviRecording> recording_;
  std::ofstream table_;
  std::uint64_t frames_ = 0;
  std::uint64_t linesReused_ = 0;  // picture lines taken from the frame before, over the run
  std::uint64_t linesDrawn_ = 0;   // and drawn dot by dot
  std::uint64_t mismatches_ = 0;   // under the verification mode, drawn lines that disagreed with the record
  std::uint64_t started_ = 0;
  std::uint64_t lastFrame_ = 0;
  std::uint64_t resumed_ = 0;
  std::uint64_t firstFrameEnd_ = 0;  // where the run proper begins, past the startup frame
  std::uint64_t titleAt_ = 0;        // when the rate was last told
  std::uint64_t titleFrames_ = 0;    // and how many frames had run by then
  std::uint64_t heldNanos_ = 0;      // the game's stops, past the first frame
};

}  // namespace snaggletooth::player
