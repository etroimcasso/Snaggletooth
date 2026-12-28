// The cartridge disassembled beside the game as it is played, driven as the
// player drives it: the closing tree held file for file to the tree the
// disassembly writes from the same run handed back, however the game stopped
// on the way — at the ceilings at any resume level, under hold, by hand, with
// the ceilings changed, for RAM until RAM is at the resume percent's level —
// and with trees made in the middle, a reset, a second
// session, and either machine thread; the directory refused for another image;
// the two commands asked for after each tree; the close answering a request
// and ending only when its work is done; the status through a stop; the
// title's parts, its pages and the close's progress in it; the buffer's
// directory gone at the close; and the plan made before the first tree, the
// values its trees run from the play, and a second session's closing tree held
// to the tree `snes_disasm` writes from its own run.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../rom/run_test_support.h"
#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "player/live_disasm.h"
#include "rom/rom_disasm.h"
#include "rom/rom_observe.h"
#include "rom/rom_render.h"
#include "rom/rom_verify.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snaggletooth::player {
namespace {

constexpr std::uint64_t kFrame = 357'954u;  // one NTSC frame of the master clock, roughly
constexpr std::uint64_t kNever = ~std::uint64_t{0} / 2u;  // a tree interval no case reaches
constexpr unsigned kStuckPasses = 20'000;                 // a stop's passes, a millisecond and more each
constexpr std::size_t kWide = 1000;                       // a title's room that holds every part
const std::string kDash = " \xE2\x80\x94 ";               // the dash between two of a title's parts, as UTF-8

std::uint64_t nowNanos() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// A directory of this case's own, empty at the start of it.
class PlayerLiveDisassembly : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = std::filesystem::temp_directory_path() /
            ("snaggletooth-live-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(root_);
    std::filesystem::create_directories(root_);
  }
  void TearDown() override { std::filesystem::remove_all(root_); }
  std::filesystem::path root_;
};

// A player's pads: the next frame's presented at every frame the PPU finishes,
// each told to `live` from inside the report where there is one, as the player
// tells its own.
struct FramePads final : FrameObserver {
  Snes& machine;
  const disasm::InputScript& input;
  LiveDisassembly* live = nullptr;
  std::uint32_t count = 0;
  FramePads(Snes& m, const disasm::InputScript& i) : machine(m), input(i) {
    disasm::detail::presentPads(machine, input, 0);
  }
  void frame(const VideoFrame&) override {
    ++count;
    for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
      const disasm::PortState held = input.portAt(port, count);
      disasm::presentPort(machine, port, held);
      if (live != nullptr) live->port(port, held);
    }
  }
};

SnesConfig configFor(std::span<const std::uint8_t> rom, bool audioThread, bool pictureThread) {
  SnesConfig config;
  config.rom = rom;
  config.apuThread = audioThread;
  config.ppuThread = pictureThread;
  return config;
}

// Every file under `directory`, by its path there.
std::map<std::string, std::string> filesUnder(const std::filesystem::path& directory) {
  std::map<std::string, std::string> files;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
    if (!entry.is_regular_file()) continue;
    std::ifstream in(entry.path(), std::ios::binary);
    files[std::filesystem::relative(entry.path(), directory).generic_string()] =
        std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  return files;
}

void expectSameTree(const std::filesystem::path& a, const std::filesystem::path& b, const std::string& what) {
  const std::map<std::string, std::string> left = filesUnder(a);
  const std::map<std::string, std::string> right = filesUnder(b);
  ASSERT_FALSE(left.empty()) << what;
  std::vector<std::string> leftNames;
  std::vector<std::string> rightNames;
  for (const auto& [name, bytes] : left) leftNames.push_back(name);
  for (const auto& [name, bytes] : right) rightNames.push_back(name);
  ASSERT_EQ(leftNames, rightNames) << what;
  for (const auto& [name, bytes] : left) EXPECT_TRUE(bytes == right.at(name)) << what << ": " << name << " differs";
}

// How a case drives the run, on top of E1-10's loop.
struct Plan {
  std::uint64_t cycles = 12u * kFrame;
  bool audioThread = false;
  bool pictureThread = false;
  std::uint64_t resetAt = 0;  // master cycles; 0: no reset
  // After each run of the machine, before `afterRun`.
  std::function<void(LiveDisassembly&, std::uint64_t master)> afterEachRun;
  // On each pass of a stop, before `whileStopped`; `pass` counts from 0.
  std::function<void(LiveDisassembly&, Stopped why, unsigned pass)> eachStopPass;
  // Once a stop has ended, before the machine runs again.
  std::function<void(LiveDisassembly&)> afterStop;
  // On each pass of the close.
  std::function<void(LiveDisassembly&)> eachClosePass;
  // Once the close is done, with the class still standing.
  std::function<void(LiveDisassembly&)> afterClose;
  // Past `cycles`, the game plays on, a quarter frame every 4 ms, while this
  // answers true, for five minutes at most.
  std::function<bool(LiveDisassembly&)> playOn;
};

struct Lines {
  std::mutex mutex;
  std::vector<std::string> said;
  std::vector<std::string> always;
  [[nodiscard]] std::size_t count(const std::string& prefix) {
    std::lock_guard lock(mutex);
    std::size_t n = 0;
    for (const std::string& line : said) n += line.rfind(prefix, 0) == 0u ? 1u : 0u;
    for (const std::string& line : always) n += line.rfind(prefix, 0) == 0u ? 1u : 0u;
    return n;
  }
};

struct Played {
  std::optional<TreeSummary> closing;
  std::string error;
  std::size_t trees = 0;
  unsigned stopsAtLimit = 0;
  unsigned stopsByHand = 0;
  unsigned stops = 0;  // the times a run of the machine ended in a stop of either kind
  LiveStatus last;     // the status once the close was done
};

LiveHooks hooksInto(Lines& lines, std::function<std::optional<int>(const std::vector<std::string>&, bool)> run = {},
                    std::function<void(std::string_view)> step = {}) {
  return LiveHooks{.say = [&lines](const std::string& line) {
                     std::lock_guard lock(lines.mutex);
                     lines.said.push_back(line);
                   },
                   .always = [&lines](const std::string& line) {
                     std::lock_guard lock(lines.mutex);
                     lines.always.push_back(line);
                   },
                   .run = std::move(run),
                   .step = std::move(step)};
}

