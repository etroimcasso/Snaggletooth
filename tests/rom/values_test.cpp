// The values a host's played run runs, held to the toolkit's second run: the
// same outcomes, counts and notes on every example from a run told each pad as
// the host presented it, whether the pads were presented after the step that
// wrapped the beam, inside a frame report or between two calls; the hold a
// run built to wait for its plan keeps; the machine rebuilt at an entry from
// the last whole machine, across a reset and from inside a step; a
// disassembly handed a host's way of running the values, and the plan it
// carries; and the plan made with the sound program off.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "rom/rom_buffered_run.h"
#include "rom/rom_disasm.h"
#include "rom/rom_observe.h"
#include "rom/rom_observe_internal.h"
#include "rom/rom_record.h"
#include "run_test_support.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snaggletooth::disasm {
namespace {

constexpr std::uint64_t kFrame = 357'954u;      // one NTSC frame of the master clock, roughly
constexpr std::uint64_t kSecond = 21'477'272u;  // one second of the master clock
constexpr std::uint64_t kCycles = 12u * kFrame;

// A directory of this case's own, empty at the start of it.
class RomValues : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::temp_directory_path() /
           ("snaggletooth-values-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }
  std::filesystem::path dir_;
};

// A run's options. The snapshot files' ceiling holds two of the `enumerating`
// example's snapshots, so its values run from snapshots in files and in RAM both.
BufferedRunOptions waiting(bool awaitPlan) {
  return BufferedRunOptions{.memoryBytes = 1'000'000'000,
                            .diskBytes = 64'000'000'000,
                            .snapshotBytes = 5'000'000,
                            .threads = 2,
                            .atLimit = AtLimit::Refuse,
                            .memoryLevelPercent = 100,
                            .awaitPlan = awaitPlan};
}

// The toolkit's first run of `cycles` under `script`, and the plan the
// disassembly makes over it, the values not run.
struct Toolkit {
  RunObservation first;
  std::vector<std::string> firstNotes;
  EnumerationPlan plan;
};
Toolkit toolkitOf(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& script) {
  Toolkit out;
  out.first = observeRun(rom, cycles, script, out.firstNotes);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observed = std::make_shared<RunObservation>(out.first);
  request.observedNotes = out.firstNotes;
  request.recordRun = false;
  out.plan = disassembleCartridge(request).plan;
  return out;
}

// The toolkit's second run of `plan`, as `disassembleCartridge` makes it.
struct Values {
  RunObservation observation;
  std::vector<std::string> notes;
};
Values secondRun(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& script,
                 const EnumerationPlan& plan, const RunObservation& first) {
  Values out;
  out.observation = observeRun(rom, cycles, script, out.notes, {}, plan, first.instructions, first.divergences);
  return out;
}

// A host's played run and the values it ran: the observation's notes, the
// values' answer and notes, the progress at the end, and the host's master
// cycles.
struct Played {
  std::vector<std::string> observedNotes;
  RunObservation values;
  std::vector<std::string> notes;
  BufferedRun::Progress progress;
  std::uint64_t master = 0;
};

// The observation at the host's boundary, then the values of `asked`, then the
// end; with `afterEnd`, the end and then the values.
void closeOut(BufferedRun& run, const EnumerationPlan& asked, Played& out, bool afterEnd = false) {
  if (afterEnd) {
    static_cast<void>(run.finish(out.observedNotes));
    out.values = run.enumerate(asked, out.notes, {});
    out.progress = run.progress();
    return;
  }
  static_cast<void>(run.observation(out.observedNotes));
  out.values = run.enumerate(asked, out.notes, {});
  out.progress = run.progress();
  std::vector<std::string> finished;
  static_cast<void>(run.finish(finished));
}

// A port holding `pad`, or empty where it is nothing.
PortState portHolding(const std::optional<Joypad>& pad) {
  if (!pad) return PortState{};
  return PortState{.kind = PortKind::Pad, .pads = {pad, std::nullopt, std::nullopt, std::nullopt}};
}

// Gives each port what the script holds at `frame`, and tells the run.
void presentAndTell(Snes& machine, BufferedRun& run, const InputScript& input, std::uint32_t frame) {
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    const PortState held = input.portAt(port, frame);
    presentPort(machine, port, held);
    run.port(port, held);
  }
}

// The host `observeRun` is: the machine stepped to the budget, each frame's
// pads presented after the step that wrapped the beam and told to the run,
// and a keyframe there. The run is handed `plan`, and asked for the values of
// `asked`, or of `plan` without it, before its end or, with `afterEnd`, after.
Played steppedPlay(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input,
                   const std::filesystem::path& dir, const EnumerationPlan& plan,
                   const EnumerationPlan* asked = nullptr, bool afterEnd = false) {
  Snes machine{SnesConfig{.rom = rom}};
  BufferedRun run{machine, rom, dir, waiting(true)};
  run.plan(plan);
  std::uint32_t frame = 0;
  presentAndTell(machine, run, input, frame);
  std::uint64_t spent = 0;
  while (spent < cycles) {
    spent += machine.step();
    if (run.frame() != frame) {
      frame = run.frame();
      presentAndTell(machine, run, input, frame);
      run.keyframe();
    }
  }
  Played out;
  out.master = machine.state().master;
  closeOut(run, asked != nullptr ? *asked : plan, out, afterEnd);
  return out;
}

// A player's pads: the next frame's presented at every frame the PPU finishes,
// each told to the run from inside the report.
struct TellingPads final : FrameObserver {
  Snes& machine;
  const InputScript& input;
  BufferedRun* run = nullptr;
  std::uint32_t count = 0;
  TellingPads(Snes& m, const InputScript& i) : machine(m), input(i) { detail::presentPads(machine, input, 0); }
  void frame(const VideoFrame&) override {
    ++count;
    for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
      const PortState held = input.portAt(port, count);
      presentPort(machine, port, held);
      if (run != nullptr) run->port(port, held);
    }
  }
};

