// The run with the host's thread copying and the watching on threads of its
// own, held to the run on the host's thread: the same observation and the same
// notes on every example, however the host runs the machine and however many
// threads check it; a reset and an observation midway as `ObservedRun` takes
// them; the refusals; a buffer that reaches its bound, one that goes through
// files, and a keyframe the kept work RAM differs from; a buffer that keeps
// the host's records past its ceilings, ceilings changed in the middle, the
// level the host sets for the buffer's RAM, the classes the host's stop moves
// the run's threads to, and the snapshots a run handed a plan keeps in files
// under their ceiling and in RAM past it.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "run_test_support.h"
#include "rom/rom_buffer.h"
#include "rom/rom_buffered_run.h"
#include "rom/rom_disasm.h"
#include "rom/rom_observe.h"
#include "rom/rom_observe_internal.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snaggletooth::disasm {
namespace {

constexpr std::uint64_t kFrame = 357'954u;  // one NTSC frame of the master clock, roughly

// A directory of this case's own, empty at the start of it.
class RomBufferedRun : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::temp_directory_path() /
           ("snaggletooth-buffered-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }
  std::filesystem::path dir_;
};

struct Hosted {
  RunObservation observation;
  std::vector<std::string> notes;
  std::uint64_t master = 0;
  BufferedRun::Progress progress;
};

BufferedRunOptions withThreads(unsigned threads) {
  return BufferedRunOptions{
      .memoryBytes = 1'000'000'000, .diskBytes = 64'000'000'000, .snapshotBytes = 10'000'000'000,
      .threads = threads, .atLimit = AtLimit::Refuse,
      .memoryLevelPercent = 100, .awaitPlan = false};
}

// The host `observeRun` is: the machine stepped to the budget, each frame's pads
// presented after the step that wrapped the beam, and here a keyframe there too.
Hosted bufferedSteps(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input,
                     const std::filesystem::path& dir, BufferedRunOptions options) {
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir, options};
  std::uint32_t frame = 0;
  detail::presentPads(machine, input, frame);
  std::uint64_t spent = 0;
  while (spent < cycles) {
    spent += machine.step();
    if (run.frame() != frame) {
      frame = run.frame();
      detail::presentPads(machine, input, frame);
      run.keyframe();
    }
  }
  Hosted out;
  out.master = machine.state().master;
  out.observation = run.finish(out.notes);
  out.progress = run.progress();
  return out;
}

SnesConfig threadedConfig(std::span<const std::uint8_t> rom, bool audioThread, bool pictureThread) {
  SnesConfig config;
  config.rom = rom;
  config.apuThread = audioThread;
  config.ppuThread = pictureThread;
  return config;
}

// A player's pads: the next frame's presented at every frame the PPU finishes.
struct FramePads final : FrameObserver {
  Snes& machine;
  const InputScript& input;
  std::uint32_t count = 0;
  FramePads(Snes& m, const InputScript& i) : machine(m), input(i) { detail::presentPads(machine, input, 0); }
  void frame(const VideoFrame&) override { detail::presentPads(machine, input, ++count); }
};

// A host that runs the machine a quarter frame at a time past `cycles`, then
// finishes the instruction the last call stopped inside with one step(): with
// `options`, a BufferedRun, a keyframe after every call that saw the beam wrap;
// without, an ObservedRun.
Hosted runHost(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input, bool audioThread,
               bool pictureThread, const std::filesystem::path* dir, BufferedRunOptions options) {
  Snes machine{threadedConfig(rom, audioThread, pictureThread)};
  FramePads pads{machine, input};
  machine.setFrameObserver(&pads);
  Hosted out;
  if (dir != nullptr) {
    BufferedRun run{machine, rom, *dir, options};
    std::uint32_t frame = 0;
    while (machine.state().master < cycles) {
      machine.run(kFrame / 4u);
      if (run.frame() != frame) {
        frame = run.frame();
        run.keyframe();
      }
    }
    machine.step();
    out.master = machine.state().master;
    out.observation = run.finish(out.notes);
    out.progress = run.progress();
  } else {
    ObservedRun run{machine, rom};
    while (machine.state().master < cycles) machine.run(kFrame / 4u);
    machine.step();
    out.master = machine.state().master;
    out.observation = run.finish(out.notes);
  }
  machine.setFrameObserver(nullptr);
  return out;
}

// A host over a run built to keep: the machine stepped to the budget as
// `bufferedSteps` steps it. With `stops`, after any step that leaves the buffer
// at its ceilings it stops, tells the run, and waits for the buffer to drain to
// nothing before it runs again. With `limitsAt`, at that many cycles the
// ceilings go to `larger`, and at twice that many to `smaller`.
struct KeepingHost {
  bool stops = false;
  std::uint64_t limitsAt = 0;
  std::pair<std::uint64_t, std::uint64_t> larger{0, 0};
  std::pair<std::uint64_t, std::uint64_t> smaller{0, 0};
};
struct Kept {
  Hosted hosted;
  unsigned stopsMade = 0;
  bool atLimitSeen = false;
};
Kept keepingSteps(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input,
                  const std::filesystem::path& dir, BufferedRunOptions options, KeepingHost host) {
  options.atLimit = AtLimit::Keep;
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir, options};
  Kept out;
  std::uint32_t frame = 0;
  detail::presentPads(machine, input, frame);
  std::uint64_t spent = 0;
  unsigned limitsSet = 0;
  while (spent < cycles) {
    spent += machine.step();
    if (run.frame() != frame) {
      frame = run.frame();
      detail::presentPads(machine, input, frame);
      run.keyframe();
    }
    if (host.limitsAt != 0u && limitsSet == 0u && spent >= host.limitsAt) {
      run.setLimits(host.larger.first, host.larger.second);
      limitsSet = 1;
    } else if (host.limitsAt != 0u && limitsSet == 1u && spent >= 2u * host.limitsAt) {
      run.setLimits(host.smaller.first, host.smaller.second);
      limitsSet = 2;
    }
    if (!run.atLimit()) continue;
    out.atLimitSeen = true;
    if (!host.stops) continue;
    ++out.stopsMade;
    run.hostStopped(true);
    while (run.progress().held != 0u) std::this_thread::sleep_for(std::chrono::microseconds(200));
    run.hostStopped(false);
  }
  out.hosted.master = machine.state().master;
  out.hosted.observation = run.finish(out.hosted.notes);
  out.hosted.progress = run.progress();
  EXPECT_FALSE(run.full()) << "a keeping buffer never fills";
  return out;
}

