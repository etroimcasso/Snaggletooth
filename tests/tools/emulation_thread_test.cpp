// A game stepped on a thread of its own, with the case as its window: the port
// that posts between the two sides, and the thread. The run records what a run
// on the calling thread records; the newest picture is the one the window
// takes; a show waits for its present and stops waiting once none comes; the
// pads are read at each sample point on the game's thread, and nothing is
// waited for; the window's requests reach the run in the order made, saves and
// loads among them, and what became of each crosses back; a stop is
// published and the panel's actions reach it; stopping ends the thread from a
// run, a stop and a wait; many posts wake the window once; and the bound ends
// the thread.

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "../rom/run_test_support.h"
#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "player/display.h"
#include "player/emulation_thread.h"
#include "player/frame_port.h"
#include "player/game_loop.h"
#include "player/live_disasm.h"
#include "player/pads.h"
#include "rom/input_script.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {
namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr std::uint64_t kStart = 5'000'000'000u;   // what the counted clock reads as a case begins
constexpr std::uint64_t kStopPass = 20'000'000u;   // the wait between two passes of a stop
constexpr std::uint64_t kLongWait = 60'000'000'000u;  // a wait no case sits out
constexpr auto kPatience = std::chrono::seconds(60);  // how long a case waits for the other thread

[[nodiscard]] FrameRate consoleRate() { return consoleFrameRate(consoleClock(Region::Ntsc)); }

// A run held to the console's own rate, every frame shown.
[[nodiscard]] GameSetup paced() {
  GameSetup setup;
  setup.plan.pacing = Pacing{.rate = consoleRate(), .locked = false};
  return setup;
}

// A run no frame of which waits for its deadline, every frame shown.
[[nodiscard]] GameSetup unthrottled() {
  GameSetup setup = paced();
  setup.plan.unthrottled = true;
  return setup;
}

// What a window opens with where it holds the run to a 60 Hz display.
[[nodiscard]] SpeedPlan heldToTheDisplay() {
  const FrameRate panel{.numerator = 60u, .denominator = 1u};
  SpeedPlan plan;
  plan.pacing = Pacing{.rate = panel, .locked = true};
  plan.paced = panel;
  return plan;
}

// And where it does not.
[[nodiscard]] SpeedPlan notHeld() {
  SpeedPlan plan;
  plan.pacing = Pacing{.rate = consoleRate(), .locked = false};
  return plan;
}

// A port's setup over `plan` with nothing to wake and the waits a session gives.
[[nodiscard]] PostedSetup quiet(const SpeedPlan& plan) {
  PostedSetup setup;
  setup.plan = plan;
  return setup;
}

// A pad with one button down.
[[nodiscard]] Joypad holding(bool Joypad::*button) {
  Joypad pad;
  pad.*button = true;
  return pad;
}

// A picture of one byte value.
struct Flat {
  Flat(unsigned across, unsigned down, std::uint8_t value)
      : width(across), height(down), bytes(static_cast<std::size_t>(across) * down * 4u, value) {}
  [[nodiscard]] Shown shown() const { return Shown{.pixels = bytes.data(), .width = width, .height = height}; }
  unsigned width;
  unsigned height;
  std::vector<std::uint8_t> bytes;
};

// Waits for `holds`, looking each millisecond; false where it never did.
template <typename Predicate>
[[nodiscard]] bool eventually(Predicate&& holds) {
  const steady_clock::time_point until = steady_clock::now() + kPatience;
  while (!holds()) {
    if (steady_clock::now() > until) return false;
    std::this_thread::sleep_for(milliseconds(1));
  }
  return true;
}

[[nodiscard]] std::string bytesOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// A machine over an example and the clock its game counts: the clock moves only
// when the game waits, and a stop's pass spends a millisecond of real time so
// the other thread runs.
struct Bench {
  explicit Bench(std::vector<std::uint8_t> image, bool machineThreads = false)
      : rom(std::move(image)), machine(configOf(rom, machineThreads)) {}

  [[nodiscard]] static SnesConfig configOf(const std::vector<std::uint8_t>& image, bool machineThreads) {
    SnesConfig config;
    config.rom = image;
    config.apuThread = machineThreads;
    config.ppuThread = machineThreads;
    return config;
  }

  [[nodiscard]] GameClock clock() {
    return GameClock{.now = [this] { return now; },
                     .sleep = [this](std::uint64_t nanos) {
                       now += nanos;
                       if (nanos == kStopPass) std::this_thread::sleep_for(milliseconds(1));
                     }};
  }

  std::vector<std::uint8_t> rom;
  Snes machine;
  std::uint64_t now = kStart;
};

// The port of a run stepped on the calling thread: it asks for nothing and keeps
// the last picture shown.
struct Still final : FramePort {
  void show(const Shown& picture) override {
    ++shows;
    width = picture.width;
    height = picture.height;
    last.assign(picture.pixels, picture.pixels + static_cast<std::size_t>(picture.width) * picture.height * 4u);
  }
  void shape(unsigned, unsigned) override {}
  void showDevice(unsigned, unsigned) override {}
  [[nodiscard]] SpeedPlan takeSpeed(const Speed&) override { return SpeedPlan{}; }
  [[nodiscard]] PortsHeld pads(std::uint32_t, bool) override { return PortsHeld{}; }
  void rate(const std::string&, std::uint64_t) override {}
  [[nodiscard]] bool closing() override { return false; }
  [[nodiscard]] bool takePause() override { return false; }
  [[nodiscard]] bool takeToggle() override { return false; }
  [[nodiscard]] bool handPaused() override { return false; }
  void setHandPaused(bool) override {}
  [[nodiscard]] bool takeReset() override { return false; }
  [[nodiscard]] std::optional<Speed> takeSpeedAsked() override { return std::nullopt; }
  [[nodiscard]] std::optional<PanelActions> takePanel() override { return std::nullopt; }
  // The saves and loads a case asks before a step, taken one a step.
  [[nodiscard]] std::optional<StateRequest> takeStateRequest() override {
    if (stateAsked.empty()) return std::nullopt;
    StateRequest request = stateAsked.front();
    stateAsked.pop_front();
    return request;
  }
  void stateDone(StateOutcome outcome) override { stateOutcomes.push_back(std::move(outcome)); }
  void idle() override {}
  void attention() override {}
  void stopped(const std::string&) override {}
  void resumed(std::uint64_t) override {}

  std::uint64_t shows = 0;
  unsigned width = 0;
  unsigned height = 0;
  std::vector<std::uint8_t> last;
  std::deque<StateRequest> stateAsked;
  std::vector<StateOutcome> stateOutcomes;
};

// A thread a case starts, joined when the case leaves, whichever way it leaves:
// `release` lets the thread run to its end where the case has not joined it.
struct Joined {
  ~Joined() {
    if (!thread.joinable()) return;
    release();
    thread.join();
  }
  std::function<void()> release;
  std::thread thread;
};