// E1-10's loop over `rom`, into `directory`.
Played play(std::span<const std::uint8_t> rom, const std::filesystem::path& directory, LiveOptions options,
            LiveHooks hooks, const Plan& plan) {
  const disasm::InputScript script = disasm::exampleScript();
  Snes machine{configFor(rom, plan.audioThread, plan.pictureThread)};
  FramePads pads{machine, script};
  machine.setFrameObserver(&pads);
  Played out;
  {
    LiveDisassembly live{machine, rom, directory, std::move(options), std::move(hooks)};
    pads.live = &live;
    live.start();
    bool reset = false;
    const auto runOnce = [&] {
      machine.run(kFrame / 4u);
      if (plan.afterEachRun) plan.afterEachRun(live, machine.state().master);
      Stopped why = live.afterRun(nowNanos());
      if (why == Stopped::AtLimit) ++out.stopsAtLimit;
      if (why == Stopped::ByHand) ++out.stopsByHand;
      if (why != Stopped::No) ++out.stops;
      for (unsigned pass = 0; why != Stopped::No; ++pass) {
        if (plan.eachStopPass) plan.eachStopPass(live, why, pass);
        // A stop no case ends by itself in this long fails the case, and is
        // resumed so the case finishes.
        if (pass >= kStuckPasses) {
          if (pass == kStuckPasses) ADD_FAILURE() << "the game stayed stopped for " << kStuckPasses << " passes";
          live.togglePause();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const Stopped was = why;
        why = live.whileStopped(nowNanos());
        if (was != Stopped::AtLimit && why == Stopped::AtLimit) ++out.stopsAtLimit;
        if (why == Stopped::No && plan.afterStop) plan.afterStop(live);
      }
      if (plan.resetAt != 0u && !reset && machine.state().master >= plan.resetAt) {
        reset = true;
        live.reset();
      }
    };
    while (machine.state().master < plan.cycles) runOnce();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
    while (plan.playOn && plan.playOn(live) && std::chrono::steady_clock::now() < deadline) {
      runOnce();
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    live.beginClose();
    while (!live.closed()) {
      if (plan.eachClosePass) plan.eachClosePass(live);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    out.closing = live.closingTree(out.error);
    out.last = live.status();
    out.trees = out.last.trees;
    if (plan.afterClose) plan.afterClose(live);
    pads.live = nullptr;
  }
  machine.setFrameObserver(nullptr);
  return out;
}

// The loop `observeRun` is, under a live disassembly: the machine stepped to
// `cycles`, the script's pads for frame 0 presented before the first step and
// each frame's after the step that wraps the beam, each told to the live run,
// and `afterRun` once a quarter frame of master cycles has passed. A stop is
// waited out a millisecond a pass. `beforeClose` runs once the play is over and
// before the close begins.
Played steppedPlay(std::span<const std::uint8_t> rom, const std::filesystem::path& directory, LiveOptions options,
                   LiveHooks hooks, std::uint64_t cycles, LiveDisassembly** bound = nullptr,
                   const std::function<void(LiveDisassembly&)>& beforeClose = {}) {
  const disasm::InputScript script = disasm::exampleScript();
  Snes machine{configFor(rom, false, false)};
  Played out;
  LiveDisassembly live{machine, rom, directory, std::move(options), std::move(hooks)};
  if (bound != nullptr) *bound = &live;
  const auto present = [&](std::uint32_t frame) {
    for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
      const disasm::PortState held = script.portAt(port, frame);
      disasm::presentPort(machine, port, held);
      live.port(port, held);
    }
  };
  live.start();
  std::uint32_t frame = 0;
  present(frame);
  std::uint64_t spent = 0;
  std::uint64_t nextLook = kFrame / 4u;
  while (spent < cycles) {
    spent += machine.step();
    if (live.frame() != frame) {
      frame = live.frame();
      present(frame);
    }
    if (spent < nextLook) continue;
    nextLook = spent + kFrame / 4u;
    Stopped why = live.afterRun(nowNanos());
    for (unsigned pass = 0; why != Stopped::No; ++pass) {
      if (pass == kStuckPasses) {
        ADD_FAILURE() << "the game stayed stopped for " << kStuckPasses << " passes";
        live.togglePause();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      why = live.whileStopped(nowNanos());
    }
  }
  if (beforeClose) beforeClose(live);
  live.beginClose();
  while (!live.closed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  out.closing = live.closingTree(out.error);
  out.last = live.status();
  out.trees = out.last.trees;
  if (bound != nullptr) *bound = nullptr;
  return out;
}

// The tree `snes_disasm` writes into `directory` from a run of its own of
// `cycles` under the example script, its second run included.
void toolkitTree(std::span<const std::uint8_t> rom, const std::filesystem::path& directory, std::uint64_t cycles) {
  bool found = false;
  std::string error;
  std::optional<disasm::CartridgeRequest> request = disasm::treeRequest(rom, directory, found, error);
  ASSERT_TRUE(request.has_value()) << error;
  request->captureSound = true;
  request->observeRun = true;
  request->runMasterCycles = cycles;
  request->input = disasm::exampleScript();
  const disasm::CartridgeDisassembly disassembly = disasm::disassembleCartridge(*request);
  ASSERT_TRUE(disasm::writeProject(disassembly, directory, error)) << error;
}

// The `enumerating` cartridge with its fifth loader called only while B alone
// is down: reset turns the auto-read on beside the vertical-blank interrupt,
// and the handler, in place of reading RDNMI and counting the frame, stores
// `$4219` exclusive-or `$80` to `$7E:0020` and takes the index it bounds below
// five from there. With no button the index is `$80` and there is no call; with
// B alone it is 0. So the routine's first entry follows a pad. With
// `thisFrames`, the handler reads `$4219` through a routine at `$9F00` that
// first waits for the frame's auto-read to begin, 64 polls at most, and to end,
// so the pad it reads is the one presented in the frame's own report, after the
// frame's keyframe: the machine at the entry is rebuilt only from a run told
// that pad.
std::vector<std::uint8_t> padGatedEnumeratingImage(bool thisFrames = false) {
  std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const auto expectAt = [&](std::size_t at, std::initializer_list<std::uint8_t> bytes) {
    for (const std::uint8_t byte : bytes) EXPECT_EQ(rom[at++], byte) << "the enumerating cartridge's layout";
  };
  expectAt(0x002Cu, {0xA9u, 0x80u});                                                       // $802C LDA #$80 (NMITIMEN)
  expectAt(0x0E04u, {0xAFu, 0x10u, 0x42u, 0x00u, 0xAFu, 0x20u, 0x00u, 0x7Eu, 0x1Au});      // $8E04: RDNMI, the count
  expectAt(0x0E1Du, {0xAFu, 0x22u, 0x00u, 0x7Eu});                                         // $8E1D LDA $7E:0022
  rom[0x002Du] = 0x81u;  // NMITIMEN = $81: the interrupt and the auto-read
  const std::array<std::uint8_t, 9> handler{0xAFu, 0x19u, 0x42u, 0x00u,  // $8E04 LDA $00:4219
                                            0x49u, 0x80u,                // $8E08 EOR #$80
                                            0xEAu, 0xEAu, 0xEAu};        // $8E0A NOP x3, then STA $7E:0020
  std::copy(handler.begin(), handler.end(), rom.begin() + 0x0E04);
  rom[0x0E1Eu] = 0x20u;  // $8E1D LDA $7E:0020
  if (thisFrames) {
    const std::array<std::uint8_t, 9> calling{0x20u, 0x00u, 0x9Fu,                         // $8E04 JSR !$9F00
                                              0xEAu, 0xEAu, 0xEAu, 0xEAu, 0xEAu, 0xEAu};  // $8E07 NOP x6
    std::copy(calling.begin(), calling.end(), rom.begin() + 0x0E04);
    const std::array<std::uint8_t, 31> reading{
        0x5Au,                       // $9F00 PHY             A8, X16
        0xA0u, 0x40u, 0x00u,         // $9F01 LDY #$0040
        0xAFu, 0x12u, 0x42u, 0x00u,  // $9F04 LDA $00:4212    HVBJOY
        0x29u, 0x01u,                // $9F08 AND #$01
        0xD0u, 0x03u,                // $9F0A BNE $9F0F       the auto-read has begun
        0x88u,                       // $9F0C DEY
        0xD0u, 0xF5u,                // $9F0D BNE $9F04
        0xAFu, 0x12u, 0x42u, 0x00u,  // $9F0F LDA $00:4212
        0x29u, 0x01u,                // $9F13 AND #$01
        0xD0u, 0xF8u,                // $9F15 BNE $9F0F       until it ends
        0xAFu, 0x19u, 0x42u, 0x00u,  // $9F17 LDA $00:4219
        0x49u, 0x80u,                // $9F1B EOR #$80
        0x7Au,                       // $9F1D PLY
        0x60u,                       // $9F1E RTS
    };
    for (std::size_t i = 0; i < reading.size(); ++i) EXPECT_EQ(rom[0x1F00u + i], 0u) << "the space at $9F00 is free";
    std::copy(reading.begin(), reading.end(), rom.begin() + 0x1F00);
  }
  return rom;
}

// The manifest under `directory`, whole.
std::string manifestOf(const std::filesystem::path& directory) {
  std::ifstream in(directory / "project.snagifest", std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// How many of the manifest's lines are `enumerated` lines.
std::size_t enumeratedLines(const std::string& manifest) {
  std::size_t count = 0;
  std::istringstream in(manifest);
  for (std::string line; std::getline(in, line);) count += line.rfind("enumerated ", 0) == 0u ? 1u : 0u;
  return count;
}

// A tree written over an earlier one held to a tree written fresh, file for
// file but for the files under `runs/`: every file of the fresh tree is there,
// the same; a file only the earlier tree holds is one `earlier` names and the
// tree's manifest does not, since a tree's files are written in place.
void expectSameTreeButRuns(const std::filesystem::path& over, const std::filesystem::path& fresh,
                           const std::map<std::string, std::string>& earlier, const std::string& what) {
  std::map<std::string, std::string> left = filesUnder(over);
  std::map<std::string, std::string> right = filesUnder(fresh);
  std::erase_if(left, [](const auto& file) { return file.first.rfind("runs/", 0) == 0u; });
  std::erase_if(right, [](const auto& file) { return file.first.rfind("runs/", 0) == 0u; });
  ASSERT_FALSE(right.empty()) << what;
  for (const auto& [name, bytes] : right) {
    const auto there = left.find(name);
    if (there == left.end()) {
      ADD_FAILURE() << what << ": " << name << " is missing";
      continue;
    }
    EXPECT_TRUE(bytes == there->second) << what << ": " << name << " differs";
  }
  const std::string manifest = manifestOf(over);
  for (const auto& [name, bytes] : left) {
    if (right.count(name) != 0u) continue;
    EXPECT_EQ(earlier.count(name), 1u) << what << ": " << name << " is the tree's own";
    EXPECT_EQ(manifest.find(name), std::string::npos) << what << ": the manifest names " << name;
  }
}

// The tree the disassembly writes from the same run, made by an `ObservedRun`
// over the same loop and handed back as a host's run.
void referenceTree(std::span<const std::uint8_t> rom, const std::filesystem::path& directory, const Plan& plan) {
  const disasm::InputScript script = disasm::exampleScript();
  Snes machine{configFor(rom, plan.audioThread, plan.pictureThread)};
  FramePads pads{machine, script};
  machine.setFrameObserver(&pads);
  disasm::ObservedRun run{machine, rom};
  bool reset = false;
  while (machine.state().master < plan.cycles) {
    machine.run(kFrame / 4u);
    if (plan.resetAt != 0u && !reset && machine.state().master >= plan.resetAt) {
      reset = true;
      run.reset();
    }
  }
  std::vector<std::string> notes;
  disasm::RunObservation observation = run.finish(notes);
  machine.setFrameObserver(nullptr);
  bool found = false;
  std::string error;
  std::optional<disasm::CartridgeRequest> request = disasm::treeRequest(rom, directory, found, error);
  ASSERT_TRUE(request.has_value()) << error;
  request->observed = std::make_shared<disasm::RunObservation>(std::move(observation));
  request->observedNotes = notes;
  request->captureSound = true;
  const disasm::CartridgeDisassembly disassembly = disasm::disassembleCartridge(*request);
  ASSERT_TRUE(disasm::writeProject(disassembly, directory, error)) << error;
}

LiveOptions quiet(std::uint64_t memoryBytes = 1'000'000'000, std::uint64_t diskBytes = 64'000'000'000,
                  PauseSettings pause = {}) {
  return LiveOptions{.bufferDirectory = {},
                     .memoryBytes = memoryBytes,
                     .diskBytes = diskBytes,
                     .snapshotBytes = 10'000'000'000,
                     .threads = 2,
                     .pause = pause,
                     .commands = {},
                     .image = {},
                     .treeIntervalNanos = kNever,
                     .closingStep = {},
                     .closingStepName = {}};
}

// The two commands, as files a test's hook stands in for.
std::filesystem::path commandsIn(const std::filesystem::path& directory, bool render, bool verify) {
  std::filesystem::create_directories(directory);
#if defined(_WIN32)
  const char* const suffix = ".exe";
#else
  const char* const suffix = "";
#endif
  if (render) std::ofstream(directory / (std::string("snes_render") + suffix)) << "";
  if (verify) std::ofstream(directory / (std::string("snes_verify") + suffix)) << "";
  return directory;
}

}  // namespace

TEST_F(PlayerLiveDisassembly, TheClosingTreeIsTheTreeOfTheSameRunHandedBack) {
  for (const std::vector<std::uint8_t>& rom : {examples::movingImage(), examples::drawingImage()}) {
    const Plan plan;
    std::filesystem::remove_all(root_ / "live");
    std::filesystem::remove_all(root_ / "reference");
    Lines lines;
    const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
    ASSERT_TRUE(played.closing.has_value()) << played.error;
    referenceTree(rom, root_ / "reference", plan);
    expectSameTree(root_ / "live", root_ / "reference", "the closing tree");
    EXPECT_EQ(played.trees, 1u) << "the closing tree alone";
    EXPECT_EQ(lines.count("tree: "), 1u);
    EXPECT_GT(played.closing->instructions, 0u);
    EXPECT_EQ(played.closing->placed, played.closing->imageBytes) << "every byte placed";
  }
}

TEST_F(PlayerLiveDisassembly, StopsAtTheCeilingsAtAnyResumeLevelLoseNothing) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan plan;
  referenceTree(rom, root_ / "reference", plan);
  for (const unsigned level : {0u, 50u, 100u}) {
    const std::string what = "resume at " + std::to_string(level);
    std::filesystem::remove_all(root_ / "live");
    Lines lines;
    const Played played = play(rom, root_ / "live", quiet(3'000'000, 0, {.resumePercent = level, .hold = false}),
                               hooksInto(lines), plan);
    ASSERT_TRUE(played.closing.has_value()) << what << ": " << played.error;
    EXPECT_GT(played.stopsAtLimit, 0u) << what;
    EXPECT_GT(lines.count("stopped: the disassembly's buffer holds "), 0u) << what;
    EXPECT_GT(lines.count("resumed after "), 0u) << what;
    expectSameTree(root_ / "live", root_ / "reference", what);
  }
}

TEST_F(PlayerLiveDisassembly, AStopUnderHoldLastsUntilTheToggle) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  Plan plan;
  unsigned begun = 0;
  unsigned reachedTwenty = 0;
  std::chrono::steady_clock::time_point firstBegan;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (why != Stopped::AtLimit) return;
    if (pass == 0u && ++begun == 1u) firstBegan = std::chrono::steady_clock::now();
    if (pass == 20u) ++reachedTwenty;
    // The buffer drains under the level long before twenty passes of waiting;
    // under hold only the toggle resumes, asked until it is granted. The first
    // stop is held past the two seconds after which a stop says its drain.
    const bool firstHeld = begun == 1u && std::chrono::steady_clock::now() - firstBegan < std::chrono::milliseconds(2500);
    if (pass >= 20u && !firstHeld) live.togglePause();
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(8'000'000, 0, {.resumePercent = 50, .hold = true}),
                             hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_GT(begun, 0u);
  EXPECT_EQ(reachedTwenty, begun) << "every stop lasted to the toggle";
  EXPECT_EQ(lines.count("draining at "), 1u) << "a stop past two seconds says its drain, once";
  EXPECT_GT(lines.count("stopped: the disassembly's buffer holds "), 0u);
  {
    std::lock_guard lock(lines.mutex);
    const auto held = std::find_if(lines.said.begin(), lines.said.end(), [](const std::string& line) {
      return line.rfind("stopped: ", 0) == 0u;
    });
    ASSERT_NE(held, lines.said.end());
    EXPECT_NE(held->find("; the pause chord resumes it"), std::string::npos) << *held;
  }
  expectSameTree(root_ / "live", root_ / "reference", "under hold");
}

TEST_F(PlayerLiveDisassembly, AStopByHandLastsUntilTheResumeByHand) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  Plan plan;
  bool toggled = false;
  unsigned longest = 0;
  std::string pausedText;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t master) {
    if (!toggled && master >= 4u * kFrame) {
      toggled = true;
      live.togglePause();
    }
  };
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    ASSERT_EQ(why, Stopped::ByHand);
    longest = std::max(longest, pass);
    if (pass == 0u) pausedText = live.statusText();
    if (pass == 10u) live.togglePause();
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_EQ(played.stopsByHand, 1u);
  EXPECT_EQ(longest, 10u);
  EXPECT_EQ(lines.count("disassembly paused: the buffer holds "), 1u);
  EXPECT_EQ(pausedText.rfind("paused, ", 0), 0u) << pausedText;
  EXPECT_EQ(lines.count("resumed after "), 1u);
  expectSameTree(root_ / "live", root_ / "reference", "a stop by hand");
}

TEST_F(PlayerLiveDisassembly, AResumeAskedAtTheCeilingsIsRefusedAndSaid) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Plan plan;
  unsigned asks = 0;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (why == Stopped::AtLimit && pass == 0u) {
      ++asks;
      live.togglePause();
    }
  };
  Lines lines;
  // Ceilings under the blocks two open streams are charged: at the ceilings
  // throughout, so an ask while any byte is held over a 0 level is refused,
  // and one that finds the buffer empty is granted.
  const Played played =
      play(rom, root_ / "live", quiet(3'000'000, 0, {.resumePercent = 0, .hold = false}), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_GT(asks, 0u);
  EXPECT_GT(lines.count("the buffer is at its ceilings; the game resumes at 0 MB"), 0u);
  EXPECT_LE(lines.count("the buffer is at its ceilings; the game resumes at 0 MB"), asks);
}