bool anyNoteHolds(const std::vector<std::string>& notes, std::string_view text) {
  for (const std::string& note : notes) {
    if (note.find(text) != std::string::npos) return true;
  }
  return false;
}

// The plan the toolkit makes over its own run of `cycles` under the examples'
// script, the values not run.
EnumerationPlan toolkitPlan(std::span<const std::uint8_t> rom, std::uint64_t cycles) {
  std::vector<std::string> notes;
  const RunObservation first = observeRun(rom, cycles, exampleScript(), notes);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observed = std::make_shared<RunObservation>(first);
  request.observedNotes = notes;
  request.recordRun = false;
  return disassembleCartridge(request).plan;
}

// Gives each port what the script holds at `frame`, and tells the run.
void presentAndTell(Snes& machine, BufferedRun& run, const InputScript& input, std::uint32_t frame) {
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    const PortState held = input.portAt(port, frame);
    presentPort(machine, port, held);
    run.port(port, held);
  }
}

// A run handed a plan and its values: the values' answer and notes; the
// progress once they ran; the size of each snapshot file then, in the order
// of their numbers; and whether the snapshots' directory was gone once the run
// was.
struct ValuesPlayed {
  RunObservation values;
  std::vector<std::string> notes;
  BufferedRun::Progress progress;
  std::vector<std::uint64_t> fileSizes;
  bool directoryGone = false;
};

// The host `observeRun` is, over a run built to wait for `plan` and handed it:
// the machine stepped to the budget, each frame's pads presented after the
// step that wrapped the beam and told to the run, and a keyframe there;
// `beforeStep` is called before every step. Then the run is finished and its
// values of `plan` run.
ValuesPlayed valuesPlay(std::span<const std::uint8_t> rom, std::uint64_t cycles, const std::filesystem::path& dir,
                        std::uint64_t snapshotBytes, const EnumerationPlan& plan,
                        const std::function<void(BufferedRun&, const Snes&)>& beforeStep = {}) {
  ValuesPlayed out;
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir,
                    BufferedRunOptions{.memoryBytes = 1'000'000'000, .diskBytes = 64'000'000'000,
                                       .snapshotBytes = snapshotBytes, .threads = 2, .atLimit = AtLimit::Refuse,
                                       .memoryLevelPercent = 100, .awaitPlan = true}};
    run.plan(plan);
    const InputScript script = exampleScript();
    std::uint32_t frame = 0;
    presentAndTell(machine, run, script, frame);
    std::uint64_t spent = 0;
    while (spent < cycles) {
      if (beforeStep) beforeStep(run, machine);
      spent += machine.step();
      if (run.frame() == frame) continue;
      frame = run.frame();
      presentAndTell(machine, run, script, frame);
      run.keyframe();
    }
    std::vector<std::string> observed;
    static_cast<void>(run.finish(observed));
    out.values = run.enumerate(plan, out.notes, {});
    out.progress = run.progress();
    for (std::uint64_t n = 1;; ++n) {
      const std::filesystem::path file = dir / "snapshots" / (std::to_string(n) + ".snagsnap");
      std::error_code missing;
      if (!std::filesystem::is_regular_file(file, missing)) break;
      out.fileSizes.push_back(std::filesystem::file_size(file));
    }
  }
  out.directoryGone = !std::filesystem::exists(dir / "snapshots");
  return out;
}

// The outcomes, the five counts and the notes of two runs' values.
void expectSameValues(const ValuesPlayed& a, const ValuesPlayed& b, const std::string& what) {
  EXPECT_EQ(a.values.enumerated, b.values.enumerated) << what;
  EXPECT_EQ(a.values.variantsPlanned, b.values.variantsPlanned) << what;
  EXPECT_EQ(a.values.variantsRun, b.values.variantsRun) << what;
  EXPECT_EQ(a.values.variantsReturned, b.values.variantsReturned) << what;
  EXPECT_EQ(a.values.variantsConfined, b.values.variantsConfined) << what;
  EXPECT_EQ(a.values.enumerationCycles, b.values.enumerationCycles) << what;
  EXPECT_EQ(a.notes, b.notes) << what;
}

std::uint64_t sum(const std::vector<std::uint64_t>& sizes) {
  std::uint64_t total = 0;
  for (const std::uint64_t size : sizes) total += size;
  return total;
}

constexpr std::uint64_t kValuesCycles = 12u * kFrame;

// The `enumerating` example and the plan over its run, made once for every case
// that reads them.
const std::vector<std::uint8_t>& enumeratingRom() {
  static const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  return rom;
}
const EnumerationPlan& enumeratingPlan() {
  static const EnumerationPlan plan = toolkitPlan(enumeratingRom(), kValuesCycles);
  return plan;
}

}  // namespace

