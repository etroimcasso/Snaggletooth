// The game's side of a run, driven with no window: a port that records each
// call and answers what a case sets, and a clock the case counts. What a frame
// asks of the port and in which order; the deadlines a run is held to and the
// lost time it writes off; a run that shows no faster than its interval; a
// script's pads; the reset and the pause taken between two runs; a stop that
// runs no cycle; the bound; a save and a load taken between two runs, and the
// bound counted on across a load; a speed taken at a frame's end; the recording, the
// sound and the script held to the machine run plainly; a GPU device's frame;
// and a disassembly's stop with the panel's actions.

#include <chrono>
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
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "../rom/run_test_support.h"
#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "player/device_picture.h"
#include "player/display.h"
#include "player/frame_port.h"
#include "player/game_loop.h"
#include "player/live_disasm.h"
#include "player/pads.h"
#include "rom/input_script.h"
#include "snaggletooth/snes/ppu_timeline.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"
#include "video/avi_writer.h"

namespace snaggletooth::player {
namespace {

constexpr std::uint64_t kStart = 5'000'000'000u;      // what the counted clock reads as a case begins
constexpr std::uint64_t kStopPass = 20'000'000u;      // the wait between two passes of a stop
constexpr std::uint64_t kTooManySteps = 200'000u;     // more steps than any case takes

// A port that writes down what the game's side asks, in the order it asks, and
// answers what the case set.
struct Port final : FramePort {
  Port(std::vector<std::string>& into, Snes& watched, const std::uint64_t& clock)
      : trace(into), machine(watched), now(clock) {}

  // ---- what a case sets ----
  PortsHeld held;                        // what the ports hold
  SpeedPlan plan;                        // the answer to takeSpeed
  bool close = false;
  bool pauseAsked = false;
  bool toggleAsked = false;
  bool resetAsked = false;
  bool handPause = false;
  std::optional<Speed> speedAsked;       // the answer to the next takeSpeedAsked
  std::optional<PanelActions> panel;     // the answer to the next takePanel
  std::deque<Present> presents;          // the answers to takePresent, front first
  std::deque<StateRequest> stateAsked;   // the answers to takeStateRequest, front first
  std::function<void()> onShow;
  std::function<void()> onSample;        // every pads call
  std::function<void(unsigned pass)> onStopped;

  // ---- what the game's side asked ----
  std::vector<std::string>& trace;       // the frame report's calls, and the clock's waits
  Snes& machine;
  const std::uint64_t& now;
  std::vector<std::uint32_t> sampled;    // the frame of each pads call
  std::vector<bool> sampledLive;
  std::vector<std::uint64_t> sampledAt;  // the clock at each
  std::vector<std::size_t> shownAfter;   // the pads calls made before each show
  std::vector<std::uint64_t> within;      // what each show was told it had until its frame is due
  unsigned shownWidth = 0;
  unsigned shownHeight = 0;
  bool shownPixels = false;
  std::vector<Speed> speeds;
  std::vector<std::string> rates;
  std::vector<std::uint64_t> ratesAt;
  std::vector<std::string> statuses;     // each stopped pass's status
  std::vector<std::uint64_t> stoppedMaster;
  std::vector<std::uint64_t> resumedNanos;
  unsigned attentions = 0;
  unsigned idles = 0;
  std::uint64_t pauseTakenMaster = 0;    // the machine's cycles at the last takePause that answered true
  std::uint64_t resetTakenMaster = 0;    // and at the last takeReset that did
  std::uint64_t speedTakenMaster = 0;    // and at the last takeSpeedAsked that answered a speed
  std::vector<std::uint64_t> stateTakenMaster;  // and at each takeStateRequest that answered one
  std::vector<StateOutcome> stateOutcomes;      // each stateDone, in order
  std::vector<std::size_t> stateDoneAfter;      // the frames shown before each

  void show(const Shown& picture) override {
    trace.push_back("show");
    shownAfter.push_back(sampled.size());
    shownWidth = picture.width;
    shownHeight = picture.height;
    shownPixels = picture.pixels != nullptr;
    if (onShow) onShow();
  }
  void presentWithin(std::uint64_t nanos) override { within.push_back(nanos); }
  [[nodiscard]] std::optional<Present> takePresent() override {
    if (presents.empty()) return std::nullopt;
    const Present front = presents.front();
    presents.pop_front();
    return front;
  }
  void shape(unsigned width, unsigned rows) override {
    trace.push_back("shape " + std::to_string(width) + "x" + std::to_string(rows));
  }
  void showDevice(unsigned width, unsigned rows) override {
    trace.push_back("showDevice " + std::to_string(width) + "x" + std::to_string(rows));
    shownAfter.push_back(sampled.size());
  }
  [[nodiscard]] SpeedPlan takeSpeed(const Speed& speed) override {
    trace.push_back(speed.unlimited ? std::string("takeSpeed unlimited") : "takeSpeed " + std::to_string(speed.percent));
    speeds.push_back(speed);
    return plan;
  }
  [[nodiscard]] PortsHeld pads(std::uint32_t frame, bool live) override {
    trace.push_back("pads " + std::to_string(frame));
    sampled.push_back(frame);
    sampledLive.push_back(live);
    sampledAt.push_back(now);
    if (onSample) onSample();
    return held;
  }
  void rate(const std::string& text, std::uint64_t nanos) override {
    trace.push_back("rate");
    rates.push_back(text);
    ratesAt.push_back(nanos);
  }
  [[nodiscard]] bool closing() override { return close; }
  [[nodiscard]] bool takePause() override {
    if (pauseAsked) pauseTakenMaster = machine.state().master;
    return std::exchange(pauseAsked, false);
  }
  [[nodiscard]] bool takeToggle() override { return std::exchange(toggleAsked, false); }
  [[nodiscard]] bool handPaused() override { return handPause; }
  void setHandPaused(bool paused) override { handPause = paused; }
  [[nodiscard]] bool takeReset() override {
    if (resetAsked) resetTakenMaster = machine.state().master;
    return std::exchange(resetAsked, false);
  }
  [[nodiscard]] std::optional<Speed> takeSpeedAsked() override {
    if (speedAsked) speedTakenMaster = machine.state().master;
    return std::exchange(speedAsked, std::nullopt);
  }
  [[nodiscard]] std::optional<PanelActions> takePanel() override { return std::exchange(panel, std::nullopt); }
  [[nodiscard]] std::optional<StateRequest> takeStateRequest() override {
    if (stateAsked.empty()) return std::nullopt;
    stateTakenMaster.push_back(machine.state().master);
    StateRequest request = stateAsked.front();
    stateAsked.pop_front();
    return request;
  }
  void stateDone(StateOutcome outcome) override {
    stateOutcomes.push_back(std::move(outcome));
    stateDoneAfter.push_back(shownAfter.size());
  }
  void idle() override { ++idles; }
  void attention() override { ++attentions; }
  void stopped(const std::string& status) override {
    statuses.push_back(status);
    stoppedMaster.push_back(machine.state().master);
    if (onStopped) onStopped(static_cast<unsigned>(statuses.size()));
  }
  void resumed(std::uint64_t heldNanos) override { resumedNanos.push_back(heldNanos); }
};

// A machine over an example, the port, and a clock that moves only when the loop
// waits or a case moves it.
struct Bench {
  explicit Bench(std::vector<std::uint8_t> image, bool audioThread = false, bool pictureThread = false)
      : rom(std::move(image)), machine(configOf(rom, audioThread, pictureThread)), port(trace, machine, now) {}