TEST_F(PlayerLiveDisassembly, LargerCeilingsResumeAStopAndSmallerOnesStopPlay) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  Plan plan;
  bool raised = false;
  bool lowered = false;
  unsigned raisedStopPasses = 0;  // the passes of the stop the larger ceilings were set in
  unsigned stopsAfterLowered = 0;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (!raised && why == Stopped::AtLimit && pass == 0u) {
      // At 8 MB the stop comes past 4.85 MB held, over the 4 MB level; at
      // 1 GB the level is 500 MB, and the next look resumes the game.
      raised = true;
      live.setLimits(1'000'000'000, 0, 10'000'000'000);
    }
    if (raised && !lowered) ++raisedStopPasses;
    if (lowered && pass == 0u) ++stopsAfterLowered;
  };
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t master) {
    if (raised && !lowered && master >= 8u * kFrame) {
      lowered = true;
      live.setLimits(3'000'000, 0, 10'000'000'000);
    }
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(8'000'000, 0), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_TRUE(raised);
  ASSERT_TRUE(lowered);
  EXPECT_EQ(raisedStopPasses, 1u) << "the larger ceilings resumed the stop at its next look";
  EXPECT_GT(stopsAfterLowered, 0u) << "the smaller ceilings stopped play";
  expectSameTree(root_ / "live", root_ / "reference", "ceilings changed");
}

TEST_F(PlayerLiveDisassembly, TreesInTheMiddleAssembleBackAndLeaveTheClosingTreeAsItWas) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  std::mutex mutex;
  std::size_t verified = 0;
  std::size_t identical = 0;
  // The two commands, run in this process: the tree rendered, then held to the image.
  const auto run = [&](const std::vector<std::string>& arguments, bool) -> std::optional<int> {
    const std::filesystem::path directory = arguments.at(1);
    if (arguments.size() == 2u) {
      std::size_t rendered = 0;
      std::string error;
      return disasm::renderTree(directory, rendered, error) ? 0 : 1;
    }
    const disasm::VerifyReport report = disasm::verifyTree(directory, rom);
    std::lock_guard lock(mutex);
    ++verified;
    if (report.identical()) ++identical;
    return report.identical() ? 0 : 1;
  };
  LiveOptions options = quiet();
  options.commands = commandsIn(root_ / "commands", true, true);
  options.treeIntervalNanos = 0;
  // The game held still, after its first frame and its sixth, until a tree
  // written from what it has played is verified: the run is the reference's
  // length.
  Plan plan;
  std::size_t waitedFor = 0;
  const auto verifiedSoFar = [&] {
    std::lock_guard lock(mutex);
    return verified;
  };
  plan.afterEachRun = [&](LiveDisassembly&, std::uint64_t master) {
    const std::size_t want = master >= 6u * kFrame ? 2u : master >= kFrame ? 1u : 0u;
    if (want <= waitedFor) return;
    waitedFor = want;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (verifiedSoFar() < want && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_GE(played.trees, 3u) << "two in the middle and the closing tree";
  // A tree from the middle whose commands had not begun when the close was
  // asked for is written and not verified; the two waited for and the last are.
  EXPECT_GE(verified, 3u);
  EXPECT_LE(verified, played.trees);
  EXPECT_EQ(identical, verified) << "and each assembles back to the image";
  // The rendered bank files are the reference's after rendering it too.
  std::size_t rendered = 0;
  std::string error;
  ASSERT_TRUE(disasm::renderTree(root_ / "reference", rendered, error)) << error;
  expectSameTree(root_ / "live", root_ / "reference", "after trees in the middle");
}

TEST_F(PlayerLiveDisassembly, ATreeFromTheFirstFrameLeavesTheClosingTreeAsItWouldBe) {
  // The drawing cartridge's tree after its first quarter frame lifts its VRAM
  // as bytes the run has not seen drawn; the closing tree, from the whole run,
  // writes them as tiles and maps. The session's trees read the directory as it
  // stood when the session began, so the first names nothing for the last.
  const std::vector<std::uint8_t> rom = examples::drawingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  LiveOptions options = quiet();
  options.treeIntervalNanos = 0;
  Plan plan;
  bool waited = false;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    if (waited) return;
    waited = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (live.status().trees == 0u && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_GE(played.trees, 2u) << "a tree from the first frame, and the closing tree";
  // Every file of the reference, byte for byte; a file the first tree wrote
  // under a name the closing tree does not use stays beside them, unnamed by
  // the manifest.
  const std::map<std::string, std::string> live = filesUnder(root_ / "live");
  const std::map<std::string, std::string> expected = filesUnder(root_ / "reference");
  ASSERT_FALSE(expected.empty());
  for (const auto& [name, bytes] : expected) {
    ASSERT_EQ(live.count(name), 1u) << name << " is missing";
    EXPECT_TRUE(live.at(name) == bytes) << name << " differs";
  }
  const std::string manifest = live.at("project.snagifest");
  for (const auto& [name, bytes] : live) {
    if (expected.count(name) != 0u) continue;
    EXPECT_EQ(manifest.find(name), std::string::npos) << name << " is left from the first tree, and named";
  }
}

TEST_F(PlayerLiveDisassembly, RamPastItsCeilingStopsTheGameUntilItHasDrained) {
  // No RAM and 64 MB of files: once a block is handed, RAM holds more than the
  // blocks being written and one more, with the two ceilings together far off.
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  Plan plan;
  unsigned seen = 0;
  bool forRam = false;  // the current stop is one for RAM
  // With no RAM to drain to, a stop for RAM lasts until the buffer holds nothing.
  plan.afterStop = [&](LiveDisassembly& live) {
    if (std::exchange(forRam, false)) {
      EXPECT_EQ(live.status().buffer.held, 0u) << "a stop for RAM ended early";
    }
  };
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (why != Stopped::AtLimit || pass != 0u) return;
    const LiveStatus s = live.status();
    if (!s.memoryStop) return;
    forRam = true;
    ++seen;
    EXPECT_FALSE(s.secondsToResume.has_value()) << "a stop for RAM counts to no level of the two ceilings";
    EXPECT_EQ(live.statusText().rfind("stopped, ", 0), 0u) << live.statusText();
    EXPECT_NE(live.statusText().find(" of 0 MB RAM, resumes at 0 MB"), std::string::npos) << live.statusText();
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(0, 64'000'000), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_GT(seen, 0u) << "the game stopped for RAM";
  EXPECT_GT(lines.count("stopped: the disassembly's buffer holds "), 0u);
  {
    std::lock_guard lock(lines.mutex);
    std::size_t ramStops = 0;
    for (const std::string& line : lines.said) {
      if (line.rfind("stopped: ", 0) != 0u) continue;
      EXPECT_NE(line.find(" of RAM, past its 0 MB ceiling, while its files are written; the game resumes at 0 MB of RAM"),
                std::string::npos)
          << line;
      ++ramStops;
    }
    EXPECT_GT(ramStops, 0u);
  }
  expectSameTree(root_ / "live", root_ / "reference", "stops for RAM");
}

TEST_F(PlayerLiveDisassembly, TheResumePercentIsTheLevelTheBuffersRamIsKeptTo) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Plan plan;
  bool checked = false;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    if (std::exchange(checked, true)) return;
    EXPECT_EQ(live.status().buffer.memoryLevel, 500'000'000u) << "50 % of 1 GB";
    live.setPauseSettings({.resumePercent = 80, .hold = false});
    EXPECT_EQ(live.status().buffer.memoryLevel, 800'000'000u) << "a new resume percent is a new level";
    EXPECT_EQ(live.status().buffer.snapshotBytes, 10'000'000'000u) << "the snapshot files' ceiling the options set";
    live.setLimits(2'000'000'000, 64'000'000'000, 3'000'000'000);
    EXPECT_EQ(live.status().buffer.memoryLevel, 1'600'000'000u) << "the level follows the RAM ceiling";
    EXPECT_EQ(live.status().buffer.snapshotBytes, 3'000'000'000u) << "the snapshot files' ceiling reaches the run";
  };
  plan.afterClose = [&](LiveDisassembly& live) {
    EXPECT_NO_THROW(live.setPauseSettings({.resumePercent = 10, .hold = false}));
    EXPECT_EQ(live.pauseSettings().resumePercent, 10u);
    EXPECT_EQ(live.status().buffer.memoryLevel, 1'600'000'000u) << "the run is not reached once the close begins";
  };
  Lines lines;
  const Played played = play(rom, root_ / "live",
                             quiet(1'000'000'000, 64'000'000'000, {.resumePercent = 50, .hold = false}),
                             hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_TRUE(checked);
}

TEST_F(PlayerLiveDisassembly, AStopForRamEndsAtTheNextLookOnceRamIsAtItsLevel) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const Plan reference;
  referenceTree(rom, root_ / "reference", reference);
  Plan plan;
  bool raised = false;
  bool counting = false;
  unsigned passes = 0;  // the passes of the stop the larger RAM ceiling was set in
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (!raised && why == Stopped::AtLimit && pass == 0u && live.status().memoryStop) {
      // With no RAM the level is 0; at 1 GB it is 500 MB, which RAM stands under.
      raised = true;
      counting = true;
      live.setLimits(1'000'000'000, 64'000'000, 10'000'000'000);
    }
    if (counting) ++passes;
  };
  plan.afterStop = [&](LiveDisassembly&) { counting = false; };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(0, 64'000'000), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_TRUE(raised) << "the game stopped for RAM";
  EXPECT_EQ(passes, 1u) << "RAM at its level resumed the stop at its next look";
  expectSameTree(root_ / "live", root_ / "reference", "a stop for RAM resumed at its level");
}

TEST_F(PlayerLiveDisassembly, TheTitleSaysTheBuffersSizesAndTurnsWhileTheWorkMoves) {
  constexpr std::uint64_t kSecond = 1'000'000'000u;
  // The ten frames of the spinner, as UTF-8.
  const std::array<std::string, 10> frames = {"\xE2\xA0\x8B", "\xE2\xA0\x99", "\xE2\xA0\xB9", "\xE2\xA0\xB8",
                                              "\xE2\xA0\xBC", "\xE2\xA0\xB4", "\xE2\xA0\xA6", "\xE2\xA0\xA7",
                                              "\xE2\xA0\x87", "\xE2\xA0\x8F"};
  LiveStatus s;
  s.buffer.memoryUsed = 412'000'000u;
  s.buffer.memoryBytes = 1'000'000'000u;
  s.buffer.diskUsed = 0u;
  s.buffer.diskBytes = 64'000'000'000u;
  s.buffer.snapshotBytes = 10'000'000'000u;
  s.buffer.playedMaster = 1000u;
  LiveTitle title;
  const std::string sizes =
      "RAM 412 MB of 1.0 GB" + kDash + "files 0 MB of 64.0 GB" + kDash + "snapshots 0 MB of 10.0 GB ";
  EXPECT_EQ(title.text("", s, 0u, kWide), sizes + frames[0]) << "the first frame";
  EXPECT_EQ(title.text("", s, kSecond / 2u, kWide), sizes + frames[0]) << "nothing moved: the spinner stands";
  s.buffer.playedMaster = 2000u;
  EXPECT_EQ(title.text("", s, kSecond, kWide), sizes + frames[1]) << "the threads played on";
  s.buffer.held = 5u;
  EXPECT_EQ(title.text("", s, kSecond, kWide), sizes + frames[2]) << "the buffer moved";
  s.trees = 1u;
  EXPECT_EQ(title.text("", s, kSecond, kWide), sizes + frames[3]) << "a tree was written";
  s.work = Work::Render;
  EXPECT_EQ(title.text("", s, kSecond, kWide), sizes + frames[4]) << "a command is running over the tree";
  EXPECT_EQ(title.text("", s, kSecond, kWide), sizes + frames[5]) << "and goes on turning while it runs";
  s.work = Work::Watching;
  s.buffer.memoryUsed = 999'000'000u;
  s.buffer.diskUsed = 2'500'000'000u;
  s.buffer.snapshotFileBytes = 1'200'000'000u;
  EXPECT_EQ(title.text("", s, kSecond + kSecond / 2u, kWide), sizes + frames[5]) << "the sizes stand for two seconds";
  EXPECT_EQ(title.text("", s, 2u * kSecond, kWide),
            "RAM 999 MB of 1.0 GB" + kDash + "files 2.5 GB of 64.0 GB" + kDash + "snapshots 1.2 GB of 10.0 GB " +
                frames[5])
      << "and are taken again after them";
  EXPECT_EQ(title.text("60.1 fps", s, 2u * kSecond, kWide),
            "60.1 fps" + kDash + "RAM 999 MB of 1.0 GB" + kDash + "files 2.5 GB of 64.0 GB" + kDash +
                "snapshots 1.2 GB of 10.0 GB " + frames[5])
      << "the lead comes first";
  for (unsigned step = 6; step < 12; ++step) {
    ++s.buffer.playedMaster;
    const std::string text = title.text("", s, 2u * kSecond, kWide);
    EXPECT_EQ(text.substr(text.size() - 3u), frames[step % 10u]) << "step " << step;
  }
  // The tree's records being read beside the game stand after the lead, and,
  // at the close, are what the close is at.
  s.work = Work::Records;
  s.step = "decompressing runs/0002.snagrun.zst (20.3 MB)";
  const std::string reading = title.text("60.1 fps", s, 2u * kSecond, kWide);
  EXPECT_EQ(reading.rfind("60.1 fps" + kDash + "decompressing runs/0002.snagrun.zst (20.3 MB)" + kDash + "RAM ", 0), 0u)
      << reading;
  s.closing = true;
  s.buffer.held = 0u;
  const std::string closing = title.text("60.1 fps", s, 3u * kSecond, kWide);
  EXPECT_EQ(closing.rfind("finishing: reading the run records, decompressing runs/0002.snagrun.zst (20.3 MB), ", 0), 0u)
      << closing;
  // The plan made after them stands there the same way, with its step where it has one.
  s.closing = false;
  s.work = Work::Plan;
  s.step = "proving what every path reaches";
  const std::string planning = title.text("60.1 fps", s, 3u * kSecond, kWide);
  EXPECT_EQ(planning.rfind("60.1 fps" + kDash + "planning the routines to run, proving what every path reaches" + kDash +
                               "RAM ",
                           0),
            0u)
      << planning;
  s.step.clear();
  const std::string unnamed = title.text("60.1 fps", s, 3u * kSecond, kWide);
  EXPECT_EQ(unnamed.rfind("60.1 fps" + kDash + "planning the routines to run" + kDash + "RAM ", 0), 0u) << unnamed;
  s.closing = true;
  s.step = "tracing";
  const std::string closingPlan = title.text("60.1 fps", s, 4u * kSecond, kWide);
  EXPECT_EQ(closingPlan.rfind("finishing: planning the routines to run, tracing, ", 0), 0u) << closingPlan;
}

TEST_F(PlayerLiveDisassembly, TheTitleIsAPageAtATimeWhereTheRoomDoesNotHoldIt) {
  constexpr std::uint64_t kSecond = 1'000'000'000u;
  const std::string dot = " \xE2\xA0\x8B";  // nothing moves here, so the spinner stands at its first frame
  LiveStatus s;
  s.buffer.memoryUsed = 412'000'000u;
  s.buffer.memoryBytes = 1'000'000'000u;
  s.buffer.diskBytes = 64'000'000'000u;
  s.buffer.snapshotBytes = 10'000'000'000u;
  const std::string lead = "60.1 fps";                    // 8 characters
  const std::string ram = "RAM 412 MB of 1.0 GB";          // 20
  const std::string files = "files 0 MB of 64.0 GB";       // 21
  const std::string snapshots = "snapshots 0 MB of 10.0 GB";  // 25
  // The four, three dashes of three and the spinner's two: 85 characters.
  {
    LiveTitle title;
    const std::string whole = lead + kDash + ram + kDash + files + kDash + snapshots + dot;
    EXPECT_EQ(title.text(lead, s, 0u, 85u), whole) << "room for all of it";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond, 85u), whole) << "one page is every page";
    EXPECT_EQ(title.text(lead, s, 8u * kSecond, 85u), whole);
  }
  {
    LiveTitle title;
    EXPECT_EQ(title.text(lead, s, 0u, 84u), lead + kDash + ram + kDash + files + dot)
        << "one character short: the snapshots wait";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond, 84u), snapshots + dot) << "then the next";
    EXPECT_EQ(title.text(lead, s, 8u * kSecond, 84u), lead + kDash + ram + kDash + files + dot)
        << "the first follows the last";
  }
  {
    // The lead, a dash, the RAM and the spinner: 33 characters, then the files
    // and the snapshots: 51.
    LiveTitle title;
    EXPECT_EQ(title.text(lead, s, 0u, 56u), lead + kDash + ram + dot) << "short of the files: they wait";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond - 1u, 56u), lead + kDash + ram + dot) << "a page lasts four seconds";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond, 56u), files + kDash + snapshots + dot) << "then the next";
    EXPECT_EQ(title.text(lead, s, 8u * kSecond - 1u, 56u), files + kDash + snapshots + dot);
    EXPECT_EQ(title.text(lead, s, 8u * kSecond, 56u), lead + kDash + ram + dot) << "the first follows the last";
  }
  {
    // The lead, a dash, the RAM and the spinner: 33 characters.
    LiveTitle fits;
    EXPECT_EQ(fits.text(lead, s, 0u, 33u), lead + kDash + ram + dot);
    LiveTitle title;
    EXPECT_EQ(title.text(lead, s, 0u, 32u), lead + dot) << "one character short of two parts";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond, 32u), ram + dot);
    EXPECT_EQ(title.text(lead, s, 8u * kSecond, 32u), files + dot);
    EXPECT_EQ(title.text(lead, s, 12u * kSecond, 32u), snapshots + dot);
    EXPECT_EQ(title.text(lead, s, 16u * kSecond, 32u), lead + dot);
  }
  {
    LiveTitle title;
    EXPECT_EQ(title.text(lead, s, 0u, 0u), lead + dot) << "a page holds one part however little room there is";
    EXPECT_EQ(title.text(lead, s, 4u * kSecond, 0u), ram + dot);
    EXPECT_EQ(title.text(lead, s, 8u * kSecond, 0u), files + dot);
    EXPECT_EQ(title.text(lead, s, 12u * kSecond, 0u), snapshots + dot);
    EXPECT_EQ(title.text("", s, 13u * kSecond, 0u), ram + dot) << "a lead gone from the last page leaves the first";
  }
  {
    LiveTitle title;
    EXPECT_EQ(title.text("", s, 0u, 0u), ram + dot) << "no lead: the RAM is the first page";
    EXPECT_EQ(title.text("", s, 4u * kSecond, 0u), files + dot);
    EXPECT_EQ(title.text("", s, 8u * kSecond, 0u), snapshots + dot);
    EXPECT_EQ(title.text("", s, 12u * kSecond, 0u), ram + dot);
  }
  {
    // Eight characters of two bytes each take the room of eight.
    const std::string accented = "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
    LiveTitle title;
    EXPECT_EQ(title.text(accented, s, 0u, 33u), accented + kDash + ram + dot) << "the room is counted in characters";
  }
}