TEST_F(RomBufferedRun, APortsRecordCarriesTheKindAndTheSocketsAndRebuildsThem) {
  const PortState tap{.kind = PortKind::Multitap,
                      .pads = {Joypad{.a = true}, std::nullopt, Joypad{}, Joypad{.r = true}}};
  const PortState pad{.kind = PortKind::Pad, .pads = {Joypad{.b = true}, std::nullopt, std::nullopt, std::nullopt}};
  for (const PortState& held : {tap, pad, PortState{}}) {
    const PadsRecord record = padsRecordOf(JoypadPort::Two, held);
    EXPECT_EQ(record.port, JoypadPort::Two);
    EXPECT_EQ(record.kind, held.kind);
    for (std::size_t s = 0; s < 4u; ++s) EXPECT_EQ(record.sockets[s].plugged, held.pads[s].has_value()) << s;
    // Through the record's 54 bytes, as the buffer carries it.
    std::array<std::uint8_t, sizeof(PadsRecord)> bytes{};
    std::memcpy(bytes.data(), &record, bytes.size());
    PadsRecord back;
    std::memcpy(&back, bytes.data(), bytes.size());
    EXPECT_EQ(portStateOf(back), held);
  }
  const PadsRecord one = padsRecordOf(JoypadPort::One, tap);
  const std::vector<std::uint8_t> r = Joypad{.r = true}.asBytes();
  EXPECT_TRUE(std::equal(r.begin(), r.end(), one.sockets[3].pad.begin())) << "a socket's pad as its twelve bytes";
  EXPECT_EQ(one.sockets[1].pad, (std::array<std::uint8_t, 12>{})) << "an empty socket's bytes are zero";

  // A machine rebuilt from a keyframe is given the multitap at the keyframe's own cycles.
  const std::vector<std::uint8_t>& rom = enumeratingRom();
  Snes host{SnesConfig{.rom = rom}};
  const SnesState base = host.state();
  const detail::PadEvent event{.master = base.master, .frame = 0, .port = JoypadPort::Two, .held = tap, .sequence = 2};
  Snes sandbox{SnesConfig{.rom = rom}};
  std::string why;
  ASSERT_TRUE(detail::rebuildAt(sandbox, base, base.master, 1, std::span(&event, 1), {}, base.master, base.cpu, base.wram, why))
      << why;
  EXPECT_EQ(sandbox.portKind(JoypadPort::Two), PortKind::Multitap);
  EXPECT_EQ(sandbox.multitap(JoypadPort::Two), Multitap{.pads = tap.pads});
  EXPECT_FALSE(sandbox.joypad(JoypadPort::One).has_value());
}

TEST_F(RomBufferedRun, TheObservationIsObserveRunsOnEveryExample) {
  const InputScript script = exampleScript();
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    std::vector<std::string> ownNotes;
    const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
    const Hosted reference = runHost(rom, 12u * kFrame, script, false, false, nullptr, {});
    for (const unsigned threads : {1u, 3u}) {
      const std::string what = std::string(example.name) + ", " + std::to_string(threads) + " threads";
      const Hosted stepped = bufferedSteps(rom, 12u * kFrame, script, dir_, withThreads(threads));
      expectSameObservation(own, stepped.observation, what + ", step()");
      EXPECT_EQ(stepped.notes, ownNotes) << what;
      EXPECT_EQ(stepped.progress.keyframesDiffered, 0u) << what;
      const Hosted ran = runHost(rom, 12u * kFrame, script, false, false, &dir_, withThreads(threads));
      ASSERT_EQ(ran.master, reference.master) << what;
      expectSameObservation(reference.observation, ran.observation, what + ", run()");
      EXPECT_EQ(ran.notes, reference.notes) << what;
      EXPECT_EQ(ran.progress.keyframesDiffered, 0u) << what;
      EXPECT_EQ(ran.progress.playedMaster, ran.progress.hostMaster) << what << ": every boundary played";
      EXPECT_EQ(ran.progress.held, 0u) << what;
    }
  }
}

TEST_F(RomBufferedRun, TheObservationIsTheSameUnderEitherThreadAndBoth) {
  // The drawing cartridge runs transfers and HDMA every frame and keys two
  // voices on, so both streams carry every kind of record.
  const std::vector<std::uint8_t> rom = examples::drawingImage();
  const InputScript script = exampleScript();
  const Hosted reference = runHost(rom, 12u * kFrame, script, false, false, nullptr, {});
  ASSERT_GT(reference.observation.spc700Instructions, 0u);
  ASSERT_FALSE(reference.observation.samples.empty()) << "a key-on is in the run";
  for (const bool audioThread : {false, true}) {
    for (const bool pictureThread : {false, true}) {
      const std::string what = std::string("audio thread ") + (audioThread ? "on" : "off") + ", picture thread " +
                               (pictureThread ? "on" : "off");
      const Hosted ran = runHost(rom, 12u * kFrame, script, audioThread, pictureThread, &dir_, withThreads(2));
      ASSERT_EQ(ran.master, reference.master) << what;
      expectSameObservation(reference.observation, ran.observation, what);
      EXPECT_EQ(ran.notes, reference.notes) << what;
      EXPECT_EQ(ran.progress.keyframesDiffered, 0u) << what;
    }
  }
}

TEST_F(RomBufferedRun, AResetInTheMiddleIsTakenAsObservedRunTakesIt) {
  // The resetting cartridge has a fill open, a table walked and a helper that
  // never returns at the reset. An observation right after it ends the
  // buffer's blocks on the reset's records.
  const std::vector<std::uint8_t> rom = resettingImage();
  const auto host = [&](auto& run, Snes& machine, RunObservation& atReset, std::vector<std::string>& atResetNotes) {
    std::uint64_t spent = 0;
    while (machine.state().cpu.pc != 0x808Du && spent < 2u * kFrame) spent += machine.step();
    spent = 0;
    while (spent < kFrame + kFrame / 2u) spent += machine.step();
    run.reset();
    atReset = run.observation(atResetNotes);
    spent = 0;
    while (spent < 3u * kFrame) spent += machine.step();
  };
  Snes plainMachine{SnesConfig{.rom = rom}};
  ObservedRun plain{plainMachine, rom};
  RunObservation plainAtReset;
  std::vector<std::string> plainAtResetNotes;
  host(plain, plainMachine, plainAtReset, plainAtResetNotes);
  std::vector<std::string> plainNotes;
  const RunObservation expected = plain.finish(plainNotes);
  ASSERT_EQ(plainMachine.state().cpu.pc, 0x806Fu) << "the pass after the reset spins";
  EXPECT_EQ(expected.divergences, 0u);
  EXPECT_EQ(expected.spc700Divergences, 0u);

  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(2)};
  RunObservation atReset;
  std::vector<std::string> atResetNotes;
  host(run, machine, atReset, atResetNotes);
  EXPECT_EQ(run.frame(), plain.frame()) << "the reset is no wrap of the beam on the host's count either";
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  expectSameObservation(plainAtReset, atReset, "at the reset");
  EXPECT_EQ(atResetNotes, plainAtResetNotes);
  expectSameObservation(expected, seen, "a reset in the helper's spin");
  EXPECT_EQ(notes, plainNotes);
}