  [[nodiscard]] static SnesConfig configOf(const std::vector<std::uint8_t>& image, bool audioThread,
                                           bool pictureThread) {
    SnesConfig config;
    config.rom = image;
    config.apuThread = audioThread;
    config.ppuThread = pictureThread;
    return config;
  }

  [[nodiscard]] GameClock clock() {
    return GameClock{.now = [this] { return now; },
                     .sleep = [this](std::uint64_t nanos) {
                       now += nanos;
                       trace.push_back("sleep " + std::to_string(nanos));
                     }};
  }

  std::vector<std::uint8_t> rom;
  Snes machine;
  std::vector<std::string> trace;
  std::uint64_t now = kStart;
  Port port;
};

// A pad with one button down.
[[nodiscard]] Joypad holding(bool Joypad::*button) {
  Joypad pad;
  pad.*button = true;
  return pad;
}

[[nodiscard]] FrameRate consoleRate() { return consoleFrameRate(consoleClock(Region::Ntsc)); }

// A run held to the console's own rate, every frame shown.
[[nodiscard]] GameSetup paced() {
  GameSetup setup;
  setup.plan.pacing = Pacing{.rate = consoleRate(), .locked = false};
  return setup;
}

// A run held to a 60 Hz display, every frame shown.
[[nodiscard]] GameSetup heldToADisplay() {
  constexpr FrameRate kPanel{.numerator = 60u, .denominator = 1u};
  GameSetup setup;
  setup.plan.pacing = Pacing{.rate = kPanel, .locked = true};
  setup.plan.paced = kPanel;
  return setup;
}

// A run no frame of which waits, shown no faster than every `showEvery` nanoseconds.
[[nodiscard]] GameSetup unthrottled(std::uint64_t showEvery) {
  GameSetup setup = paced();
  setup.plan.unthrottled = true;
  setup.plan.showEvery = showEvery;
  return setup;
}

// Steps `game` until it has finished `frames` frames.
void runTo(GameLoop& game, std::uint64_t frames) {
  for (std::uint64_t steps = 0; game.frames() < frames; ++steps) {
    ASSERT_LT(steps, kTooManySteps);
    ASSERT_TRUE(game.step());
  }
}

[[nodiscard]] std::string bytesOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A file's text as a program reads text: where the platform ends a written line
// with a carriage return and a line feed, each such pair reads as a line feed.
// The run's table is written as text.
[[nodiscard]] std::string textOf(const std::filesystem::path& path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::vector<std::string> linesOf(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) lines.push_back(line);
  return lines;
}

// The machine run with nothing between it and the case: the script's pads of
// frame 0 before the first step and of frame n at the report that ends frame
// n + 1, every frame added to a recording as it arrives, and the sound drained
// each quarter frame until the machine has run `seconds`.
struct PlainRun final : FrameObserver {
  PlainRun(Snes& watched, const disasm::InputScript& input, std::filesystem::path recordingAt)
      : machine(watched), script(input), at(std::move(recordingAt)), console(consoleClock(Region::Ntsc)) {}

  void present(std::uint32_t frame) {
    const PortsHeld held{.one = script.portAt(JoypadPort::One, frame), .two = script.portAt(JoypadPort::Two, frame)};
    disasm::presentPort(machine, JoypadPort::One, held.one);
    disasm::presentPort(machine, JoypadPort::Two, held.two);
    recorder.frame(frame, held);
  }

  void frame(const VideoFrame& picture) override {
    ++frames;
    if (!recording) {
      recording = std::make_unique<video::AviRecording>(
          at, picture.width, picture.height,
          video::FrameRate{.rate = static_cast<std::uint32_t>(console.hertzNumerator),
                           .scale = static_cast<std::uint32_t>(console.masterCyclesPerFrame * console.hertzDenominator)});
    }
    recording->add(picture);
    present(frames - 1u);
  }

  void run(std::uint64_t seconds) {
    const std::uint64_t bound = seconds * (console.hertzNumerator / console.hertzDenominator);
    machine.setFrameObserver(this);
    present(0u);
    while (machine.state().master < bound) {
      machine.run(console.masterCyclesPerFrame / 4u);
      const std::vector<StereoFrame> made = machine.takeFrames();
      sound.insert(sound.end(), made.begin(), made.end());
    }
    machine.setFrameObserver(nullptr);
    if (recording) recording->finish();
    recording.reset();
  }

  Snes& machine;
  const disasm::InputScript& script;
  std::filesystem::path at;
  ConsoleClock console;
  std::unique_ptr<video::AviRecording> recording;
  PadRecorder recorder;
  std::vector<StereoFrame> sound;
  std::uint32_t frames = 0;
};

// A GPU device's picture that draws nothing: every frame placed line for line,
// read back as bytes that count the read, at a cost of 777 ns.
struct FakeDevice final : DevicePicture {
  [[nodiscard]] gpu::RowMap lastRows() const noexcept override { return gpu::RowMap{1u, 0u, 1u}; }
  [[nodiscard]] bool readBack(unsigned width, unsigned rows, std::vector<std::uint8_t>& rgba) override {
    ++reads;
    rgba.assign(static_cast<std::size_t>(width) * rows * 4u, static_cast<std::uint8_t>(reads));
    return true;
  }
  void redraw(gpu::RowMap) override { ++redraws; }
  [[nodiscard]] std::uint64_t lastDrawNanos() const noexcept override { return 777u; }
  unsigned reads = 0;
  unsigned redraws = 0;
};

// A directory of this case's own, empty at the start of it.
class PlayerGameLoop : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = std::filesystem::temp_directory_path() /
            ("snaggletooth-game-loop-" + std::string(which == nullptr ? "case" : which->name()));
    std::error_code ignored;
    std::filesystem::remove_all(root_, ignored);
    std::filesystem::create_directories(root_);
  }
  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(root_, ignored);
  }
  std::filesystem::path root_;
};

// A port holding `pad`, or an empty port where it is nothing.
disasm::PortState portHolding(const std::optional<Joypad>& pad) {
  if (!pad) return disasm::PortState{};
  return disasm::PortState{.kind = PortKind::Pad, .pads = {pad, std::nullopt, std::nullopt, std::nullopt}};
}

// The two ports holding a pad each, or nothing.
PortsHeld padsIn(const std::optional<Joypad>& one, const std::optional<Joypad>& two) {
  return PortsHeld{.one = portHolding(one), .two = portHolding(two)};
}

}  // namespace