// A directory of this case's own, empty at the start of it.
class PlayerEmulationThread : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = std::filesystem::temp_directory_path() /
            ("snaggletooth-emulation-thread-" + std::string(which == nullptr ? "case" : which->name()));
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

TEST_F(PlayerEmulationThread, TheThreadedRunRecordsWhatTheInlineRunRecords) {
  const disasm::InputScript script = disasm::exampleScript();
  unsigned which = 0;
  for (const std::vector<std::uint8_t>& rom : {examples::movingImage(), examples::drawingImage()}) {
    for (const bool machineThreads : {false, true}) {
      const std::string what = "image " + std::to_string(which / 2u) + (machineThreads ? ", the machine's threads on" : "");
      const std::filesystem::path inlineAt = root_ / ("inline-" + std::to_string(which));
      const std::filesystem::path threadedAt = root_ / ("threaded-" + std::to_string(which));
      ++which;
      std::filesystem::create_directories(inlineAt);
      std::filesystem::create_directories(threadedAt);
      GameSetup setup = unthrottled();
      setup.script = &script;
      setup.seconds = 1u;

      // The run stepped on this thread.
      Bench here(rom, machineThreads);
      Still still;
      GameLoop plain(here.machine, still, here.clock(), setup);
      plain.record(inlineAt, "run", inlineAt / "run.snaginput");
      here.machine.setFrameObserver(&plain);
      plain.beginRun();
      while (plain.step()) {
      }
      here.machine.setFrameObserver(nullptr);
      plain.finish();

      // The same run stepped on a thread of its own, this thread its window.
      Bench there(rom, machineThreads);
      PostedPort port(PostedSetup{.plan = setup.plan, .wake = {}, .readPads = {}, .showWaitNanos = kLongWait});
      GameLoop game(there.machine, port, there.clock(), setup);
      game.record(threadedAt, "run", threadedAt / "run.snaginput");
      there.machine.setFrameObserver(&game);
      game.beginRun();
      EXPECT_FALSE(port.ended()) << what;
      EmulationThread thread(game, port);
      thread.start();
      PostedPicture picture;
      std::uint64_t taken = 0;
      std::uint64_t lastSequence = 0;
      bool inOrder = true;
      const auto takeOne = [&] {
        if (!port.takePicture(picture)) return;
        inOrder = inOrder && picture.sequence > lastSequence;
        lastSequence = picture.sequence;
        ++taken;
        port.presented(picture.sequence, 0u);
      };
      ASSERT_TRUE(eventually([&] {
        port.beginPass();
        takeOne();
        return port.ended();
      })) << what;
      thread.join();
      takeOne();
      there.machine.setFrameObserver(nullptr);
      game.finish();

      EXPECT_EQ(game.frames(), plain.frames()) << what;
      EXPECT_EQ(game.frames(), 60u) << what;
      const std::string recorded = bytesOf(threadedAt / "run.avi");
      EXPECT_FALSE(recorded.empty()) << what;
      EXPECT_TRUE(recorded == bytesOf(inlineAt / "run.avi")) << what << ": the recording differs";
      EXPECT_FALSE(game.sound().empty()) << what;
      EXPECT_TRUE(game.sound() == plain.sound()) << what << ": the sound differs";
      const std::string written = bytesOf(threadedAt / "run.snaginput");
      EXPECT_FALSE(written.empty()) << what;
      EXPECT_EQ(written, bytesOf(inlineAt / "run.snaginput")) << what;
      EXPECT_TRUE(there.machine.state().asBytes() == here.machine.state().asBytes()) << what << ": the machines differ";

      // The window took pictures in the order shown, and the last it holds is the
      // run's last frame, which is the last the other run showed.
      EXPECT_GE(taken, 1u) << what;
      EXPECT_LE(taken, 60u) << what;
      EXPECT_TRUE(inOrder) << what;
      EXPECT_EQ(lastSequence, 60u) << what;
      EXPECT_EQ(still.shows, 60u) << what;
      EXPECT_EQ(picture.width, still.width) << what;
      EXPECT_EQ(picture.height, still.height) << what;
      EXPECT_EQ(picture.width, 256u) << what;
      EXPECT_EQ(picture.height, 224u) << what;
      EXPECT_TRUE(picture.pixels == still.last) << what << ": the last picture differs";
      EXPECT_EQ(port.showsUnpresented(), 0u) << what;
    }
  }
}

TEST_F(PlayerEmulationThread, TheNewestPictureIsTheOneTaken) {
  PostedPort port(quiet(notHeld()));
  PostedPicture mine;
  // Nothing shown, nothing to take.
  mine.width = 7u;
  EXPECT_FALSE(port.takePicture(mine));
  EXPECT_EQ(mine.width, 7u);
  EXPECT_FALSE(port.takeDevice().has_value());
  EXPECT_FALSE(port.takeShape().has_value());

  // Two shown before the window looks: the second is the one taken.
  const Flat first(256u, 224u, 0x11u);
  const Flat second(256u, 224u, 0x22u);
  port.show(first.shown());
  port.show(second.shown());
  ASSERT_TRUE(port.takePicture(mine));
  EXPECT_EQ(mine.sequence, 2u);
  EXPECT_EQ(mine.width, 256u);
  EXPECT_EQ(mine.height, 224u);
  EXPECT_TRUE(mine.pixels == second.bytes);
  // It is taken once, and the window's picture is left as it was.
  EXPECT_FALSE(port.takePicture(mine));
  EXPECT_EQ(mine.sequence, 2u);
  EXPECT_TRUE(mine.pixels == second.bytes);

  // A picture of another shape, through the buffers the two sides hand back and
  // forth.
  const Flat wide(512u, 448u, 0x33u);
  port.show(wide.shown());
  ASSERT_TRUE(port.takePicture(mine));
  EXPECT_EQ(mine.sequence, 3u);
  EXPECT_EQ(mine.width, 512u);
  EXPECT_EQ(mine.height, 448u);
  EXPECT_TRUE(mine.pixels == wide.bytes);
  port.show(first.shown());
  port.show(second.shown());
  port.show(first.shown());
  ASSERT_TRUE(port.takePicture(mine));
  EXPECT_EQ(mine.sequence, 6u);
  EXPECT_TRUE(mine.pixels == first.bytes);

  // A device's frame crosses as its shape and its place among the shows.
  port.showDevice(256u, 224u);
  port.showDevice(512u, 448u);
  const std::optional<PostedDevice> device = port.takeDevice();
  ASSERT_TRUE(device.has_value());
  EXPECT_EQ(device->width, 512u);
  EXPECT_EQ(device->rows, 448u);
  EXPECT_EQ(device->sequence, 8u);
  EXPECT_FALSE(port.takeDevice().has_value());
  // The picture's and the device's shows are two things to take.
  EXPECT_FALSE(port.takePicture(mine));

  // A shape is taken where it changed.
  port.shape(256u, 224u);
  std::optional<PostedShape> shape = port.takeShape();
  ASSERT_TRUE(shape.has_value());
  EXPECT_EQ(shape->width, 256u);
  EXPECT_EQ(shape->rows, 224u);
  port.shape(256u, 224u);
  EXPECT_FALSE(port.takeShape().has_value());
  port.shape(256u, 448u);
  port.shape(512u, 448u);
  shape = port.takeShape();
  ASSERT_TRUE(shape.has_value());
  EXPECT_EQ(shape->width, 512u);
  EXPECT_EQ(shape->rows, 448u);
  EXPECT_EQ(port.showsUnpresented(), 0u);
}