TEST_F(RomBufferedRun, TheResetLineGoesThroughTheSoundCpuAsObservedRunTakesIt) {
  // The sound boot program of the test's own: after the reset it writes $04
  // through $F3 to whatever register the reset left the DSP's address at, and
  // keys voice 0 on without setting DIR. Four points a CPU step apart.
  std::vector<std::uint8_t> rom = examples::loRomImage(1);
  examples::put(rom, 0x0000u, {0x80u, 0xFEu});  // $8000 BRA $8000
  SnesConfig config;
  config.rom = rom;
  config.bootRom = resettingBootImage();
  for (const unsigned offset : {0u, 5u, 10u, 15u}) {
    const std::string what = "reset after " + std::to_string(offset) + " more steps";
    const auto host = [&](auto& run, Snes& machine) {
      std::uint64_t spent = 0;
      while (spent < kFrame) spent += machine.step();
      for (unsigned k = 0; k < offset; ++k) static_cast<void>(machine.step());
      run.reset();
      spent = 0;
      while (spent < kFrame) spent += machine.step();
    };
    Snes plainMachine{config};
    ObservedRun plain{plainMachine, rom};
    host(plain, plainMachine);
    std::vector<std::string> plainNotes;
    const RunObservation expected = plain.finish(plainNotes);
    ASSERT_TRUE(!expected.samples.empty() || !plainNotes.empty()) << what << ": the key-on after the reset is seen";

    Snes machine{config};
    BufferedRun run{machine, rom, dir_, withThreads(2)};
    host(run, machine);
    std::vector<std::string> notes;
    const RunObservation seen = run.finish(notes);
    expectSameObservation(expected, seen, what);
    EXPECT_EQ(notes, plainNotes) << what;
  }
}

TEST_F(RomBufferedRun, AnObservationOnTheHostsThreadHoldsTheSoundCpusSamplesAndNotes) {
  // The drawing cartridge keys two voices on; with its directory's entry 0
  // pointed at $FF01, one of them makes a note on the sound CPU.
  std::vector<std::uint8_t> noting = examples::drawingImage();
  noting[0x2780u] = 0x01u;  // entry 0: start $FF01
  noting[0x2781u] = 0xFFu;
  for (const std::vector<std::uint8_t>& rom : {examples::drawingImage(), noting}) {
    Snes plainMachine{SnesConfig{.rom = rom}};
    ObservedRun plain{plainMachine, rom};
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir_, withThreads(2)};
    std::uint64_t spent = 0;
    while (spent < 12u * kFrame) spent += machine.step();
    std::uint64_t plainSpent = 0;
    while (plainSpent < 12u * kFrame) plainSpent += plainMachine.step();
    std::vector<std::string> plainNotes;
    const RunObservation expected = plain.observation(plainNotes);
    std::vector<std::string> notes;
    const RunObservation seen = run.observation(notes);
    ASSERT_TRUE(!expected.samples.empty() || !plainNotes.empty());
    expectSameObservation(expected, seen, "midway");
    EXPECT_EQ(notes, plainNotes);
    std::vector<std::string> ignored;
    static_cast<void>(plain.finish(ignored));
    static_cast<void>(run.finish(ignored));
  }
}

TEST_F(RomBufferedRun, AnObservationOnTheHostsThreadIsObservedRunsAtTheSameBoundary) {
  // The moving cartridge walks two HDMA tables and sends a sprite table every
  // frame, so halfway down a frame a walk is open.
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const std::uint64_t middle = 2u * kFrame + kFrame / 2u;
  Snes plainMachine{SnesConfig{.rom = rom}};
  ObservedRun plain{plainMachine, rom};
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(2)};
  std::uint64_t spent = 0;
  while (spent < middle) spent += machine.step();
  std::uint64_t plainSpent = 0;
  while (plainSpent < middle) plainSpent += plainMachine.step();
  ASSERT_EQ(machine.state().master, plainMachine.state().master);

  std::vector<std::string> plainMidNotes;
  const RunObservation plainMid = plain.observation(plainMidNotes);
  std::vector<std::string> midNotes;
  const RunObservation mid = run.observation(midNotes);
  expectSameObservation(plainMid, mid, "midway");
  EXPECT_EQ(midNotes, plainMidNotes);
  EXPECT_GT(mid.instructions, 0u);
  EXPECT_EQ(run.progress().playedMaster, run.progress().hostMaster) << "the threads reached the host's boundary";

  while (spent < 4u * kFrame) spent += machine.step();
  while (plainSpent < 4u * kFrame) plainSpent += plainMachine.step();
  std::vector<std::string> plainNotes;
  const RunObservation whole = plain.finish(plainNotes);
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  expectSameObservation(whole, seen, "with an observation midway");
  EXPECT_EQ(notes, plainNotes);
}