// A host that runs the machine a quarter frame at a time past `cycles`, then
// finishes the instruction the last call stopped inside with one step(), a
// keyframe after every call that saw the beam wrap. The pads are presented
// inside the frame report, or, with `betweenCalls`, after that keyframe; and
// told to the run unless `untold`.
Played hostPlay(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input,
                const std::filesystem::path& dir, const EnumerationPlan& plan, bool betweenCalls,
                bool untold = false) {
  Snes machine{SnesConfig{.rom = rom}};
  TellingPads pads{machine, input};
  if (!betweenCalls) machine.setFrameObserver(&pads);
  Played out;
  {
    BufferedRun run{machine, rom, dir, waiting(true)};
    pads.run = untold ? nullptr : &run;
    run.plan(plan);
    std::uint32_t frame = 0;
    while (machine.state().master < cycles) {
      machine.run(kFrame / 4u);
      if (run.frame() != frame) {
        frame = run.frame();
        run.keyframe();
        if (betweenCalls) presentAndTell(machine, run, input, frame);
      }
    }
    machine.step();
    out.master = machine.state().master;
    closeOut(run, plan, out);
    pads.run = nullptr;
  }
  machine.setFrameObserver(nullptr);
  return out;
}

// The number of planned routines the toolkit's second run entered: those its
// notes do not say it did not enter.
std::uint64_t enteredOf(const EnumerationPlan& plan, const std::vector<std::string>& notes) {
  std::uint64_t entered = plan.routines.size();
  for (const std::string& note : notes) {
    if (note.find(": the run did not enter it; nothing run") != std::string::npos) --entered;
  }
  return entered;
}

bool anyNoteHolds(const std::vector<std::string>& notes, std::string_view text) {
  return std::any_of(notes.begin(), notes.end(),
                     [&](const std::string& note) { return note.find(text) != std::string::npos; });
}

// The outcomes, the five counts and the notes of the values, held to the
// toolkit's.
void expectSameValues(const Values& toolkit, const Played& played, const std::string& what) {
  EXPECT_EQ(played.values.enumerated, toolkit.observation.enumerated) << what;
  EXPECT_EQ(played.values.variantsPlanned, toolkit.observation.variantsPlanned) << what;
  EXPECT_EQ(played.values.variantsRun, toolkit.observation.variantsRun) << what;
  EXPECT_EQ(played.values.variantsReturned, toolkit.observation.variantsReturned) << what;
  EXPECT_EQ(played.values.variantsConfined, toolkit.observation.variantsConfined) << what;
  EXPECT_EQ(played.values.enumerationCycles, toolkit.observation.enumerationCycles) << what;
  EXPECT_EQ(played.notes, toolkit.notes) << what;
  EXPECT_EQ(played.progress.snapshotsRefused, 0u) << what;
  EXPECT_FALSE(anyNoteHolds(played.observedNotes, "could not be rebuilt")) << what;
}

bool samePlan(const EnumerationPlan& a, const EnumerationPlan& b) {
  if (a.routines.size() != b.routines.size() || a.recordedClasses != b.recordedClasses) return false;
  for (std::size_t i = 0; i < a.routines.size(); ++i) {
    const PlannedRoutine& x = a.routines[i];
    const PlannedRoutine& y = b.routines[i];
    if (x.address != y.address || x.label != y.label || x.inputs.size() != y.inputs.size()) return false;
    for (std::size_t k = 0; k < x.inputs.size(); ++k) {
      if (x.inputs[k].reg != y.inputs[k].reg || x.inputs[k].bits != y.inputs[k].bits ||
          x.inputs[k].values != y.inputs[k].values) {
        return false;
      }
    }
  }
  return true;
}

// A cartridge that reads the pads into work RAM: reset enables the
// vertical-blank NMI and the auto-read, and every frame waits for the
// auto-read to begin and to end, polling, so the frame report falls inside an
// instruction; ORs `$4219` into `$00:0010`; and once that byte holds a button
// calls the routine at `$8100`. The routine returns; with `routineReads`, it
// first waits for the next frame's interrupt and auto-read, stores `$4219` to
// `$00:0020`, and stores `$4017` — whose bit 0 past the auto-read's sixteen
// bits is 1 with a pad in port 2 and 0 without — to `$00:0021`. The NMI
// handler at `$8200` returns.
std::vector<std::uint8_t> padReadingImage(bool routineReads) {
  std::vector<std::uint8_t> rom = examples::loRomImage(1);
  examples::put(rom, 0x0000u, {
      0xA9u, 0x81u, 0x8Du, 0x00u, 0x42u,  // $8000 NMITIMEN = $81: the NMI and the auto-read
      0xEAu,                              // $8005 NOP
      0xADu, 0x12u, 0x42u,                // $8006 LDA $4212
      0x29u, 0x01u,                       // $8009 AND #$01
      0xF0u, 0xF9u,                       // $800B BEQ $8006: until the auto-read begins
      0xADu, 0x12u, 0x42u,                // $800D LDA $4212
      0x29u, 0x01u,                       // $8010 AND #$01
      0xD0u, 0xF9u,                       // $8012 BNE $800D: until it ends
      0xADu, 0x19u, 0x42u,                // $8014 LDA $4219
      0x0Du, 0x10u, 0x00u,                // $8017 ORA $0010
      0x8Du, 0x10u, 0x00u,                // $801A STA $0010
      0xF0u, 0xE6u,                       // $801D BEQ $8005: no button yet
      0x20u, 0x00u, 0x81u,                // $801F JSR $8100
      0x80u, 0xE1u,                       // $8022 BRA $8005
  });
  if (routineReads) {
    examples::put(rom, 0x0100u, {
        0xCBu,                // $8100 WAI
        0xADu, 0x12u, 0x42u,  // $8101 LDA $4212
        0x29u, 0x01u,         // $8104 AND #$01
        0xF0u, 0xF9u,         // $8106 BEQ $8101: until the auto-read begins
        0xADu, 0x12u, 0x42u,  // $8108 LDA $4212
        0x29u, 0x01u,         // $810B AND #$01
        0xD0u, 0xF9u,         // $810D BNE $8108: until it ends
        0xADu, 0x19u, 0x42u,  // $810F LDA $4219
        0x8Du, 0x20u, 0x00u,  // $8112 STA $0020
        0xADu, 0x17u, 0x40u,  // $8115 LDA $4017
        0x8Du, 0x21u, 0x00u,  // $8118 STA $0021
        0x60u,                // $811B RTS
    });
  } else {
    examples::put(rom, 0x0100u, {0x60u});  // $8100 RTS
  }
  examples::put(rom, 0x0200u, {0x40u});  // $8200 RTI
  rom[0x7FFAu] = 0x00u;                  // the emulation-mode NMI -> $8200
  rom[0x7FFBu] = 0x82u;
  return rom;
}

// What a PadsSource is told, in order.
struct HeardPads final : detail::PadsSource {
  struct Call {
    std::uint32_t frame;
    std::uint64_t master;
    bool wrapped;
  };
  std::vector<Call> calls;
  void present(Snes&, std::uint32_t frame, std::uint64_t master, bool wrapped) override {
    calls.push_back(Call{.frame = frame, .master = master, .wrapped = wrapped});
  }
};

}  // namespace