TEST_F(PlayerEmulationThread, AShowWaitsNoLongerThanItsFrameIsDue) {
  constexpr std::uint64_t kShowWait = 300'000'000u;
  const Flat flat(256u, 224u, 0x44u);
  PostedPort port(PostedSetup{.plan = heldToTheDisplay(), .wake = {}, .readPads = {}, .showWaitNanos = kShowWait});
  port.begin();
  // A show its frame's deadline cuts short goes on at the deadline, no present come.
  steady_clock::time_point before = steady_clock::now();
  port.presentWithin(20'000'000u);
  port.show(flat.shown());
  EXPECT_GE(steady_clock::now() - before, milliseconds(15));
  EXPECT_LT(steady_clock::now() - before, milliseconds(200));
  EXPECT_EQ(port.showsUnpresented(), 0u) << "a deadline is not a present that never came; the shows wait on";

  // A frame already due waits for nothing.
  before = steady_clock::now();
  port.presentWithin(0u);
  port.show(flat.shown());
  EXPECT_LT(steady_clock::now() - before, milliseconds(10));

  // What a show is told is its own: the next, told nothing, waits its whole wait.
  before = steady_clock::now();
  port.show(flat.shown());
  EXPECT_GE(steady_clock::now() - before, milliseconds(250));
  EXPECT_EQ(port.showsUnpresented(), 1u);

  // Under --gpu-ppu the device's show is cut short the same way.
  port.presented(3u, 0u);
  before = steady_clock::now();
  port.presentWithin(20'000'000u);
  port.showDevice(256u, 224u);
  EXPECT_LT(steady_clock::now() - before, milliseconds(200));
  EXPECT_GE(steady_clock::now() - before, milliseconds(15));
  port.close();
}

TEST_F(PlayerEmulationThread, AShowWaitsForItsPresentAndStopsWaitingOnceNoneComes) {
  constexpr std::uint64_t kShowWait = 300'000'000u;
  const Flat flat(256u, 224u, 0x44u);
  {
    PostedPort port(PostedSetup{.plan = heldToTheDisplay(), .wake = {}, .readPads = {}, .showWaitNanos = kShowWait});
    // Before the thread begins, a show waits for nothing.
    PostedPicture mine;
    port.show(flat.shown());
    EXPECT_EQ(port.showsUnpresented(), 0u);
    ASSERT_TRUE(port.takePicture(mine));
    EXPECT_EQ(mine.sequence, 1u);
    port.begin();

    // The game's side: one show each time the case lets one go, the fifth after a
    // speed that leaves the display and the sixth after one that holds to it again,
    // each taken as a frame's end takes it.
    std::atomic<unsigned> let{0};
    std::atomic<unsigned> returned{0};
    std::atomic<unsigned> speedsTaken{0};
    Joined game{.release =
                    [&] {
                      let.store(6u);
                      port.close();
                    },
                .thread = std::thread([&] {
                  for (unsigned show = 1; show <= 6u; ++show) {
                    while (let.load() < show) std::this_thread::sleep_for(milliseconds(1));
                    if (show >= 5u) {
                      if (const std::optional<Speed> speed = port.takeSpeedAsked()) {
                        if (port.takeSpeed(*speed).pacing.locked == (show == 6u)) ++speedsTaken;
                      }
                    }
                    port.show(flat.shown());
                    returned.store(show);
                  }
                })};
    const auto returns = [&returned](unsigned show) { return eventually([&] { return returned.load() == show; }); };
    const auto shown = [&](std::uint64_t sequence) {
      return eventually([&] { return port.takePicture(mine) && mine.sequence == sequence; });
    };

    // The run's second show waits until the window reports it presented.
    let.store(1u);
    ASSERT_TRUE(shown(2u));
    std::this_thread::sleep_for(milliseconds(30));
    EXPECT_EQ(returned.load(), 0u);
    port.presented(1u, 0u);  // an earlier show's present is not this one's
    std::this_thread::sleep_for(milliseconds(30));
    EXPECT_EQ(returned.load(), 0u);
    port.presented(2u, 0u);
    EXPECT_TRUE(returns(1u));
    EXPECT_EQ(port.showsUnpresented(), 0u);

    // A show no present comes for goes on once its wait is out.
    const steady_clock::time_point before = steady_clock::now();
    let.store(2u);
    EXPECT_TRUE(returns(2u));
    EXPECT_GE(steady_clock::now() - before, milliseconds(250));
    EXPECT_EQ(port.showsUnpresented(), 1u);

    // The show after it does not wait: it returns with no present and no wait out.
    let.store(3u);
    EXPECT_TRUE(returns(3u));
    EXPECT_EQ(port.showsUnpresented(), 1u);

    // A present reported, the shows wait again.
    port.presented(4u, 0u);
    let.store(4u);
    ASSERT_TRUE(shown(5u));
    std::this_thread::sleep_for(milliseconds(30));
    EXPECT_EQ(returned.load(), 3u);
    port.presented(5u, 0u);
    EXPECT_TRUE(returns(4u));
    EXPECT_EQ(port.showsUnpresented(), 1u);

    // A run a speed takes off the display does not wait.
    port.postSpeed(Speed{.percent = 50u, .unlimited = false}, notHeld());
    let.store(5u);
    EXPECT_TRUE(returns(5u));
    EXPECT_EQ(speedsTaken.load(), 1u);
    EXPECT_EQ(port.showsUnpresented(), 1u);

    // One a speed holds to the display again waits, and the report of a later
    // show's present ends the wait as its own would.
    port.postSpeed(Speed{}, heldToTheDisplay());
    let.store(6u);
    ASSERT_TRUE(shown(7u));
    std::this_thread::sleep_for(milliseconds(30));
    EXPECT_EQ(returned.load(), 5u);
    EXPECT_EQ(speedsTaken.load(), 2u);
    port.presented(8u, 0u);
    EXPECT_TRUE(returns(6u));
    EXPECT_EQ(port.showsUnpresented(), 1u);
    game.thread.join();
  }
  {
    // With no wait given, a show waits two frame intervals of the display's rate.
    PostedPort port(quiet(heldToTheDisplay()));
    port.begin();
    const steady_clock::time_point before = steady_clock::now();
    port.show(flat.shown());
    EXPECT_GE(steady_clock::now() - before, milliseconds(30));
    EXPECT_EQ(port.showsUnpresented(), 1u);
    // A device's show waits as a picture's does.
    port.presented(1u, 0u);
    const steady_clock::time_point again = steady_clock::now();
    port.showDevice(256u, 224u);
    EXPECT_GE(steady_clock::now() - again, milliseconds(30));
    EXPECT_EQ(port.showsUnpresented(), 2u);
  }
  {
    // A run not held to the display never waits.
    PostedPort port(PostedSetup{.plan = notHeld(), .wake = {}, .readPads = {}, .showWaitNanos = kLongWait});
    port.begin();
    port.show(flat.shown());
    port.showDevice(256u, 224u);
    EXPECT_EQ(port.showsUnpresented(), 0u);
  }
}