TEST_F(PlayerGameLoop, AFrameShowsThenWaitsThenSamplesThePads) {
  Bench bench(examples::movingImage());
  bench.port.held = padsIn(holding(&Joypad::b), std::nullopt);
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);

  // Frame zero's pads reach the machine before its first step.
  game.beginRun();
  EXPECT_EQ(bench.trace, std::vector<std::string>{"pads 0"});
  EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(holding(&Joypad::b)));
  EXPECT_FALSE(bench.machine.joypad(JoypadPort::Two).has_value());
  EXPECT_EQ(bench.machine.state().master, 0u);
  bench.trace.clear();

  // Each frame: the picture, the wait for the frame's deadline, the pads.
  const FrameDeadline deadline(Region::Ntsc);
  bench.port.held.one = portHolding(holding(&Joypad::start));
  runTo(game, 2u);
  EXPECT_EQ(bench.trace, (std::vector<std::string>{
                             "show",
                             "sleep " + std::to_string(deadline.owedAt(1u)),
                             "pads 0",
                             "show",
                             "sleep " + std::to_string(deadline.owedAt(2u) - deadline.owedAt(1u)),
                             "pads 1",
                         }));
  EXPECT_EQ(bench.port.sampledLive, (std::vector<bool>{true, true, true}));
  EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(holding(&Joypad::start)));
  EXPECT_TRUE(bench.port.shownPixels);
  EXPECT_EQ(bench.port.shownWidth, 256u);
  EXPECT_EQ(bench.port.shownHeight, 224u);

  // The thirtieth frame tells the rate over the thirty, after its pads.
  runTo(game, 30u);
  ASSERT_EQ(bench.port.rates.size(), 1u);
  EXPECT_EQ(bench.port.rates[0], rateText(30u * 1000u * kNanosPerSecond / deadline.owedAt(30u)) + " fps");
  EXPECT_EQ(bench.port.rates[0], "60.098 fps");
  EXPECT_EQ(bench.port.ratesAt[0], kStart + deadline.owedAt(30u));
  ASSERT_GE(bench.trace.size(), 2u);
  EXPECT_EQ(bench.trace[bench.trace.size() - 1u], "rate");
  EXPECT_EQ(bench.trace[bench.trace.size() - 2u], "pads 29");
  EXPECT_EQ(game.frames(), 30u);
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, AMultitapHeldAtTheSamplePointReachesTheMachineAndTheRecorder) {
  Bench bench(examples::movingImage());
  const disasm::PortState tap{.kind = PortKind::Multitap,
                              .pads = {Joypad{}, std::nullopt, std::nullopt, std::nullopt}};
  bench.port.held = PortsHeld{.one = portHolding(Joypad{}), .two = tap};
  // From the fifth pads call, frame 3's, socket C holds Y.
  bench.port.onSample = [&bench] {
    if (bench.port.sampled.size() == 5u) bench.port.held.two.pads[2] = holding(&Joypad::y);
  };
  GameLoop game(bench.machine, bench.port, bench.clock(), unthrottled(0u));
  game.record(root_, "run", root_ / "run.snaginput");
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  EXPECT_EQ(bench.machine.portKind(JoypadPort::Two), PortKind::Multitap);
  EXPECT_EQ(bench.machine.multitap(JoypadPort::Two), Multitap{.pads = tap.pads});
  EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(Joypad{}));
  runTo(game, 3u);
  EXPECT_FALSE(bench.machine.multitap(JoypadPort::Two).pads[2].has_value()) << "frame 2's sample";
  runTo(game, 8u);
  Multitap after{.pads = tap.pads};
  after.pads[2] = holding(&Joypad::y);
  EXPECT_EQ(bench.machine.multitap(JoypadPort::Two), after);
  bench.machine.setFrameObserver(nullptr);
  game.finish();
  EXPECT_EQ(bytesOf(root_ / "run.snaginput"),
            "frame 0 1 none\n"
            "frame 0 2 multitap\n"
            "frame 0 2a none\n"
            "frame 0 2b unplugged\n"
            "frame 0 2c unplugged\n"
            "frame 0 2d unplugged\n"
            "frame 3 2c y\n");
}