// Every example played as `observeRun` plays it, each pad told to the run:
// the values it runs from the play are the second run's, and every routine
// the second run entered has a snapshot. An example with no planned routine
// answers no value.
TEST_F(RomValues, TheValuesFromThePlayAreTheSecondRuns) {
  const InputScript script = exampleScript();
  bool planned = false;
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    const std::string what(example.name);
    const Toolkit toolkit = toolkitOf(rom, kCycles, script);
    const Values reference = secondRun(rom, kCycles, script, toolkit.plan, toolkit.first);
    const Played played = steppedPlay(rom, kCycles, script, dir_, toolkit.plan);
    if (toolkit.plan.routines.empty()) {
      EXPECT_TRUE(played.values.enumerated.empty()) << what;
      EXPECT_EQ(played.values.variantsPlanned, 0u) << what;
      EXPECT_EQ(played.values.variantsRun, 0u) << what;
      EXPECT_TRUE(played.notes.empty()) << what;
      EXPECT_EQ(played.progress.snapshotsTaken, 0u) << what;
      continue;
    }
    planned = true;
    expectSameValues(reference, played, what);
    EXPECT_EQ(played.progress.snapshotsTaken, enteredOf(toolkit.plan, reference.notes)) << what;
  }
  EXPECT_TRUE(planned) << "an example plans a routine";
}

// The values asked once the run is finished are run from the planned
// routines as the whole run left them: the second run's, as the values asked
// before the end are.
TEST_F(RomValues, TheValuesAfterTheEndAreTheSecondRuns) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  const Toolkit toolkit = toolkitOf(rom, kCycles, script);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  const Values reference = secondRun(rom, kCycles, script, toolkit.plan, toolkit.first);
  ASSERT_FALSE(reference.observation.enumerated.empty());
  const Played played = steppedPlay(rom, kCycles, script, dir_, toolkit.plan, nullptr, true);
  expectSameValues(reference, played, "after the end");
  EXPECT_EQ(played.progress.snapshotsTaken, enteredOf(toolkit.plan, reference.notes));
}

// A run built to wait for its plan holds the main CPU's records until it is
// handed one, and an empty plan releases it; a second plan, a plan once the
// run is finished, and the values before an observation or the end after the
// plan, each throw. The values once the run is finished answer.
TEST_F(RomValues, TheRunHoldsUntilItsPlan) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir_ / "held", waiting(true)};
    std::uint64_t spent = 0;
    while (spent < kFrame) spent += machine.step();
    // Time for a thread that did not wait to play what the buffer handed over.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    while (run.progress().playedMaster == 0u && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const BufferedRun::Progress held = run.progress();
    EXPECT_EQ(held.playedMaster, 0u) << "nothing played before the plan";
    EXPECT_GT(held.held, 0u) << "the buffer holds the play";
    run.plan(EnumerationPlan{});
    std::vector<std::string> notes;
    static_cast<void>(run.observation(notes));
    EXPECT_EQ(run.progress().playedMaster, run.progress().hostMaster) << "the run plays to the host's boundary";
    EXPECT_THROW(run.plan(EnumerationPlan{}), std::logic_error);
    static_cast<void>(run.finish(notes));
    EXPECT_THROW(run.plan(EnumerationPlan{}), std::logic_error);
    RunObservation after;
    EXPECT_NO_THROW(after = run.enumerate(EnumerationPlan{}, notes, {})) << "the values once the run is finished";
    EXPECT_EQ(after.variantsPlanned, 0u);
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir_ / "unasked", waiting(false)};
    std::uint64_t spent = 0;
    while (spent < kFrame) spent += machine.step();
    std::vector<std::string> notes;
    static_cast<void>(run.observation(notes));
    run.plan(EnumerationPlan{});
    EXPECT_THROW(static_cast<void>(run.enumerate(EnumerationPlan{}, notes, {})), std::logic_error)
        << "no observation since the plan";
    static_cast<void>(run.observation(notes));
    EXPECT_NO_THROW(static_cast<void>(run.enumerate(EnumerationPlan{}, notes, {})));
  }
  {
    Snes machine{SnesConfig{.rom = rom}};
    BufferedRun run{machine, rom, dir_ / "planless", waiting(false)};
    std::vector<std::string> notes;
    static_cast<void>(run.finish(notes));
    EXPECT_THROW(run.plan(EnumerationPlan{}), std::logic_error) << "a run finished with no plan";
    EXPECT_THROW(static_cast<void>(run.enumerate(EnumerationPlan{}, notes, {})), std::logic_error)
        << "the values of a run finished with no plan";
  }
}

// A loader that calls its caller's return address: its value's run from the
// play ends at the return to its caller, the stack back above the entry's, as
// the second run's does.
TEST_F(RomValues, AValuesReturnIsTheStackPointerAsWellAsTheAddress) {
  const std::vector<std::uint8_t> rom = reenteringImage();
  const InputScript none;
  const Toolkit toolkit = toolkitOf(rom, kCycles, none);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  const Values reference = secondRun(rom, kCycles, none, toolkit.plan, toolkit.first);
  ASSERT_FALSE(reference.observation.enumerated.empty());
  const Played played = steppedPlay(rom, kCycles, none, dir_, toolkit.plan);
  expectSameValues(reference, played, "the caller's return");
}

// The `enumerating` cartridge played a quarter frame at a time, each frame's
// pads presented inside the frame report and told from there: every routine
// entered is rebuilt at its entry, and the values are the second run's over
// the same play.
TEST_F(RomValues, APadPresentedInsideAFrameReportRebuilds) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  const Toolkit toolkit = toolkitOf(rom, kCycles, script);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  const Played played = hostPlay(rom, kCycles, script, dir_, toolkit.plan, false);
  const Toolkit same = toolkitOf(rom, played.master, script);
  const Values reference = secondRun(rom, played.master, script, toolkit.plan, same.first);
  ASSERT_GT(reference.observation.variantsRun, 0u);
  expectSameValues(reference, played, "inside the report");
  EXPECT_EQ(played.progress.snapshotsTaken, enteredOf(toolkit.plan, reference.notes));
}