TEST_F(RomBufferedRun, AnObservationFromAnotherThreadIsOfWhatTheBufferHandedOver) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(2)};
  std::uint64_t spent = 0;
  while (spent < 3u * kFrame) spent += machine.step();
  RunObservation elsewhere;
  std::vector<std::string> elsewhereNotes;
  std::thread asker([&] { elsewhere = run.observation(elsewhereNotes); });
  asker.join();
  std::vector<std::string> hereNotes;
  const RunObservation here = run.observation(hereNotes);
  EXPECT_GT(elsewhere.instructions, 0u) << "three frames fill blocks the buffer hands over";
  EXPECT_LE(elsewhere.instructions, here.instructions) << "the block being written is not handed over from there";
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  EXPECT_EQ(seen.instructions, here.instructions);
  EXPECT_EQ(seen.divergences, 0u);
}

TEST_F(RomBufferedRun, AMachinePastPowerOnOrWithAnObserverOrADirectoryThatCannotBeMadeIsRefused) {
  const std::vector<std::uint8_t> rom = examples::threeBankImage();
  {
    Snes machine{SnesConfig{.rom = rom}};
    static_cast<void>(machine.step());
    EXPECT_THROW(BufferedRun(machine, rom, dir_, {}), std::logic_error) << "the machine has run";
    EXPECT_EQ(machine.observer(), nullptr);
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    ObservedRun other{machine, rom};
    EXPECT_THROW(BufferedRun(machine, rom, dir_, {}), std::logic_error) << "observers set";
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    const std::vector<std::uint8_t> tooSmall(16, 0u);
    EXPECT_THROW(BufferedRun(machine, tooSmall, dir_, {}), std::logic_error) << "no cartridge header";
    EXPECT_EQ(machine.instructionObserver(), nullptr);
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    std::filesystem::create_directories(dir_);
    { std::ofstream(dir_ / "file") << "a file, not a directory"; }
    EXPECT_THROW(BufferedRun(machine, rom, dir_ / "file" / "buffer", {}), std::runtime_error);
    EXPECT_EQ(machine.observer(), nullptr);
    EXPECT_EQ(machine.apuObserver(), nullptr);
    EXPECT_EQ(machine.instructionObserver(), nullptr);
  }
}

TEST_F(RomBufferedRun, TheObserversAreTheRunsUntilItFinishesOrGoes) {
  const std::vector<std::uint8_t> rom = examples::threeBankImage();
  {
    Snes machine{SnesConfig{.rom = rom}};
    {
      BufferedRun run{machine, rom, dir_, withThreads(1)};
      EXPECT_NE(machine.observer(), nullptr);
      EXPECT_NE(machine.apuObserver(), nullptr);
      EXPECT_NE(machine.instructionObserver(), nullptr);
      for (int i = 0; i < 1000; ++i) static_cast<void>(machine.step());
      // Let go without finish(): every thread is joined, the observers cleared.
    }
    EXPECT_EQ(machine.observer(), nullptr);
    EXPECT_EQ(machine.apuObserver(), nullptr);
    EXPECT_EQ(machine.instructionObserver(), nullptr);
    EXPECT_FALSE(std::filesystem::exists(dir_)) << "the buffer's directory goes with the run";
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir_, withThreads(1)};
    std::vector<std::string> notes;
    static_cast<void>(run.finish(notes));
    EXPECT_EQ(machine.observer(), nullptr);
    EXPECT_EQ(machine.instructionObserver(), nullptr);
    EXPECT_THROW(static_cast<void>(run.finish(notes)), std::logic_error) << "finished once";
    EXPECT_THROW(run.keyframe(), std::logic_error);
    EXPECT_THROW(static_cast<void>(run.observation(notes)), std::logic_error);
  }
}

TEST_F(RomBufferedRun, ABufferThatGoesThroughFilesPlaysEveryRecord) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
  const Hosted throughFiles = bufferedSteps(rom, 12u * kFrame, script, dir_,
                                        BufferedRunOptions{.memoryBytes = 1'000'000, .diskBytes = 256'000'000, .snapshotBytes = 10'000'000'000,
                                                           .threads = 1, .atLimit = AtLimit::Refuse, .memoryLevelPercent = 100, .awaitPlan = false});
  expectSameObservation(own, throughFiles.observation, "1 MB of RAM");
  EXPECT_EQ(throughFiles.notes, ownNotes);
  EXPECT_GT(throughFiles.progress.diskWritten, 0u) << "the run went through files";
  EXPECT_EQ(throughFiles.progress.diskUsed, 0u) << "and every file was read back";
  EXPECT_EQ(throughFiles.progress.memoryBytes, 1'000'000u);
  EXPECT_EQ(throughFiles.progress.diskBytes, 256'000'000u);
  EXPECT_FALSE(std::filesystem::exists(dir_)) << "and they are gone";
}

TEST_F(RomBufferedRun, ABufferThatFillsLeavesTheObservationOfWhatCameBefore) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_,
                  BufferedRunOptions{.memoryBytes = 1'000'000, .diskBytes = 3'000'000, .snapshotBytes = 10'000'000'000,
                                     .threads = 2, .atLimit = AtLimit::Refuse, .memoryLevelPercent = 100, .awaitPlan = false}};
  std::uint64_t spent = 0;
  std::uint32_t frame = 0;
  std::uint32_t wraps = 0;  // the beam's wraps, counted here
  detail::presentPads(machine, script, frame);
  while (spent < 12u * kFrame) {
    const std::uint16_t line = machine.state().vpos;
    spent += machine.step();
    if (machine.state().vpos < line) ++wraps;
    if (run.frame() != frame) {
      frame = run.frame();
      detail::presentPads(machine, script, frame);
    }
  }
  EXPECT_TRUE(run.full());
  EXPECT_GT(wraps, 0u);
  EXPECT_EQ(run.frame(), wraps) << "the frames go on being counted";
  EXPECT_LE(run.progress().diskUsed, 3'000'000u) << "the files stay within their limit";
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  EXPECT_GT(seen.instructions, 0u);
  EXPECT_LT(seen.instructions, own.instructions) << "the run stopped watching at the bound";
  EXPECT_EQ(seen.divergences, 0u);
  EXPECT_FALSE(anyNoteHolds(notes, "disagreed"));
}