TEST_F(PlayerGameLoop, TheRunIsHeldToItsDeadlinesAndWritesOffLostTime) {
  Bench bench(examples::movingImage());
  const FrameDeadline deadline(Region::Ntsc);
  const std::uint64_t interval = deadline.wholeNanos();
  const auto owed = [&deadline](std::uint64_t frames) { return deadline.owedAt(frames); };
  // What each frame costs before its wait, by the frame's number.
  std::vector<std::uint64_t> cost(12u, 0u);
  for (const std::size_t quick : {1u, 2u, 3u, 5u, 7u}) cost[quick] = interval / 4u;
  cost[4] = owed(4u) - owed(3u) + interval / 2u;  // half an interval late
  cost[6] = 5u * interval;                        // four intervals late
  cost[8] = owed(8u) - owed(7u) + 2u * interval;  // two intervals late, to the nanosecond
  bench.port.onShow = [&] { bench.now += cost[bench.port.shownAfter.size()]; };
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 11u);
  // The clock at each frame's sample point, which is where its wait ended.
  const auto sampleOf = [&bench](std::size_t frame) { return bench.port.sampledAt[frame]; };
  ASSERT_EQ(bench.port.sampledAt.size(), 12u);

  // A frame that costs less than its interval is held to its deadline.
  for (std::size_t frame = 1; frame <= 3u; ++frame) EXPECT_EQ(sampleOf(frame), kStart + owed(frame)) << frame;
  // A frame half an interval late is not waited for, and the run catches its schedule.
  EXPECT_EQ(sampleOf(4u), kStart + owed(4u) + interval / 2u);
  EXPECT_EQ(sampleOf(5u), kStart + owed(5u));
  // More than two intervals late: the lost time is written off, and the frames
  // after are owed from where the run stands.
  const std::uint64_t lost = owed(5u) + 5u * interval - owed(6u);
  EXPECT_EQ(sampleOf(6u), kStart + owed(5u) + 5u * interval);
  EXPECT_EQ(sampleOf(7u), kStart + lost + owed(7u));
  // Two intervals late exactly is chased, not written off.
  EXPECT_EQ(sampleOf(8u), kStart + lost + owed(8u) + 2u * interval);
  EXPECT_EQ(sampleOf(9u), sampleOf(8u));
  EXPECT_EQ(sampleOf(11u), kStart + lost + owed(11u));
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, EachShowIsToldTheTimeUntilItsFrameIsDue) {
  Bench bench(examples::movingImage());
  const FrameDeadline deadline(Region::Ntsc);
  const std::uint64_t interval = deadline.wholeNanos();
  const auto owed = [&deadline](std::uint64_t frames) { return deadline.owedAt(frames); };
  // Frame 2's sample point leaves the run four intervals late.
  bench.port.onSample = [&] {
    if (bench.port.sampled.size() == 3u) bench.now += 4u * interval;
  };
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 4u);
  ASSERT_EQ(bench.port.within.size(), 4u);
  EXPECT_EQ(bench.port.within[0], owed(1u));
  EXPECT_EQ(bench.port.within[1], owed(2u) - owed(1u));
  EXPECT_EQ(bench.port.within[2], 0u) << "a frame already due waits for no present";
  EXPECT_EQ(bench.port.within[3], owed(4u) - owed(3u)) << "the lost time written off, owed from where the run stands";
  bench.machine.setFrameObserver(nullptr);

  // An unthrottled run has no deadline to keep.
  Bench flat(examples::movingImage());
  GameLoop loose(flat.machine, flat.port, flat.clock(), unthrottled(0u));
  flat.machine.setFrameObserver(&loose);
  loose.beginRun();
  runTo(loose, 3u);
  EXPECT_EQ(flat.port.within, (std::vector<std::uint64_t>{0u, 0u, 0u}));
  flat.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, ARunHeldToTheDisplayFollowsItsPresents) {
  Bench bench(examples::movingImage());
  const FramePace pace(FrameRate{.numerator = 60u, .denominator = 1u});
  const std::uint64_t interval = pace.wholeNanos();
  const std::int64_t half = static_cast<std::int64_t>(interval / 2u);
  const std::int64_t bound = static_cast<std::int64_t>(interval / 400u);
  // What the window reports for each show, by the show's number: the number it
  // reports and how long after the show it reports it.
  struct Report {
    std::uint64_t show;
    std::uint64_t sequence;
    std::int64_t after;
  };
  std::vector<Report> reports{
      {.show = 1u, .sequence = 1u, .after = half},                 // half a frame: nothing moves
      {.show = 2u, .sequence = 2u, .after = half + 400'000},       // 400 µs late: a sixteenth of it
      {.show = 3u, .sequence = 3u, .after = half + 12'000'000},    // 12 ms late: the bound, not more
      {.show = 4u, .sequence = 4u, .after = 100'000},              // 100 µs after: the bound earlier
      {.show = 5u, .sequence = 5u, .after = half - 160'000},       // 160 µs early: a sixteenth of it
      {.show = 6u, .sequence = 7u, .after = half + 4'000'000},     // a show not yet made
      {.show = 7u, .sequence = 7u, .after = -1},                   // dated before its show
      {.show = 26u, .sequence = 6u, .after = half + 4'000'000}};   // twenty shows back
  // A window presenting late for ten shows running.
  for (std::uint64_t show = 30u; show < 40u; ++show) {
    reports.push_back(Report{.show = show, .sequence = show, .after = half + 12'000'000});
  }
  bench.port.onShow = [&] {
    const std::uint64_t show = bench.port.shownAfter.size();
    for (const Report& report : reports) {
      if (report.show != show) continue;
      bench.port.presents.push_back(Present{
          .sequence = report.sequence,
          .nanos = static_cast<std::uint64_t>(static_cast<std::int64_t>(bench.now) + report.after)});
    }
  };
  GameLoop game(bench.machine, bench.port, bench.clock(), heldToADisplay());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 41u);
  ASSERT_EQ(bench.port.sampledAt.size(), 42u);
  EXPECT_TRUE(bench.port.presents.empty()) << "a held run takes a present every frame";
  // A frame's sample point is where its deadline put it; a present moves the
  // deadlines of the frames after the one it was taken in.
  const auto moved = [&](std::uint64_t frame) {
    return static_cast<std::int64_t>(bench.port.sampledAt[frame]) - static_cast<std::int64_t>(kStart + pace.owedAt(frame));
  };
  EXPECT_EQ(moved(1u), 0);
  EXPECT_EQ(moved(2u), 0) << "a present half a frame after its show leaves the schedule";
  EXPECT_EQ(moved(3u), 25'000) << "400 µs late moves the next deadline later by a sixteenth of it";
  EXPECT_EQ(moved(4u), 25'000 + bound) << "12 ms late moves it by the bound alone, a four-hundredth of a frame";
  EXPECT_EQ(moved(5u), 25'000) << "a present early in the frame moves it earlier, by the bound alone";
  EXPECT_EQ(moved(6u), 15'000) << "160 µs early moves it earlier by a sixteenth of it";
  for (std::uint64_t frame = 7u; frame <= 30u; ++frame) {
    EXPECT_EQ(moved(frame), 15'000)
        << "frame " << frame << ": no present, a present ahead of the shows, one dated before its show and one "
        << "twenty shows back move nothing";
  }
  // Ten late presents running move the run ten bounds: a quarter of a percent of
  // its time, whatever the window does.
  for (std::uint64_t frame = 31u; frame <= 40u; ++frame) {
    EXPECT_EQ(moved(frame), 15'000 + static_cast<std::int64_t>(frame - 30u) * bound) << frame;
  }
  EXPECT_EQ(moved(41u), moved(40u));
  bench.machine.setFrameObserver(nullptr);

  // A run not held to its display, one at another speed and an unthrottled one take
  // no present, and a not-held run keeps its plain deadlines.
  const auto untaken = [](const GameSetup& setup, std::vector<std::uint64_t>* sampledAt) {
    Bench other(examples::movingImage());
    other.port.onShow = [&other] {
      other.port.presents.push_back(Present{.sequence = other.port.shownAfter.size(), .nanos = other.now + 12'000'000u});
    };
    GameLoop loop(other.machine, other.port, other.clock(), setup);
    other.machine.setFrameObserver(&loop);
    loop.beginRun();
    runTo(loop, 4u);
    other.machine.setFrameObserver(nullptr);
    if (sampledAt != nullptr) *sampledAt = other.port.sampledAt;
    return other.port.presents.size();
  };
  std::vector<std::uint64_t> plain;
  EXPECT_EQ(untaken(paced(), &plain), 4u);
  const FrameDeadline deadline(Region::Ntsc);
  ASSERT_EQ(plain.size(), 5u);
  for (std::uint64_t frame = 1u; frame <= 4u; ++frame) EXPECT_EQ(plain[frame], kStart + deadline.owedAt(frame)) << frame;
  GameSetup scaled = heldToADisplay();
  scaled.plan.scaled = true;
  EXPECT_EQ(untaken(scaled, nullptr), 4u);
  EXPECT_EQ(untaken(unthrottled(0u), nullptr), 4u);
}

TEST_F(PlayerGameLoop, AThinnedRunShowsNoFasterThanItsInterval) {
  Bench bench(examples::movingImage());
  constexpr std::uint64_t kFrameCost = 1'000'000u;
  bench.port.onSample = [&bench] { bench.now += kFrameCost; };
  GameLoop game(bench.machine, bench.port, bench.clock(), unthrottled(5u * kFrameCost / 2u));
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 10u);
  // Two and a half frames between presents: every third frame is shown.
  EXPECT_EQ(bench.port.shownAfter, (std::vector<std::size_t>{1u, 4u, 7u, 10u}));
  EXPECT_EQ(game.frames(), 10u);
  // No frame waits.
  for (const std::string& call : bench.trace) EXPECT_NE(call.rfind("sleep", 0), 0u) << call;
  EXPECT_EQ(bench.now, kStart + 11u * kFrameCost);
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, AScriptedRunTakesItsPadsFromTheScript) {
  Bench bench(examples::movingImage());
  const disasm::InputScript script = disasm::exampleScript();
  // What the devices hold is no part of a scripted run.
  bench.port.held = padsIn(holding(&Joypad::a), holding(&Joypad::x));
  GameSetup setup = paced();
  setup.script = &script;
  GameLoop game(bench.machine, bench.port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  EXPECT_EQ(bench.machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, 0u));
  bool pressed = false;
  for (std::uint32_t frame = 1; frame <= 12u; ++frame) {
    runTo(game, frame);
    // The report that ends a frame presents the pads of the frame whose blank begins.
    EXPECT_EQ(bench.machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, frame - 1u)) << frame;
    EXPECT_EQ(bench.machine.joypad(JoypadPort::Two), script.padAt(JoypadPort::Two, frame - 1u)) << frame;
    const std::optional<Joypad>& one = bench.machine.joypad(JoypadPort::One);
    pressed = pressed || (one.has_value() && one->start);
  }
  EXPECT_TRUE(pressed) << "the script presses Start within twelve frames";
  // The port is asked at every sample point, for its events, and never for the pads.
  EXPECT_EQ(bench.port.sampled,
            (std::vector<std::uint32_t>{0u, 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u}));
  for (const bool live : bench.port.sampledLive) EXPECT_FALSE(live);
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, TheResetAndThePauseAreTakenBetweenTwoRuns) {
  Bench bench(examples::movingImage());
  const std::uint64_t chunk = consoleClock(Region::Ntsc).masterCyclesPerFrame / 4u;
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  ASSERT_TRUE(game.step());
  const std::uint64_t before = bench.machine.state().master;
  ASSERT_GE(before, chunk);

  // The reset is taken once the step's run has ended, and the machine's count
  // starts again.
  bench.port.resetAsked = true;
  ASSERT_TRUE(game.step());
  EXPECT_GT(bench.port.resetTakenMaster, before + chunk / 2u);
  EXPECT_EQ(bench.machine.state().master, 0u);
  EXPECT_FALSE(bench.port.resetAsked);

  // The pause chord in a run that disassembles nothing, where the host has not
  // asked for it to pause: the game goes on, and says so once.
  std::ostringstream said;
  std::streambuf* const standard = std::cerr.rdbuf(said.rdbuf());
  bench.port.pauseAsked = true;
  const bool first = game.step();
  const std::uint64_t taken = bench.port.pauseTakenMaster;
  const std::uint64_t after = bench.machine.state().master;
  bench.port.pauseAsked = true;
  const bool second = game.step();
  std::cerr.rdbuf(standard);
  EXPECT_TRUE(first);
  EXPECT_TRUE(second);
  EXPECT_EQ(taken, after) << "the chord is taken after the step's run";
  EXPECT_GE(after, chunk);
  EXPECT_EQ(said.str(), "pause: this run disassembles nothing, so there is nothing to wait for; the game goes on\n");
  EXPECT_TRUE(bench.port.statuses.empty());
  EXPECT_FALSE(bench.port.handPause);
  // The port's idle is called once a step.
  EXPECT_EQ(bench.port.idles, 4u);
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, AStopRunsNoCycleAndMovesThePacingPastIt) {
  Bench bench(examples::movingImage());
  const FrameDeadline deadline(Region::Ntsc);
  GameSetup setup = paced();
  setup.pauseAnyGame = true;
  GameLoop game(bench.machine, bench.port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 3u);
  ASSERT_EQ(bench.port.sampledAt.back(), kStart + deadline.owedAt(3u));

  // The chord stops the game; pressed again on the stop's third pass, it resumes it.
  bench.trace.clear();
  bench.port.pauseAsked = true;
  bench.port.onStopped = [&bench](unsigned pass) {
    if (pass == 3u) bench.port.pauseAsked = true;
  };
  ASSERT_TRUE(game.step());
  const std::uint64_t master = bench.machine.state().master;
  EXPECT_EQ(bench.port.statuses, (std::vector<std::string>{"Paused", "Paused", "Paused"}));
  EXPECT_EQ(bench.port.stoppedMaster, (std::vector<std::uint64_t>{master, master, master}));
  EXPECT_EQ(bench.port.pauseTakenMaster, master);
  const std::string wait = "sleep " + std::to_string(kStopPass);
  EXPECT_EQ(bench.trace, (std::vector<std::string>{wait, wait, wait}));
  EXPECT_EQ(bench.port.resumedNanos, std::vector<std::uint64_t>{3u * kStopPass});
  EXPECT_FALSE(bench.port.handPause);
  // One idle a pass and one for the step.
  EXPECT_EQ(bench.port.idles, 4u + 4u * 3u);
  EXPECT_EQ(bench.port.attentions, 0u);

  // Every deadline after the stop is the stop later, and the mean rate carries none of it.
  runTo(game, 6u);
  EXPECT_EQ(bench.port.sampledAt[4], kStart + deadline.owedAt(4u) + 3u * kStopPass);
  EXPECT_EQ(bench.port.sampledAt[6], kStart + deadline.owedAt(6u) + 3u * kStopPass);
  EXPECT_EQ(game.meanMilliFps(), 5u * 1000u * kNanosPerSecond / (deadline.owedAt(6u) - deadline.owedAt(1u)));
  EXPECT_EQ(game.meanMilliFps(), 60098u);

  // A stop the port ends: the game is closing.
  bench.port.handPause = true;
  bench.port.onStopped = [&bench](unsigned pass) {
    if (pass == 5u) bench.port.close = true;
  };
  ASSERT_TRUE(game.step());
  EXPECT_EQ(bench.port.statuses.size(), 5u);
  EXPECT_FALSE(game.step());
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, TheBoundEndsTheRunWithNothingRunPastIt) {
  const ConsoleClock console = consoleClock(Region::Ntsc);
  const std::uint64_t chunk = console.masterCyclesPerFrame / 4u;
  const std::uint64_t second = console.hertzNumerator / console.hertzDenominator;
  {
    Bench bench(examples::movingImage());
    GameSetup setup = unthrottled(0u);
    setup.seconds = 1u;
    GameLoop game(bench.machine, bench.port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    std::uint64_t steps = 0;
    std::uint64_t last = 0;
    while (game.step()) {
      last = bench.machine.state().master;
      ASSERT_LT(++steps, kTooManySteps);
    }
    // The step that reached the bound was the last, and it began short of it.
    EXPECT_GE(last, second);
    EXPECT_LT(last, second + 2u * chunk);
    EXPECT_EQ(bench.machine.state().master, last);
    EXPECT_FALSE(game.step());
    EXPECT_EQ(bench.machine.state().master, last);
    EXPECT_EQ(game.frames(), 60u);
    bench.machine.setFrameObserver(nullptr);
  }
  {
    // A reset starts the machine's count again and not the run's.
    Bench bench(examples::movingImage());
    GameSetup setup = unthrottled(0u);
    setup.seconds = 1u;
    GameLoop game(bench.machine, bench.port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    std::uint64_t steps = 0;
    while (game.step()) {
      if (++steps == 100u) bench.port.resetAsked = true;
      ASSERT_LT(steps, kTooManySteps);
    }
    const std::uint64_t total = bench.port.resetTakenMaster + bench.machine.state().master;
    EXPECT_GT(bench.port.resetTakenMaster, 0u);
    EXPECT_GE(total, second);
    EXPECT_LT(total, second + 2u * chunk);
    bench.machine.setFrameObserver(nullptr);
  }
  {
    // No bound: the port alone ends the run.
    Bench bench(examples::movingImage());
    GameLoop game(bench.machine, bench.port, bench.clock(), unthrottled(0u));
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    for (unsigned step = 0; step < 400u; ++step) ASSERT_TRUE(game.step());
    EXPECT_GT(bench.machine.state().master, second);
    const std::uint64_t stood = bench.machine.state().master;
    bench.port.close = true;
    EXPECT_FALSE(game.step());
    EXPECT_EQ(bench.machine.state().master, stood);
    bench.machine.setFrameObserver(nullptr);
  }
}

// A save is taken once the step's run has ended, and answers the machine's state
// as bytes as the step leaves it; nothing else of the run moves.
TEST_F(PlayerGameLoop, ASaveIsTakenBetweenTwoRunsAndAnswersTheMachinesState) {
  const std::uint64_t chunk = consoleClock(Region::Ntsc).masterCyclesPerFrame / 4u;
  Bench bench(examples::movingImage());
  Bench plain(examples::movingImage());
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  GameLoop control(plain.machine, plain.port, plain.clock(), paced());
  bench.machine.setFrameObserver(&game);
  plain.machine.setFrameObserver(&control);
  game.beginRun();
  control.beginRun();
  for (unsigned step = 0; step < 20u; ++step) {
    ASSERT_TRUE(game.step());
    ASSERT_TRUE(control.step());
  }
  const std::uint64_t before = bench.machine.state().master;
  bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Save, .slot = 4, .state = nullptr});
  ASSERT_TRUE(game.step());
  ASSERT_TRUE(control.step());
  ASSERT_EQ(bench.port.stateOutcomes.size(), 1u);
  const StateOutcome& saved = bench.port.stateOutcomes.front();
  EXPECT_EQ(saved.action, StateAction::Save);
  EXPECT_EQ(saved.slot, 4u);
  EXPECT_TRUE(saved.done);
  EXPECT_EQ(saved.bytes, bench.machine.state().asBytes()) << "the state as the step left it";
  ASSERT_EQ(bench.port.stateTakenMaster.size(), 1u);
  EXPECT_GT(bench.port.stateTakenMaster.front(), before + chunk / 2u) << "taken after the step's run";
  EXPECT_TRUE(bench.port.stateAsked.empty());
  for (unsigned step = 0; step < 20u; ++step) {
    ASSERT_TRUE(game.step());
    ASSERT_TRUE(control.step());
  }
  EXPECT_EQ(game.frames(), control.frames());
  EXPECT_EQ(bench.now, plain.now) << "the deadlines are where they were";
  EXPECT_TRUE(bench.machine.state() == plain.machine.state());

  // Two asked at once are taken one a step.
  bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Save, .slot = 5, .state = nullptr});
  bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Save, .slot = 6, .state = nullptr});
  ASSERT_TRUE(game.step());
  ASSERT_EQ(bench.port.stateOutcomes.size(), 2u);
  EXPECT_EQ(bench.port.stateOutcomes.back().slot, 5u);
  EXPECT_EQ(bench.port.stateAsked.size(), 1u);
  ASSERT_TRUE(game.step());
  ASSERT_EQ(bench.port.stateOutcomes.size(), 3u);
  EXPECT_EQ(bench.port.stateOutcomes.back().slot, 6u);
  EXPECT_NE(bench.port.stateOutcomes[1].bytes, bench.port.stateOutcomes[2].bytes) << "each its own step's state";
  bench.machine.setFrameObserver(nullptr);
  plain.machine.setFrameObserver(nullptr);
}

// A load is taken once the step's run has ended, and the machine is the state
// handed in, as a machine restored to it directly is; the devices present the
// ports again at the next sample point.
TEST_F(PlayerGameLoop, ALoadRestoresBetweenTwoRunsAndThePortsArePresentedAgain) {
  Bench bench(examples::movingImage());
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 4u);
  const SnesState kept = bench.machine.state();
  runTo(game, 9u);
  const std::uint64_t frames = game.frames();
  bench.port.stateAsked.push_back(
      StateRequest{.action = StateAction::Load, .slot = 2, .state = std::make_shared<const SnesState>(kept)});
  ASSERT_TRUE(game.step());
  ASSERT_EQ(bench.port.stateOutcomes.size(), 1u);
  EXPECT_EQ(bench.port.stateOutcomes.front().action, StateAction::Load);
  EXPECT_EQ(bench.port.stateOutcomes.front().slot, 2u);
  EXPECT_TRUE(bench.port.stateOutcomes.front().done);
  EXPECT_TRUE(bench.port.stateOutcomes.front().why.empty());
  EXPECT_TRUE(bench.machine.state() == kept);

  Snes direct(Bench::configOf(bench.rom, false, false));
  ASSERT_TRUE(direct.restore(kept));
  EXPECT_TRUE(bench.machine.state() == direct.state());

  // The state held nothing in port 1; the devices hold B there, and from the next
  // sample point the machine has it.
  EXPECT_NE(kept.portKind[0], PortKind::Pad);
  bench.port.held = PortsHeld{.one = portHolding(holding(&Joypad::b)), .two = {}};
  runTo(game, frames + 1u);
  EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(holding(&Joypad::b)));
  bench.machine.setFrameObserver(nullptr);
}