// As above, each frame's pads presented between two calls, after the keyframe.
TEST_F(RomValues, APadPresentedBetweenCallsRebuilds) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  const Toolkit toolkit = toolkitOf(rom, kCycles, script);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  const Played played = hostPlay(rom, kCycles, script, dir_, toolkit.plan, true);
  const Toolkit same = toolkitOf(rom, played.master, script);
  const Values reference = secondRun(rom, played.master, script, toolkit.plan, same.first);
  ASSERT_GT(reference.observation.variantsRun, 0u);
  expectSameValues(reference, played, "between calls");
  EXPECT_EQ(played.progress.snapshotsTaken, enteredOf(toolkit.plan, reference.notes));
}

// A keyframe the host takes where its call stopped inside a step, before the
// first call of the first loader: the loader's machine is rebuilt from it, and
// the values are the second run's over the same play.
TEST_F(RomValues, AKeyframeInsideAStepRebuilds) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript none;
  const Toolkit toolkit = toolkitOf(rom, kCycles, none);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  Snes machine{SnesConfig{.rom = rom}};
  Played played;
  {
    BufferedRun run{machine, rom, dir_, waiting(true)};
    run.plan(toolkit.plan);
    // Three master cycles a call, beside a machine stepped from power-on, until
    // a call stops inside a step.
    Snes stepped{SnesConfig{.rom = rom}};
    std::uint64_t boundary = 0;
    bool entered = false;
    do {
      machine.run(3u);
      while (boundary < machine.state().master) {
        boundary += stepped.step();
        const SnesState& at = stepped.state();
        if (((static_cast<Address>(at.cpu.pbr) << 16) | at.cpu.pc) == 0x008100u) entered = true;
      }
    } while (boundary == machine.state().master && !entered);
    ASSERT_NE(boundary, machine.state().master) << "the keyframe falls inside a step";
    run.keyframe();
    std::uint32_t frame = 0;
    while (machine.state().master < kCycles) {
      machine.run(kFrame / 4u);
      if (run.frame() != frame) {
        frame = run.frame();
        run.keyframe();
      }
    }
    machine.step();
    played.master = machine.state().master;
    closeOut(run, toolkit.plan, played);
  }
  const Toolkit same = toolkitOf(rom, played.master, none);
  const Values reference = secondRun(rom, played.master, none, toolkit.plan, same.first);
  ASSERT_GT(reference.observation.variantsRun, 0u);
  expectSameValues(reference, played, "a keyframe inside a step");
  EXPECT_EQ(played.progress.snapshotsTaken, enteredOf(toolkit.plan, reference.notes));
}

// The console's reset line pulled before the first loader is called: each
// entry after it is rebuilt across the reset from the state the run was bound
// at, or, with a keyframe after the reset, from that keyframe, which the
// machine's own counter places from zero again and which holds the reset.
TEST_F(RomValues, AResetInThePlayRebuildsAcrossIt) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript none;
  const Toolkit toolkit = toolkitOf(rom, kCycles, none);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  // No keyframe after the reset, one right after it, and one a hundred master
  // cycles after it.
  for (const std::uint64_t keyframeAt : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{100}}) {
    const std::string what = keyframeAt == 0u ? "no keyframe after the reset"
                                              : "a keyframe " + std::to_string(keyframeAt) + " after the reset";
    Snes machine{SnesConfig{.rom = rom}};
    Played played;
    {
      BufferedRun run{machine, rom, dir_ / std::to_string(keyframeAt), waiting(true)};
      run.plan(toolkit.plan);
      std::uint64_t spent = 0;
      while (spent < 200u) spent += machine.step();
      ASSERT_NE(((static_cast<Address>(machine.state().cpu.pbr) << 16) | machine.state().cpu.pc), 0x008100u);
      run.reset();
      if (keyframeAt == 1u) run.keyframe();
      if (keyframeAt == 100u) {
        spent = 0;
        while (spent < keyframeAt) spent += machine.step();
        run.keyframe();
      }
      std::uint32_t frame = 0;
      while (machine.state().master < kCycles) {
        machine.run(kFrame / 4u);
        if (run.frame() != frame) {
          frame = run.frame();
          run.keyframe();
        }
      }
      machine.step();
      closeOut(run, toolkit.plan, played);
    }
    EXPECT_EQ(played.progress.snapshotsRefused, 0u) << what;
    EXPECT_FALSE(anyNoteHolds(played.observedNotes, "could not be rebuilt")) << what;
    EXPECT_GT(played.progress.snapshotsTaken, 0u) << what;
    EXPECT_GT(played.values.variantsRun, 0u) << what;
  }
}

// The machine rebuilt from power-on across a reset the host pulled between
// two steps is the machine stepped to the reset, reset and stepped on, byte
// for byte; a target that falls inside a step is refused, naming the step.
TEST(RomValuesRebuild, AResetBetweenTheBaseAndTheEntry) {
  const std::vector<std::uint8_t> rom = resettingImage();
  Snes host{SnesConfig{.rom = rom}};
  const SnesState base = host.state();
  std::uint64_t spent = 0;
  while (spent < kFrame + kFrame / 3u) spent += host.step();
  const std::uint64_t resetAt = spent;
  host.reset();
  while (spent < resetAt + kFrame / 2u) spent += host.step();
  const std::uint64_t target = spent;
  const SnesState expected = host.state();

  const detail::ResetEvent reset{.master = resetAt, .sequence = 1};
  Snes sandbox{SnesConfig{.rom = rom}};
  std::string why;
  ASSERT_TRUE(detail::rebuildAt(sandbox, base, 0, 0, {}, std::span(&reset, 1), target, expected.cpu, expected.wram, why))
      << why;
  EXPECT_EQ(sandbox.state().asBytes(), expected.asBytes());

  const std::uint64_t next = target + host.step();
  Snes past{SnesConfig{.rom = rom}};
  EXPECT_FALSE(
      detail::rebuildAt(past, base, 0, 0, {}, std::span(&reset, 1), target + 1u, expected.cpu, expected.wram, why));
  EXPECT_EQ(why, "the step ending at master cycle " + std::to_string(next) + " passed the entry's " +
                     std::to_string(target + 1u));
}