TEST_F(PlayerLiveDisassembly, TheTitleShowsTheLeadAtOnceWhenWhatItSaysChanges) {
  constexpr std::uint64_t kSecond = 1'000'000'000u;
  // The text without its spinner, which turns as the buffer moves.
  const auto page = [](const std::string& text) { return text.substr(0, text.size() - 4u); };
  LiveStatus s;
  s.buffer.memoryUsed = 412'000'000u;
  s.buffer.memoryBytes = 1'000'000'000u;
  s.buffer.diskBytes = 64'000'000'000u;
  const std::string ram = "RAM 412 MB of 1.0 GB";
  LiveTitle title;
  // No room: a part a page.
  EXPECT_EQ(page(title.text("60.1 fps", s, 0u, 0u)), "60.1 fps");
  EXPECT_EQ(page(title.text("60.1 fps", s, 4u * kSecond, 0u)), ram);
  s.stopped = Stopped::AtLimit;
  EXPECT_EQ(page(title.text("stopped", s, 5u * kSecond, 0u)), "stopped") << "the game stopped";
  EXPECT_EQ(page(title.text("stopped", s, 9u * kSecond - 1u, 0u)), "stopped") << "and its page lasts its four seconds";
  EXPECT_EQ(page(title.text("stopped", s, 9u * kSecond, 0u)), ram);
  s.stopped = Stopped::ByHand;
  EXPECT_EQ(page(title.text("by hand", s, 10u * kSecond, 0u)), "by hand") << "the stop became one by hand";
  EXPECT_EQ(page(title.text("by hand", s, 14u * kSecond, 0u)), ram);
  s.stopped = Stopped::No;
  EXPECT_EQ(page(title.text("59.9 fps", s, 15u * kSecond, 0u)), "59.9 fps") << "the game resumed";
  EXPECT_EQ(page(title.text("60.0 fps", s, 16u * kSecond, 0u)), "60.0 fps") << "a lead that only reads differently";
  EXPECT_EQ(page(title.text("60.0 fps", s, 19u * kSecond, 0u)), ram) << "leaves the page its four seconds";
  s.closing = true;
  s.buffer.held = 1'000'000'000u;
  EXPECT_EQ(page(title.text("", s, 20u * kSecond, 0u)), "finishing: 0 MB of 1.0 GB played, 0 %") << "the close began";
  EXPECT_EQ(page(title.text("", s, 24u * kSecond, 0u)), ram);
  s.buffer.held = 500'000'000u;
  EXPECT_EQ(page(title.text("", s, 25u * kSecond, 0u)), ram) << "the buffer draining is the same stage";
  s.work = Work::Tree;
  EXPECT_EQ(page(title.text("", s, 26u * kSecond, 0u)), ram) << "and so is a tree from the middle of the session";
  s.work = Work::Watching;
  s.buffer.held = 0u;
  EXPECT_EQ(page(title.text("", s, 27u * kSecond, 0u)), "finishing: 1.0 GB of 1.0 GB played, 100 %")
      << "the buffer is played";
  static_cast<void>(title.text("", s, 31u * kSecond, 0u));
  s.work = Work::Tree;
  EXPECT_EQ(page(title.text("", s, 32u * kSecond, 0u)), "finishing: writing the last tree, 0 s");
  static_cast<void>(title.text("", s, 36u * kSecond, 0u));
  s.work = Work::Render;
  EXPECT_EQ(page(title.text("", s, 37u * kSecond, 0u)), "finishing: snes_render, 0 s");
  static_cast<void>(title.text("", s, 41u * kSecond, 0u));
  s.work = Work::Verify;
  EXPECT_EQ(page(title.text("", s, 42u * kSecond, 0u)), "finishing: snes_verify, 0 s");
  static_cast<void>(title.text("", s, 46u * kSecond, 0u));
  s.work = Work::Done;
  EXPECT_EQ(page(title.text("", s, 47u * kSecond, 0u)), "finishing: closing the buffer, 0 s");
}

TEST_F(PlayerLiveDisassembly, TheClosesProgressCountsFromTheMostTheBufferHeld) {
  // What the title says first, with room for all of it.
  const auto lead = [](const std::string& text) { return text.substr(0, text.find(kDash)); };
  LiveStatus s;
  s.buffer.memoryBytes = 1'000'000'000u;
  s.buffer.diskBytes = 64'000'000'000u;
  LiveTitle title;
  // What the buffer held while the game ran is no part of the close.
  s.buffer.held = 50'000'000'000u;
  EXPECT_EQ(lead(title.text("60.1 fps", s, 0u, kWide)), "60.1 fps");
  s.closing = true;
  s.buffer.held = 12'400'000'000u;
  EXPECT_EQ(lead(title.text("60.1 fps", s, 1u, kWide)), "finishing: 0 MB of 12.4 GB played, 0 %")
      << "the lead handed is not read while the close works";
  s.buffer.held = 9'200'000'000u;
  s.secondsToEmpty = 100.0;
  EXPECT_EQ(lead(title.text("", s, 2u, kWide)), "finishing: 3.2 GB of 12.4 GB played, 25 %, about 1 min 40 s left");
  s.buffer.held = 12'500'000'000u;
  EXPECT_EQ(lead(title.text("", s, 3u, kWide)), "finishing: 0 MB of 12.5 GB played, 0 %, about 1 min 40 s left")
      << "the buffer took its last blocks after the close began";
  s.buffer.held = 6'250'000'000u;
  s.secondsToEmpty.reset();
  EXPECT_EQ(lead(title.text("", s, 4u, kWide)), "finishing: 6.2 GB of 12.5 GB played, 50 %") << "no rate yet: no time";
  s.buffer.held = 0u;
  s.secondsToEmpty = 0.0;
  EXPECT_EQ(lead(title.text("", s, 5u, kWide)), "finishing: 12.5 GB of 12.5 GB played, 100 %")
      << "nothing is left to time";
  // Each stage after the buffer says how long it has run, from when it began.
  constexpr std::uint64_t kSecond = 1'000'000'000u;
  s.work = Work::Tree;
  EXPECT_EQ(lead(title.text("", s, 6u, kWide)), "finishing: writing the last tree, 0 s");
  s.step = "proving what every path reaches";
  EXPECT_EQ(lead(title.text("", s, 6u + 70u * kSecond, kWide)),
            "finishing: writing the last tree, proving what every path reaches, 1 min 10 s")
      << "the tree names its step, and its time runs through the steps";
  s.step = "writing the files";
  EXPECT_EQ(lead(title.text("", s, 6u + 130u * kSecond, kWide)),
            "finishing: writing the last tree, writing the files, 2 min 10 s");
  // With a time left from the session's last tree, that is what it says; once
  // that has run out it says how long the stage has run.
  s.treeSecondsLeft = 40.0;
  EXPECT_EQ(lead(title.text("", s, 6u + 130u * kSecond, kWide)),
            "finishing: writing the last tree, writing the files, about 40 s left");
  s.treeSecondsLeft = 0.0;
  EXPECT_EQ(lead(title.text("", s, 6u + 130u * kSecond, kWide)),
            "finishing: writing the last tree, writing the files, 2 min 10 s");
  s.treeSecondsLeft.reset();
  s.step.clear();
  s.work = Work::Render;
  EXPECT_EQ(lead(title.text("", s, 6u + 131u * kSecond, kWide)), "finishing: snes_render, 0 s")
      << "a stage's time begins with the stage";
  EXPECT_EQ(lead(title.text("", s, 6u + 143u * kSecond, kWide)), "finishing: snes_render, 12 s");
  s.work = Work::Verify;
  EXPECT_EQ(lead(title.text("", s, 6u + 150u * kSecond, kWide)), "finishing: snes_verify, 0 s");
  EXPECT_EQ(lead(title.text("", s, 6u + 190u * kSecond, kWide)), "finishing: snes_verify, 40 s");
  s.work = Work::Done;
  EXPECT_EQ(lead(title.text("", s, 6u + 191u * kSecond, kWide)), "finishing: closing the buffer, 0 s");
  EXPECT_EQ(lead(title.text("", s, 6u + 194u * kSecond, kWide)), "finishing: closing the buffer, 3 s");

  // A tree from the middle of the session, still being made and checked while
  // the buffer is played: the buffer is what the close has left.
  LiveTitle middle;
  LiveStatus m;
  m.closing = true;
  m.buffer.held = 1'000'000'000u;
  m.work = Work::Tree;
  EXPECT_EQ(lead(middle.text("", m, 0u, kWide)), "finishing: 0 MB of 1.0 GB played, 0 %");
  m.buffer.held = 500'000'000u;
  m.work = Work::Render;
  EXPECT_EQ(lead(middle.text("", m, 1u, kWide)), "finishing: 500 MB of 1.0 GB played, 50 %");
  m.work = Work::Verify;
  EXPECT_EQ(lead(middle.text("", m, 2u, kWide)), "finishing: 500 MB of 1.0 GB played, 50 %");

  // A close with nothing in the buffer.
  LiveTitle empty;
  LiveStatus e;
  e.closing = true;
  EXPECT_EQ(lead(empty.text("", e, 0u, kWide)), "finishing: nothing left to play");
}

TEST_F(PlayerLiveDisassembly, TheTitlesRoomIsItsBarInCharactersLessTheNameAndItsDash) {
  EXPECT_EQ(titleCharacters(""), 0u);
  EXPECT_EQ(titleCharacters("Game"), 4u);
  // An e with an acute accent, a dash and a braille dot: two bytes, three and three.
  EXPECT_EQ(titleCharacters("\xC3\xA9\xE2\x80\x94\xE2\xA0\x8B"), 3u);
  EXPECT_EQ(titleRoom(700.0, 7.0, "Game"), 93u) << "a hundred characters, less the name's four and the dash's three";
  EXPECT_EQ(titleRoom(699.0, 7.0, "Game"), 92u) << "a part of a character is none";
  EXPECT_EQ(titleRoom(800.0, 8.0, "Game"), 93u);
  EXPECT_EQ(titleRoom(700.0, 7.0, "\xC3\xA9"), 96u) << "the name is counted in characters";
  EXPECT_EQ(titleRoom(77.0, 7.0, "Game"), 4u);
  EXPECT_EQ(titleRoom(49.0, 7.0, "Game"), 0u) << "the name and its dash fill the bar";
  EXPECT_EQ(titleRoom(42.0, 7.0, "Game"), 0u) << "and overflow it";
  EXPECT_EQ(titleRoom(0.0, 7.0, "Game"), 0u);
  EXPECT_EQ(titleRoom(-700.0, 7.0, ""), 0u);
  EXPECT_EQ(titleRoom(700.0, 0.0, ""), 0u);
  EXPECT_EQ(titleRoom(700.0, -7.0, ""), 0u);
  EXPECT_EQ(titleRoom(1e30, 1.0, ""), 999'999'997u) << "a width past any window's is a billion characters";
}

TEST_F(PlayerLiveDisassembly, TheSessionIsCountedAndSaidInOneLine) {
  LiveStatus s;
  s.buffer.memoryBytes = 1'000'000'000u;
  s.buffer.diskBytes = 64'000'000'000u;
  s.mostHeld = 412'000'000u;
  EXPECT_EQ(sessionText(s), "the buffer held at most 412 MB against 1.0 GB of RAM and 64.0 GB of files; 0 MB went "
                            "through its files; the game never stopped");
  s.buffer.memoryBytes = 4'000'000'000u;
  s.mostHeld = 4'100'000'000u;
  s.buffer.diskWritten = 2'600'000'000u;
  s.stops = 1u;
  s.stoppedNanos = 40'000'000'000u;
  EXPECT_EQ(sessionText(s), "the buffer held at most 4.1 GB against 4.0 GB of RAM and 64.0 GB of files; 2.6 GB went "
                            "through its files; the game stopped once for 40 s");
  s.stops = 2u;
  s.stoppedNanos = 100'000'000'000u;
  EXPECT_EQ(sessionText(s), "the buffer held at most 4.1 GB against 4.0 GB of RAM and 64.0 GB of files; 2.6 GB went "
                            "through its files; the game stopped 2 times for 1 min 40 s");
  // The snapshots a run of values took, before the stops, those kept in RAM
  // said where there are any.
  s.buffer.snapshotsTaken = 38u;
  s.buffer.snapshotFiles = 38u;
  s.buffer.snapshotFileBytes = 1'200'000'000u;
  s.buffer.snapshotBytes = 10'000'000'000u;
  EXPECT_EQ(sessionText(s), "the buffer held at most 4.1 GB against 4.0 GB of RAM and 64.0 GB of files; 2.6 GB went "
                            "through its files; 38 snapshots, 1.2 GB in files against 10.0 GB; the game stopped 2 "
                            "times for 1 min 40 s");
  s.buffer.snapshotsTaken = 1u;
  s.buffer.snapshotFiles = 0u;
  s.buffer.snapshotFileBytes = 0u;
  s.buffer.snapshotsInRam = 1u;
  s.buffer.snapshotBytes = 0u;
  EXPECT_EQ(sessionText(s), "the buffer held at most 4.1 GB against 4.0 GB of RAM and 64.0 GB of files; 2.6 GB went "
                            "through its files; 1 snapshot, 0 MB in files against 0 MB, 1 kept in RAM; the game "
                            "stopped 2 times for 1 min 40 s");
  s.buffer.snapshotsTaken = 0u;
  s.buffer.snapshotsInRam = 0u;

  // A session that stops at ceilings of five megabytes of RAM and no files.
  // With the blocks being written counted, the buffer holds more than 1.8 MB
  // of handed bytes whenever it stands at them.
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Lines lines;
  Plan watched;
  bool looked = false;
  watched.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (why != Stopped::AtLimit || pass != 0u || std::exchange(looked, true)) return;
    EXPECT_GT(live.status().mostHeld, 1'800'000u) << "kept at the look that found the ceilings";
    EXPECT_EQ(live.status().stops, 1u) << "counted as it begins";
  };
  const Played stopped = play(rom, root_ / "stopped", quiet(5'000'000, 0), hooksInto(lines), watched);
  ASSERT_TRUE(stopped.closing.has_value()) << stopped.error;
  EXPECT_TRUE(looked);
  ASSERT_GT(stopped.stops, 0u);
  EXPECT_EQ(stopped.last.stops, stopped.stops) << "every stop counted once";
  EXPECT_GT(stopped.last.stoppedNanos, 0u) << "and its time kept";
  EXPECT_GT(stopped.last.mostHeld, 1'800'000u);
  EXPECT_EQ(stopped.last.buffer.held, 0u) << "the close played it all, and the most it held stands";
  EXPECT_EQ(stopped.last.buffer.diskWritten, 0u) << "no files to write";

  // One that never reaches its ceilings.
  const Played free = play(rom, root_ / "free", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(free.closing.has_value()) << free.error;
  EXPECT_EQ(free.stops, 0u);
  EXPECT_EQ(free.last.stops, 0u);
  EXPECT_EQ(free.last.stoppedNanos, 0u);
  EXPECT_EQ(sessionText(free.last).rfind("the game never stopped"), sessionText(free.last).size() - 22u);
}