// `--seconds` counts the cycles run in this run: a load of an earlier state and
// one of a later state move the machine's count back and on, and the run's count
// with neither.
TEST_F(PlayerGameLoop, TheBoundCountsOnAcrossALoad) {
  const ConsoleClock console = consoleClock(Region::Ntsc);
  const std::uint64_t chunk = console.masterCyclesPerFrame / 4u;
  const std::uint64_t second = console.hertzNumerator / console.hertzDenominator;
  Bench ahead(examples::movingImage());
  static_cast<void>(ahead.machine.run(3u * second));
  const auto later = std::make_shared<const SnesState>(ahead.machine.state());

  Bench bench(examples::movingImage());
  GameSetup setup = unthrottled(0u);
  setup.seconds = 1u;
  GameLoop game(bench.machine, bench.port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  std::shared_ptr<const SnesState> earlier;
  std::uint64_t steps = 0;
  while (game.step()) {
    ++steps;
    if (steps == 50u) earlier = std::make_shared<const SnesState>(bench.machine.state());
    if (steps == 120u) {
      bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Load, .slot = 1, .state = earlier});
    }
    if (steps == 160u) {
      bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Load, .slot = 2, .state = later});
    }
    ASSERT_LT(steps, kTooManySteps);
  }
  ASSERT_EQ(bench.port.stateOutcomes.size(), 2u);
  EXPECT_TRUE(bench.port.stateOutcomes[0].done);
  EXPECT_TRUE(bench.port.stateOutcomes[1].done);
  ASSERT_EQ(bench.port.stateTakenMaster.size(), 2u);
  EXPECT_GT(later->master, bench.port.stateTakenMaster[1]) << "the second load moves the count on";
  // What the machine ran: where it stands, and what each load moved it off.
  const std::int64_t run = static_cast<std::int64_t>(bench.machine.state().master) +
                           static_cast<std::int64_t>(bench.port.stateTakenMaster[0]) -
                           static_cast<std::int64_t>(earlier->master) +
                           static_cast<std::int64_t>(bench.port.stateTakenMaster[1]) -
                           static_cast<std::int64_t>(later->master);
  EXPECT_GE(run, static_cast<std::int64_t>(second));
  EXPECT_LT(run, static_cast<std::int64_t>(second + 2u * chunk));
  bench.machine.setFrameObserver(nullptr);
}