TEST_F(PlayerEmulationThread, APresentIsTakenWithItsNumberAndTime) {
  const Flat flat(256u, 224u, 0x44u);
  PostedPort port(quiet(heldToTheDisplay()));
  // Before any present, nothing.
  EXPECT_FALSE(port.takePresent().has_value());

  // A present is taken once, with its number and the time it was reported.
  port.presented(3u, 500u);
  const std::optional<Present> first = port.takePresent();
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(first->sequence, 3u);
  EXPECT_EQ(first->nanos, 500u);
  EXPECT_FALSE(port.takePresent().has_value()) << "a present is taken once";

  // Two reported before a take: the newer is the one taken, whichever came last.
  port.presented(5u, 900u);
  port.presented(4u, 950u);
  const std::optional<Present> newest = port.takePresent();
  ASSERT_TRUE(newest.has_value());
  EXPECT_EQ(newest->sequence, 5u);
  EXPECT_EQ(newest->nanos, 900u);

  // The report that ends a show's wait is the one the game takes after it.
  port.begin();
  std::atomic<bool> returned{false};
  Joined game{.release = [&port] { port.close(); },
              .thread = std::thread([&] {
                port.show(flat.shown());
                returned.store(true);
              })};
  PostedPicture mine;
  ASSERT_TRUE(eventually([&] { return port.takePicture(mine); }));
  port.presented(mine.sequence, 1'200u);
  EXPECT_TRUE(eventually([&returned] { return returned.load(); }));
  game.thread.join();
  const std::optional<Present> ended = port.takePresent();
  ASSERT_TRUE(ended.has_value());
  EXPECT_EQ(ended->sequence, mine.sequence);
  EXPECT_EQ(ended->nanos, 1'200u);
  port.close();
}

TEST_F(PlayerEmulationThread, ThePadsAreReadAtEachSamplePointOnTheGamesThread) {
  const auto scriptOf = [](const std::filesystem::path& path) {
    std::string error;
    const std::optional<disasm::InputScript> script = disasm::parseInputScript(bytesOf(path), error);
    EXPECT_TRUE(script.has_value()) << error;
    return script.value_or(disasm::InputScript{});
  };
  // What the port reads at each sample point, and on which thread: the port's
  // `readPads` stands for the run's devices, read where the sample point is.
  struct Reads {
    std::mutex mutex;
    std::vector<std::thread::id> on;  // the thread each read was made on, in order
    [[nodiscard]] std::size_t count() {
      const std::lock_guard lock(mutex);
      return on.size();
    }
    [[nodiscard]] std::thread::id at(std::size_t which) {
      const std::lock_guard lock(mutex);
      return on[which];
    }
    // Records a read and answers its number, the first being 1.
    [[nodiscard]] std::size_t made() {
      const std::lock_guard lock(mutex);
      on.push_back(std::this_thread::get_id());
      return on.size();
    }
  };
  const std::thread::id here = std::this_thread::get_id();
  {
    // Frame zero's pads are read as the run begins, on the thread that begins it,
    // and reach the machine before its first step. Each frame's end then reads
    // once more, on the game's thread, for the frame whose sample point it is:
    // Start down at the first read, nothing for the two after, B down from the
    // fourth read on, which is frame 2's.
    Bench bench(examples::movingImage());
    Reads reads;
    PostedPort port(PostedSetup{.plan = notHeld(),
                                .wake = {},
                                .readPads =
                                    [&reads] {
                                      const std::size_t read = reads.made();
                                      if (read == 1u) return padsIn(holding(&Joypad::start), std::nullopt);
                                      return padsIn(read >= 4u ? holding(&Joypad::b) : Joypad{}, std::nullopt);
                                    },
                                .showWaitNanos = kLongWait});
    GameSetup setup = unthrottled();
    setup.seconds = 1u;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    game.record(root_, "read", root_ / "read.snaginput");
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EXPECT_EQ(reads.count(), 1u);
    EXPECT_EQ(reads.at(0u), here);
    EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(holding(&Joypad::start)));
    EXPECT_FALSE(bench.machine.joypad(JoypadPort::Two).has_value());

    EmulationThread thread(game, port);
    thread.start();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
    game.finish();
    // Sixty frames, one read at each frame's end, every one of them on the game's
    // thread.
    EXPECT_EQ(game.frames(), 60u);
    ASSERT_EQ(reads.count(), 61u);
    for (std::size_t read = 1; read < 61u; ++read) EXPECT_NE(reads.at(read), here) << read;
    EXPECT_EQ(bench.machine.joypad(JoypadPort::One), std::optional<Joypad>(holding(&Joypad::b)));
    // The script holds what each frame's sample point read. Frame zero's line is
    // the read at the first frame's end, so Start is on no line.
    const disasm::InputScript written = scriptOf(root_ / "read.snaginput");
    for (std::uint32_t frame = 0; frame < 60u; ++frame) {
      const std::optional<Joypad> pad = written.padAt(JoypadPort::One, frame);
      ASSERT_TRUE(pad.has_value()) << frame;
      EXPECT_EQ(pad->b, frame >= 2u) << frame;
      EXPECT_FALSE(pad->start) << frame;
      EXPECT_FALSE(written.padAt(JoypadPort::Two, frame).has_value()) << frame;
    }
  }
  {
    // A run a script drives reads nothing, and what the devices hold is no part of it.
    const disasm::InputScript script = disasm::exampleScript();
    Bench bench(examples::movingImage());
    Reads reads;
    PostedPort port(PostedSetup{.plan = notHeld(),
                                .wake = {},
                                .readPads =
                                    [&reads] {
                                      static_cast<void>(reads.made());
                                      return padsIn(holding(&Joypad::a), holding(&Joypad::x));
                                    },
                                .showWaitNanos = kLongWait});
    GameSetup setup = unthrottled();
    setup.script = &script;
    setup.seconds = 1u;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    thread.start();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
    EXPECT_EQ(reads.count(), 0u);
    EXPECT_EQ(game.frames(), 60u);
    EXPECT_EQ(bench.machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, 59u));
    EXPECT_EQ(bench.machine.joypad(JoypadPort::Two), script.padAt(JoypadPort::Two, 59u));
  }
  {
    // A multitap read reaches the game whole, its four sockets with it: socket B
    // holds L throughout, and socket D holds R from frame 2's read on.
    Bench bench(examples::movingImage());
    Reads reads;
    const disasm::PortState tap{.kind = PortKind::Multitap,
                                .pads = {Joypad{}, holding(&Joypad::l), std::nullopt, std::nullopt}};
    disasm::PortState later = tap;
    later.pads[3] = holding(&Joypad::r);
    PostedPort port(PostedSetup{.plan = notHeld(),
                                .wake = {},
                                .readPads =
                                    [&reads, &tap, &later] {
                                      const std::size_t read = reads.made();
                                      return PortsHeld{.one = disasm::PortState{}, .two = read >= 4u ? later : tap};
                                    },
                                .showWaitNanos = kLongWait});
    GameSetup setup = unthrottled();
    setup.seconds = 1u;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    game.record(root_, "multitap", root_ / "multitap.snaginput");
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EXPECT_EQ(bench.machine.multitap(JoypadPort::Two), Multitap{.pads = tap.pads});
    EmulationThread thread(game, port);
    thread.start();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
    game.finish();
    EXPECT_EQ(game.frames(), 60u);
    EXPECT_EQ(reads.count(), 61u);
    EXPECT_EQ(bench.machine.multitap(JoypadPort::Two), Multitap{.pads = later.pads});
    EXPECT_FALSE(bench.machine.joypad(JoypadPort::One).has_value());
    const disasm::InputScript written = scriptOf(root_ / "multitap.snaginput");
    EXPECT_EQ(written.portAt(JoypadPort::Two, 0u).pads[1], std::optional<Joypad>(holding(&Joypad::l)));
    EXPECT_FALSE(written.portAt(JoypadPort::Two, 1u).pads[3].has_value());
    EXPECT_EQ(written.portAt(JoypadPort::Two, 2u).pads[3], std::optional<Joypad>(holding(&Joypad::r)))
        << "the fourth read is frame 2's";
    EXPECT_EQ(written.portAt(JoypadPort::Two, 59u), later);
  }
  {
    // A port given nothing to read answers empty ports. One given a reader calls
    // it for a live sample point alone, on the calling thread, running or not,
    // and waits for nothing.
    PostedPort bare(quiet(notHeld()));
    EXPECT_EQ(bare.pads(0u, true), PortsHeld{});
    EXPECT_EQ(bare.pads(0u, false), PortsHeld{});
    Reads reads;
    PostedPort port(PostedSetup{.plan = notHeld(),
                                .wake = {},
                                .readPads =
                                    [&reads] {
                                      static_cast<void>(reads.made());
                                      return padsIn(holding(&Joypad::y), std::nullopt);
                                    },
                                .showWaitNanos = kLongWait});
    EXPECT_EQ(port.pads(7u, false), PortsHeld{});
    EXPECT_EQ(reads.count(), 0u);
    const steady_clock::time_point before = steady_clock::now();
    EXPECT_EQ(port.pads(7u, true), padsIn(holding(&Joypad::y), std::nullopt));
    EXPECT_LT(steady_clock::now() - before, milliseconds(100));
    ASSERT_EQ(reads.count(), 1u);
    EXPECT_EQ(reads.at(0u), here);
    port.begin();
    EXPECT_EQ(port.pads(8u, true), padsIn(holding(&Joypad::y), std::nullopt));
    EXPECT_EQ(reads.count(), 2u);
  }
}