TEST_F(RomBufferedRun, AKeyframeTheKeptWorkRamDiffersFromIsCountedAndNotedOnce) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(2)};
  std::uint64_t spent = 0;
  while (spent < 2u * kFrame) spent += machine.step();
  run.keyframe();
  // A byte of work RAM changed behind every observer's back.
  SnesState state = machine.state();
  state.wram[0x1F00u] = static_cast<std::uint8_t>(state.wram[0x1F00u] ^ 0xFFu);
  ASSERT_TRUE(machine.restore(state));
  run.keyframe();
  run.keyframe();
  std::vector<std::string> notes;
  static_cast<void>(run.finish(notes));
  EXPECT_EQ(run.progress().keyframesDiffered, 2u) << "the first matched, the two after the change did not";
  std::size_t said = 0;
  for (const std::string& note : notes) {
    if (note == "run: the kept work RAM differs from the machine's at frame " + std::to_string(run.frame())) ++said;
  }
  EXPECT_EQ(said, 1u);
}


TEST_F(RomBufferedRun, AKeepingHostThatStopsAtTheCeilingsGetsTheWholeObservation) {
  // 3 MB is under the three blocks two open streams and one more are charged,
  // so that host stops after every step; 8 MB stops it once a block or so is
  // handed, and it waits for the threads to drain the buffer.
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
  for (const std::uint64_t memory : {3'000'000ull, 8'000'000ull}) {
    const std::string what = std::to_string(memory / 1'000'000u) + " MB and no files";
    const Kept kept = keepingSteps(rom, 12u * kFrame, script, dir_,
                                   BufferedRunOptions{.memoryBytes = memory, .diskBytes = 0, .snapshotBytes = 10'000'000'000,
                                                      .threads = 2, .atLimit = AtLimit::Keep, .memoryLevelPercent = 100, .awaitPlan = false},
                                   KeepingHost{.stops = true, .limitsAt = 0, .larger = {}, .smaller = {}});
    EXPECT_GT(kept.stopsMade, 0u) << what;
    expectSameObservation(own, kept.hosted.observation, what);
    EXPECT_EQ(kept.hosted.notes, ownNotes) << what;
    EXPECT_EQ(kept.hosted.progress.diskWritten, 0u) << what << ": no files";
  }
}

TEST_F(RomBufferedRun, AKeepingHostThatNeverStopsKeepsEveryCallsRecords) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
  const Kept kept = keepingSteps(rom, 12u * kFrame, script, dir_,
                                 BufferedRunOptions{.memoryBytes = 3'000'000, .diskBytes = 0, .snapshotBytes = 10'000'000'000,
                                                    .threads = 2, .atLimit = AtLimit::Keep, .memoryLevelPercent = 100, .awaitPlan = false},
                                 KeepingHost{.stops = false, .limitsAt = 0, .larger = {}, .smaller = {}});
  EXPECT_TRUE(kept.atLimitSeen) << "the ceilings were passed";
  expectSameObservation(own, kept.hosted.observation, "past the ceilings");
  EXPECT_EQ(kept.hosted.notes, ownNotes);
}

TEST_F(RomBufferedRun, CeilingsChangedInTheMiddleLoseNothing) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, 12u * kFrame, script, ownNotes);
  for (const bool stops : {false, true}) {
    const std::string what = stops ? "stopping" : "never stopping";
    const Kept kept = keepingSteps(rom, 12u * kFrame, script, dir_,
                                   BufferedRunOptions{.memoryBytes = 8'000'000, .diskBytes = 0, .snapshotBytes = 10'000'000'000,
                                                      .threads = 2, .atLimit = AtLimit::Keep, .memoryLevelPercent = 100, .awaitPlan = false},
                                   KeepingHost{.stops = stops,
                                               .limitsAt = 4u * kFrame,
                                               .larger = {64'000'000, 64'000'000},
                                               .smaller = {1'000'000, 2'000'000}});
    expectSameObservation(own, kept.hosted.observation, what);
    EXPECT_EQ(kept.hosted.notes, ownNotes) << what;
    EXPECT_EQ(kept.hosted.progress.memoryBytes, 1'000'000u) << what << ": the last ceilings";
    EXPECT_EQ(kept.hosted.progress.diskBytes, 2'000'000u) << what;
  }
}

TEST_F(RomBufferedRun, TheHostsStopRaisesEveryThreadOfTheRun) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(2)};
  // The pool's two, the sound thread, and each stream's own. The thread that
  // plays the main CPU's blocks stays at the class it started with.
  const unsigned all = 2u + 1u + 2u;
  const auto within = [&](unsigned lowered) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (run.progress().threadsLowered != lowered && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return run.progress().threadsLowered == lowered;
  };
  EXPECT_EQ(run.progress().threads, 2u);
  EXPECT_TRUE(within(all)) << "every thread but the main CPU's lowered while the host runs";
  std::uint64_t spent = 0;
  while (spent < kFrame) spent += machine.step();
  run.hostStopped(true);
  EXPECT_TRUE(within(0u)) << "and none while it is stopped";
  run.hostStopped(false);
  EXPECT_TRUE(within(all)) << "lowered again when it runs";
  while (spent < 2u * kFrame) spent += machine.step();
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  EXPECT_EQ(seen.divergences, 0u);
}