TEST_F(PlayerLiveDisassembly, ATreesTimeLeftIsWhatTheLastWrittenTreeSpentInItsSteps) {
  constexpr std::uint64_t kSecond = 1'000'000'000u;
  TreeSteps steps;
  EXPECT_FALSE(steps.secondsLeft(0u).has_value()) << "no tree yet";
  // The first tree: 10 s of tracing, 30 s of proving in two visits with 5 s
  // of booting between them, and 20 s of writing.
  steps.begin("tracing", 0u);
  EXPECT_FALSE(steps.secondsLeft(5u * kSecond).has_value()) << "no tree written to measure it against";
  steps.begin("proving", 10u * kSecond);
  steps.begin("proving", 12u * kSecond);  // told again while it runs: the same step
  steps.begin("booting", 25u * kSecond);
  steps.begin("proving", 30u * kSecond);  // returned to: one step
  steps.begin("writing", 45u * kSecond);
  steps.begin({}, 65u * kSecond);
  EXPECT_FALSE(steps.secondsLeft(65u * kSecond).has_value()) << "no step runs";
  steps.finished();
  EXPECT_FALSE(steps.secondsLeft(70u * kSecond).has_value()) << "between two trees";

  // The second tree, from a clock of its own.
  const std::uint64_t t = 1000u * kSecond;
  steps.begin("tracing", t);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t), 65.0) << "the whole of the last tree";
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 4u * kSecond), 61.0);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 10u * kSecond), 55.0);
  EXPECT_FALSE(steps.secondsLeft(t + 10u * kSecond + 1u).has_value())
      << "a step that has run longer than it did in the last tree is measured by nothing";
  EXPECT_FALSE(steps.secondsLeft(t + 14u * kSecond).has_value());
  steps.begin("proving", t + 14u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 24u * kSecond), 45.0) << "20 s of proving, the booting and the writing";
  steps.begin("booting", t + 24u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 26u * kSecond), 23.0) << "3 s of booting and the writing: proving came before";
  steps.begin("proving", t + 29u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 34u * kSecond), 35.0) << "back in proving: 15 s of it, booting done, the writing";
  steps.begin("lifting", t + 34u * kSecond);
  EXPECT_FALSE(steps.secondsLeft(t + 35u * kSecond).has_value()) << "a step the last tree did not have";
  steps.begin("writing", t + 40u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 45u * kSecond), 15.0);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(t + 60u * kSecond), 0.0) << "the last step, as long as it was";
  EXPECT_FALSE(steps.secondsLeft(t + 90u * kSecond).has_value()) << "and past that";

  // Given up, the second tree measures nothing: the next is held to the first.
  steps.givenUp();
  EXPECT_FALSE(steps.secondsLeft(t + 91u * kSecond).has_value());
  steps.begin("writing", 2000u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(2000u * kSecond + 5u * kSecond), 15.0);
  // Written, it becomes the measure: one step of 30 s.
  steps.begin({}, 2030u * kSecond);
  steps.finished();
  steps.begin("writing", 3000u * kSecond);
  EXPECT_DOUBLE_EQ(*steps.secondsLeft(3000u * kSecond + 10u * kSecond), 20.0);
  steps.begin("tracing", 3010u * kSecond);
  EXPECT_FALSE(steps.secondsLeft(3011u * kSecond).has_value()) << "the first tree's steps are gone with it";
}