// A base taken where the host's call stopped inside a step, at the master
// cycles it stopped at, rebuilds the boundary after it: the first step
// finishes that step. A pad told after the base reaches the sandbox once its
// master cycles are reached; one told before it is in the base already.
TEST(RomValuesRebuild, ABaseInsideAStepAndThePadsAfterIt) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  // The host runs three master cycles a call, a machine stepped from power-on
  // beside it, until a call stops where the stepped machine's boundaries pass
  // over: inside a step.
  Snes host{SnesConfig{.rom = rom}};
  Snes stepped{SnesConfig{.rom = rom}};
  std::uint64_t boundary = 0;
  do {
    host.run(3u);
    while (boundary < host.state().master) boundary += stepped.step();
  } while (boundary == host.state().master && host.state().master < 2u * kFrame);
  ASSERT_NE(boundary, host.state().master) << "the base falls inside a step";
  const SnesState base = host.state();
  const std::uint64_t baseMaster = base.master;
  std::uint64_t spent = baseMaster + host.step();
  ASSERT_EQ(boundary, spent) << "the host's step finishes the step the base fell inside";
  Joypad held;
  held.start = true;
  Joypad other;
  other.select = true;
  host.setJoypad(JoypadPort::One, held);
  const detail::PadEvent stale{.master = 0, .frame = 0, .port = JoypadPort::Two, .held = portHolding(other), .sequence = 1};
  const detail::PadEvent pad{.master = spent, .frame = 0, .port = JoypadPort::One, .held = portHolding(held), .sequence = 2};
  while (spent < baseMaster + kFrame) spent += host.step();
  host.setJoypad(JoypadPort::Two, other);
  const SnesState expected = host.state();
  const detail::PadEvent last{.master = spent, .frame = 0, .port = JoypadPort::Two, .held = portHolding(other), .sequence = 3};
  const detail::PadEvent pads[] = {stale, pad, last};

  Snes sandbox{SnesConfig{.rom = rom}};
  std::string why;
  ASSERT_TRUE(detail::rebuildAt(sandbox, base, baseMaster, 1, pads, {}, spent, expected.cpu, expected.wram, why))
      << why;
  EXPECT_EQ(sandbox.state().asBytes(), expected.asBytes());
  EXPECT_EQ(sandbox.joypad(JoypadPort::One), std::optional<Joypad>(held));
  EXPECT_EQ(sandbox.joypad(JoypadPort::Two), std::optional<Joypad>(other)) << "a pad told at the entry's own cycles";

  Snes early{SnesConfig{.rom = rom}};
  const detail::PadEvent first[] = {stale, pad};
  std::string ignored;
  static_cast<void>(detail::rebuildAt(early, base, baseMaster, 1, first, {}, spent, expected.cpu, expected.wram, ignored));
  EXPECT_FALSE(early.joypad(JoypadPort::Two).has_value()) << "a pad told before the base is not given again";

  Snes counted{SnesConfig{.rom = rom}};
  EXPECT_FALSE(detail::rebuildAt(counted, base, base.master - 1u, 1, pads, {}, spent, expected.cpu, expected.wram, why))
      << "a base placed a cycle early misses the boundary";
}

// A disassembly handed a host's run and a way of running the values hands it
// the plan it makes and takes its answer as the second run's; without one it
// runs nothing and still carries the plan, as a disassembly stopped as the
// lift begins does.
TEST(RomValuesRequest, TheHostsFunctionRunsThePlan) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  std::vector<std::string> firstNotes;
  const RunObservation first = observeRun(rom, kSecond, script, firstNotes);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observed = std::make_shared<RunObservation>(first);
  request.observedNotes = firstNotes;

  const CartridgeDisassembly without = disassembleCartridge(request);
  ASSERT_FALSE(without.plan.routines.empty());
  EXPECT_TRUE(without.enumerated.empty()) << "a host's run without the function runs nothing";
  EXPECT_EQ(without.enumeration.planned, 0u);
  EXPECT_EQ(without.enumeration.run, 0u);

  const Values answer = secondRun(rom, kSecond, script, without.plan, first);
  ASSERT_FALSE(answer.observation.enumerated.empty());
  std::optional<EnumerationPlan> given;
  CartridgeRequest asking = request;
  asking.observed = std::make_shared<RunObservation>(first);
  asking.enumerate = [&](const EnumerationPlan& plan, std::vector<std::string>& notes, const ProgressSink&) {
    given = plan;
    notes.push_back("enumerate sub_008100: a note the host's function made");
    return answer.observation;
  };
  const CartridgeDisassembly with = disassembleCartridge(asking);
  ASSERT_TRUE(given.has_value());
  EXPECT_TRUE(samePlan(*given, without.plan));
  EXPECT_TRUE(samePlan(with.plan, without.plan));
  EXPECT_EQ(with.enumerated, answer.observation.enumerated);
  EXPECT_EQ(with.enumeration.planned, answer.observation.variantsPlanned);
  EXPECT_EQ(with.enumeration.run, answer.observation.variantsRun);
  EXPECT_EQ(with.enumeration.returned, answer.observation.variantsReturned);
  EXPECT_EQ(with.enumeration.confined, answer.observation.variantsConfined);
  EXPECT_EQ(with.enumeration.cycles, answer.observation.enumerationCycles);
  ASSERT_TRUE(with.record.has_value());
  EXPECT_EQ(with.record->observation.enumerated, answer.observation.enumerated);
  EXPECT_EQ(with.record->observation.variantsRun, answer.observation.variantsRun);
  EXPECT_EQ(with.record->observation.enumerationCycles, answer.observation.enumerationCycles);
  EXPECT_EQ(with.record->enumerationNotes,
            (std::vector<std::string>{"enumerate sub_008100: a note the host's function made"}));
  EXPECT_NE(std::find(with.notes.begin(), with.notes.end(), "enumerate sub_008100: a note the host's function made"),
            with.notes.end());

  const std::vector<std::uint8_t> other = resettingImage();
  std::vector<std::string> otherNotes;
  const RunObservation otherFirst = observeRun(other, kSecond, script, otherNotes);
  CartridgeRequest unplanned;
  unplanned.rom = other;
  unplanned.captureSound = false;
  unplanned.observed = std::make_shared<RunObservation>(otherFirst);
  unplanned.observedNotes = otherNotes;
  int asked = 0;
  unplanned.enumerate = [&](const EnumerationPlan&, std::vector<std::string>&, const ProgressSink&) {
    ++asked;
    return RunObservation{};
  };
  const CartridgeDisassembly none = disassembleCartridge(unplanned);
  ASSERT_TRUE(none.plan.routines.empty());
  EXPECT_EQ(asked, 0) << "an empty plan asks the host for nothing";

  bool liftTold = false;
  CartridgeRequest stopping = request;
  stopping.observed = std::make_shared<RunObservation>(first);
  stopping.progress = [&](const Progress& p) {
    if (p.stage == "lifting the files") liftTold = true;
  };
  stopping.stop = [&] { return liftTold; };
  const CartridgeDisassembly stopped = disassembleCartridge(stopping);
  EXPECT_TRUE(stopped.stopped);
  EXPECT_TRUE(samePlan(stopped.plan, without.plan));
}