// A state `Snes::restore` refuses — a save of another size than the cartridge's —
// leaves the machine as it was and says why.
TEST_F(PlayerGameLoop, ALoadTheMachineRefusesSaysWhyAndLeavesTheMachineAlone) {
  Bench bench(examples::movingImage());
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  ASSERT_TRUE(game.step());
  auto other = std::make_shared<SnesState>(bench.machine.state());
  other->sram.resize(other->sram.size() + 2048u);
  bench.port.stateAsked.push_back(StateRequest{.action = StateAction::Load, .slot = 7, .state = other});
  ASSERT_TRUE(game.step());
  const SnesState after = bench.machine.state();
  ASSERT_EQ(bench.port.stateOutcomes.size(), 1u);
  EXPECT_FALSE(bench.port.stateOutcomes.front().done);
  EXPECT_EQ(bench.port.stateOutcomes.front().slot, 7u);
  EXPECT_EQ(bench.port.stateOutcomes.front().why, "the state's save is another size than this cartridge's");
  EXPECT_FALSE(after == *other);
  EXPECT_EQ(after.sram.size(), other->sram.size() - 2048u);
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, ASpeedIsTakenAtAFramesEndAndCountedFromThere) {
  Bench bench(examples::movingImage());
  const FrameDeadline deadline(Region::Ntsc);
  const FrameRate half = scaledRate(consoleRate(), 50u);
  GameLoop game(bench.machine, bench.port, bench.clock(), paced());
  std::vector<Speed> told;
  std::vector<FrameRate> pacedAtTelling;
  game.setSpeedListener([&](const Speed& speed) {
    told.push_back(speed);
    pacedAtTelling.push_back(game.pacing().rate);
  });
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 2u);
  EXPECT_EQ(game.pacing().rate.numerator, consoleRate().numerator);

  // Asked of the port between two frames, the speed is taken at the next one's
  // end: after its picture, before its pads, and the frame it is taken in waits
  // for nothing.
  bench.port.plan = SpeedPlan{.pacing = Pacing{.rate = half, .locked = false},
                              .paced = half,
                              .showEvery = 0u,
                              .unthrottled = false,
                              .scaled = true};
  bench.port.speedAsked = Speed{.percent = 50u, .unlimited = false};
  bench.trace.clear();
  const std::uint64_t standing = bench.now;
  const std::uint64_t asked = bench.machine.state().master;
  EXPECT_TRUE(bench.port.speeds.empty());
  runTo(game, 3u);
  // The port is asked before the step's run, so a speed asked between two steps
  // is the run's from the first cycle after it.
  EXPECT_EQ(bench.port.speedTakenMaster, asked);
  EXPECT_FALSE(bench.port.speedAsked.has_value());
  EXPECT_EQ(bench.trace, (std::vector<std::string>{"show", "takeSpeed 50", "pads 2"}));
  EXPECT_EQ(bench.now, standing);
  ASSERT_EQ(told.size(), 1u);
  EXPECT_EQ(told[0], (Speed{.percent = 50u, .unlimited = false}));
  EXPECT_EQ(pacedAtTelling[0].numerator, half.numerator);
  EXPECT_EQ(pacedAtTelling[0].denominator, half.denominator);
  EXPECT_EQ(game.pacing().rate.denominator, half.denominator);
  EXPECT_FALSE(game.pacing().locked);

  // The frames after it are owed from that moment at the speed's rate.
  const FramePace pace(half);
  runTo(game, 5u);
  EXPECT_EQ(bench.port.sampledAt[4], standing + pace.owedAt(1u));
  EXPECT_EQ(bench.port.sampledAt[5], standing + pace.owedAt(2u));
  EXPECT_EQ(pace.owedAt(1u), 2u * deadline.owedAt(1u));
  // It is taken once.
  EXPECT_EQ(bench.port.speeds.size(), 1u);
  EXPECT_EQ(told.size(), 1u);

  // An unlimited speed: no frame waits from there on.
  bench.port.plan = SpeedPlan{.pacing = Pacing{.rate = consoleRate(), .locked = false},
                              .paced = std::nullopt,
                              .showEvery = 0u,
                              .unthrottled = true,
                              .scaled = false};
  bench.port.speedAsked = Speed{.percent = 100u, .unlimited = true};
  runTo(game, 6u);
  bench.trace.clear();
  runTo(game, 8u);
  EXPECT_EQ(bench.trace, (std::vector<std::string>{"show", "pads 6", "show", "pads 7"}));
  EXPECT_EQ(told.back(), (Speed{.percent = 100u, .unlimited = true}));
  bench.machine.setFrameObserver(nullptr);
}