TEST_F(RomBufferedRun, AFinishedRunHasNoThreadLoweredAndRefusesNewCeilingsAndStops) {
  const std::vector<std::uint8_t> rom = examples::threeBankImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_, withThreads(3)};
  for (int i = 0; i < 1000; ++i) static_cast<void>(machine.step());
  std::vector<std::string> notes;
  static_cast<void>(run.finish(notes));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (run.progress().threadsLowered != 0u && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(run.progress().threadsLowered, 0u);
  EXPECT_THROW(run.setLimits(1'000'000, 1'000'000), std::logic_error);
  EXPECT_THROW(run.hostStopped(true), std::logic_error);
}

TEST_F(RomBufferedRun, TheRamLevelIsTheHostsToSet) {
  const std::vector<std::uint8_t> rom = examples::threeBankImage();
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRunOptions options = withThreads(1);
    options.memoryLevelPercent = 50;
    BufferedRun run{machine, rom, dir_ / "set", options};
    EXPECT_EQ(run.progress().memoryLevel, 500'000'000u) << "half of 1 GB";
    EXPECT_TRUE(run.memoryAtLevel()) << "nothing held";
    run.setMemoryLevel(80);
    EXPECT_EQ(run.progress().memoryLevel, 800'000'000u);
    run.setLimits(2'000'000'000, 64'000'000'000);
    EXPECT_EQ(run.progress().memoryLevel, 1'600'000'000u) << "the level follows the ceiling";
    std::vector<std::string> notes;
    static_cast<void>(run.finish(notes));
    EXPECT_THROW(run.setMemoryLevel(10), std::logic_error) << "a finished run";
  }
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRunOptions defaults;
  defaults.threads = 1;
  BufferedRun run{machine, rom, dir_ / "default", defaults};
  EXPECT_EQ(run.progress().memoryLevel, run.progress().memoryBytes) << "the default level is the ceiling";
  std::vector<std::string> notes;
  static_cast<void>(run.finish(notes));
}

TEST_F(RomBufferedRun, AFailureKeepsWhatWasPlayedBeforeIt) {
  // The CPU stream's directory is made a file once the run is bound, and the
  // buffer holds no RAM of its own, so the first block it moves to a file
  // fails. The threads play nothing more; what they played is answered, and
  // said to be all there is.
  const std::vector<std::uint8_t> rom = examples::movingImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_,
                  BufferedRunOptions{.memoryBytes = 0, .diskBytes = 256'000'000, .snapshotBytes = 10'000'000'000,
                                     .threads = 1, .atLimit = AtLimit::Refuse, .memoryLevelPercent = 100, .awaitPlan = false}};
  std::filesystem::remove_all(dir_ / "cpu");
  { std::ofstream(dir_ / "cpu") << "a file, not a directory"; }
  std::uint64_t spent = 0;
  while (spent < 60u * kFrame && run.failure().empty()) spent += machine.step();
  ASSERT_FALSE(run.failure().empty()) << "a block went to a file";
  EXPECT_NE(run.failure().find("could not write"), std::string::npos) << run.failure();
  std::vector<std::string> midNotes;
  const RunObservation mid = run.observation(midNotes);
  ASSERT_FALSE(midNotes.empty());
  EXPECT_EQ(midNotes.back(), "run: " + run.failure() + "; the observation holds what was played before it");
  const std::uint64_t failedAt = spent;
  while (spent < failedAt + 2u * kFrame) spent += machine.step();
  std::vector<std::string> notes;
  const RunObservation seen = run.finish(notes);
  ASSERT_FALSE(notes.empty());
  EXPECT_EQ(notes.back(), "run: " + run.failure() + "; the observation holds what was played before it");
  EXPECT_EQ(seen.instructions, mid.instructions) << "nothing played after the failure";
  EXPECT_EQ(seen.divergences, 0u);
  std::vector<std::string> ownNotes;
  const RunObservation own = observeRun(rom, spent, InputScript{}, ownNotes);
  EXPECT_LT(seen.instructions, own.instructions);
}

// ---- the snapshots in files -----------------------------------------------------

// Every snapshot in a file under the run's directory, read back when the values
// run, gives the values every snapshot in RAM gives; the files are there while
// the run is and gone with it.
TEST_F(RomBufferedRun, ASnapshotInAFileRunsTheValuesTheCopyInRamRuns) {
  const ValuesPlayed inFiles = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "files", 1'000'000'000u,
                                          enumeratingPlan());
  const ValuesPlayed inRam = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "ram", 0u, enumeratingPlan());
  ASSERT_GT(inFiles.progress.snapshotsTaken, 1u) << "the run entered more than one planned routine";
  EXPECT_EQ(inFiles.progress.snapshotsRefused, 0u);
  EXPECT_EQ(inFiles.progress.snapshotFiles, inFiles.progress.snapshotsTaken);
  EXPECT_EQ(inFiles.progress.snapshotsInRam, 0u);
  EXPECT_EQ(inFiles.progress.snapshotBytes, 1'000'000'000u);
  EXPECT_EQ(inFiles.fileSizes.size(), inFiles.progress.snapshotFiles) << "one file a snapshot, numbered from 1";
  EXPECT_EQ(inFiles.progress.snapshotFileBytes, sum(inFiles.fileSizes));
  EXPECT_TRUE(inFiles.directoryGone);
  EXPECT_EQ(inRam.progress.snapshotsTaken, inFiles.progress.snapshotsTaken);
  EXPECT_EQ(inRam.progress.snapshotFiles, 0u);
  EXPECT_EQ(inRam.progress.snapshotFileBytes, 0u);
  EXPECT_EQ(inRam.progress.snapshotsInRam, inRam.progress.snapshotsTaken);
  EXPECT_TRUE(inRam.fileSizes.empty());
  EXPECT_TRUE(inRam.directoryGone);
  ASSERT_FALSE(inRam.values.enumerated.empty());
  EXPECT_GT(inRam.values.variantsRun, 0u);
  expectSameValues(inFiles, inRam, "in files against in RAM");
}