// The plan over a tree's record, made with the sound program captured and
// without it, is one plan.
TEST(RomValuesRequest, ThePlanWithTheSoundOffIsThePlanWithItOn) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  std::vector<std::string> notes;
  const RunObservation first = observeRun(rom, kSecond, exampleScript(), notes);
  CartridgeRequest request;
  request.rom = rom;
  request.bootMasterCycles = kSecond / 2u;
  request.records = std::make_shared<const FoldedRecords>(
      FoldedRecords{.folded = foldRecords(std::vector<RunRecord>{
                        RunRecord{.observation = first, .notes = notes, .enumerationNotes = {}}}),
                    .heads = {RecordHead{.file = {}, .counts = countsOf(first), .distinct = true}}});
  request.captureSound = true;
  const CartridgeDisassembly on = disassembleCartridge(request);
  request.captureSound = false;
  const CartridgeDisassembly off = disassembleCartridge(request);
  ASSERT_FALSE(off.plan.routines.empty());
  EXPECT_TRUE(samePlan(on.plan, off.plan));
}

// A planned routine the play never entered is noted, by the run's values and
// by the toolkit's second run, in one sentence; a routine of the tree's plan
// the run was never handed is not run, counted or noted.
TEST_F(RomValues, ARoutineNotEnteredIsNotedAndOneNeverHandedIsNot) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  const Toolkit toolkit = toolkitOf(rom, kCycles, script);
  const PlannedRoutine never{.address = 0x00FFF0u,
                             .label = "sub_00FFF0",
                             .inputs = {EnumerationInput{.reg = InputRegister::X, .bits = 8, .values = {0u, 1u}, .memory = std::nullopt}}};
  EnumerationPlan handed = toolkit.plan;
  handed.routines.push_back(never);
  const Values reference = secondRun(rom, kCycles, script, handed, toolkit.first);
  EXPECT_TRUE(anyNoteHolds(reference.notes, "enumerate sub_00FFF0: the run did not enter it; nothing run"));
  std::uint64_t values = 0;
  for (const PlannedRoutine& routine : handed.routines) {
    for (const EnumerationInput& in : routine.inputs) values += in.values.size();
  }
  EXPECT_EQ(reference.observation.variantsPlanned, values) << "a routine not entered counts its values as planned";

  const Played played = steppedPlay(rom, kCycles, script, dir_ / "handed", handed);
  EXPECT_EQ(played.notes, reference.notes);
  EXPECT_EQ(played.values.variantsPlanned, reference.observation.variantsPlanned);

  // The run handed the toolkit's plan, asked for the values of a plan that holds one routine more.
  const Played unhanded = steppedPlay(rom, kCycles, script, dir_ / "unhanded", toolkit.plan);
  const Played asked = steppedPlay(rom, kCycles, script, dir_ / "asked", toolkit.plan, &handed);
  EXPECT_EQ(asked.notes, unhanded.notes) << "the routine the run was never handed is not noted";
  EXPECT_EQ(asked.values.variantsPlanned, unhanded.values.variantsPlanned) << "nor counted";
  EXPECT_EQ(asked.values.enumerated, unhanded.values.enumerated);
}

// A pad the frame report presents between the frame's keyframe and the first
// entry of a planned routine reaches the work RAM through the auto-read: told
// to the run, the routine's machine is rebuilt; untold, it cannot be, which is
// noted once for the routine, never tried again at its later entries, and not
// said to be a routine the run did not enter.
TEST_F(RomValues, APadTheRunWasNotToldIsARebuildRefusedOnce) {
  const std::vector<std::uint8_t> rom = padReadingImage(false);
  std::string error;
  const std::optional<InputScript> script = parseInputScript("frame 12 1 start\n", error);
  ASSERT_TRUE(script.has_value()) << error;
  const EnumerationPlan plan{.routines = {PlannedRoutine{.address = 0x008100u, .label = "sub_008100", .inputs = {}}},
                             .recordedClasses = {}};
  const Played told = hostPlay(rom, 20u * kFrame, *script, dir_ / "told", plan, false);
  EXPECT_EQ(told.progress.snapshotsTaken, 1u);
  EXPECT_EQ(told.progress.snapshotsRefused, 0u);
  EXPECT_FALSE(anyNoteHolds(told.observedNotes, "could not be rebuilt"));
  EXPECT_TRUE(told.notes.empty());

  const Played untold = hostPlay(rom, 20u * kFrame, *script, dir_ / "untold", plan, false, true);
  EXPECT_EQ(untold.progress.snapshotsTaken, 0u);
  EXPECT_EQ(untold.progress.snapshotsRefused, 1u);
  const auto refusals = std::count_if(untold.observedNotes.begin(), untold.observedNotes.end(), [](const std::string& n) {
    return n.rfind("enumerate sub_008100: the machine at its entry could not be rebuilt from the keyframe at frame ", 0) ==
               0 &&
           n.find("; nothing run") != std::string::npos;
  });
  EXPECT_EQ(refusals, 1) << "noted once, though the routine is entered every frame after";
  EXPECT_TRUE(untold.notes.empty()) << "a routine whose machine was refused is not one the run did not enter";
}

// A value's run of a routine that waits a frame and reads the pads reads the
// pads the host presented in that frame: the values from the play are the
// second run's, whose script holds B the frame after Start and leaves port 2
// empty.
TEST_F(RomValues, AValuesRunReadsTheSessionsPads) {
  const std::vector<std::uint8_t> rom = padReadingImage(true);
  std::string error;
  const std::optional<InputScript> script = parseInputScript("frame 12 1 start\nframe 13 1 b\n", error);
  ASSERT_TRUE(script.has_value()) << error;
  EnumerationPlan plan{.routines = {PlannedRoutine{
                           .address = 0x008100u,
                           .label = "sub_008100",
                           .inputs = {EnumerationInput{.reg = InputRegister::X, .bits = 8, .values = {0u, 1u}, .memory = std::nullopt}}}},
                       .recordedClasses = std::vector<std::uint16_t>(0x20000u, 0u)};
  plan.recordedClasses[0x20u] = 1u;
  plan.recordedClasses[0x21u] = 1u;
  const std::uint64_t cycles = 20u * kFrame;
  std::vector<std::string> firstNotes;
  const RunObservation first = observeRun(rom, cycles, *script, firstNotes);
  const Values reference = secondRun(rom, cycles, *script, plan, first);
  ASSERT_EQ(reference.observation.enumerated.size(), 1u);
  ASSERT_EQ(reference.observation.enumerated[0].extents.size(), 1u);
  const std::vector<std::uint8_t>& read = reference.observation.enumerated[0].extents[0].values;
  ASSERT_EQ(read.size(), 2u);
  EXPECT_EQ(read[0], 0x80u) << "B, the frame after Start";
  EXPECT_EQ(read[1] & 1u, 0u) << "no pad in port 2";
  const Played played = steppedPlay(rom, cycles, *script, dir_, plan);
  expectSameValues(reference, played, "the session's pads");
}