TEST_F(PlayerGameLoop, TheRecordingKeepsEveryFrameAndTheSoundEveryChunk) {
  const disasm::InputScript script = disasm::exampleScript();
  unsigned image = 0;
  for (const std::vector<std::uint8_t>& rom : {examples::movingImage(), examples::drawingImage()}) {
    const std::string what = "image " + std::to_string(image);
    const std::filesystem::path kept = root_ / ("kept-" + std::to_string(image));
    const std::filesystem::path plain = root_ / ("plain-" + std::to_string(image));
    ++image;
    std::filesystem::create_directories(kept);
    std::filesystem::create_directories(plain);

    // The loop's run, shown a frame in ten.
    Bench bench(rom);
    constexpr std::uint64_t kFrameCost = 1'000'000u;
    bench.port.onSample = [&bench] { bench.now += kFrameCost; };
    GameSetup setup = unthrottled(19u * kFrameCost / 2u);
    setup.script = &script;
    setup.seconds = 1u;
    std::vector<StereoFrame> handedOn;
    setup.sound = [&handedOn](const std::vector<StereoFrame>& frames) {
      handedOn.insert(handedOn.end(), frames.begin(), frames.end());
    };
    GameLoop game(bench.machine, bench.port, bench.clock(), setup);
    game.record(kept, "run", kept / "run.snaginput");
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    std::uint64_t steps = 0;
    while (game.step()) ASSERT_LT(++steps, kTooManySteps) << what;
    bench.machine.setFrameObserver(nullptr);
    game.finish();

    // The same image run plainly under the same script.
    Bench other(rom);
    PlainRun reference(other.machine, script, plain / "run.avi");
    reference.run(1u);

    EXPECT_EQ(game.frames(), reference.frames) << what;
    EXPECT_EQ(game.frames(), 60u) << what;
    EXPECT_EQ(bench.port.shownAfter.size(), 6u) << what << ": a frame in ten is shown";
    const std::string recorded = bytesOf(kept / "run.avi");
    EXPECT_FALSE(recorded.empty()) << what;
    EXPECT_TRUE(recorded == bytesOf(plain / "run.avi")) << what << ": the recording differs";
    EXPECT_FALSE(reference.sound.empty()) << what;
    EXPECT_TRUE(game.sound() == reference.sound) << what << ": the sound kept differs";
    EXPECT_TRUE(handedOn == reference.sound) << what << ": the sound handed on differs";
    EXPECT_EQ(bytesOf(kept / "run.snaginput"), disasm::writeInputScript(reference.recorder.script())) << what;
    EXPECT_TRUE(bench.machine.state().asBytes() == other.machine.state().asBytes()) << what << ": the machines differ";

    // The table: its head, then a row a frame, each beginning with the frame's number.
    const std::vector<std::string> rows = linesOf(textOf(kept / "run.csv"));
    ASSERT_EQ(rows.size(), 61u) << what;
    EXPECT_EQ(rows[0], "frame,wall_ns,emulated_ns,master,dots,milli_fps,mean_milli_fps,gpu_ns") << what;
    EXPECT_EQ(rows[1].rfind("1,", 0), 0u) << what << ": " << rows[1];
    EXPECT_EQ(rows[60].rfind("60,", 0), 0u) << what << ": " << rows[60];
    EXPECT_EQ(rows[60].substr(rows[60].size() - 2u), ",0") << what << ": no device, no device time";
  }

  // A run the devices drive writes what they held as its script.
  Bench bench(examples::movingImage());
  bench.port.onSample = [&bench] {
    const std::size_t asked = bench.port.sampled.size();
    bench.port.held.one = portHolding(asked >= 4u && asked < 7u ? holding(&Joypad::b) : Joypad{});
  };
  GameLoop game(bench.machine, bench.port, bench.clock(), unthrottled(0u));
  const std::filesystem::path live = root_ / "live";
  std::filesystem::create_directories(live);
  game.record(live, "run", live / "run.snaginput");
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  runTo(game, 10u);
  bench.machine.setFrameObserver(nullptr);
  game.finish();
  std::string error;
  const std::optional<disasm::InputScript> written = disasm::parseInputScript(bytesOf(live / "run.snaginput"), error);
  ASSERT_TRUE(written.has_value()) << error;
  // The fourth, fifth and sixth pads calls sample frames 2, 3 and 4: the first is
  // frame zero's before the machine steps, and the second frame zero's again.
  for (std::uint32_t frame = 0; frame < 10u; ++frame) {
    const bool down = frame >= 2u && frame < 5u;
    const std::optional<Joypad> pad = written->padAt(JoypadPort::One, frame);
    ASSERT_TRUE(pad.has_value()) << frame;
    EXPECT_EQ(pad->b, down) << frame;
    EXPECT_FALSE(written->padAt(JoypadPort::Two, frame).has_value()) << frame;
  }
}