// A ceiling with room for the first snapshot and not the second keeps the
// first in a file and every one after it in RAM, and the values are the same.
TEST_F(RomBufferedRun, ASnapshotPastTheCeilingStaysInRamAndIsCounted) {
  const ValuesPlayed inFiles = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "files", 1'000'000'000u,
                                          enumeratingPlan());
  ASSERT_GE(inFiles.fileSizes.size(), 2u);
  const std::uint64_t ceiling = inFiles.fileSizes[0] + inFiles.fileSizes[1] - 1u;
  const ValuesPlayed past = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "past", ceiling, enumeratingPlan());
  EXPECT_EQ(past.progress.snapshotFiles, 1u);
  EXPECT_EQ(past.progress.snapshotsInRam, past.progress.snapshotsTaken - 1u);
  EXPECT_EQ(past.progress.snapshotFileBytes, inFiles.fileSizes[0]);
  EXPECT_LE(past.progress.snapshotFileBytes, ceiling);
  EXPECT_EQ(past.fileSizes.size(), 1u);
  EXPECT_TRUE(past.directoryGone);
  expectSameValues(past, inFiles, "one in a file and the rest in RAM");
}

// The snapshots the run has taken once its threads have played every step the
// host has made: asked when the CPU stands at the first instruction of a
// routine of `plan` it has not stood at before, and nothing otherwise.
std::optional<std::uint64_t> takenAtANewEntry(BufferedRun& run, const Snes& machine, const EnumerationPlan& plan,
                                              std::set<Address>& seen) {
  const Cpu65816State& cpu = machine.state().cpu;
  const Address at = (static_cast<Address>(cpu.pbr) << 16) | cpu.pc;
  const bool planned = std::any_of(plan.routines.begin(), plan.routines.end(),
                                   [&](const PlannedRoutine& routine) { return routine.address == at; });
  if (!planned || !seen.insert(at).second) return std::nullopt;
  std::vector<std::string> ignored;
  static_cast<void>(run.observation(ignored));
  return run.progress().snapshotsTaken;
}

// A ceiling raised once the first snapshot is taken keeps that one in RAM and
// the ones taken after it in files; a finished run takes no new ceiling.
TEST_F(RomBufferedRun, ARaisedCeilingTakesTheSnapshotsTakenFromThen) {
  std::set<Address> seen;
  std::uint64_t takenAtRaise = 0;
  const ValuesPlayed raised = valuesPlay(
      enumeratingRom(), kValuesCycles, dir_ / "raised", 0u, enumeratingPlan(), [&](BufferedRun& run, const Snes& machine) {
        if (takenAtRaise != 0u) return;
        const std::optional<std::uint64_t> taken = takenAtANewEntry(run, machine, enumeratingPlan(), seen);
        if (!taken || *taken == 0u) return;
        takenAtRaise = *taken;
        run.setSnapshotLimit(1'000'000'000u);
      });
  ASSERT_EQ(takenAtRaise, 1u) << "the ceiling is raised after the first snapshot and before the second";
  ASSERT_GE(raised.progress.snapshotsTaken, 2u);
  EXPECT_EQ(raised.progress.snapshotsInRam, 1u) << "the first, under the ceiling it was taken under";
  EXPECT_EQ(raised.progress.snapshotFiles, raised.progress.snapshotsTaken - 1u);
  EXPECT_EQ(raised.progress.snapshotBytes, 1'000'000'000u);
  const ValuesPlayed inRam = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "ram", 0u, enumeratingPlan());
  expectSameValues(raised, inRam, "a ceiling raised in the middle");

  const std::vector<std::uint8_t> rom = examples::movingImage();
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir_ / "finished", withThreads(1)};
  std::vector<std::string> notes;
  static_cast<void>(run.finish(notes));
  EXPECT_THROW(run.setSnapshotLimit(1u), std::logic_error);
}

// A snapshot whose file cannot be written is kept in RAM and counted there,
// and the values are the same: the snapshots' directory is put aside once the
// first snapshot is in its file, a file standing in its place, and put back
// once the next has been taken.
TEST_F(RomBufferedRun, ASnapshotFileThatDoesNotReadBackIsNotKept) {
  const std::filesystem::path dir = dir_ / "broken";
  const std::filesystem::path snapshots = dir / "snapshots";
  const std::filesystem::path aside = dir_ / "aside";
  std::set<Address> seen;
  std::uint64_t takenAtBreak = 0;
  bool restored = false;
  const ValuesPlayed broken = valuesPlay(
      enumeratingRom(), kValuesCycles, dir, 1'000'000'000u, enumeratingPlan(), [&](BufferedRun& run, const Snes& machine) {
        if (restored) return;
        const std::optional<std::uint64_t> taken = takenAtANewEntry(run, machine, enumeratingPlan(), seen);
        if (!taken) return;
        if (takenAtBreak == 0u && *taken != 0u) {
          takenAtBreak = *taken;
          std::filesystem::rename(snapshots, aside);
          std::ofstream(snapshots) << "a file, not a directory";
        } else if (takenAtBreak != 0u && *taken > takenAtBreak) {
          restored = true;
          std::filesystem::remove(snapshots);
          std::filesystem::rename(aside, snapshots);
        }
      });
  ASSERT_EQ(takenAtBreak, 1u);
  ASSERT_TRUE(restored) << "a snapshot was taken while the directory was a file";
  EXPECT_EQ(broken.progress.snapshotsInRam, 1u);
  EXPECT_EQ(broken.progress.snapshotFiles, broken.progress.snapshotsTaken - 1u);
  EXPECT_EQ(broken.fileSizes.size(), 1u) << "the second file was never written";
  EXPECT_TRUE(broken.directoryGone);
  const ValuesPlayed inRam = valuesPlay(enumeratingRom(), kValuesCycles, dir_ / "ram", 0u, enumeratingPlan());
  expectSameValues(broken, inRam, "a file that could not be written");
}

}  // namespace snaggletooth::disasm