// The script's pads reach a machine at a wrap of the beam, those of the frame
// given, and at no other call.
TEST(RomValuesPads, TheScriptsPadsArePresentedAtAWrap) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  Snes machine{SnesConfig{.rom = rom}};
  detail::ScriptPads pads{script};
  pads.present(machine, 2, 100, false);
  EXPECT_FALSE(machine.joypad(JoypadPort::One).has_value()) << "no wrap, nothing presented";
  pads.present(machine, 2, 200, true);
  EXPECT_EQ(machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, 2));
  ASSERT_TRUE(machine.joypad(JoypadPort::One).has_value());
  EXPECT_TRUE(machine.joypad(JoypadPort::One)->b);
  pads.present(machine, 6, 300, true);
  EXPECT_EQ(machine.joypad(JoypadPort::One), script.padAt(JoypadPort::One, 6));
}

// A session's pads reach a machine once its master cycles reach theirs, those
// at one master in order; a call with fewer cycles than the last starts again
// from the first event at those cycles.
TEST(RomValuesPads, TheSessionsPadsArePresentedByMasterCycle) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  Snes machine{SnesConfig{.rom = rom}};
  Joypad b;
  b.b = true;
  Joypad y;
  y.y = true;
  const detail::PadEvent events[] = {
      {.master = 100, .frame = 0, .port = JoypadPort::One, .held = portHolding(b), .sequence = 1},
      {.master = 200, .frame = 0, .port = JoypadPort::One, .held = portHolding(y), .sequence = 2},
      {.master = 200, .frame = 0, .port = JoypadPort::Two, .held = portHolding(b), .sequence = 3},
      {.master = 300, .frame = 1, .port = JoypadPort::One, .held = portHolding(std::nullopt), .sequence = 4},
  };
  detail::SessionPads pads{events};
  pads.present(machine, 0, 99, false);
  EXPECT_FALSE(machine.joypad(JoypadPort::One).has_value());
  pads.present(machine, 0, 100, false);
  EXPECT_EQ(machine.joypad(JoypadPort::One), std::optional<Joypad>(b));
  pads.present(machine, 0, 250, false);
  EXPECT_EQ(machine.joypad(JoypadPort::One), std::optional<Joypad>(y));
  EXPECT_EQ(machine.joypad(JoypadPort::Two), std::optional<Joypad>(b));
  pads.present(machine, 1, 300, true);
  EXPECT_FALSE(machine.joypad(JoypadPort::One).has_value());

  machine.setJoypad(JoypadPort::One, std::nullopt);
  machine.setJoypad(JoypadPort::Two, std::nullopt);
  pads.present(machine, 0, 200, false);
  EXPECT_EQ(machine.joypad(JoypadPort::One), std::optional<Joypad>(y)) << "from the first event at 200 again";
  EXPECT_EQ(machine.joypad(JoypadPort::Two), std::optional<Joypad>(b));
  machine.setJoypad(JoypadPort::One, std::nullopt);
  pads.present(machine, 0, 250, false);
  EXPECT_FALSE(machine.joypad(JoypadPort::One).has_value()) << "an event presented once is not presented again";
}

// A value's pads are told the snapshot's frame and master cycles before its
// first step, then the master cycles after each step, the frame counted up
// and `wrapped` set at each wrap of the beam.
TEST(RomValuesPads, AValuesPadsAreToldBeforeItsFirstStepAndAfterEach) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const CartridgeBoard board = cartridgeBoard(rom);
  Snes machine{SnesConfig{.rom = rom}};
  std::uint64_t spent = 0;
  while ((static_cast<Address>(machine.state().cpu.pbr) << 16 | machine.state().cpu.pc) != 0x008100u) {
    spent += machine.step();
  }
  detail::Planned planned;
  planned.routine = PlannedRoutine{.address = 0x008100u, .label = "sub_008100", .inputs = {}};
  planned.longest = kSecond;
  planned.footprint.assign(0x20000u, true);
  for (std::uint16_t r = 0x2100u; r <= 0x43FFu; ++r) planned.registers.insert(r);
  const detail::Snapshot snapshot{.state = machine.state(),
                                  .shadow = ir::Provenance{board, rom.size(), 64},
                                  .returnTo = 0x00804Du,
                                  .enteredFrom = 0x00804Au,
                                  .entryS = machine.state().cpu.s,
                                  .frame = 3,
                                  .spent = spent};
  const detail::VariantSetting setting{.reg = InputRegister::X, .bits = 16, .memory = std::nullopt, .value = 0};
  SnesState state = snapshot.state;
  ir::Provenance copy = snapshot.shadow;
  detail::setInput(state, setting, copy);
  Snes sandbox{SnesConfig{.rom = rom}};
  ASSERT_TRUE(sandbox.restore(state));
  detail::Recorder rec{detail::MachineView{sandbox}, copy};
  copy.carries = &rec;
  sandbox.setObserver(&rec);
  detail::Lockstep step{board, rom.size(), state.cpu, copy};
  step.expectedReturns.insert(snapshot.returnTo);
  step.expectedNext = 0x008100u;
  std::vector<std::string> notes;
  std::uint64_t cycles = 0;
  std::vector<bool> scratch(0x20000u, false);
  bool wroteScratch = false;
  bool inputWritten = false;
  HeardPads heard;
  const std::optional<EnumeratedRun> run =
      detail::runVariant(snapshot, planned, {}, scratch, wroteScratch, inputWritten, setting, sandbox, step, rec, copy,
                         rom, board, heard, "sub_008100", notes, cycles);
  sandbox.setObserver(nullptr);
  ASSERT_TRUE(run.has_value()) << (notes.empty() ? std::string() : notes.back());
  ASSERT_GE(heard.calls.size(), 2u);
  EXPECT_EQ(heard.calls[0].frame, 3u);
  EXPECT_EQ(heard.calls[0].master, spent);
  EXPECT_FALSE(heard.calls[0].wrapped);
  EXPECT_EQ(heard.calls.back().master, spent + cycles) << "the last call is at the value's last boundary";
  std::uint32_t frame = 3;
  for (std::size_t i = 1; i < heard.calls.size(); ++i) {
    EXPECT_GT(heard.calls[i].master, heard.calls[i - 1].master) << i;
    if (heard.calls[i].wrapped) ++frame;
    EXPECT_EQ(heard.calls[i].frame, frame) << i;
  }

  // A value whose return address is never reached runs its second of the
  // master clock across many wraps, the frame counted at each.
  detail::Snapshot endless = snapshot;
  endless.returnTo = 0xFFFFFFu;
  ASSERT_TRUE(sandbox.restore(state));
  ir::Provenance again = endless.shadow;
  detail::Recorder rec2{detail::MachineView{sandbox}, again};
  again.carries = &rec2;
  sandbox.setObserver(&rec2);
  detail::Lockstep step2{board, rom.size(), state.cpu, again};
  step2.expectedReturns.insert(endless.returnTo);
  step2.expectedNext = 0x008100u;
  HeardPads long_;
  std::vector<std::string> refused;
  planned.longest = 0;
  const std::optional<EnumeratedRun> none =
      detail::runVariant(endless, planned, {}, scratch, wroteScratch, inputWritten, setting, sandbox, step2, rec2, again,
                         rom, board, long_, "sub_008100", refused, cycles);
  sandbox.setObserver(nullptr);
  EXPECT_FALSE(none.has_value());
  const auto wraps = std::count_if(long_.calls.begin(), long_.calls.end(), [](const HeardPads::Call& c) { return c.wrapped; });
  EXPECT_GE(wraps, 50);
  EXPECT_EQ(long_.calls.back().frame, 3u + static_cast<std::uint32_t>(wraps));
}