TEST_F(PlayerGameLoop, ADevicesFrameIsShapedEveryFrameAndShownAndRecordedFromItsTexture) {
  Bench bench(examples::movingImage());
  FakeDevice device;
  constexpr std::uint64_t kFrameCost = 1'000'000u;
  bench.port.onSample = [&bench] { bench.now += kFrameCost; };
  GameSetup setup = unthrottled(5u * kFrameCost / 2u);
  setup.device = &device;
  GameLoop game(bench.machine, bench.port, bench.clock(), setup);
  game.record(root_, "run", root_ / "run.snaginput");
  bench.machine.setPpuTimelineObserver(&game);
  game.beginRun();
  bench.trace.clear();
  runTo(game, 5u);
  bench.machine.setPpuTimelineObserver(nullptr);
  game.finish();

  // The window is told the shape every frame; the texture is shown where the
  // interval allows, and never through `show`.
  EXPECT_EQ(bench.trace, (std::vector<std::string>{
                             "shape 256x224", "showDevice 256x224", "pads 0",
                             "shape 256x224", "pads 1",
                             "shape 256x224", "pads 2",
                             "shape 256x224", "showDevice 256x224", "pads 3",
                             "shape 256x224", "pads 4",
                         }));
  // Every frame is read back for the recording, shown or not, and the table
  // carries the device's time.
  EXPECT_EQ(device.reads, 5u);
  EXPECT_EQ(device.redraws, 0u);
  EXPECT_FALSE(bytesOf(root_ / "run.avi").empty());
  const std::vector<std::string> rows = linesOf(textOf(root_ / "run.csv"));
  ASSERT_EQ(rows.size(), 6u);
  for (std::size_t row = 1; row < rows.size(); ++row) {
    ASSERT_GE(rows[row].size(), 4u);
    EXPECT_EQ(rows[row].substr(rows[row].size() - 4u), ",777") << rows[row];
  }

  // A run that keeps nothing reads nothing back.
  Bench quiet(examples::movingImage());
  FakeDevice unread;
  GameSetup plain = unthrottled(0u);
  plain.device = &unread;
  GameLoop watched(quiet.machine, quiet.port, quiet.clock(), plain);
  quiet.machine.setPpuTimelineObserver(&watched);
  watched.beginRun();
  runTo(watched, 3u);
  quiet.machine.setPpuTimelineObserver(nullptr);
  EXPECT_EQ(unread.reads, 0u);
  EXPECT_EQ(quiet.port.shownAfter.size(), 3u);
}

TEST_F(PlayerGameLoop, ADisassemblysStopIsPlayedOutAndThePanelsActionsReachIt) {
  Bench bench(examples::movingImage());
  const disasm::InputScript script = disasm::exampleScript();
  std::vector<std::string> said;
  std::mutex saying;
  const auto keep = [&said, &saying](const std::string& line) {
    std::lock_guard lock(saying);
    said.push_back(line);
  };
  LiveOptions options;
  options.threads = 2;
  options.treeIntervalNanos = ~std::uint64_t{0} / 2u;
  {
    LiveDisassembly live(bench.machine, bench.rom, root_ / "tree", options,
                         LiveHooks{.say = keep, .always = keep, .run = {}, .step = {}});
    GameSetup setup = unthrottled(0u);
    setup.script = &script;
    setup.live = &live;
    // The stop's wait is counted, and a millisecond of it is spent, since the
    // disassembly's own threads are at work.
    GameClock clock = bench.clock();
    clock.sleep = [&bench](std::uint64_t nanos) {
      bench.now += nanos;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
    GameLoop game(bench.machine, bench.port, clock, setup);
    bench.machine.setFrameObserver(&game);
    live.start();
    game.beginRun();
    // The session's opening, where there is one, is a stop played out like any other.
    runTo(game, 4u);
    const std::size_t opening = bench.port.statuses.size();
    const std::size_t openingEnds = bench.port.resumedNanos.size();

    // The chord stops it by hand; the panel changes the pause settings on the
    // second pass and the ceilings on the third; the host's toggle resumes it on
    // the fifth.
    const PauseSettings wanted{.resumePercent = 30u, .hold = true};
    bench.port.pauseAsked = true;
    bench.port.onStopped = [&bench, opening, wanted](unsigned pass) {
      if (pass == opening + 2u) {
        bench.port.panel = PanelActions{.toggle = false, .pause = wanted, .limits = std::nullopt};
      } else if (pass == opening + 3u) {
        bench.port.panel = PanelActions{
            .toggle = false,
            .pause = std::nullopt,
            .limits = PanelLimits{.memoryBytes = 700'000'000u, .diskBytes = 9'000'000'000u, .snapshotBytes = 8'000'000'000u}};
      } else if (pass == opening + 5u) {
        bench.port.toggleAsked = true;
      }
    };
    const std::uint64_t began = bench.now;
    ASSERT_TRUE(game.step());
    const std::uint64_t master = bench.machine.state().master;
    ASSERT_EQ(bench.port.statuses.size(), opening + 5u);
    EXPECT_EQ(bench.port.statuses[opening].rfind("paused, ", 0), 0u) << bench.port.statuses[opening];
    for (std::size_t pass = opening; pass < bench.port.stoppedMaster.size(); ++pass) {
      EXPECT_EQ(bench.port.stoppedMaster[pass], master) << pass;
    }
    EXPECT_EQ(live.pauseSettings(), wanted);
    const LiveStatus status = live.status();
    EXPECT_EQ(status.buffer.memoryBytes, 700'000'000u);
    EXPECT_EQ(status.buffer.diskBytes, 9'000'000'000u);
    EXPECT_EQ(status.buffer.snapshotBytes, 8'000'000'000u);
    EXPECT_EQ(status.stopped, Stopped::No);
    ASSERT_EQ(bench.port.resumedNanos.size(), openingEnds + 1u);
    EXPECT_EQ(bench.port.resumedNanos.back(), 5u * kStopPass);
    EXPECT_EQ(bench.now, began + 5u * kStopPass);
    EXPECT_EQ(bench.port.attentions, 0u) << "a stop by hand draws no eye";
    EXPECT_FALSE(bench.port.toggleAsked);

    // The panel's resume button is the toggle: it stops a running game by hand.
    game.apply(PanelActions{.toggle = true, .pause = std::nullopt, .limits = std::nullopt});
    bench.port.onStopped = [&bench](unsigned) { bench.port.panel = PanelActions{.toggle = true, .pause = std::nullopt, .limits = std::nullopt}; };
    const std::size_t passes = bench.port.statuses.size();
    ASSERT_TRUE(game.step());
    EXPECT_EQ(bench.port.statuses.size(), passes + 1u) << "stopped by the button, resumed by it on the first pass";
    EXPECT_EQ(live.status().stopped, Stopped::No);

    // The game plays on, its pads the script's.
    bench.port.onStopped = {};
    runTo(game, 8u);
    EXPECT_EQ(bench.machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, 7u));
    bench.machine.setFrameObserver(nullptr);
    live.beginClose();
    while (!live.closed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::string error;
    EXPECT_TRUE(live.closingTree(error).has_value()) << error;
  }
}

}  // namespace snaggletooth::player