TEST_F(PlayerEmulationThread, RequestsAreTakenBetweenTwoRunsInTheOrderMade) {
  {
    // Each request is held until the game takes it, once.
    PostedPort port(quiet(notHeld()));
    EXPECT_FALSE(port.closing());
    EXPECT_FALSE(port.takePause());
    EXPECT_FALSE(port.takeToggle());
    EXPECT_FALSE(port.takeReset());
    EXPECT_FALSE(port.handPaused());
    EXPECT_FALSE(port.takeSpeedAsked().has_value());
    EXPECT_FALSE(port.takePanel().has_value());

    port.askPause();
    EXPECT_FALSE(port.takeToggle());
    EXPECT_FALSE(port.takeReset());
    EXPECT_TRUE(port.takePause());
    EXPECT_FALSE(port.takePause());
    port.askToggle();
    EXPECT_FALSE(port.takePause());
    EXPECT_TRUE(port.takeToggle());
    EXPECT_FALSE(port.takeToggle());
    port.askReset();
    EXPECT_FALSE(port.takePause());
    EXPECT_TRUE(port.takeReset());
    EXPECT_FALSE(port.takeReset());
    port.setHandPaused(true);
    EXPECT_TRUE(port.handPaused());
    EXPECT_TRUE(port.handPaused());
    port.setHandPaused(false);
    EXPECT_FALSE(port.handPaused());

    // The panel's actions are taken one a pass, in the order posted.
    const PauseSettings wanted{.resumePercent = 30u, .hold = true};
    port.postPanel(PanelActions{.toggle = false, .pause = wanted, .limits = std::nullopt});
    port.postPanel(PanelActions{.toggle = true, .pause = std::nullopt, .limits = std::nullopt});
    port.postPanel(PanelActions{
        .toggle = false, .pause = std::nullopt, .limits = PanelLimits{.memoryBytes = 1u, .diskBytes = 2u, .snapshotBytes = 3u}});
    std::optional<PanelActions> did = port.takePanel();
    ASSERT_TRUE(did.has_value());
    EXPECT_EQ(did->pause, std::optional<PauseSettings>(wanted));
    EXPECT_FALSE(did->toggle);
    did = port.takePanel();
    ASSERT_TRUE(did.has_value());
    EXPECT_TRUE(did->toggle);
    EXPECT_FALSE(did->pause.has_value());
    did = port.takePanel();
    ASSERT_TRUE(did.has_value());
    ASSERT_TRUE(did->limits.has_value());
    EXPECT_EQ(did->limits->diskBytes, 2u);
    EXPECT_FALSE(port.takePanel().has_value());

    // A speed posted before the last was taken replaces it, its plan with it.
    const FrameRate half = scaledRate(consoleRate(), 50u);
    SpeedPlan slow = notHeld();
    slow.pacing.rate = half;
    slow.paced = half;
    slow.scaled = true;
    slow.showEvery = 123u;
    port.postSpeed(Speed{.percent = 200u, .unlimited = false}, heldToTheDisplay());
    port.postSpeed(Speed{.percent = 50u, .unlimited = false}, slow);
    const std::optional<Speed> speed = port.takeSpeedAsked();
    ASSERT_TRUE(speed.has_value());
    EXPECT_EQ(*speed, (Speed{.percent = 50u, .unlimited = false}));
    EXPECT_FALSE(port.takeSpeedAsked().has_value());
    const SpeedPlan plan = port.takeSpeed(*speed);
    EXPECT_FALSE(plan.pacing.locked);
    EXPECT_EQ(plan.pacing.rate.denominator, half.denominator);
    ASSERT_TRUE(plan.paced.has_value());
    EXPECT_EQ(plan.paced->numerator, half.numerator);
    EXPECT_TRUE(plan.scaled);
    EXPECT_EQ(plan.showEvery, 123u);

    // The close stays.
    port.close();
    EXPECT_TRUE(port.closing());
    EXPECT_TRUE(port.closing());
  }
  {
    // A reset asked before the thread starts is taken after the first run, and
    // the machine's count starts again there while the run's bound does not.
    const ConsoleClock console = consoleClock(Region::Ntsc);
    const std::uint64_t chunk = console.masterCyclesPerFrame / 4u;
    const std::uint64_t second = console.hertzNumerator / console.hertzDenominator;
    const disasm::InputScript script = disasm::exampleScript();
    Bench bench(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    GameSetup setup = unthrottled();
    setup.script = &script;
    setup.seconds = 1u;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    port.askReset();
    EmulationThread thread(game, port);
    thread.start();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
    EXPECT_LT(bench.machine.state().master, second);
    EXPECT_GE(bench.machine.state().master + 2u * chunk, second);
    EXPECT_FALSE(port.takeReset());
  }
  {
    // The host's pause and the chord stop a running game between two runs, and
    // each ends the stop.
    Bench bench(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    GameSetup setup = unthrottled();
    const disasm::InputScript script = disasm::exampleScript();
    setup.script = &script;
    setup.pauseAnyGame = true;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    thread.start();
    EXPECT_FALSE(port.stopStatus().has_value());
    port.setHandPaused(true);
    ASSERT_TRUE(eventually([&port] { return port.stopStatus().has_value(); }));
    EXPECT_EQ(port.stopStatus(), std::optional<std::string>("Paused"));
    EXPECT_FALSE(port.takeResumed().has_value());
    port.setHandPaused(false);
    ASSERT_TRUE(eventually([&port] { return !port.stopStatus().has_value(); }));
    std::optional<std::uint64_t> held;
    ASSERT_TRUE(eventually([&] {
      held = port.takeResumed();
      return held.has_value();
    }));
    EXPECT_GE(*held, kStopPass);
    EXPECT_EQ(*held % kStopPass, 0u) << "the stop's passes, each 20 ms of the game's clock";
    EXPECT_FALSE(port.takeResumed().has_value());

    port.askPause();
    ASSERT_TRUE(eventually([&port] { return port.stopStatus().has_value(); }));
    EXPECT_TRUE(port.handPaused());
    port.askPause();
    ASSERT_TRUE(eventually([&port] { return !port.stopStatus().has_value(); }));
    EXPECT_FALSE(port.handPaused());
    EXPECT_FALSE(port.takeAttention());
    thread.stop();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
  }
}

// The saves and loads cross the threads one a step, in the order asked, and what
// became of each crosses back the same way, waking the window; a run on the
// thread ends where the same run stepped on the calling thread ends.
TEST_F(PlayerEmulationThread, SavesAndLoadsCrossTheThreadsInTheOrderAsked) {
  {
    unsigned wakes = 0;
    PostedSetup setup = quiet(notHeld());
    setup.wake = [&wakes] { ++wakes; };
    PostedPort port(setup);
    EXPECT_FALSE(port.takeStateRequest().has_value());
    EXPECT_FALSE(port.takeStateOutcome().has_value());
    port.askState(StateRequest{.action = StateAction::Save, .slot = 1, .state = nullptr});
    port.askState(StateRequest{.action = StateAction::Load, .slot = 2, .state = std::make_shared<const SnesState>()});
    port.askState(StateRequest{.action = StateAction::Save, .slot = 3, .state = nullptr});
    for (const unsigned slot : {1u, 2u, 3u}) {
      const std::optional<StateRequest> request = port.takeStateRequest();
      ASSERT_TRUE(request.has_value());
      EXPECT_EQ(request->slot, slot);
      EXPECT_EQ(request->action, slot == 2u ? StateAction::Load : StateAction::Save);
      EXPECT_EQ(request->state != nullptr, slot == 2u);
    }
    EXPECT_FALSE(port.takeStateRequest().has_value());
    port.stateDone(StateOutcome{
        .action = StateAction::Save, .slot = 1, .done = true, .bytes = std::vector<std::uint8_t>(2u, 1u), .why = {}});
    EXPECT_EQ(wakes, 1u);
    port.stateDone(StateOutcome{.action = StateAction::Load, .slot = 2, .done = false, .bytes = {}, .why = "no"});
    EXPECT_EQ(wakes, 1u) << "one wake until the window begins a pass";
    port.beginPass();
    port.stateDone(StateOutcome{
        .action = StateAction::Save, .slot = 3, .done = true, .bytes = std::vector<std::uint8_t>(1u, 3u), .why = {}});
    EXPECT_EQ(wakes, 2u);
    for (const unsigned slot : {1u, 2u, 3u}) {
      const std::optional<StateOutcome> outcome = port.takeStateOutcome();
      ASSERT_TRUE(outcome.has_value());
      EXPECT_EQ(outcome->slot, slot);
    }
    EXPECT_FALSE(port.takeStateOutcome().has_value());
  }
  {
    // A save, a load of another machine's state and a save again, asked before
    // the thread starts: the same outcomes and the same machine as the run on the
    // calling thread.
    const disasm::InputScript script = disasm::exampleScript();
    Bench elsewhere(examples::movingImage());
    static_cast<void>(elsewhere.machine.run(consoleClock(Region::Ntsc).masterCyclesPerFrame * 30u));
    const auto loaded = std::make_shared<const SnesState>(elsewhere.machine.state());
    const std::vector<StateRequest> asked = {
        StateRequest{.action = StateAction::Save, .slot = 1, .state = nullptr},
        StateRequest{.action = StateAction::Load, .slot = 2, .state = loaded},
        StateRequest{.action = StateAction::Save, .slot = 3, .state = nullptr}};
    GameSetup setup = unthrottled();
    setup.script = &script;
    setup.seconds = 1u;

    Bench inline_(examples::movingImage());
    Still still;
    still.stateAsked.assign(asked.begin(), asked.end());
    GameLoop plain(inline_.machine, still, inline_.clock(), setup);
    inline_.machine.setFrameObserver(&plain);
    plain.beginRun();
    while (plain.step()) {
    }
    inline_.machine.setFrameObserver(nullptr);

    Bench threaded(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    for (const StateRequest& request : asked) port.askState(request);
    GameLoop game(threaded.machine, port, threaded.clock(), setup);
    threaded.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    thread.start();
    thread.join();
    threaded.machine.setFrameObserver(nullptr);

    ASSERT_EQ(still.stateOutcomes.size(), 3u);
    for (const StateOutcome& expected : still.stateOutcomes) {
      const std::optional<StateOutcome> outcome = port.takeStateOutcome();
      ASSERT_TRUE(outcome.has_value());
      EXPECT_EQ(outcome->action, expected.action);
      EXPECT_EQ(outcome->slot, expected.slot);
      EXPECT_EQ(outcome->done, expected.done);
      EXPECT_EQ(outcome->bytes, expected.bytes);
    }
    EXPECT_FALSE(port.takeStateOutcome().has_value());
    EXPECT_TRUE(still.stateOutcomes[1].done);
    EXPECT_FALSE(still.stateOutcomes[2].bytes.empty());
    EXPECT_TRUE(threaded.machine.state() == inline_.machine.state());
  }
}

TEST_F(PlayerEmulationThread, AStopIsPublishedAndThePanelsActionsReachTheRun) {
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
  LiveDisassembly live(bench.machine, bench.rom, root_ / "tree", options,
                       LiveHooks{.say = keep, .always = keep, .run = {}, .step = {}});
  PostedPort port(quiet(notHeld()));
  GameSetup setup = unthrottled();
  setup.script = &script;
  setup.live = &live;
  GameLoop game(bench.machine, port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  live.start();
  game.beginRun();
  EmulationThread thread(game, port);
  thread.start();
  // The session's opening, where there is one, is over once the game tells a rate.
  ASSERT_TRUE(eventually([&port] { return port.takeRate().has_value(); }));
  static_cast<void>(port.takeResumed());

  // The chord stops the game by hand, and the stop's phrase is published.
  port.askPause();
  std::optional<std::string> status;
  ASSERT_TRUE(eventually([&] {
    status = port.stopStatus();
    return status.has_value() && status->rfind("paused, ", 0) == 0u;
  })) << status.value_or("no stop");
  EXPECT_EQ(live.status().stopped, Stopped::ByHand);
  EXPECT_FALSE(port.takeAttention()) << "a stop by hand draws no eye";
  EXPECT_FALSE(port.takeResumed().has_value());

  // What the person does in the panel reaches the disassembly from the stop's passes.
  const PauseSettings wanted{.resumePercent = 30u, .hold = true};
  port.postPanel(PanelActions{.toggle = false, .pause = wanted, .limits = std::nullopt});
  port.postPanel(PanelActions{
      .toggle = false,
      .pause = std::nullopt,
      .limits = PanelLimits{.memoryBytes = 700'000'000u, .diskBytes = 9'000'000'000u, .snapshotBytes = 8'000'000'000u}});
  ASSERT_TRUE(eventually([&live] { return live.status().buffer.snapshotBytes == 8'000'000'000u; }));
  EXPECT_EQ(live.pauseSettings(), wanted);
  const LiveStatus look = live.status();
  EXPECT_EQ(look.buffer.memoryBytes, 700'000'000u);
  EXPECT_EQ(look.buffer.diskBytes, 9'000'000'000u);
  EXPECT_TRUE(port.stopStatus().has_value());

  // The panel's button resumes it, and the end of the stop is published once.
  port.postPanel(PanelActions{.toggle = true, .pause = std::nullopt, .limits = std::nullopt});
  ASSERT_TRUE(eventually([&port] { return !port.stopStatus().has_value(); }));
  std::optional<std::uint64_t> held;
  ASSERT_TRUE(eventually([&] {
    held = port.takeResumed();
    return held.has_value();
  }));
  EXPECT_GE(*held, kStopPass);
  EXPECT_EQ(live.status().stopped, Stopped::No);
  // The game plays on.
  ASSERT_TRUE(eventually([&port] { return port.takeRate().has_value(); }));

  thread.stop();
  thread.join();
  EXPECT_TRUE(port.ended());
  bench.machine.setFrameObserver(nullptr);
  live.beginClose();
  ASSERT_TRUE(eventually([&live] { return live.closed(); }));
  std::string error;
  EXPECT_TRUE(live.closingTree(error).has_value()) << error;
}

TEST_F(PlayerEmulationThread, StopEndsTheThreadFromARunAStopAndAWait) {
  const disasm::InputScript script = disasm::exampleScript();
  const auto joinsSoon = [](EmulationThread& thread) {
    const steady_clock::time_point before = steady_clock::now();
    thread.stop();
    thread.join();
    return steady_clock::now() - before < std::chrono::seconds(30);
  };
  {
    // From a run.
    Bench bench(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    GameSetup setup = unthrottled();
    setup.script = &script;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    EXPECT_FALSE(port.ended());
    thread.start();
    ASSERT_TRUE(eventually([&port] { return port.takeRate().has_value(); }));
    EXPECT_FALSE(port.ended());
    EXPECT_TRUE(joinsSoon(thread));
    EXPECT_TRUE(port.ended());
    EXPECT_TRUE(port.closing());
    // Stopped and joined again, nothing happens.
    thread.stop();
    thread.join();
    bench.machine.setFrameObserver(nullptr);
  }
  {
    // From a stop being played out.
    Bench bench(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    GameSetup setup = unthrottled();
    setup.script = &script;
    setup.pauseAnyGame = true;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    thread.start();
    port.setHandPaused(true);
    ASSERT_TRUE(eventually([&port] { return port.stopStatus().has_value(); }));
    EXPECT_TRUE(joinsSoon(thread));
    EXPECT_TRUE(port.ended());
    bench.machine.setFrameObserver(nullptr);
  }
  {
    // From a show's wait for its present.
    Bench bench(examples::movingImage());
    PostedPort port(PostedSetup{.plan = heldToTheDisplay(), .wake = {}, .readPads = {}, .showWaitNanos = kLongWait});
    GameSetup setup = paced();
    setup.plan = heldToTheDisplay();
    setup.script = &script;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    EmulationThread thread(game, port);
    thread.start();
    PostedPicture mine;
    ASSERT_TRUE(eventually([&] { return port.takePicture(mine); }));
    EXPECT_TRUE(joinsSoon(thread));
    EXPECT_TRUE(port.ended());
    EXPECT_EQ(port.showsUnpresented(), 0u) << "a wait the close ends has not run out";
    bench.machine.setFrameObserver(nullptr);
  }
  {
    // A thread let go while it runs is stopped and joined.
    Bench bench(examples::movingImage());
    PostedPort port(quiet(notHeld()));
    GameSetup setup = unthrottled();
    setup.script = &script;
    GameLoop game(bench.machine, port, bench.clock(), setup);
    bench.machine.setFrameObserver(&game);
    game.beginRun();
    {
      EmulationThread thread(game, port);
      thread.start();
      ASSERT_TRUE(eventually([&port] { return port.takeRate().has_value(); }));
    }
    EXPECT_TRUE(port.ended());
    bench.machine.setFrameObserver(nullptr);
    // One never started is let go with nothing to end.
    PostedPort idle(quiet(notHeld()));
    GameLoop unstarted(bench.machine, idle, bench.clock(), setup);
    { EmulationThread never(unstarted, idle); }
    EXPECT_FALSE(idle.ended());
    EXPECT_FALSE(idle.closing());
  }
}

TEST_F(PlayerEmulationThread, TheWindowIsWokenOnceForManyFrames) {
  const disasm::InputScript script = disasm::exampleScript();
  std::atomic<unsigned> wakes{0};
  std::atomic<bool> classSet{false};
  Bench bench(examples::movingImage());
  std::atomic<unsigned> reads{0};
  PostedPort port(PostedSetup{.plan = notHeld(),
                              .wake = [&wakes] { ++wakes; },
                              .readPads =
                                  [&reads] {
                                    ++reads;
                                    return padsIn(holding(&Joypad::a), std::nullopt);
                                  },
                              .showWaitNanos = 1u});
  GameSetup setup = unthrottled();
  setup.script = &script;
  setup.seconds = 1u;
  GameLoop game(bench.machine, port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  EXPECT_EQ(wakes.load(), 0u);
  // What the host hands the thread to set its class is called on the thread.
  const std::thread::id here = std::this_thread::get_id();
  std::thread::id calledOn = here;
  EmulationThread thread(game, port, [&] {
    calledOn = std::this_thread::get_id();
    classSet.store(true);
  });
  thread.start();
  thread.join();
  bench.machine.setFrameObserver(nullptr);
  EXPECT_TRUE(classSet.load());
  EXPECT_NE(calledOn, here);
  // Sixty frames' pictures, two rates and the end, and the window was woken once.
  EXPECT_EQ(game.frames(), 60u);
  EXPECT_EQ(wakes.load(), 1u);

  // Once the window has begun a pass, the next post wakes it, and only that one.
  const Flat flat(256u, 224u, 0x55u);
  unsigned expected = 1u;
  const auto wokenBy = [&](const char* what, const auto& post) {
    port.beginPass();
    post();
    ++expected;
    EXPECT_EQ(wakes.load(), expected) << what;
    post();
    EXPECT_EQ(wakes.load(), expected) << what << ", a second time";
  };
  wokenBy("a picture", [&] { port.show(flat.shown()); });
  wokenBy("a device's frame", [&] { port.showDevice(256u, 224u); });
  wokenBy("a rate", [&] { port.rate("60.000 fps", 1u); });
  wokenBy("the eye", [&] { port.attention(); });
  wokenBy("a stop's pass", [&] { port.stopped("paused"); });
  wokenBy("a stop's end", [&] { port.resumed(1u); });
  wokenBy("the end", [&] { port.end(); });
  // A shape wakes where it changed.
  port.beginPass();
  port.shape(256u, 224u);
  EXPECT_EQ(wakes.load(), ++expected);
  port.beginPass();
  port.shape(256u, 224u);
  EXPECT_EQ(wakes.load(), expected);
  port.shape(512u, 224u);
  EXPECT_EQ(wakes.load(), ++expected);
  // A sample point wakes nothing and posts nothing: it reads the ports where it
  // is, and a scripted run's reads nothing.
  EXPECT_EQ(reads.load(), 0u) << "the scripted run read no port";
  port.beginPass();
  EXPECT_EQ(port.pads(0u, true), padsIn(holding(&Joypad::a), std::nullopt));
  EXPECT_EQ(reads.load(), 1u);
  EXPECT_EQ(port.pads(0u, false), PortsHeld{});
  EXPECT_EQ(reads.load(), 1u);
  EXPECT_EQ(wakes.load(), expected);
  // What was posted is there to take.
  EXPECT_TRUE(port.takeAttention());
  EXPECT_FALSE(port.takeAttention());
  const std::optional<PostedRate> rate = port.takeRate();
  ASSERT_TRUE(rate.has_value());
  EXPECT_EQ(rate->text, "60.000 fps");
  EXPECT_EQ(rate->nanos, 1u);
  EXPECT_FALSE(port.takeRate().has_value());
  EXPECT_FALSE(port.stopStatus().has_value());
  EXPECT_EQ(port.takeResumed(), std::optional<std::uint64_t>(1u));
  // A port with nothing to call is posted to as any other.
  PostedPort unwoken(quiet(notHeld()));
  unwoken.rate("50.000 fps", 2u);
  const std::optional<PostedRate> kept = unwoken.takeRate();
  ASSERT_TRUE(kept.has_value());
  EXPECT_EQ(kept->text, "50.000 fps");
}

TEST_F(PlayerEmulationThread, TheBoundEndsTheThreadAndSaysSo) {
  const ConsoleClock console = consoleClock(Region::Ntsc);
  const std::uint64_t chunk = console.masterCyclesPerFrame / 4u;
  const std::uint64_t second = console.hertzNumerator / console.hertzDenominator;
  const disasm::InputScript script = disasm::exampleScript();
  Bench bench(examples::movingImage());
  PostedPort port(quiet(notHeld()));
  GameSetup setup = unthrottled();
  setup.script = &script;
  setup.seconds = 1u;
  GameLoop game(bench.machine, port, bench.clock(), setup);
  bench.machine.setFrameObserver(&game);
  game.beginRun();
  EmulationThread thread(game, port);
  EXPECT_FALSE(port.ended());
  thread.start();
  // The loop ends by itself, and the port says so before the thread is joined.
  ASSERT_TRUE(eventually([&port] { return port.ended(); }));
  thread.join();
  bench.machine.setFrameObserver(nullptr);
  EXPECT_TRUE(port.ended());
  EXPECT_FALSE(port.closing()) << "the bound ended it, not a close";
  EXPECT_EQ(game.frames(), 60u);
  EXPECT_GE(bench.machine.state().master, second);
  EXPECT_LT(bench.machine.state().master, second + 2u * chunk);
  // Nothing runs past it.
  const std::uint64_t stood = bench.machine.state().master;
  EXPECT_FALSE(game.step());
  EXPECT_EQ(bench.machine.state().master, stood);
}

}  // namespace snaggletooth::player