TEST_F(PlayerLiveDisassembly, ATreeBegunInTheMiddleIsGivenUpAtTheClose) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveOptions options = quiet();
  options.treeIntervalNanos = 20'000'000;  // a look every 20 ms, so a tree begins while the game plays
  std::mutex mutex;
  std::vector<std::string> steps;
  std::atomic<bool> inside{false};
  std::atomic<bool> release{false};
  // The first tree is held at its first step until the close has begun.
  const auto step = [&](std::string_view name) {
    {
      std::lock_guard lock(mutex);
      steps.emplace_back(name);
    }
    if (!inside.exchange(true)) {
      while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  Plan plan;
  plan.cycles = 2u * kFrame;
  plan.playOn = [&](LiveDisassembly&) { return !inside.load(); };
  bool asked = false;
  plan.eachClosePass = [&](LiveDisassembly& live) {
    if (std::exchange(asked, true)) return;
    EXPECT_EQ(live.status().step, "tracing") << "the status says the step the tree is at";
    EXPECT_EQ(live.status().stepNumber, 1u)
        << "the close is at its first step, playing the buffer, and counts no step of a tree from the middle of the "
           "session";
    release = true;
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, {}, step), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_EQ(lines.count("quit during a mid-session tree: skipped it"), 1u);
  EXPECT_EQ(lines.count("tree: "), 1u) << "the last tree alone was written";
  EXPECT_EQ(played.trees, 1u);
  EXPECT_EQ(played.last.step, "") << "no step once the trees are done";
  // The tree given up went no further than the step it was at when the close
  // was asked for; the last tree went through every step, the files after the
  // disassembly's own and the session's record after the files.
  std::lock_guard lock(mutex);
  ASSERT_GE(steps.size(), 9u);
  EXPECT_EQ(steps[0], "tracing");
  EXPECT_EQ(steps[1], "") << "given up there: its steps over";
  EXPECT_EQ(steps[2], "ending the run") << "the last tree, from its first step: the run's end";
  EXPECT_EQ(steps[3], "tracing");
  EXPECT_EQ(steps[4], "proving what every path reaches");
  const std::vector<std::string> end(steps.end() - 5, steps.end());
  EXPECT_EQ(end, (std::vector<std::string>{"lifting the files", "drawing the previews", "writing the files",
                                           "compressing the run's record", ""}));
}

TEST_F(PlayerLiveDisassembly, TheStatusSaysWhatATreeHasLeftByTheLastTreesSteps) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveOptions options = quiet();
  options.treeIntervalNanos = 20'000'000;
  std::atomic<unsigned> ended{0};   // trees whose steps are over
  std::atomic<bool> inside{false};
  std::atomic<bool> release{false};
  // The first tree spends two seconds in its first step; the second is held
  // in the same step, where the first one's two seconds are its measure.
  const auto step = [&](std::string_view name) {
    if (name.empty()) {
      ++ended;
      return;
    }
    if (name != "tracing") return;
    if (ended == 0u) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
    } else if (!inside.exchange(true)) {
      while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  Plan plan;
  plan.cycles = 2u * kFrame;
  // The game is held still until the first tree is written, so there is more
  // for the run to find after it and a second tree begins.
  bool waited = false;
  plan.afterEachRun = [&](LiveDisassembly&, std::uint64_t) {
    if (std::exchange(waited, true)) return;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (ended == 0u && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  plan.playOn = [&](LiveDisassembly&) { return !inside.load(); };
  bool asked = false;
  plan.eachClosePass = [&](LiveDisassembly& live) {
    if (std::exchange(asked, true)) return;
    const LiveStatus s = live.status();
    EXPECT_EQ(s.step, "tracing");
    EXPECT_TRUE(s.treeSecondsLeft.has_value()) << "the first tree is its measure";
    if (s.treeSecondsLeft) {
      EXPECT_GT(*s.treeSecondsLeft, 0.5) << "most of the first tree's two seconds of tracing, and its other steps";
    }
    release = true;
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, {}, step), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_TRUE(asked);
  EXPECT_FALSE(played.last.treeSecondsLeft.has_value()) << "no tree is being made";
}

// The close asked for as a tree from the middle begins writing its files: it
// writes none, and the last tree is the one written.
TEST_F(PlayerLiveDisassembly, ATreeGivenUpAsItsFilesBeginWritesNone) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveOptions options = quiet();
  options.treeIntervalNanos = 20'000'000;
  std::atomic<bool> inside{false};
  std::atomic<bool> release{false};
  const auto step = [&](std::string_view name) {
    if (name != "writing the files" || inside.exchange(true)) return;
    while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  Plan plan;
  plan.cycles = 2u * kFrame;
  plan.playOn = [&](LiveDisassembly&) { return !inside.load(); };
  plan.eachClosePass = [&](LiveDisassembly&) { release = true; };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, {}, step), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_EQ(lines.count("quit during a mid-session tree: skipped it"), 1u);
  EXPECT_EQ(lines.count("tree: "), 1u) << "the last tree alone was written";
  EXPECT_EQ(played.trees, 1u);
}

TEST_F(PlayerLiveDisassembly, TheCommandsOfATreeFromTheMiddleStopAtTheClose) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveOptions options = quiet();
  options.treeIntervalNanos = 20'000'000;
  options.commands = commandsIn(root_ / "commands", true, true);
  std::mutex mutex;
  std::vector<std::size_t> asked;  // each command asked for, by how many arguments it was handed
  std::atomic<bool> inside{false};
  std::atomic<bool> release{false};
  // The first tree's `snes_render` is held until the close has begun.
  const auto run = [&](const std::vector<std::string>& arguments, bool) -> std::optional<int> {
    {
      std::lock_guard lock(mutex);
      asked.push_back(arguments.size());
    }
    if (!inside.exchange(true)) {
      while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
  };
  Plan plan;
  plan.cycles = 2u * kFrame;
  plan.playOn = [&](LiveDisassembly&) { return !inside.load(); };
  plan.eachClosePass = [&](LiveDisassembly&) { release = true; };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_EQ(played.trees, 2u) << "the tree from the middle was written, and the last";
  // The first tree's render, held; its verify is not begun; then the last tree's two.
  std::lock_guard lock(mutex);
  EXPECT_EQ(asked, (std::vector<std::size_t>{2u, 2u, 3u}));
}

TEST_F(PlayerLiveDisassembly, ANewTreeBeginsOnlyWhenTheRunHasFoundMore) {
  // A cartridge that spins in one place from its first instruction.
  std::vector<std::uint8_t> idle = examples::loRomImage(1);
  examples::put(idle, 0x0000u, {0x80u, 0xFEu});  // $8000 BRA $8000
  LiveOptions options = quiet();
  options.treeIntervalNanos = 20'000'000;  // a look every 20 ms
  Plan plan;
  plan.cycles = 20u * kFrame;
  std::optional<std::size_t> treesBegunWhileIdle;
  // The run plays the records of every run of the game but the newest, which it
  // takes up with the run after it: `handed` is where the game stood one run back.
  std::uint64_t handed = 0;
  std::uint64_t newest = 0;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    handed = newest;
    newest = live.status().buffer.hostMaster;
  };
  plan.playOn = [&](LiveDisassembly& live) {
    // The game holds at its twentieth frame, and the run's threads play all
    // they were handed. A look of all of it either finds nothing the newest
    // tree lacks or makes a tree of it, and the look after that one finds
    // nothing new; the wait is for a look of all of it that made no tree. A
    // look under way as the run catches up may have taken a part of it, so the
    // look that counts is the second one after.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    std::optional<std::uint64_t> from;
    std::size_t treesAt = 0;
    for (;;) {
      const LiveStatus s = live.status();
      if (s.work == Work::Watching) {
        if (!from && s.buffer.playedMaster == handed) {
          from = s.looks;
          treesAt = s.trees;
        } else if (from && s.looks >= *from + 2u) {
          if (s.trees == treesAt) break;
          from = s.looks;
          treesAt = s.trees;
        }
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        ADD_FAILURE() << "no look of the whole run within a minute: played " << s.buffer.playedMaster << " of "
                      << handed << ", " << s.looks << " looks";
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // A look every 20 ms for a second, and none begins a tree.
    const LiveStatus before = live.status();
    const auto idleUntil = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < idleUntil) {
      EXPECT_EQ(live.status().work, Work::Watching) << "a look with nothing new found began a tree";
      if (live.status().work != Work::Watching) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const LiveStatus after = live.status();
    EXPECT_GT(after.looks, before.looks) << "the thread went on looking";
    treesBegunWhileIdle = after.trees - before.trees;
    return false;
  };
  Lines lines;
  const Played played = play(idle, root_ / "live", options, hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_TRUE(treesBegunWhileIdle.has_value());
  EXPECT_EQ(*treesBegunWhileIdle, 0u) << "the looks after a tree of the whole run found nothing new";

  // The moving cartridge finds its transfers at reset and its handler's at the
  // first vertical blank. The game holds after its first quarter frame until the
  // thread has begun a tree, which is then of a run short of that blank: a tree
  // in the middle, then another once the run finds the handler's.
  std::filesystem::remove_all(root_ / "live");
  Plan moving;
  moving.cycles = 2u * kFrame;
  moving.afterEachRun = [](LiveDisassembly& live, std::uint64_t) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (live.status().trees == 0u && live.status().work != Work::Tree &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  moving.playOn = [](LiveDisassembly& live) { return live.status().trees < 2u; };
  LiveOptions often = quiet();
  often.treeIntervalNanos = 0;
  const Played more = play(examples::movingImage(), root_ / "live", often, hooksInto(lines), moving);
  ASSERT_TRUE(more.closing.has_value()) << more.error;
  EXPECT_GE(more.trees, 3u);
}

TEST_F(PlayerLiveDisassembly, AResetInTheMiddleIsTheReferencesReset) {
  const std::vector<std::uint8_t> rom = disasm::resettingImage();
  Plan plan;
  plan.cycles = 6u * kFrame;
  plan.resetAt = 3u * kFrame;
  referenceTree(rom, root_ / "reference", plan);
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  expectSameTree(root_ / "live", root_ / "reference", "a reset in the middle");
}

TEST_F(PlayerLiveDisassembly, ASecondSessionKeepsWhatTheFirstReached) {
  // The dispatching cartridge jumps through a table its run reads.
  const std::vector<std::uint8_t> rom = examples::dispatchingImage();
  Lines lines;
  const Played first = play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  const auto reachedIn = [&](const std::filesystem::path& directory) {
    std::ifstream in(directory / "project.snagifest", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    const std::optional<disasm::ManifestInput> manifest = disasm::parseManifest(text, error);
    EXPECT_TRUE(manifest.has_value()) << error;
    std::vector<disasm::Address> targets;
    if (manifest) {
      for (const disasm::ReachedTarget& r : manifest->reached) targets.push_back(r.target);
    }
    return targets;
  };
  const std::vector<disasm::Address> before = reachedIn(root_ / "live");
  ASSERT_FALSE(before.empty()) << "the first session reached indirect targets";
  bool found = false;
  std::size_t entries = 0;
  std::size_t files = 0;
  std::string error;
  ASSERT_TRUE(LiveDisassembly::readable(rom, root_ / "live", found, entries, files, error)) << error;
  EXPECT_TRUE(found);
  EXPECT_GT(files, 0u);
  // A shorter second session, under the same script.
  Plan shorter;
  shorter.cycles = 2u * kFrame;
  const Played second = play(rom, root_ / "live", quiet(), hooksInto(lines), shorter);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  const std::vector<disasm::Address> after = reachedIn(root_ / "live");
  for (const disasm::Address target : before) {
    EXPECT_NE(std::find(after.begin(), after.end(), target), after.end()) << "kept: " << target;
  }
}

TEST_F(PlayerLiveDisassembly, ADirectoryWrittenForAnotherImageIsRefused) {
  Lines lines;
  Plan plan;
  plan.cycles = kFrame;
  const Played played = play(examples::movingImage(), root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  bool found = false;
  std::size_t entries = 0;
  std::size_t files = 0;
  std::string error;
  // An image of three banks, where the tree was written for one of one bank.
  EXPECT_FALSE(LiveDisassembly::readable(examples::threeBankImage(), root_ / "live", found, entries, files, error));
  EXPECT_TRUE(found);
  EXPECT_NE(error.find((root_ / "live" / "project.snagifest").string()), std::string::npos) << error;
  EXPECT_TRUE(LiveDisassembly::readable(examples::threeBankImage(), root_ / "empty", found, entries, files, error));
  EXPECT_FALSE(found) << "a directory with no manifest takes any image";
}

// The check the player makes before its window opens reads a record only as far
// as its head; the whole of it is read on the tree's thread, said as it goes.
TEST_F(PlayerLiveDisassembly, TheCheckBeforeTheWindowReadsNoMoreOfARecordThanItsHead) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Lines lines;
  Plan plan;
  plan.cycles = kFrame;
  const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  const std::filesystem::path record = root_ / "live" / "runs" / "0001.snagrun.zst";
  ASSERT_TRUE(std::filesystem::exists(record));
  // Bytes past the record's frame: a whole read refuses them, and a read of the
  // head never reaches them.
  {
    std::ofstream out(record, std::ios::binary | std::ios::app);
    out << "not a frame";
  }
  bool found = false;
  std::size_t entries = 0;
  std::size_t files = 0;
  std::string error;
  EXPECT_TRUE(LiveDisassembly::readable(rom, root_ / "live", found, entries, files, error)) << error;
  EXPECT_TRUE(found);
  bool wholeFound = false;
  std::string wholeError;
  EXPECT_FALSE(disasm::treeRequest(rom, root_ / "live", wholeFound, wholeError).has_value())
      << "a whole read refuses the record";
}

TEST_F(PlayerLiveDisassembly, TheTwoCommandsRunAfterEachTreeLoweredWhileTheGamePlays) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  struct Asked {
    std::vector<std::string> arguments;
    bool lowered = false;
  };
  std::mutex mutex;
  std::vector<Asked> asked;
  const auto run = [&](const std::vector<std::string>& arguments, bool lowered) -> std::optional<int> {
    std::lock_guard lock(mutex);
    asked.push_back(Asked{.arguments = arguments, .lowered = lowered});
    return 0;
  };
  LiveOptions options = quiet();
  options.commands = commandsIn(root_ / "commands", true, true);
  options.image = root_ / "game.sfc";
  options.treeIntervalNanos = 0;
  Plan plan;
  plan.cycles = 2u * kFrame;
  // Playing until a tree in the middle has had both its commands run.
  plan.playOn = [&](LiveDisassembly&) {
    std::lock_guard lock(mutex);
    return asked.size() < 2u;
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_EQ(asked.size(), 2u * played.trees);
  ASSERT_GE(played.trees, 2u);
  const std::string live = (root_ / "live").string();
  for (std::size_t i = 0; i < asked.size(); i += 2u) {
    EXPECT_NE(asked[i].arguments.at(0).find("snes_render"), std::string::npos);
    EXPECT_EQ(asked[i].arguments, (std::vector<std::string>{asked[i].arguments.at(0), live}));
    EXPECT_NE(asked[i + 1u].arguments.at(0).find("snes_verify"), std::string::npos);
    EXPECT_EQ(asked[i + 1u].arguments,
              (std::vector<std::string>{asked[i + 1u].arguments.at(0), live, options.image.string()}));
  }
  EXPECT_TRUE(asked.front().lowered) << "a tree in the middle, the game playing";
  EXPECT_FALSE(asked.back().lowered) << "the closing tree's";
}

// A host's closing step runs once, after the last tree's two commands, handed
// that tree's summary, and the close names it while it runs: the status, the
// count of the close's steps, the title and the line a request to close is
// answered with. The status keeps the last tree written, a tree in the middle's
// before the close.
TEST_F(PlayerLiveDisassembly, TheHostsClosingStepRunsLastNamedAndTheLastTreeIsKept) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  std::mutex mutex;
  std::vector<std::string> order;
  std::vector<TreeSummary> handed;
  const auto run = [&](const std::vector<std::string>& arguments, bool) -> std::optional<int> {
    std::lock_guard lock(mutex);
    order.push_back(arguments.at(0).find("snes_render") != std::string::npos ? "snes_render" : "snes_verify");
    return 0;
  };
  LiveOptions options = quiet();
  options.commands = commandsIn(root_ / "commands", true, true);
  options.image = root_ / "game.sfc";
  options.treeIntervalNanos = 0;
  options.closingStepName = "committing the session";
  options.closingStep = [&](const TreeSummary& last) {
    {
      std::lock_guard lock(mutex);
      order.emplace_back("closing step");
      handed.push_back(last);
    }
    // Long enough for the close's passes to see it.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  };
  Plan plan;
  plan.cycles = 2u * kFrame;
  std::optional<TreeSummary> middle;
  plan.playOn = [&](LiveDisassembly& live) {
    middle = live.status().lastTree;
    return !middle.has_value();
  };
  bool named = false;
  std::size_t stepNumber = 0;
  std::size_t stepsTotal = 0;
  std::string title;
  std::string answer;
  Lines lines;
  plan.eachClosePass = [&](LiveDisassembly& live) {
    const LiveStatus s = live.status();
    if (s.work != Work::Host || named) return;
    named = true;
    EXPECT_EQ(s.step, "committing the session");
    stepNumber = s.stepNumber;
    stepsTotal = s.stepsTotal;
    LiveTitle text;
    title = text.text("", s, nowNanos(), kWide);
    live.closeAsked("kill");
  };
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_TRUE(middle.has_value()) << "a tree in the middle is in the status";
  EXPECT_GT(middle->files, 0u);
  ASSERT_EQ(handed.size(), 1u) << "once, at the close";
  EXPECT_EQ(handed.front().files, played.closing->files);
  EXPECT_EQ(handed.front().instructions, played.closing->instructions);
  EXPECT_EQ(handed.front().entries, played.closing->entries);
  ASSERT_GE(order.size(), 3u);
  EXPECT_EQ(std::vector<std::string>(order.end() - 3, order.end()),
            (std::vector<std::string>{"snes_render", "snes_verify", "closing step"}));
  EXPECT_TRUE(named) << "the close named the step while it ran";
  EXPECT_EQ(stepNumber + 1u, stepsTotal) << "the step before the buffer's close";
  EXPECT_EQ(title.rfind("finishing: committing the session, ", 0), 0u) << title;
  EXPECT_EQ(lines.count("still finishing the disassembly: committing the session"), 1u);
  ASSERT_TRUE(played.last.lastTree.has_value());
  EXPECT_EQ(played.last.lastTree->files, played.closing->files);
  EXPECT_EQ(played.last.lastTree->instructions, played.closing->instructions);
  EXPECT_EQ(played.last.work, Work::Done) << "the step left the close to finish";
}

TEST_F(PlayerLiveDisassembly, AnAbsentCommandIsSaidOnceAndAFailingOneEachTime) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  std::atomic<unsigned> runs{0};
  const auto run = [&](const std::vector<std::string>&, bool) -> std::optional<int> {
    ++runs;
    return 3;
  };
  LiveOptions options = quiet();
  options.commands = commandsIn(root_ / "commands", false, true);  // snes_render is not there
  options.image = root_ / "game.sfc";
  options.treeIntervalNanos = 0;
  Plan plan;
  plan.cycles = 2u * kFrame;
  plan.playOn = [&](LiveDisassembly&) { return runs.load() < 2u; };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_GE(played.trees, 3u);
  EXPECT_EQ(runs.load(), played.trees) << "snes_verify alone ran, after each tree";
  EXPECT_EQ(lines.count("snes_render is not beside the player; run it over the tree by hand: snes_render " +
                        (root_ / "live").string()),
            1u);
  EXPECT_EQ(lines.count("snes_verify exited 3"), played.trees);
}

TEST_F(PlayerLiveDisassembly, ARequestToCloseDuringTheCloseIsAnsweredAndEndsNothing) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  std::atomic<bool> release{false};
  std::atomic<bool> inside{false};
  const auto run = [&](const std::vector<std::string>& arguments, bool) -> std::optional<int> {
    if (arguments.size() == 2u) {
      inside = true;
      while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return 0;
  };
  LiveOptions options = quiet();
  options.commands = commandsIn(root_ / "commands", true, true);
  Plan plan;
  plan.cycles = 2u * kFrame;
  unsigned answered = 0;
  plan.eachClosePass = [&](LiveDisassembly& live) {
    if (inside && answered < 2u) {
      ++answered;
      live.closeAsked("kill -9 4242");
      EXPECT_FALSE(live.closed()) << "a request ends nothing";
      EXPECT_EQ(live.statusText(), "finishing the disassembly, snes_render is running");
      if (answered == 2u) release = true;
    }
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines, run), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_EQ(answered, 2u);
  EXPECT_EQ(lines.count("still finishing the disassembly: snes_render is running. It ends by itself when that is "
                        "done; kill -9 4242 ends it without the last tree"),
            2u);
}

TEST_F(PlayerLiveDisassembly, TheStatusSaysWhereTheStopStands) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Plan plan;
  bool seen = false;
  bool raisedSeen = false;
  bool loweredAgain = false;
  // Within a wait of `done`.
  const auto soon = [&](auto done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return done();
  };
  plan.afterStop = [&](LiveDisassembly& live) {
    if (!seen || loweredAgain) return;
    loweredAgain = true;
    // The pool's two, the sound thread and the two streams', lowered again; the
    // thread that plays the main CPU's blocks is never lowered.
    EXPECT_TRUE(soon([&] { return live.status().buffer.threadsLowered == 5u; })) << "the run lowered once the game runs";
  };
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (seen || why != Stopped::AtLimit) return;
    if (!raisedSeen) {
      raisedSeen = true;
      EXPECT_TRUE(soon([&] { return live.status().buffer.threadsLowered == 0u; })) << "the run raised while stopped";
    }
    const LiveStatus s = live.status();
    EXPECT_EQ(s.stopped, Stopped::AtLimit);
    EXPECT_FALSE(s.closing);
    EXPECT_EQ(s.ceiling, 3'000'000u);
    EXPECT_EQ(s.resumeLevel, 1'500'000u);
    EXPECT_FALSE(s.secondsToResume.has_value()) << "under hold the stop has no end to count to";
    EXPECT_EQ(s.pause, (PauseSettings{.resumePercent = 50, .hold = true}));
    EXPECT_EQ(s.buffer.threads, 2u);
    EXPECT_EQ(live.statusText().rfind("stopped, ", 0), 0u) << live.statusText();
    EXPECT_NE(live.statusText().find(", the pause chord resumes"), std::string::npos) << live.statusText();
    if (pass >= 5u) {
      seen = true;
      live.setPauseSettings({.resumePercent = 50, .hold = false});
      const LiveStatus free = live.status();
      EXPECT_FALSE(free.pause.hold);
      ASSERT_TRUE(free.secondsToResume.has_value() || free.buffer.held > free.resumeLevel);
      live.togglePause();
    }
  };
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    if (live.status().stopped == Stopped::No) {
      EXPECT_EQ(live.statusText(), "") << "nothing to say while the game runs";
    }
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(3'000'000, 0, {.resumePercent = 50, .hold = true}),
                             hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_TRUE(seen);
}

TEST_F(PlayerLiveDisassembly, TheBuffersDirectoryGoesAtTheClose) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Plan plan;
  bool there = false;
  plan.afterEachRun = [&](LiveDisassembly&, std::uint64_t) {
    there = there || std::filesystem::exists(root_ / "live" / "buffer");
  };
  bool goneAtClose = false;
  plan.afterClose = [&](LiveDisassembly&) { goneAtClose = !std::filesystem::exists(root_ / "live" / "buffer"); };
  Lines lines;
  const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  EXPECT_TRUE(there) << "the buffer is under the tree while the game plays";
  EXPECT_TRUE(goneAtClose) << "the close removes it, before the class goes";
}

TEST_F(PlayerLiveDisassembly, TheTreeIsTheSameUnderEitherMachineThreadAndBoth) {
  const std::vector<std::uint8_t> rom = examples::drawingImage();
  referenceTree(rom, root_ / "reference", Plan{});
  for (const bool audioThread : {false, true}) {
    for (const bool pictureThread : {false, true}) {
      if (!audioThread && !pictureThread) continue;
      const std::string what = std::string("audio thread ") + (audioThread ? "on" : "off") + ", picture thread " +
                               (pictureThread ? "on" : "off");
      std::filesystem::remove_all(root_ / "live");
      Plan plan;
      plan.audioThread = audioThread;
      plan.pictureThread = pictureThread;
      Lines lines;
      const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
      ASSERT_TRUE(played.closing.has_value()) << what << ": " << played.error;
      expectSameTree(root_ / "live", root_ / "reference", what);
    }
  }
}

TEST_F(PlayerLiveDisassembly, OnlyTheClosingTreeKeepsTheSessionsRunAsARecord) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveOptions options = quiet();
  options.treeIntervalNanos = 0;
  Plan plan;
  bool waited = false;
  bool recordInTheMiddle = true;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    if (waited) return;
    waited = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (live.status().trees == 0u && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    recordInTheMiddle = std::filesystem::exists(root_ / "live" / "runs");
  };
  Lines lines;
  const Played played = play(rom, root_ / "live", options, hooksInto(lines), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  ASSERT_GE(played.trees, 2u) << "a tree from the middle, and the closing tree";
  EXPECT_FALSE(recordInTheMiddle) << "a tree from the middle keeps no record";
  std::vector<std::string> records;
  for (const auto& [name, bytes] : filesUnder(root_ / "live")) {
    if (name.rfind("runs/", 0) == 0) records.push_back(name);
  }
  EXPECT_EQ(records, std::vector<std::string>{"runs/0001.snagrun.zst"});
}

TEST_F(PlayerLiveDisassembly, ASecondSessionsFirstTreeHoldsWhatOnlyTheFirstSessionFound) {
  // The dispatching cartridge jumps through a table its run reads; a quarter
  // frame of a second session reaches none of it.
  const std::vector<std::uint8_t> rom = examples::dispatchingImage();
  Lines lines;
  const Played first = play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  const auto manifestIn = [&](const std::filesystem::path& directory) {
    std::ifstream in(directory / "project.snagifest", std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  const auto linesOf = [](const std::string& text, const std::string& kind) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
      if (line.rfind(kind + " ", 0) == 0) out.push_back(line.substr(0, line.find(' ', line.find_first_not_of(' ', kind.size()))));
    }
    return out;
  };
  const std::string before = manifestIn(root_ / "live");
  const std::vector<std::string> reached = linesOf(before, "reached");
  const std::vector<std::string> seen = linesOf(before, "seen");
  ASSERT_FALSE(reached.empty());
  ASSERT_FALSE(seen.empty());

  LiveOptions options = quiet();
  options.treeIntervalNanos = 0;
  Plan plan;
  plan.cycles = 2u * kFrame;
  std::string firstTree;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    if (!firstTree.empty()) return;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (live.status().trees == 0u && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    firstTree = manifestIn(root_ / "live");
  };
  const Played second = play(rom, root_ / "live", options, hooksInto(lines), plan);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  ASSERT_FALSE(firstTree.empty());
  const std::vector<std::string> reachedThen = linesOf(firstTree, "reached");
  const std::vector<std::string> seenThen = linesOf(firstTree, "seen");
  for (const std::string& line : reached) {
    EXPECT_NE(std::find(reachedThen.begin(), reachedThen.end(), line), reachedThen.end()) << line;
  }
  // A site the run saw the registers at is kept by the records alone: no
  // manifest line of the kind is read back.
  for (const std::string& line : seen) {
    EXPECT_NE(std::find(seenThen.begin(), seenThen.end(), line), seenThen.end()) << line;
  }
  EXPECT_EQ(filesUnder(root_ / "live").count("runs/0002.snagrun.zst"), 1u) << "each session keeps its run";
  // Each session's record is said as it is compressed and kept, and the second
  // session says the first's as it is decompressed and read.
  EXPECT_EQ(lines.count("compressing the run's record"), 2u);
  EXPECT_EQ(lines.count("kept the session's run as runs/0001.snagrun.zst ("), 1u);
  EXPECT_EQ(lines.count("kept the session's run as runs/0002.snagrun.zst ("), 1u);
  EXPECT_EQ(lines.count("decompressing runs/0001.snagrun.zst ("), 1u);
  EXPECT_EQ(lines.count("read 1 run record in "), 1u);

  // The second session again: its run is the one the second record holds, and
  // no file is written for it. While a record is read, the status says so: the
  // first record's step is held until the game's thread has looked.
  Plan again;
  again.cycles = 2u * kFrame;
  std::atomic<bool> reading{false};
  std::atomic<bool> looked{false};
  std::string readingStep;
  const auto step = [&](std::string_view name) {
    if (name.rfind("decompressing runs/0001", 0) != 0) return;
    reading = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (!looked && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  Work seenWork = Work::Watching;
  // The game's thread looks after each run of the game and on each pass of a
  // stop: the session opens with the game stopped, and the reading may begin
  // before the first run's look or after it, inside that stop.
  const auto lookWhileReading = [&](LiveDisassembly& live) {
    if (!reading || looked) return;
    const LiveStatus status = live.status();
    seenWork = status.work;
    readingStep = status.step;
    looked = true;
  };
  again.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) { lookWhileReading(live); };
  again.eachStopPass = [&](LiveDisassembly& live, Stopped, unsigned) { lookWhileReading(live); };
  const Played third = play(rom, root_ / "live", quiet(), hooksInto(lines, {}, step), again);
  EXPECT_TRUE(seenWork == Work::Records) << "the status says the records are being read";
  EXPECT_EQ(readingStep.rfind("decompressing runs/0001.snagrun.zst (", 0), 0u) << readingStep;
  ASSERT_TRUE(third.closing.has_value()) << third.error;
  EXPECT_EQ(lines.count("the session's run is already kept as runs/0002.snagrun.zst ("), 1u);
  EXPECT_EQ(lines.count("read 2 run records in "), 1u);
  EXPECT_EQ(filesUnder(root_ / "live").count("runs/0003.snagrun.zst"), 0u);
}

// Two sessions of a cartridge whose routines the toolkit runs, into one
// directory, stepped as the toolkit's run steps: the first session's tree has
// no plan when it opens and holds no value; the second's closing tree is the
// tree `snes_disasm` writes from its own run of the same script, in every file
// but those under `runs/`.
TEST_F(PlayerLiveDisassembly, ASecondSessionsTreeIsTheToolkitsTree) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const std::uint64_t cycles = 12u * kFrame;
  Lines lines;
  LiveDisassembly* firstBound = nullptr;
  std::atomic<bool> firstPlanned{false};
  const auto firstStep = [&](std::string_view) {
    if (firstBound != nullptr && firstBound->status().work == Work::Plan) firstPlanned = true;
  };
  const Played first =
      steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines, {}, firstStep), cycles, &firstBound);
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  EXPECT_FALSE(firstPlanned) << "a directory with no record makes no plan";
  EXPECT_EQ(enumeratedLines(manifestOf(root_ / "live")), 0u) << "the first session opens with no plan";
  EXPECT_EQ(first.last.buffer.snapshotsTaken, 0u);
  const std::map<std::string, std::string> firstFiles = filesUnder(root_ / "live");
  const Played second = steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), cycles);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  EXPECT_GT(second.last.buffer.snapshotsTaken, 0u);
  EXPECT_EQ(second.last.buffer.snapshotsRefused, 0u);
  EXPECT_GT(enumeratedLines(manifestOf(root_ / "live")), 0u) << "the second session runs the values";
  toolkitTree(rom, root_ / "toolkit", cycles);
  expectSameTreeButRuns(root_ / "live", root_ / "toolkit", firstFiles, "the second session's closing tree");
}