// The values of a plan the run was handed more routines than: the routines
// the asked plan lacks are not run, counted or noted, and each routine's
// inputs are the asked plan's.
TEST_F(RomValues, TheAskedPlanNamesTheInputs) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const InputScript script = exampleScript();
  const Toolkit toolkit = toolkitOf(rom, kCycles, script);
  ASSERT_FALSE(toolkit.plan.routines.empty());
  EnumerationPlan handed = toolkit.plan;
  handed.routines.push_back(PlannedRoutine{
      .address = 0x00FFF0u,
      .label = "sub_00FFF0",
      .inputs = {EnumerationInput{.reg = InputRegister::X, .bits = 8, .values = {0u, 1u}, .memory = std::nullopt}}});
  const Played lacking = steppedPlay(rom, kCycles, script, dir_ / "lacking", handed, &toolkit.plan);
  const Values reference = secondRun(rom, kCycles, script, toolkit.plan, toolkit.first);
  expectSameValues(reference, lacking, "the asked plan lacks a routine");

  EnumerationPlan trimmed = toolkit.plan;
  for (PlannedRoutine& routine : trimmed.routines) {
    for (EnumerationInput& in : routine.inputs) in.values.resize(1u);
  }
  const Played fewer = steppedPlay(rom, kCycles, script, dir_ / "fewer", toolkit.plan, &trimmed);
  const Values fewerReference = secondRun(rom, kCycles, script, trimmed, toolkit.first);
  ASSERT_LT(fewerReference.observation.variantsPlanned, reference.observation.variantsPlanned);
  expectSameValues(fewerReference, fewer, "the asked plan's inputs");
}

// A reset told before the base is in the base and is not pulled again; a
// register file or a byte of work RAM that differs at the entry, and a kept
// work RAM of another size, are refused and named.
TEST(RomValuesRebuild, WhatTheRebuildRefuses) {
  const std::vector<std::uint8_t> rom = resettingImage();
  Snes host{SnesConfig{.rom = rom}};
  std::uint64_t spent = 0;
  while (spent < kFrame / 3u) spent += host.step();
  const std::uint64_t resetAt = spent;
  host.reset();
  while (spent < resetAt + kFrame / 4u) spent += host.step();
  const SnesState base = host.state();
  const std::uint64_t baseMaster = spent;
  while (spent < baseMaster + kFrame / 4u) spent += host.step();
  const SnesState expected = host.state();
  const detail::ResetEvent reset{.master = resetAt, .sequence = 1};
  std::string why;

  Snes after{SnesConfig{.rom = rom}};
  ASSERT_TRUE(detail::rebuildAt(after, base, baseMaster, 1, {}, std::span(&reset, 1), spent, expected.cpu,
                                expected.wram, why))
      << why;
  EXPECT_EQ(after.state().asBytes(), expected.asBytes()) << "the reset before the base is not pulled again";

  Cpu65816State otherCpu = expected.cpu;
  otherCpu.a = static_cast<std::uint16_t>(otherCpu.a ^ 0x0101u);
  Snes cpu{SnesConfig{.rom = rom}};
  EXPECT_FALSE(detail::rebuildAt(cpu, base, baseMaster, 1, {}, {}, spent, otherCpu, expected.wram, why));
  EXPECT_EQ(why, "the register file differs from the entry's record");

  std::vector<std::uint8_t> otherWram(expected.wram.begin(), expected.wram.end());
  otherWram[0x10005u] = static_cast<std::uint8_t>(otherWram[0x10005u] ^ 0xFFu);
  Snes wram{SnesConfig{.rom = rom}};
  EXPECT_FALSE(detail::rebuildAt(wram, base, baseMaster, 1, {}, {}, spent, expected.cpu, otherWram, why));
  EXPECT_EQ(why, "work RAM differs at $7F:0005");

  Joypad held;
  held.a = true;
  const detail::PadEvent atBase{.master = baseMaster, .frame = 0, .port = JoypadPort::One, .held = portHolding(held), .sequence = 2};
  Snes still{SnesConfig{.rom = rom}};
  ASSERT_TRUE(detail::rebuildAt(still, base, baseMaster, 1, std::span(&atBase, 1), {}, baseMaster, base.cpu, base.wram,
                                why))
      << why;
  EXPECT_EQ(still.joypad(JoypadPort::One), std::optional<Joypad>(held)) << "an event at the base's own cycles";

  otherWram.resize(0x100u);
  Snes small{SnesConfig{.rom = rom}};
  EXPECT_FALSE(detail::rebuildAt(small, base, baseMaster, 1, {}, {}, spent, expected.cpu, otherWram, why));
  EXPECT_EQ(why, "the kept work RAM is not the machine's size");
}

}  // namespace snaggletooth::disasm