// Before a second session's first tree the tree's thread makes the plan: the
// status says `Plan`, the step hook is told the disassembly's steps from
// `tracing`, and the title names the planning; a tree from the middle of the
// session holds the values run from the play, from the snapshots in files under the buffer's
// directory, which are gone once the session closes.
TEST_F(PlayerLiveDisassembly, TheSessionPlansBeforeItsFirstTreeAndItsTreesRunTheValues) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const std::uint64_t cycles = 12u * kFrame;
  Lines lines;
  ASSERT_TRUE(steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), cycles).closing.has_value());

  std::mutex mutex;
  std::vector<std::string> steps;
  std::vector<Work> works;
  std::vector<std::string> titles;
  LiveDisassembly* bound = nullptr;
  std::atomic<bool> treeBegun{false};
  const auto step = [&](std::string_view name) {
    if (bound == nullptr || name.empty()) return;
    const LiveStatus status = bound->status();
    LiveTitle title;
    std::lock_guard lock(mutex);
    if (status.trees == 0u && status.work != Work::Records && status.work != Work::Tree && !treeBegun) {
      steps.emplace_back(name);
      works.push_back(status.work);
      titles.push_back(title.text("60.0 fps", status, nowNanos(), kWide));
    }
    if (status.work == Work::Tree) treeBegun = true;
  };
  LiveOptions options = quiet();
  options.treeIntervalNanos = 1'000'000u;
  std::string middle;
  disasm::BufferedRun::Progress atTree;
  bool snapshotFilesThere = false;
  const Played second = steppedPlay(rom, root_ / "live", options, hooksInto(lines, {}, step), cycles, &bound,
                                    [&](LiveDisassembly& live) {
                                      const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
                                      while (std::chrono::steady_clock::now() < deadline) {
                                        if (live.status().trees != 0u) {
                                          middle = manifestOf(root_ / "live");
                                          if (enumeratedLines(middle) != 0u) {
                                            atTree = live.status().buffer;
                                            snapshotFilesThere = std::filesystem::exists(
                                                root_ / "live" / "buffer" / "snapshots" / "1.snagsnap");
                                            break;
                                          }
                                        }
                                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                                      }
                                    });
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  std::lock_guard lock(mutex);
  ASSERT_FALSE(steps.empty());
  EXPECT_EQ(steps.front(), "tracing") << "the plan's disassembly begins with the trace";
  bool planned = false;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    if (works[i] != Work::Plan) continue;
    planned = true;
    EXPECT_NE(titles[i].find(kDash + "planning the routines to run, " + steps[i] + kDash), std::string::npos)
        << titles[i];
  }
  EXPECT_TRUE(planned) << "the status passes through Plan";
  // The plan's disassembly boots no sound program and stops as the lift begins.
  for (std::size_t i = 0; i < steps.size(); ++i) {
    if (works[i] != Work::Plan) continue;
    EXPECT_EQ(steps[i].rfind("booting the sound program", 0), std::string::npos) << steps[i];
    EXPECT_NE(steps[i], "drawing the previews");
  }
  EXPECT_NE(std::find(steps.begin(), steps.end(), "lifting the files"), steps.end()) << "the plan reaches the lift";
  EXPECT_GT(enumeratedLines(middle), 0u) << "a tree from the middle of the session runs the values";
  EXPECT_GT(atTree.snapshotFiles, 0u) << "the snapshots the tree ran from are in files";
  EXPECT_EQ(atTree.snapshotsInRam, 0u);
  EXPECT_GT(atTree.snapshotFileBytes, 0u);
  EXPECT_EQ(atTree.snapshotBytes, options.snapshotBytes);
  EXPECT_TRUE(snapshotFilesThere);
  EXPECT_EQ(second.last.buffer.snapshotFiles, second.last.buffer.snapshotsTaken);
  EXPECT_FALSE(std::filesystem::exists(root_ / "live" / "buffer" / "snapshots")) << "the files went at the close";
}

// A directory the session cannot read hands the run an empty plan: the game's
// records are played, and the error is said once, by the closing tree.
TEST_F(PlayerLiveDisassembly, AnUnreadableDirectoryPlaysWithAnEmptyPlan) {
  Lines lines;
  ASSERT_TRUE(steppedPlay(examples::movingImage(), root_ / "live", quiet(), hooksInto(lines), kFrame).closing.has_value());
  std::uint64_t played = 0;
  // An image of three banks, where the tree was written for one of one bank.
  const Played other = steppedPlay(examples::threeBankImage(), root_ / "live", quiet(), hooksInto(lines), 4u * kFrame,
                                   nullptr, [&](LiveDisassembly& live) {
                                     const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
                                     while (live.status().buffer.playedMaster == 0u &&
                                            std::chrono::steady_clock::now() < deadline) {
                                       std::this_thread::sleep_for(std::chrono::milliseconds(5));
                                     }
                                     played = live.status().buffer.playedMaster;
                                   });
  EXPECT_FALSE(other.closing.has_value());
  EXPECT_GT(played, 0u) << "the run plays with an empty plan";
  std::lock_guard lock(lines.mutex);
  const std::string manifest = (root_ / "live" / "project.snagifest").string();
  EXPECT_EQ(std::count_if(lines.always.begin(), lines.always.end(),
                          [&](const std::string& line) { return line.find(manifest) != std::string::npos; }),
            1) << "said once";
}

// A close asked while the plan is made says what is left, in the status line
// and in the answer to a request to close; the plan stops at its next step and
// the last tree follows.
TEST_F(PlayerLiveDisassembly, ACloseWhileThePlanIsMadeSaysSo) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  Lines lines;
  ASSERT_TRUE(steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), 4u * kFrame).closing.has_value());

  LiveDisassembly* bound = nullptr;
  std::atomic<bool> planning{false};
  std::atomic<bool> release{false};
  std::mutex mutex;
  std::vector<std::string> afterHeld;  // the plan's steps once the close was asked
  const auto step = [&](std::string_view name) {
    if (bound == nullptr || name.empty() || bound->status().work != Work::Plan) return;
    if (planning) {
      std::lock_guard lock(mutex);
      afterHeld.emplace_back(name);
      return;
    }
    if (name != "tracing") return;
    planning = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (!release && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  Snes machine{configFor(rom, false, false)};
  LiveDisassembly live{machine, rom, root_ / "live", quiet(), hooksInto(lines, {}, step)};
  bound = &live;
  live.start();
  std::uint64_t spent = 0;
  while (spent < kFrame) spent += machine.step();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
  while (!planning && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ASSERT_TRUE(planning) << "the plan begins";
  live.beginClose();
  EXPECT_EQ(live.statusText(), "finishing the disassembly, the routines to run are being planned, then the last tree");
  live.closeAsked("kill -9 1");
  release = true;
  while (!live.closed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  bound = nullptr;
  std::string error;
  EXPECT_TRUE(live.closingTree(error).has_value()) << error;
  EXPECT_EQ(lines.count("still finishing the disassembly: the routines to run are being planned, then the last tree. "),
            1u);
  std::lock_guard lock(mutex);
  EXPECT_TRUE(afterHeld.empty()) << "the plan stops at its next step: " << (afterHeld.empty() ? "" : afterHeld.front());
}

// A routine the game calls only once a pad is down is run from the play: its
// machine is rebuilt across the pad the player told the run, every snapshot is
// taken, and the second session's closing tree is the toolkit's.
TEST_F(PlayerLiveDisassembly, ARoutineCalledOnAPadIsRunFromThePlay) {
  const std::vector<std::uint8_t> rom = padGatedEnumeratingImage();
  const std::uint64_t cycles = 12u * kFrame;
  Lines lines;
  const Played first = steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), cycles);
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  const std::map<std::string, std::string> firstFiles = filesUnder(root_ / "live");
  const Played second = steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), cycles);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  EXPECT_GT(second.last.buffer.snapshotsTaken, 0u);
  EXPECT_EQ(second.last.buffer.snapshotsRefused, 0u) << "the pads the run was told rebuild the machine";
  const std::string manifest = manifestOf(root_ / "live");
  EXPECT_NE(manifest.find(" by sub_008D00 A="), std::string::npos) << "the loader behind the pad ran its values";
  toolkitTree(rom, root_ / "toolkit", cycles);
  expectSameTreeButRuns(root_ / "live", root_ / "toolkit", firstFiles, "the second session's closing tree");
}

// The plan's steps measure no tree: with the plan held five seconds in its
// trace, the time a later tree has left, by the last written tree's steps, is
// no more than that tree took, and not the plan's five seconds more.
TEST_F(PlayerLiveDisassembly, ThePlansStepsMeasureNoTree) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const std::uint64_t cycles = 4u * kFrame;
  Lines lines;
  ASSERT_TRUE(steppedPlay(rom, root_ / "live", quiet(), hooksInto(lines), cycles).closing.has_value());

  constexpr double kHeldSeconds = 5.0;
  LiveDisassembly* bound = nullptr;
  std::atomic<bool> held{false};
  std::mutex mutex;
  std::optional<double> mostLeft;
  bool measured = false;
  std::uint64_t firstBegan = 0;  // the first tree's trace, on the steady clock
  std::uint64_t firstEnded = 0;  // and its last step's end
  const auto step = [&](std::string_view name) {
    if (bound == nullptr) return;
    const LiveStatus status = bound->status();
    if (status.work == Work::Plan && name == "tracing" && !held) {
      held = true;
      std::this_thread::sleep_for(std::chrono::duration<double>(kHeldSeconds));
      return;
    }
    if (status.work != Work::Tree) return;
    std::lock_guard lock(mutex);
    if (status.trees == 0u && name == "tracing" && firstBegan == 0u) firstBegan = nowNanos();
    if (status.trees == 1u && name.empty() && firstEnded == 0u) firstEnded = nowNanos();
    if (status.trees == 0u || name != "tracing") return;
    measured = true;
    if (status.treeSecondsLeft && (!mostLeft || *status.treeSecondsLeft > *mostLeft)) mostLeft = status.treeSecondsLeft;
  };
  LiveOptions options = quiet();
  options.treeIntervalNanos = 1'000'000u;
  const Played second = steppedPlay(rom, root_ / "live", options, hooksInto(lines, {}, step), cycles, &bound,
                                    [](LiveDisassembly& live) {
                                      const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
                                      while (live.status().trees == 0u && std::chrono::steady_clock::now() < deadline) {
                                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                                      }
                                    });
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  EXPECT_TRUE(held) << "the plan was held";
  std::lock_guard lock(mutex);
  ASSERT_TRUE(measured) << "a tree began after one was written";
  ASSERT_TRUE(mostLeft.has_value());
  ASSERT_NE(firstEnded, 0u);
  const double firstSeconds = static_cast<double>(firstEnded - firstBegan) / 1e9;
  EXPECT_LT(*mostLeft, firstSeconds + kHeldSeconds / 2.0) << "the plan's trace is not the last tree's: the first took "
                                                          << firstSeconds << " s";
}

// Played as the player plays, each pad presented in the frame report after
// the frame's keyframe and told to the run there: a routine called on a pad
// the frame's own auto-read latched has its machine rebuilt across that pad,
// and its values run from the play.
TEST_F(PlayerLiveDisassembly, APadPresentedInTheReportIsInTheRebuiltMachine) {
  const std::vector<std::uint8_t> rom = padGatedEnumeratingImage(true);
  Lines lines;
  const Played first = play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  const Played second = play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  EXPECT_GT(second.last.buffer.snapshotsTaken, 0u);
  EXPECT_EQ(second.last.buffer.snapshotsRefused, 0u) << "the pads the run was told rebuild the machine";
  EXPECT_NE(manifestOf(root_ / "live").find(" by sub_008D00 A="), std::string::npos)
      << "the loader behind the pad ran its values";
}

// A session over a tree with run records opens with the game stopped while the
// records are read and the plan is made, says so, and resumes by itself once
// the plan is handed; a session over an empty directory opens playing.
TEST_F(PlayerLiveDisassembly, ASessionOverRecordsOpensPausedUntilThePlan) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  Lines lines;
  const Played first = play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{});
  ASSERT_TRUE(first.closing.has_value()) << first.error;
  EXPECT_EQ(first.stops, 0u) << "a first session has no plan to wait for";
  EXPECT_EQ(lines.count("preparing the disassembly"), 0u);

  Plan plan;
  std::vector<Stopped> kinds;
  std::string text;
  Work work = Work::Watching;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned pass) {
    if (pass != 0u) return;
    kinds.push_back(why);
    const LiveStatus status = live.status();
    work = status.work;
    text = live.statusText();
    EXPECT_EQ(status.records, 1u);
  };
  std::uint64_t playedAfter = 0;
  plan.afterStop = [&](LiveDisassembly& live) {
    const LiveStatus status = live.status();
    EXPECT_NE(status.work, Work::Records) << "the records are read before the game resumes";
    EXPECT_NE(status.work, Work::Plan) << "the plan is made before the game resumes";
    EXPECT_EQ(status.recordsRead, 1u);
    playedAfter = status.buffer.hostMaster;
  };
  const Played second = play(rom, root_ / "live", quiet(), hooksInto(lines), plan);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  ASSERT_EQ(kinds.size(), 1u) << "one stop, the opening";
  EXPECT_EQ(kinds.front(), Stopped::Opening);
  EXPECT_TRUE(work == Work::Records || work == Work::Plan || work == Work::Watching);
  EXPECT_TRUE(text == "preparing disassembly: reading session 0 of 1" || text == "preparing disassembly: reading session 1 of 1" ||
              text == "preparing disassembly: analyzing earlier sessions")
      << text;
  EXPECT_EQ(second.stopsByHand, 0u);
  EXPECT_EQ(second.stopsAtLimit, 0u);
  EXPECT_EQ(second.last.stops, 1u) << "the opening is one of the session's stops";
  EXPECT_GT(second.last.stoppedNanos, 0u);
  EXPECT_EQ(lines.count("preparing the disassembly from 1 earlier session; the game starts when it is ready, and the pause chord runs it "
                        "in the background"), 1u);
  EXPECT_EQ(lines.count("resumed after "), 1u);
  EXPECT_GT(second.last.buffer.snapshotsTaken, 0u) << "the plan reached the run";
  EXPECT_LT(playedAfter, 2u * kFrame) << "the game waited at the first look: " << playedAfter;
}

// The toggle during the opening plays on while the plan is still being made:
// the game runs with the buffer holding its records, no stop by hand is
// counted, and the plan, when it is handed, is the run's.
TEST_F(PlayerLiveDisassembly, TheToggleDuringTheOpeningPlaysOn) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  Lines lines;
  ASSERT_TRUE(play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{}).closing.has_value());

  // The plan's disassembly is the first to trace: the trees come after it.
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
  const auto step = [&](std::string_view name) {
    if (name != "tracing" || held) return;
    held = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (!release && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  Plan plan;
  bool toggled = false;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped why, unsigned) {
    EXPECT_EQ(why, Stopped::Opening);
    if (held && !toggled) {
      toggled = true;
      live.togglePause();
    }
  };
  std::uint64_t playedWhileHeld = 0;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t master) {
    if (!toggled || release) return;
    if (live.status().work == Work::Plan) playedWhileHeld = master;
    if (master >= 6u * kFrame) release = true;
  };
  const Played second = play(rom, root_ / "live", quiet(), hooksInto(lines, {}, step), plan);
  release = true;
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  EXPECT_TRUE(toggled);
  EXPECT_GE(playedWhileHeld, 6u * kFrame) << "the game played while the plan was held";
  EXPECT_EQ(second.stopsByHand, 0u) << "the toggle played on and paused nothing";
  EXPECT_EQ(second.stops, 1u);
  EXPECT_GT(second.last.buffer.snapshotsTaken, 0u) << "the plan reached the run after the game played on";
}

// The run's end is a step of the last tree, so the close names it, and the
// title's spinner, which turns while a tree is made, turns through it.
TEST_F(PlayerLiveDisassembly, TheRunsEndIsTheLastTreesFirstStep) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  LiveDisassembly* bound = nullptr;
  std::mutex mutex;
  std::vector<std::string> steps;
  std::optional<LiveStatus> ending;
  const auto step = [&](std::string_view name) {
    if (bound == nullptr || name.empty()) return;
    const LiveStatus status = bound->status();
    std::lock_guard lock(mutex);
    if (status.closing) steps.emplace_back(name);
    if (name == "ending the run") ending = status;
  };
  Lines lines;
  Plan plan;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) { bound = &live; };
  plan.afterClose = [&](LiveDisassembly&) { bound = nullptr; };
  const Played played = play(rom, root_ / "live", quiet(), hooksInto(lines, {}, step), plan);
  ASSERT_TRUE(played.closing.has_value()) << played.error;
  std::lock_guard lock(mutex);
  ASSERT_FALSE(steps.empty());
  EXPECT_EQ(steps.front(), "ending the run") << "the close's first step";
  ASSERT_GE(steps.size(), 2u);
  EXPECT_EQ(steps[1], "tracing") << "the last tree's disassembly follows it";
  ASSERT_TRUE(ending.has_value());
  EXPECT_EQ(ending->work, Work::Tree);
  EXPECT_EQ(ending->buffer.held, 0u) << "the buffer is played before the run ends";
  LiveTitle title;
  const std::string a = title.text("", *ending, 1'000'000'000u, kWide);
  const std::string b = title.text("", *ending, 1'000'000'001u, kWide);
  EXPECT_EQ(a.rfind("finishing: writing the last tree, ending the run", 0), 0u) << a;
  EXPECT_NE(a.substr(a.size() - 3u), b.substr(b.size() - 3u)) << "the spinner turns through the run's end";
}

// The preparation counts three steps and the close the steps of the last tree
// the session wrote with the buffer, the run's end, the record and the buffer's
// close around them; each count is the step in progress, from 1, and only
// rises, and the close's ends whole.
TEST_F(PlayerLiveDisassembly, ThePreparationAndTheCloseCountTheirSteps) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  Lines lines;
  ASSERT_TRUE(play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{}).closing.has_value());

  std::mutex mutex;
  std::vector<std::pair<std::size_t, std::size_t>> preparing;
  std::vector<std::pair<std::size_t, std::size_t>> closing;
  std::atomic<LiveDisassembly*> bound{nullptr};
  std::atomic<bool> everBound{false};
  const auto step = [&](std::string_view) {
    // The tree's thread waits at its first step until the host's first look has
    // bound the session, so every step of the preparation is counted.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (!everBound.load() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    LiveDisassembly* const live = bound.load();
    if (live == nullptr) return;
    const LiveStatus status = live->status();
    if (status.stepsTotal == 0u) return;
    std::lock_guard lock(mutex);
    (status.closing ? closing : preparing).emplace_back(status.stepNumber, status.stepsTotal);
  };
  LiveOptions options = quiet();
  options.treeIntervalNanos = 1'000'000u;
  Plan plan;
  plan.eachStopPass = [&](LiveDisassembly& live, Stopped, unsigned) {
    bound = &live;
    everBound = true;
  };
  bool waited = false;
  plan.afterEachRun = [&](LiveDisassembly& live, std::uint64_t) {
    bound = &live;
    everBound = true;
    if (std::exchange(waited, true)) return;
    // A tree from the middle of the session gives the close its steps.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (live.status().trees == 0u && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  LiveStatus last;
  plan.afterClose = [&](LiveDisassembly& live) {
    last = live.status();
    bound = nullptr;
  };
  const Played second = play(rom, root_ / "live", options, hooksInto(lines, {}, step), plan);
  ASSERT_TRUE(second.closing.has_value()) << second.error;
  std::lock_guard lock(mutex);
  ASSERT_FALSE(preparing.empty());
  EXPECT_EQ(preparing.front().first, 1u) << "reading the records is the first step";
  const auto counted = [&](std::size_t number) {
    return std::any_of(preparing.begin(), preparing.end(),
                       [&](const std::pair<std::size_t, std::size_t>& p) { return p.first == number; });
  };
  EXPECT_TRUE(counted(2u)) << "the trace is the second";
  EXPECT_TRUE(counted(3u)) << "the proof is the third";
  for (std::size_t i = 0; i < preparing.size(); ++i) {
    EXPECT_EQ(preparing[i].second, 3u);
    EXPECT_GE(preparing[i].first, 1u) << "a step in progress counts from 1";
    EXPECT_LE(preparing[i].first, 3u);
    if (i != 0u) {
      EXPECT_GE(preparing[i].first, preparing[i - 1u].first) << "the preparation's count only rises";
    }
  }
  ASSERT_FALSE(closing.empty());
  const std::size_t total = closing.front().second;
  EXPECT_GE(total, 9u) << "the buffer, the run's end, the tree's steps, the record and the buffer's close";
  EXPECT_GE(closing.front().first, 1u) << "a step in progress counts from 1";
  for (std::size_t i = 1; i < closing.size(); ++i) {
    EXPECT_GE(closing[i].first, closing[i - 1u].first) << "the close's count only rises";
    EXPECT_GE(closing[i].second, total) << "a step joins the list, none leaves it";
  }
  EXPECT_TRUE(std::any_of(closing.begin(), closing.end(),
                          [](const std::pair<std::size_t, std::size_t>& c) { return c.first > 1u && c.first < c.second; }))
      << "the last tree's steps are counted as they begin";
  EXPECT_EQ(last.stepNumber, last.stepsTotal) << "the close ends whole";
  EXPECT_GE(last.stepsTotal, total);
}

// A session over a directory with no run record has nothing to prepare, so
// the game is not held even before the tree's thread has started; one over a
// directory with a record is held from the first look.
TEST_F(PlayerLiveDisassembly, OnlyADirectoryWithARecordOpensStopped) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Lines lines;
  {
    Snes machine{configFor(rom, false, false)};
    LiveDisassembly live{machine, rom, root_ / "empty", quiet(), hooksInto(lines)};
    machine.run(kFrame / 4u);
    EXPECT_EQ(live.afterRun(nowNanos()), Stopped::No) << "before the tree's thread starts";
    EXPECT_EQ(live.status().records, 0u);
    live.start();
    live.beginClose();
    while (!live.closed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(play(rom, root_ / "live", quiet(), hooksInto(lines), Plan{}).closing.has_value());
  {
    Snes machine{configFor(rom, false, false)};
    LiveDisassembly live{machine, rom, root_ / "live", quiet(), hooksInto(lines)};
    machine.run(kFrame / 4u);
    EXPECT_EQ(live.afterRun(nowNanos()), Stopped::Opening) << "before the tree's thread starts";
    EXPECT_EQ(live.status().records, 1u);
    EXPECT_EQ(live.status().stops, 1u);
    live.start();
    live.togglePause();
    EXPECT_EQ(live.whileStopped(nowNanos()), Stopped::No) << "the toggle plays on";
    live.beginClose();
    while (!live.closed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

}  // namespace snaggletooth::player
