// The toolkit runs a loader once for every entry its index can select. The
// `enumerating` cartridge calls four loaders for only some of their entries;
// the cases pin which routines are planned and why the others are not, which
// registers are inputs and at what width, the second run's snapshot,
// footprint and self-check, every way a value is kept or refused, and what
// the manifest and the files then say. A few cases build an image of their
// own where the cartridge has no instance of what they pin. The last hold the
// snapshot as a run keeps it, in RAM or in a file, to the snapshot taken.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "ir/ir_dataflow.h"
#include "ir/ir_provenance.h"
#include "rom/rom_disasm.h"
#include "rom/rom_enumerate.h"
#include "rom/rom_observe.h"
#include "rom/rom_observe_internal.h"
#include "rom/rom_text.h"
#include "run_test_support.h"

namespace snaggletooth::disasm {
namespace {

using examples::enumeratingImage;
using examples::loRomImage;
using examples::put;

constexpr std::uint64_t kSecond = 21'477'272u;  // one second of the master clock

// The cartridge disassembled with a run of one second.
CartridgeDisassembly disassembled(const std::vector<std::uint8_t>& rom) {
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = kSecond;
  return disassembleCartridge(request);
}

// The `enumerating` cartridge, disassembled once for every case that reads it.
const std::vector<std::uint8_t>& enumeratingRom() {
  static const std::vector<std::uint8_t> rom = enumeratingImage();
  return rom;
}
const CartridgeDisassembly& enumerating() {
  static const CartridgeDisassembly out = disassembled(enumeratingRom());
  return out;
}

struct PlanAndNotes {
  EnumerationPlan plan;
  std::vector<std::string> notes;
};

// The plan over a disassembly, with the notes it wrote.
PlanAndNotes planOf(const CartridgeDisassembly& disassembly, std::span<const std::uint8_t> rom) {
  const ProvenProgram proven = proveProgram(disassembly, rom);
  PlanAndNotes out;
  out.plan = enumerationPlan(disassembly, proven, out.notes);
  return out;
}

const PlannedRoutine* routineAt(const EnumerationPlan& plan, Address address) {
  const auto found = std::find_if(plan.routines.begin(), plan.routines.end(),
                                  [&](const PlannedRoutine& r) { return r.address == address; });
  return found == plan.routines.end() ? nullptr : &*found;
}

bool hasNote(const std::vector<std::string>& notes, const std::string& note) {
  return std::find(notes.begin(), notes.end(), note) != notes.end();
}

std::vector<std::uint32_t> evens(std::uint32_t count) {
  std::vector<std::uint32_t> out;
  for (std::uint32_t i = 0; i < count; ++i) out.push_back(2u * i);
  return out;
}

// ---- the plan -------------------------------------------------------------------

// The writers of every staged extent and the routines that call them: the
// four loaders whose index a caller bounds and the two that load and mask
// their own are planned; the reset routine, the routine reset jumps to, the
// fifth loader's X, the vertical-blank handler and the sixth routine's X are
// each named once, in address order.
TEST(RomEnumerate, TheWritersAndTheirCallersArePlanned) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  std::vector<std::string> labels;
  for (const PlannedRoutine& routine : planned.plan.routines) labels.push_back(routine.label);
  EXPECT_EQ(labels, (std::vector<std::string>{"sub_008100", "sub_008500", "sub_008800", "sub_008B00", "sub_008D00",
                                              "sub_009200"}));
  EXPECT_EQ(planned.notes,
            (std::vector<std::string>{
                "enumerate reset: entered by a jump, no return to end at; not run",
                "enumerate loc_008700: entered by a jump, no return to end at; not run",
                "enumerate sub_008D00: X is bounded on every path and read on none before it is written; not an input",
                "enumerate nmi_native: entered by a jump, no return to end at; not run",
                "enumerate sub_009200: X is bounded on every path and read on none before it is written; not an input",
            }));
}

// A routine only a jump enters has no return the snapshot can name to end a
// value's run at.
TEST(RomEnumerate, ARoutineNoCallEntersIsNotRun) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  EXPECT_EQ(routineAt(planned.plan, 0x008700u), nullptr);
  EXPECT_TRUE(hasNote(planned.notes, "enumerate loc_008700: entered by a jump, no return to end at; not run"));
}

// A site no routine holds — code the CPU ran in work RAM — has no routine to run.
TEST(RomEnumerate, ABareSiteIsNotRun) {
  CartridgeDisassembly disassembly = enumerating();
  ASSERT_FALSE(disassembly.staged.empty());
  disassembly.staged.front().writers.push_back(StagedWriter{.writer = ir::Writer{.site = 0x7E1000u, .engine = false},
                                                            .unwritten = false,
                                                            .bytes = 1,
                                                            .origin = {},
                                                            .sources = {}});
  const PlanAndNotes planned = planOf(disassembly, enumeratingRom());
  ASSERT_FALSE(planned.notes.empty());
  EXPECT_EQ(planned.notes.front(), "enumerate $7E:1000: no routine holds the site; not run");
  EXPECT_EQ(planned.plan.routines.size(), 6u) << "the routines are planned as before";
}

// A routine the analysis reaches by no path has no state at its entry.
TEST(RomEnumerate, ARoutineNoPathReachesIsNotRun) {
  const CartridgeDisassembly& disassembly = enumerating();
  const std::vector<std::uint8_t>& rom = enumeratingRom();
  const CartridgeBoard board = disassembly.board;
  ProvenProgram proven;
  proven.image = [board, &rom](ir::Address address) -> std::optional<std::uint8_t> {
    const std::optional<std::size_t> offset = romOffset(board, address, rom.size());
    if (!offset) return std::nullopt;
    return rom[*offset];
  };
  const ir::Canonical canonical = [board, &rom](ir::Address address) -> std::optional<ir::Address> {
    const std::optional<std::size_t> offset = romOffset(board, address, rom.size());
    if (!offset) return std::nullopt;
    return romAddress(board.map, *offset);
  };
  proven.flow = std::make_unique<ir::Dataflow>(disassembly.program, std::vector<ir::FlowEntry>{},
                                               std::vector<ir::Sighting>{}, proven.image, canonical);
  std::vector<std::string> notes;
  const EnumerationPlan plan = enumerationPlan(disassembly, proven, notes);
  EXPECT_TRUE(plan.routines.empty());
  for (const char* label : {"sub_008100", "sub_008500", "sub_008800", "sub_008B00", "sub_009200"}) {
    EXPECT_TRUE(hasNote(notes, std::string("enumerate ") + label +
                                   ": no path the analysis follows reaches its entry; not run"))
        << label;
  }
}

// An index the caller masks and doubles before the call: eight values at the
// sixteen bits the entry's mode gives X.
TEST(RomEnumerate, AnIndexMaskedInTheCallerIsAnInput) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(loader, nullptr);
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::X);
  EXPECT_EQ(loader->inputs[0].bits, 16u);
  EXPECT_EQ(loader->inputs[0].values, evens(8));
}

// An index the caller compares against four and branches past on the carry:
// the four values below it.
TEST(RomEnumerate, AnIndexComparedInTheCallerIsAnInput) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008800u);
  ASSERT_NE(loader, nullptr);
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::A);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 1, 2, 3}));
}

// An index the routine loads from work RAM itself and masks is a memory input:
// the address, at the width of the load, over the four values the mask admits.
TEST(RomEnumerate, AnIndexLoadedFromWorkRamAndBoundedInsideIsAnInput) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008500u);
  ASSERT_NE(loader, nullptr);
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].memory, std::optional<Address>(0x7F0012u));
  EXPECT_EQ(loader->inputs[0].bits, 16u);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 2, 4, 6}));
  for (const std::string& note : planned.notes) EXPECT_EQ(note.find("sub_008500"), std::string::npos) << note;
}

// The width is the entry's: A at eight bits for the loader entered with an
// eight-bit accumulator, at sixteen for the one entered with a sixteen-bit one.
TEST(RomEnumerate, TheWidthIsTheEntryModes) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* narrow = routineAt(planned.plan, 0x008B00u);
  const PlannedRoutine* wide = routineAt(planned.plan, 0x008800u);
  ASSERT_NE(narrow, nullptr);
  ASSERT_NE(wide, nullptr);
  ASSERT_EQ(narrow->inputs.size(), 1u);
  EXPECT_EQ(narrow->inputs[0].reg, InputRegister::A);
  EXPECT_EQ(narrow->inputs[0].bits, 8u);
  EXPECT_EQ(narrow->inputs[0].values, (std::vector<std::uint32_t>{0, 1, 2, 3}));
  ASSERT_EQ(wide->inputs.size(), 1u);
  EXPECT_EQ(wide->inputs[0].bits, 16u);
}

// A writer entered with the direct register and the data bank each bounded to
// several values, and A, X and Y each one value: no input.
std::vector<std::uint8_t> boundedDirectImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE       -> native
      0xC2u, 0x30u,                // $8002 REP #$30
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $8004 LDA $7E:0010
      0x29u, 0x03u, 0x00u,         // $8008 AND #$0003
      0x5Bu,                       // $800B TCD             D in {0, 1, 2, 3}
      0xE2u, 0x20u,                // $800C SEP #$20
      0xAFu, 0x12u, 0x00u, 0x7Eu,  // $800E LDA $7E:0012
      0x29u, 0x01u,                // $8012 AND #$01
      0x48u,                       // $8014 PHA
      0xABu,                       // $8015 PLB             DBR in {0, 1}
      0xC2u, 0x30u,                // $8016 REP #$30
      0xA9u, 0x00u, 0x00u,         // $8018 LDA #$0000
      0xA2u, 0x00u, 0x00u,         // $801B LDX #$0000
      0xA0u, 0x00u, 0x00u,         // $801E LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8021 JSR !$8100
      0x80u, 0xFEu,                // $8024 BRA *
  });
  put(rom, 0x0100u, {
      0xE2u, 0x20u,                // $8100 SEP #$20        sub_008100
      0xAFu, 0x00u, 0x90u, 0x00u,  // $8102 LDA $00:9000
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8106 STA $7F:0000
      0xA9u, 0x00u,                // $810A LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $810C STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $8110 STA $00:4302    A1T0 low
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $8114 STA $00:4303    A1T0 high
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8118 STA $00:4306    DAS0 high
      0xA9u, 0x22u,                // $811C LDA #$22
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $811E STA $00:4301    BBAD0 = CGDATA
      0xA9u, 0x7Fu,                // $8122 LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $8124 STA $00:4304    A1B0
      0xA9u, 0x01u,                // $8128 LDA #$01
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $812A STA $00:4305    DAS0 low: 1
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $812E STA $00:420B    MDMAEN
      0x60u,                       // $8132 RTS
  });
  rom[0x1000u] = 0x5Au;  // $9000
  return rom;
}

TEST(RomEnumerate, DAndDbrAreNeverInputs) {
  const std::vector<std::uint8_t> rom = boundedDirectImage();
  const CartridgeDisassembly disassembly = disassembled(rom);
  const ProvenProgram proven = proveProgram(disassembly, rom);
  const ir::State* entry = proven.flow->before(Address{0x008100u});
  ASSERT_NE(entry, nullptr);
  ASSERT_TRUE(entry->registers.d.known);
  EXPECT_EQ(entry->registers.d.values.size(), 4u) << "every path bounds the direct register";
  ASSERT_TRUE(entry->registers.dbr.known);
  EXPECT_EQ(entry->registers.dbr.values.size(), 2u) << "and the data bank";
  std::vector<std::string> notes;
  const EnumerationPlan plan = enumerationPlan(disassembly, proven, notes);
  EXPECT_TRUE(plan.routines.empty());
  EXPECT_TRUE(hasNote(notes, "enumerate sub_008100: no input every path bounds; not run"));
}

// The fifth loader is entered with X bounded to eight values by the handler's
// mask, and writes X with `TAX` before anything reads it: X is noted and not
// set, and A, which `ASL A` reads first, is its one input.
TEST(RomEnumerate, ARegisterNoPathReadsIsNoInput) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  EXPECT_TRUE(hasNote(planned.notes, "enumerate sub_008D00: X is bounded on every path and read on none before it "
                                     "is written; not an input"));
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008D00u);
  ASSERT_NE(loader, nullptr);
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::A);
  EXPECT_EQ(loader->inputs[0].bits, 16u);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 1, 2, 3, 4}));
}

// A register an instruction reads before any writes it is an input: the
// fifth loader's A, read by `ASL A`, and the first loader's X, read by the
// table load's index.
TEST(RomEnumerate, ARegisterReadBeforeItIsWrittenIsAnInput) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* fifth = routineAt(planned.plan, 0x008D00u);
  const PlannedRoutine* first = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(fifth, nullptr);
  ASSERT_NE(first, nullptr);
  ASSERT_EQ(fifth->inputs.size(), 1u);
  EXPECT_EQ(fifth->inputs[0].reg, InputRegister::A);
  ASSERT_EQ(first->inputs.size(), 1u);
  EXPECT_EQ(first->inputs[0].reg, InputRegister::X);
  for (const std::string& note : planned.notes) {
    EXPECT_EQ(note.find("sub_008100: X is bounded"), std::string::npos) << note;
    EXPECT_EQ(note.find("sub_008D00: A is bounded"), std::string::npos) << note;
  }
}

// The tail every loader built below ends with: `bytes` bytes from `$7F:0000`
// to the palette on channel 0, then the accumulator back at sixteen bits;
// forty-four bytes of code.
void putPaletteSend(std::vector<std::uint8_t>& rom, std::size_t at, std::uint8_t bytes = 1) {
  put(rom, at, {
      0xA9u, 0x00u,                // LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // STA $00:4302    A1T0 low
      0x8Fu, 0x03u, 0x43u, 0x00u,  // STA $00:4303    A1T0 high
      0x8Fu, 0x06u, 0x43u, 0x00u,  // STA $00:4306    DAS0 high
      0xA9u, 0x22u,                // LDA #$22
      0x8Fu, 0x01u, 0x43u, 0x00u,  // STA $00:4301    BBAD0 = CGDATA
      0xA9u, 0x7Fu,                // LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // STA $00:4304    A1B0
      0xA9u, bytes,                // LDA #bytes
      0x8Fu, 0x05u, 0x43u, 0x00u,  // STA $00:4305    DAS0 low
      0xA9u, 0x01u,                // LDA #$01
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // STA $00:420B    MDMAEN
      0xC2u, 0x20u,                // REP #$20
  });
}

// Reset bounding X to four values with a mask and calling `$8100`, A16 X16.
void putXBoundingReset(std::vector<std::uint8_t>& rom) {
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x03u, 0x00u,         // $8010 AND #$0003
      0xAAu,                       // $8013 TAX             X in {0, 1, 2, 3}
      0xA9u, 0x00u, 0x00u,         // $8014 LDA #$0000
      0xA0u, 0x00u, 0x00u,         // $8017 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $801A JSR !$8100
      0x80u, 0xFEu,                // $801D BRA *
  });
}

// Reset storing 4 at `$7F:0012` under the data bank `$7F` and calling `$8100`,
// A16 X16, every register one value.
void putMemoryIndexReset(std::vector<std::uint8_t>& rom) {
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xE2u, 0x20u,                // $800C SEP #$20
      0xA9u, 0x7Fu,                // $800E LDA #$7F
      0x48u, 0xABu,                // $8010 PHA / PLB       DBR = $7F
      0xC2u, 0x30u,                // $8012 REP #$30
      0xA9u, 0x04u, 0x00u,         // $8014 LDA #$0004
      0x8Du, 0x12u, 0x00u,         // $8017 STA !$0012      $7F:0012
      0xA2u, 0x00u, 0x00u,         // $801A LDX #$0000
      0xA0u, 0x00u, 0x00u,         // $801D LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8020 JSR !$8100
      0x80u, 0xFEu,                // $8023 BRA *
  });
}

// A loader that loads its index from `$7F:0012`, doubles it and then masks it.
std::vector<std::uint8_t> computedIndexImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  putMemoryIndexReset(rom);
  put(rom, 0x0100u, {
      0xADu, 0x12u, 0x00u,         // $8100 LDA !$0012      sub_008100
      0x0Au,                       // $8103 ASL A           computed before the mask
      0x29u, 0x06u, 0x00u,         // $8104 AND #$0006
      0xAAu,                       // $8107 TAX
      0xE2u, 0x20u,                // $8108 SEP #$20
      0xBFu, 0x00u, 0x90u, 0x00u,  // $810A LDA $00:9000,X
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $810E STA $7F:0000
  });
  putPaletteSend(rom, 0x0112u);   // $8112
  put(rom, 0x013Eu, {0x60u});      // $813E RTS
  for (std::size_t i = 0; i < 8; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x50u + i);  // $9000
  return rom;
}

TEST(RomEnumerate, AnIndexComputedBeforeItsBoundIsNoInput) {
  const std::vector<std::uint8_t> rom = computedIndexImage();
  const PlanAndNotes planned = planOf(disassembled(rom), rom);
  EXPECT_EQ(routineAt(planned.plan, 0x008100u), nullptr);
  EXPECT_TRUE(hasNote(planned.notes, "enumerate sub_008100: no input every path bounds; not run"));
}

// A loader that loads `$7F:0012` twice, masking it with `first` into X and with
// `second` into Y: one input, the values either mask admits.
std::vector<std::uint8_t> twoMasksImage(std::uint8_t first, std::uint8_t second) {
  std::vector<std::uint8_t> rom = loRomImage(1);
  putMemoryIndexReset(rom);
  put(rom, 0x0100u, {
      0xADu, 0x12u, 0x00u,         // $8100 LDA !$0012      sub_008100
      0x29u, first, 0x00u,         // $8103 AND #first
      0xAAu,                       // $8106 TAX
      0xADu, 0x12u, 0x00u,         // $8107 LDA !$0012
      0x29u, second, 0x00u,        // $810A AND #second
      0xA8u,                       // $810D TAY
      0xBFu, 0x00u, 0x90u, 0x00u,  // $810E LDA $00:9000,X
      0xE2u, 0x20u,                // $8112 SEP #$20
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8114 STA $7F:0000
  });
  putPaletteSend(rom, 0x0118u);   // $8118
  put(rom, 0x0144u, {0x60u});      // $8144 RTS
  for (std::size_t i = 0; i < 8; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x50u + i);  // $9000
  return rom;
}

TEST(RomEnumerate, TwoLoadsOfOneAddressAreOneInput) {
  const PlanAndNotes fixture = planOf(enumerating(), enumeratingRom());
  const PlannedRoutine* sixth = routineAt(fixture.plan, 0x009200u);
  ASSERT_NE(sixth, nullptr);
  ASSERT_EQ(sixth->inputs.size(), 1u);
  EXPECT_EQ(sixth->inputs[0].memory, std::optional<Address>(0x7F0018u));
  EXPECT_EQ(sixth->inputs[0].values, (std::vector<std::uint32_t>{0, 2, 4, 6}));

  // Either order: the wider mask first, and the narrower first, whose node
  // holds two values where a later one holds four.
  for (const auto& [first, second] : {std::pair<std::uint8_t, std::uint8_t>{0x06u, 0x02u}, {0x02u, 0x06u}}) {
    const std::vector<std::uint8_t> rom = twoMasksImage(first, second);
    const PlanAndNotes planned = planOf(disassembled(rom), rom);
    const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
    ASSERT_NE(loader, nullptr) << (planned.notes.empty() ? "" : planned.notes.front());
    ASSERT_EQ(loader->inputs.size(), 1u) << static_cast<unsigned>(first);
    EXPECT_EQ(loader->inputs[0].memory, std::optional<Address>(0x7F0012u));
    EXPECT_EQ(loader->inputs[0].bits, 16u);
    EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 2, 4, 6})) << static_cast<unsigned>(first);
  }
}

// A loader entered with A bounded by its caller, which also loads and masks
// `$7F:0012`: two inputs, the register's first.
std::vector<std::uint8_t> bothInputsImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x03u, 0x00u,         // $8010 AND #$0003      A in {0, 1, 2, 3}
      0xA2u, 0x00u, 0x00u,         // $8013 LDX #$0000
      0xA0u, 0x00u, 0x00u,         // $8016 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8019 JSR !$8100
      0x80u, 0xFEu,                // $801C BRA *
  });
  put(rom, 0x0100u, {
      0x0Au,                       // $8100 ASL A           sub_008100: reads A
      0xAAu,                       // $8101 TAX
      0xAFu, 0x12u, 0x00u, 0x7Fu,  // $8102 LDA $7F:0012
      0x29u, 0x06u, 0x00u,         // $8106 AND #$0006
      0xA8u,                       // $8109 TAY
      0xBFu, 0x00u, 0x90u, 0x00u,  // $810A LDA $00:9000,X
      0xE2u, 0x20u,                // $810E SEP #$20
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8110 STA $7F:0000
  });
  putPaletteSend(rom, 0x0114u);   // $8114
  put(rom, 0x0140u, {0x60u});      // $8140 RTS
  for (std::size_t i = 0; i < 8; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x50u + i);  // $9000
  return rom;
}

TEST(RomEnumerate, AMemoryInputAndARegisterInputAreBothRead) {
  const std::vector<std::uint8_t> rom = bothInputsImage();
  const PlanAndNotes planned = planOf(disassembled(rom), rom);
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(loader, nullptr) << (planned.notes.empty() ? "" : planned.notes.front());
  ASSERT_EQ(loader->inputs.size(), 2u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::A);
  EXPECT_EQ(loader->inputs[0].memory, std::nullopt);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 1, 2, 3}));
  EXPECT_EQ(loader->inputs[1].memory, std::optional<Address>(0x7F0012u));
  EXPECT_EQ(loader->inputs[1].bits, 16u);
  EXPECT_EQ(loader->inputs[1].values, (std::vector<std::uint32_t>{0, 2, 4, 6}));
}

// A loader bounded in X that saves X on the stack, builds its byte from a
// constant address and restores X, never indexing by it: the push reads X.
std::vector<std::uint8_t> pushingLoaderImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  putXBoundingReset(rom);
  put(rom, 0x0100u, {
      0xDAu,                       // $8100 PHX             sub_008100
      0xE2u, 0x20u,                // $8101 SEP #$20
      0xAFu, 0x00u, 0x90u, 0x00u,  // $8103 LDA $00:9000
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8107 STA $7F:0000
  });
  putPaletteSend(rom, 0x010Bu);   // $810B
  put(rom, 0x0137u, {
      0xFAu,                       // $8137 PLX
      0x60u,                       // $8138 RTS
  });
  rom[0x1000u] = 0x5Au;  // $9000
  return rom;
}

TEST(RomEnumerate, APushedRegisterIsRead) {
  const std::vector<std::uint8_t> rom = pushingLoaderImage();
  const PlanAndNotes planned = planOf(disassembled(rom), rom);
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(loader, nullptr) << (planned.notes.empty() ? "" : planned.notes.front());
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::X);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0, 1, 2, 3}));
}

// A loader bounded in X whose first instruction calls a routine that compares
// X: what the callee reads at its entry, the call reads.
std::vector<std::uint8_t> callingLoaderImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  putXBoundingReset(rom);
  put(rom, 0x0100u, {
      0x20u, 0x00u, 0x82u,         // $8100 JSR !$8200      sub_008100
      0xE2u, 0x20u,                // $8103 SEP #$20
      0xAFu, 0x00u, 0x90u, 0x00u,  // $8105 LDA $00:9000
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8109 STA $7F:0000
  });
  putPaletteSend(rom, 0x010Du);   // $810D
  put(rom, 0x0139u, {0x60u});      // $8139 RTS
  put(rom, 0x0200u, {
      0xE0u, 0x02u, 0x00u,         // $8200 CPX #$0002      sub_008200: reads X
      0x60u,                       // $8203 RTS
  });
  rom[0x1000u] = 0x5Au;  // $9000
  return rom;
}

TEST(RomEnumerate, ACalleesReadsAreTheCallers) {
  const std::vector<std::uint8_t> rom = callingLoaderImage();
  const PlanAndNotes planned = planOf(disassembled(rom), rom);
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(loader, nullptr) << (planned.notes.empty() ? "" : planned.notes.front());
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::X);
}

// A loader bounded in A at sixteen bits that writes the accumulator's low
// byte at eight, then swaps the halves to take its index from the high byte:
// the eight-bit write leaves the high byte as it came in, so A is an input.
std::vector<std::uint8_t> highByteLoaderImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x00u, 0x03u,         // $8010 AND #$0300      A in {$0000, $0100, $0200, $0300}
      0xA2u, 0x00u, 0x00u,         // $8013 LDX #$0000
      0xA0u, 0x00u, 0x00u,         // $8016 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8019 JSR !$8100
      0x80u, 0xFEu,                // $801C BRA *
  });
  put(rom, 0x0100u, {
      0xE2u, 0x20u,                // $8100 SEP #$20        sub_008100
      0xA9u, 0x00u,                // $8102 LDA #$00        the low byte alone
      0xEBu,                       // $8104 XBA             the index into the low byte
      0xC2u, 0x20u,                // $8105 REP #$20
      0x29u, 0xFFu, 0x00u,         // $8107 AND #$00FF
      0x0Au,                       // $810A ASL A
      0xAAu,                       // $810B TAX
      0xE2u, 0x20u,                // $810C SEP #$20
      0xBFu, 0x00u, 0x90u, 0x00u,  // $810E LDA $00:9000,X
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8112 STA $7F:0000
  });
  putPaletteSend(rom, 0x0116u);   // $8116
  put(rom, 0x0142u, {0x60u});      // $8142 RTS
  for (std::size_t i = 0; i < 8; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x50u + i);  // $9000
  return rom;
}

TEST(RomEnumerate, AnEightBitWriteToTheAccumulatorLeavesItsHighByteLive) {
  const std::vector<std::uint8_t> rom = highByteLoaderImage();
  const PlanAndNotes planned = planOf(disassembled(rom), rom);
  const PlannedRoutine* loader = routineAt(planned.plan, 0x008100u);
  ASSERT_NE(loader, nullptr) << (planned.notes.empty() ? "" : planned.notes.front());
  ASSERT_EQ(loader->inputs.size(), 1u);
  EXPECT_EQ(loader->inputs[0].reg, InputRegister::A);
  EXPECT_EQ(loader->inputs[0].bits, 16u);
  EXPECT_EQ(loader->inputs[0].values, (std::vector<std::uint32_t>{0x0000, 0x0100, 0x0200, 0x0300}));
}

// A cartridge that copies sixteen bytes from `$9000` to `$7E:2000`, sets
// channel 1 up to send all sixteen to the palette, waits for the vertical
// blank, and starts it; the handler sets the channel's count to eight before
// the start, so the run moves eight bytes from that start where the code
// proves sixteen.
std::vector<std::uint8_t> shortenedTransferImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  rom[0x7FC0u + 0x2Au] = 0x00u;  // native NMI -> $8E00
  rom[0x7FC0u + 0x2Bu] = 0x8Eu;
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xE2u, 0x30u,                // $8002 SEP #$30
      0xA2u, 0x00u,                // $8004 LDX #$00
      0xBFu, 0x00u, 0x90u, 0x00u,  // $8006 LDA $00:9000,X
      0x9Fu, 0x00u, 0x20u, 0x7Eu,  // $800A STA $7E:2000,X
      0xE8u,                       // $800E INX
      0xE0u, 0x10u,                // $800F CPX #$10
      0xD0u, 0xF3u,                // $8011 BNE $8006
      0xA9u, 0x80u,                // $8013 LDA #$80
      0x8Fu, 0x00u, 0x42u, 0x00u,  // $8015 STA $00:4200    NMITIMEN
      0xA9u, 0x00u,                // $8019 LDA #$00
      0x8Fu, 0x10u, 0x43u, 0x00u,  // $801B STA $00:4310    DMAP1
      0xA9u, 0x22u,                // $801F LDA #$22
      0x8Fu, 0x11u, 0x43u, 0x00u,  // $8021 STA $00:4311    BBAD1 = CGDATA
      0xA9u, 0x00u,                // $8025 LDA #$00
      0x8Fu, 0x12u, 0x43u, 0x00u,  // $8027 STA $00:4312    A1T1 low
      0xA9u, 0x20u,                // $802B LDA #$20
      0x8Fu, 0x13u, 0x43u, 0x00u,  // $802D STA $00:4313    A1T1 high: $2000
      0xA9u, 0x7Eu,                // $8031 LDA #$7E
      0x8Fu, 0x14u, 0x43u, 0x00u,  // $8033 STA $00:4314    A1B1
      0xA9u, 0x10u,                // $8037 LDA #$10
      0x8Fu, 0x15u, 0x43u, 0x00u,  // $8039 STA $00:4315    DAS1 low: 16
      0xA9u, 0x00u,                // $803D LDA #$00
      0x8Fu, 0x16u, 0x43u, 0x00u,  // $803F STA $00:4316    DAS1 high
      0xCBu,                       // $8043 WAI
      0xA9u, 0x02u,                // $8044 LDA #$02
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $8046 STA $00:420B    MDMAEN: channel 1
      0x80u, 0xFEu,                // $804A BRA *
  });
  put(rom, 0x0E00u, {
      0x48u,                       // $8E00 PHA             the vertical-blank handler
      0xAFu, 0x10u, 0x42u, 0x00u,  // $8E01 LDA $00:4210    RDNMI
      0xA9u, 0x08u,                // $8E05 LDA #$08
      0x8Fu, 0x15u, 0x43u, 0x00u,  // $8E07 STA $00:4315    DAS1 low: 8
      0x68u,                       // $8E0B PLA
      0x40u,                       // $8E0C RTI
  });
  for (std::size_t i = 0; i < 16; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x30u + i);
  return rom;
}

TEST(RomEnumerate, ATransferStartedWithAnotherRangeIsNotConfirmed) {
  const CartridgeDisassembly d = disassembled(shortenedTransferImage());
  const auto moved = std::find_if(d.moved.begin(), d.moved.end(), [](const MovedRange& m) { return m.channel == 1; });
  ASSERT_NE(moved, d.moved.end()) << renderManifest(d);
  EXPECT_EQ(moved->bytes, 8u) << "the run started the site with the handler's count";
  const auto proven = std::find_if(d.dmas.begin(), d.dmas.end(), [](const DmaTransfer& t) { return t.channel == 1; });
  ASSERT_NE(proven, d.dmas.end());
  ASSERT_TRUE(proven->bytes.has_value());
  EXPECT_EQ(*proven->bytes, 16u) << "the code proves sixteen";
  EXPECT_TRUE(hasNote(d.notes, "dma " + text::address24(proven->site) +
                                   " channel 1: the code proves $7E:2000 increment bytes 16; the run wrote the extent "
                                   "and never started this transfer; its sources are the staged lines at $7E:2000"))
      << renderManifest(d);
}

// ---- the second run -------------------------------------------------------------

// The first run, the plan over the disassembly, and the second run carrying it
// out, with the notes each wrote.
struct Enumerated {
  RunObservation first;
  RunObservation second;
  std::vector<std::string> notes;
};

Enumerated enumerateRun(const std::vector<std::uint8_t>& rom, const CartridgeDisassembly& disassembly,
                        std::uint64_t instructionsOff = 0) {
  Enumerated out;
  std::vector<std::string> firstNotes;
  out.first = observeRun(rom, kSecond, InputScript{}, firstNotes);
  std::vector<std::string> planNotes;
  const EnumerationPlan plan = enumerationPlan(disassembly, proveProgram(disassembly, rom), planNotes);
  out.second = observeRun(rom, kSecond, InputScript{}, out.notes, {}, plan, out.first.instructions + instructionsOff,
                          out.first.divergences);
  return out;
}

const Enumerated& enumeratingRuns() {
  static const Enumerated runs = enumerateRun(enumeratingRom(), enumerating());
  return runs;
}

// The outcome of a routine that holds a value, or nothing.
const EnumeratedRun* runOf(const RunObservation& run, Address routine, std::uint32_t value) {
  const auto found = std::find_if(run.enumerated.begin(), run.enumerated.end(), [&](const EnumeratedRun& r) {
    return r.routine == routine && std::find(r.values.begin(), r.values.end(), value) != r.values.end();
  });
  return found == run.enumerated.end() ? nullptr : &*found;
}

const EnumeratedExtent* extentAt(const EnumeratedRun& run, Address memory) {
  const auto found = std::find_if(run.extents.begin(), run.extents.end(),
                                  [&](const EnumeratedExtent& e) { return e.memory == memory; });
  return found == run.extents.end() ? nullptr : &*found;
}

// The loader of `bothInputsImage` run: its memory input sets a byte the loader reads and does
// not index by, so every value of it builds what the register's recorded value
// builds, and each input's outcome is a line of its own.
TEST(RomEnumerate, AMemoryInputsOutcomeStandsApartFromARegisters) {
  const std::vector<std::uint8_t> rom = bothInputsImage();
  const Enumerated runs = enumerateRun(rom, disassembled(rom));
  const EnumeratedRun* registerZero = nullptr;
  const EnumeratedRun* memory = nullptr;
  for (const EnumeratedRun& r : runs.second.enumerated) {
    if (r.routine != 0x008100u) continue;
    if (r.memory) memory = &r;
    else if (std::find(r.values.begin(), r.values.end(), 0u) != r.values.end()) registerZero = &r;
  }
  ASSERT_NE(registerZero, nullptr);
  ASSERT_NE(memory, nullptr);
  EXPECT_EQ(registerZero->values, (std::vector<std::uint32_t>{0}));
  EXPECT_EQ(*memory->memory, 0x7F0012u);
  EXPECT_EQ(memory->values, (std::vector<std::uint32_t>{0, 2, 4, 6}));
  EXPECT_EQ(memory->extents, registerZero->extents) << "the same bytes, two outcomes";
}

// The snapshot is the first invocation's: every value is entered from the
// first call, whose index was entry 2, not the second's.
TEST(RomEnumerate, TheSnapshotIsTheFirstInvocations) {
  const Enumerated& runs = enumeratingRuns();
  for (const std::uint32_t value : {0u, 2u, 4u, 8u, 10u}) {
    const EnumeratedRun* run = runOf(runs.second, 0x008100u, value);
    ASSERT_NE(run, nullptr) << value;
    EXPECT_EQ(run->enteredFrom, 0x00804Au) << "the first call, not the second at $00:8065";
  }
}

// The second run executes exactly what the first did, and enumerates; told
// another count, it says so and runs nothing.
TEST(RomEnumerate, TheSecondRunMatchesTheFirst) {
  const Enumerated& runs = enumeratingRuns();
  EXPECT_EQ(runs.second.instructions, runs.first.instructions);
  EXPECT_EQ(runs.second.divergences, runs.first.divergences);
  EXPECT_EQ(runs.second.variantsRun, 26u);
  const Enumerated off = enumerateRun(enumeratingRom(), enumerating(), 1);
  EXPECT_TRUE(off.second.enumerated.empty());
  EXPECT_EQ(off.second.variantsPlanned, 0u);
  EXPECT_EQ(off.second.variantsRun, 0u);
  const std::string expected = "run: the second run executed " + std::to_string(off.first.instructions) +
                               " instructions and 0 divergences where the first executed " +
                               std::to_string(off.first.instructions + 1u) + " and 0; nothing enumerated";
  EXPECT_EQ(off.notes, (std::vector<std::string>{expected}));
}

// The footprint is everything either recorded invocation wrote: the raw
// copy's pointer and length in the direct page and its thirty-two bytes, and
// the run-length copy's counter at `$06`, which only the second invocation
// wrote — so the run-length entry the run never selected stays inside it. Its
// one extent is the thirty-two bytes the recorded extent holds; the direct
// page is scratch, noted once for the routine with the counter among it.
TEST(RomEnumerate, TheFootprintIsTheUnionOverEveryInvocation) {
  const Enumerated& runs = enumeratingRuns();
  const EnumeratedRun* run = runOf(runs.second, 0x008100u, 2u);
  ASSERT_NE(run, nullptr) << "entry 1, run-length, is confined";
  ASSERT_EQ(run->extents.size(), 1u);
  EXPECT_EQ(run->extents[0].memory, 0x7F0000u);
  EXPECT_EQ(run->extents[0].bytes, 32u);
  EXPECT_TRUE(hasNote(runs.notes, "enumerate sub_008100: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0006, "
                                  "extents the run never carried; not lifted"));
}

// A loader that waits twice for the vertical blank for entry 0, writes the
// frame count's byte for entry 1, never returns for entry 2, and writes
// nothing for entry 3; the run selects entry 0, and the handler counts frames
// in `$7E:0020`.
std::vector<std::uint8_t> waitingLoaderImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  rom[0x7FC0u + 0x2Au] = 0x00u;  // native NMI -> $8E00
  rom[0x7FC0u + 0x2Bu] = 0x8Eu;
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE       -> native
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0x8Fu, 0x10u, 0x00u, 0x7Eu,  // $800C STA $7E:0010    the index, 0
      0xE2u, 0x20u,                // $8010 SEP #$20
      0xA9u, 0x80u,                // $8012 LDA #$80
      0x8Fu, 0x00u, 0x42u, 0x00u,  // $8014 STA $00:4200    NMITIMEN
      0xC2u, 0x30u,                // $8018 REP #$30
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $801A LDA $7E:0010
      0x29u, 0x03u, 0x00u,         // $801E AND #$0003
      0x0Au,                       // $8021 ASL A
      0xAAu,                       // $8022 TAX
      0xA9u, 0x00u, 0x00u,         // $8023 LDA #$0000
      0xA0u, 0x00u, 0x00u,         // $8026 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8029 JSR !$8100
      0x80u, 0xFEu,                // $802C BRA *
  });
  put(rom, 0x0100u, {
      0xE2u, 0x20u,                // $8100 SEP #$20        sub_008100
      0xE0u, 0x00u, 0x00u,         // $8102 CPX #$0000
      0xF0u, 0x0Bu,                // $8105 BEQ $8112
      0xE0u, 0x02u, 0x00u,         // $8107 CPX #$0002
      0xF0u, 0x3Bu,                // $810A BEQ $8147
      0xE0u, 0x04u, 0x00u,         // $810C CPX #$0004
      0xF0u, 0x3Du,                // $810F BEQ $814E
      0x60u,                       // $8111 RTS             entry 3: nothing written
      0xA9u, 0x11u,                // $8112 LDA #$11        entry 0
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8114 STA $7F:0000
      0xCBu,                       // $8118 WAI
      0xCBu,                       // $8119 WAI
      0xA9u, 0x00u,                // $811A LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $811C STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $8120 STA $00:4302    A1T0 low
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $8124 STA $00:4303    A1T0 high
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8128 STA $00:4306    DAS0 high
      0x8Fu, 0x21u, 0x21u, 0x00u,  // $812C STA $00:2121    CGADD
      0xA9u, 0x22u,                // $8130 LDA #$22
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $8132 STA $00:4301    BBAD0 = CGDATA
      0xA9u, 0x7Fu,                // $8136 LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $8138 STA $00:4304    A1B0
      0xA9u, 0x01u,                // $813C LDA #$01
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $813E STA $00:4305    DAS0 low: 1
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $8142 STA $00:420B    MDMAEN
      0x60u,                       // $8146 RTS
      0xA9u, 0x22u,                // $8147 LDA #$22        entry 1
      0x8Fu, 0x20u, 0x00u, 0x7Eu,  // $8149 STA $7E:0020    the handler's byte
      0x60u,                       // $814D RTS
      0x80u, 0xFEu,                // $814E BRA *           entry 2
  });
  put(rom, 0x0E00u, {
      0x08u,                       // $8E00 PHP
      0xE2u, 0x20u,                // $8E01 SEP #$20
      0x48u,                       // $8E03 PHA
      0xAFu, 0x10u, 0x42u, 0x00u,  // $8E04 LDA $00:4210    RDNMI
      0xAFu, 0x20u, 0x00u, 0x7Eu,  // $8E08 LDA $7E:0020
      0x1Au,                       // $8E0C INC A
      0x8Fu, 0x20u, 0x00u, 0x7Eu,  // $8E0D STA $7E:0020
      0x68u,                       // $8E11 PLA
      0x28u,                       // $8E12 PLP
      0x40u,                       // $8E13 RTI
  });
  return rom;
}

const Enumerated& waitingRuns() {
  static const std::vector<std::uint8_t> rom = waitingLoaderImage();
  static const CartridgeDisassembly disassembly = disassembled(rom);
  static const Enumerated runs = enumerateRun(rom, disassembly);
  return runs;
}

// What the handler writes while the loader waits is the handler's: it is no
// part of the loader's footprint, so the entry that writes the same byte
// itself is refused.
TEST(RomEnumerate, AnInterruptsWritesAreNotTheRoutines) {
  EXPECT_TRUE(hasNote(waitingRuns().notes,
                      "enumerate sub_008100 X=$0002: wrote $7E:0020, outside what the run saw the routine write; "
                      "not lifted"));
}

// The budget is 64 times the longest invocation when that is more than a
// second: the loader's waits make its invocation two frames long.
TEST(RomEnumerate, TheLongestInvocationSetsTheBudget) {
  const std::vector<std::string>& notes = waitingRuns().notes;
  const std::string head = "enumerate sub_008100 X=$0004: did not return within ";
  const auto found = std::find_if(notes.begin(), notes.end(),
                                  [&](const std::string& note) { return note.rfind(head, 0) == 0; });
  ASSERT_NE(found, notes.end());
  const std::uint64_t budget = std::stoull(found->substr(head.size()));
  EXPECT_GT(budget, kSecond) << "the invocation, not the floor";
  EXPECT_EQ(budget % 64u, 0u);
  EXPECT_EQ(found->substr(found->size() - std::string(" cycles; not lifted").size()), " cycles; not lifted");
}

// A routine's invocation is counted to the step that ended it: its return, or
// an interrupt whose pushes overwrote its return address. The case drives the
// second run's lockstep by hand over a call, its return, a second call, a
// transfer of the pointer above the mark and an interrupt.
TEST(RomEnumerate, ARoutinesInvocationIsCountedToTheStepThatEndedIt) {
  const std::vector<std::uint8_t> rom = loRomImage(1);
  const CartridgeBoard board = cartridgeBoard(rom);
  ir::Provenance shadow{board, rom.size(), 64};
  EnumerationPlan plan;
  plan.routines.push_back(PlannedRoutine{.address = 0x008100u, .label = "sub_008100", .inputs = {}});
  detail::Enumerating enumerating{plan};
  Cpu65816State state;
  state.pc = 0x8000u;
  state.s = 0x01FFu;
  state.p = 0x30u;
  detail::Lockstep lockstep{board, rom.size(), state, shadow};
  lockstep.enumerating = &enumerating;
  std::vector<std::string> notes;
  // One step from `state`: the CPU fetched `fetches` at its program counter and
  // went to `pc` with S = `s`, the run `spent` master cycles in.
  const auto step = [&](const std::vector<std::uint8_t>& fetches, std::uint16_t pc, std::uint16_t s,
                        std::uint64_t spent, bool nmi) {
    Cpu65816State before = state;
    before.nmiPending = nmi;
    Cpu65816State after = state;
    after.pc = pc;
    after.s = s;
    ir::StepObserver observed;
    observed.cpuRan = true;
    for (std::size_t i = 0; i < fetches.size(); ++i) {
      BusAccess fetch;
      fetch.address = before.pc + static_cast<std::uint32_t>(i);
      fetch.value = fetches[i];
      fetch.kind = i == 0 ? CycleKind::OpcodeFetch : CycleKind::OperandFetch;
      observed.fetches.push_back(fetch);
    }
    enumerating.spent = spent;
    lockstep.step(before, after, observed, notes);
    state = after;
  };
  step({0x20u, 0x00u, 0x81u}, 0x8100u, 0x01FDu, 100u, false);  // JSR !$8100
  ASSERT_EQ(enumerating.live.size(), 1u);
  step({0x60u}, 0x8003u, 0x01FFu, 500u, false);  // RTS
  EXPECT_TRUE(enumerating.live.empty());
  EXPECT_EQ(enumerating.planned[0].longest, 400u);
  step({0x20u, 0x00u, 0x81u}, 0x8100u, 0x01FDu, 1000u, false);  // JSR !$8100 again
  state.x = 0x0200u;
  step({0x9Au}, 0x8101u, 0x0200u, 1100u, false);  // TXS: above the mark, not told
  ASSERT_EQ(enumerating.live.size(), 1u);
  step({}, 0x8300u, 0x01FCu, 1600u, true);  // an NMI: its pushes overwrite the return address
  EXPECT_TRUE(enumerating.live.empty());
  EXPECT_EQ(enumerating.planned[0].longest, 600u);
}

// ---- the values -----------------------------------------------------------------

// Every value of every input runs: eight for the first loader's X, four for
// the second's `$7F:0012`, four each for the third and fourth loaders' A, five
// for the fifth's, and the first of the sixth's four for `$7F:0018`, which is
// refused for the input and the rest not run; the first loader's five confined
// values are kept and its three others refused, the second's two kept and two
// refused, and every other value is kept.
TEST(RomEnumerate, EveryAdmittedValueRuns) {
  const RunObservation& run = enumeratingRuns().second;
  EXPECT_EQ(run.variantsPlanned, 29u);
  EXPECT_EQ(run.variantsRun, 26u);
  EXPECT_EQ(run.variantsReturned, 20u);
  EXPECT_EQ(run.variantsConfined, 20u);
  for (std::uint32_t value = 0; value < 5; ++value) {
    const EnumeratedRun* r = runOf(run, 0x008D00u, value);
    ASSERT_NE(r, nullptr) << value;
    EXPECT_EQ(r->reg, InputRegister::A);
    EXPECT_EQ(r->bits, 16u);
  }
  EXPECT_GT(run.enumerationCycles, kSecond) << "the endless entry ran out its second";
  std::vector<std::uint32_t> kept;
  for (const EnumeratedRun& r : run.enumerated) {
    if (r.routine == 0x008100u) kept.insert(kept.end(), r.values.begin(), r.values.end());
  }
  EXPECT_EQ(kept, (std::vector<std::uint32_t>{0, 2, 4, 8, 10}));
  for (const Address routine : {0x008800u, 0x008B00u}) {
    for (std::uint32_t value = 0; value < 4; ++value) {
      const EnumeratedRun* r = runOf(run, routine, value);
      ASSERT_NE(r, nullptr) << routine << " " << value;
      EXPECT_EQ(r->reg, InputRegister::A);
      EXPECT_EQ(r->bits, routine == 0x008800u ? 16u : 8u);
    }
  }
}

// The value the run itself selected runs like every other, and builds what
// the run built.
TEST(RomEnumerate, TheRecordedValueHasItsOwnLine) {
  const EnumeratedRun* run = runOf(enumeratingRuns().second, 0x008100u, 4u);
  ASSERT_NE(run, nullptr);
  EXPECT_EQ(run->values, (std::vector<std::uint32_t>{4})) << "no other entry builds the same bytes";
  const EnumeratedExtent* built = extentAt(*run, 0x7F0000u);
  ASSERT_NE(built, nullptr);
  ASSERT_EQ(built->values.size(), 32u);
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(built->values[i], 0x20u + i);
  EXPECT_EQ(built->sources, (std::vector<ir::OriginInterval>{{0x0380u, 0x03A1u}}));
}

// A value's sources are the runs its own invocation read: the whole
// run-length stream of entry 1, counts and header included.
TEST(RomEnumerate, AVariantsSourcesAreItsInvocationsRuns) {
  const EnumeratedRun* run = runOf(enumeratingRuns().second, 0x008100u, 2u);
  ASSERT_NE(run, nullptr);
  const EnumeratedExtent* built = extentAt(*run, 0x7F0000u);
  ASSERT_NE(built, nullptr);
  EXPECT_EQ(built->sources, (std::vector<ir::OriginInterval>{{0x0340u, 0x0351u}}));
  ASSERT_EQ(built->values.size(), 32u);
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(built->values[i], 0xA1u + i / 4u);
  EXPECT_FALSE(built->origin.approximate);
  EXPECT_EQ(built->origin.image.size(), 8u) << "the eight value bytes, every other one";
}

TEST(RomEnumerate, AVariantThatDoesNotReturnIsRefused) {
  EXPECT_TRUE(hasNote(enumeratingRuns().notes,
                      "enumerate sub_008100 X=$000C: did not return within 21477272 cycles; not lifted"));
}

TEST(RomEnumerate, AVariantThatWritesPastTheFootprintIsRefused) {
  EXPECT_TRUE(hasNote(enumeratingRuns().notes,
                      "enumerate sub_008100 X=$000E: wrote $7F:0020, outside what the run saw the routine write; "
                      "not lifted"));
}

TEST(RomEnumerate, AVariantThatWritesANewRegisterIsRefused) {
  EXPECT_TRUE(hasNote(enumeratingRuns().notes,
                      "enumerate sub_008100 X=$0006: wrote INIDISP, a register the run never saw the routine write; "
                      "not lifted"));
}

TEST(RomEnumerate, AVariantWritingNothingIsNoted) {
  EXPECT_TRUE(hasNote(waitingRuns().notes, "enumerate sub_008100 X=$0006: wrote no byte of work RAM; nothing to lift"));
  EXPECT_EQ(runOf(waitingRuns().second, 0x008100u, 6u), nullptr) << "a value that built nothing is kept as no run";
}

// A value whose lifted instruction disagrees with the machine is refused at
// the first step: the case seeds the interpreter with a node for the loader's
// first instruction whose read lands one byte off.
TEST(RomEnumerate, ADivergingVariantIsRefused) {
  const std::vector<std::uint8_t>& rom = enumeratingRom();
  const CartridgeBoard board = cartridgeBoard(rom);
  Snes machine{SnesConfig{.rom = rom}};
  while ((static_cast<Address>(machine.state().cpu.pbr) << 16 | machine.state().cpu.pc) != 0x008100u) {
    (void)machine.step();
  }
  const PlannedRoutine routine{.address = 0x008100u, .label = "sub_008100", .inputs = {}};
  detail::Planned planned;
  planned.routine = routine;
  const detail::Snapshot snapshot{.state = machine.state(),
                                  .shadow = ir::Provenance{board, rom.size(), 64},
                                  .returnTo = 0x00804Du,
                                  .enteredFrom = 0x00804Au,
                                  .entryS = machine.state().cpu.s,
                                  .frame = 0,
                                  .spent = 0};
  const detail::VariantSetting setting{.reg = InputRegister::X, .bits = 16, .memory = std::nullopt, .value = 4};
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
  // The node for `LDA $00:8200,X` under A16, X16, its read one byte off.
  const std::vector<std::uint8_t> bytes = {0xBFu, 0x00u, 0x82u, 0x00u};
  const Cpu65816Mode mode = detail::modeOf(state.cpu);
  const std::optional<Decoded> decoded = cpu65816Backend().decode(bytes, 0x008100u, 0x008100u, contextOf(mode));
  ASSERT_TRUE(decoded.has_value());
  ir::Node node = ir::liftInstruction(decoded->instruction, mode);
  const auto address = std::find_if(node.effects.begin(), node.effects.end(),
                                    [](const ir::Effect& e) { return e.op == ir::Op::LongAddress; });
  ASSERT_NE(address, node.effects.end());
  address->a.value += 1u;
  step.check.nodes.emplace(detail::Lockstep::NodeKey{0x008100u, contextOf(mode).bits, bytes}, node);
  std::vector<std::string> notes;
  std::uint64_t cycles = 0;
  std::vector<bool> scratch(0x20000u, false);
  bool wroteScratch = false;
  bool inputWritten = false;
  const InputScript none;
  detail::ScriptPads pads{none};
  const std::optional<EnumeratedRun> run =
      detail::runVariant(snapshot, planned, {}, scratch, wroteScratch, inputWritten, setting, sandbox, step, rec, copy,
                         rom, board, pads, routine.label, notes, cycles);
  sandbox.setObserver(nullptr);
  EXPECT_FALSE(run.has_value());
  EXPECT_EQ(notes, (std::vector<std::string>{
                       "enumerate sub_008100 X=$0004: the lift disagreed with the machine at $00:8100; not lifted"}));
  EXPECT_GT(cycles, 0u);
}

// The second loader's four values, each set at `$7F:0012` in the snapshot:
// entry 0 keeps the blob at `$8300`, entry 2 is the recorded entry's, the
// run-length entry writes its counter outside the one invocation the run
// recorded, and kind 3 writes `INIDISP`; the notes name the address.
TEST(RomEnumerate, AMemoryInputSetsTheBytesInTheSnapshot) {
  const Enumerated& runs = enumeratingRuns();
  const EnumeratedRun* first = runOf(runs.second, 0x008500u, 0u);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->memory, std::optional<Address>(0x7F0012u));
  EXPECT_EQ(first->bits, 16u);
  EXPECT_EQ(first->values, (std::vector<std::uint32_t>{0}));
  const EnumeratedExtent* raw = extentAt(*first, 0x7F0000u);
  ASSERT_NE(raw, nullptr);
  ASSERT_EQ(raw->values.size(), 32u);
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(raw->values[i], i);
  EXPECT_EQ(raw->sources, (std::vector<ir::OriginInterval>{{0x0300u, 0x0321u}}));
  const EnumeratedRun* recorded = runOf(runs.second, 0x008500u, 4u);
  ASSERT_NE(recorded, nullptr);
  const EnumeratedExtent* entry2 = extentAt(*recorded, 0x7F0000u);
  ASSERT_NE(entry2, nullptr);
  ASSERT_EQ(entry2->values.size(), 32u);
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(entry2->values[i], 0x20u + i);
  EXPECT_EQ(runOf(runs.second, 0x008500u, 2u), nullptr);
  EXPECT_EQ(runOf(runs.second, 0x008500u, 6u), nullptr);
  EXPECT_TRUE(hasNote(runs.notes, "enumerate sub_008500 $7F:0012=$0002: wrote $7E:0006, outside what the run saw the "
                                  "routine write; not lifted"));
  EXPECT_TRUE(hasNote(runs.notes, "enumerate sub_008500 $7F:0012=$0006: wrote INIDISP, a register the run never saw "
                                  "the routine write; not lifted"));
}

// Setting a memory input writes its bytes, low byte first, into the snapshot's
// work RAM and gives them no origin and no writer in the shadow, through which
// the run reads where they came from; the registers stay as they were.
TEST(RomEnumerate, TheSuppliedBytesHaveNoOrigin) {
  const std::vector<std::uint8_t>& rom = enumeratingRom();
  const CartridgeBoard board = cartridgeBoard(rom);
  Snes machine{SnesConfig{.rom = rom}};
  while ((static_cast<Address>(machine.state().cpu.pbr) << 16 | machine.state().cpu.pc) != 0x008500u) {
    (void)machine.step();
  }
  ir::Provenance shadow{board, rom.size(), 64};
  const ir::Origin image = shadow.at(0x008014u);  // an image byte's origin
  ASSERT_NE(image, ir::kNoOrigin);
  for (const Address byte : {0x7F0012u, 0x7F0013u}) {
    shadow.written(byte, image, ir::Writer{.site = 0x00806Du, .engine = true});
  }
  ASSERT_TRUE(shadow.writerOf(0x7F0012u).has_value());
  const detail::VariantSetting setting{.reg = InputRegister::A, .bits = 16, .memory = 0x7F0012u, .value = 0x0306u};
  SnesState state = machine.state();
  ir::Provenance copy = shadow;
  detail::setInput(state, setting, copy);
  EXPECT_EQ(state.wram[0x10012u], 0x06u);
  EXPECT_EQ(state.wram[0x10013u], 0x03u);
  EXPECT_EQ(state.cpu.a, machine.state().cpu.a);
  EXPECT_EQ(state.cpu.x, machine.state().cpu.x);
  for (const Address byte : {0x7F0012u, 0x7F0013u}) {
    EXPECT_EQ(copy.originOf(byte), std::optional<ir::Origin>(ir::kNoOrigin)) << byte;
    EXPECT_FALSE(copy.writerOf(byte).has_value()) << byte;
  }
  EXPECT_TRUE(shadow.writerOf(0x7F0012u).has_value()) << "the snapshot's own shadow is left as it was";
}

// The values run once the run is over, against everything the run saw: entry
// 1 writes the counter only the second invocation wrote, and is kept.
TEST(RomEnumerate, TheVariantsRunAtTheRunsEnd) {
  const Enumerated& runs = enumeratingRuns();
  ASSERT_NE(runOf(runs.second, 0x008100u, 2u), nullptr);
  for (const std::string& note : runs.notes) {
    EXPECT_NE(note.rfind("enumerate sub_008100 X=$0002:", 0), 0u) << note;
  }
}

// ---- what the manifest says -----------------------------------------------------

std::vector<std::string> enumeratedLinesBy(const std::string& manifest, const std::string& label) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while ((at = manifest.find("enumerated ", at)) != std::string::npos) {
    const std::size_t end = manifest.find('\n', at);
    const std::string line = manifest.substr(at, end - at);
    if (line.find(" by " + label + " ") != std::string::npos) out.push_back(line);
    at = end;
  }
  return out;
}

// The line of an outcome holding `value` by `label`, or nothing.
std::optional<std::string> lineOf(const std::vector<std::string>& lines, const std::string& value) {
  for (const std::string& line : lines) {
    if (line.find(" " + value + " entered from ") != std::string::npos) return line;
  }
  return std::nullopt;
}

// A value whose routine carries what it builds itself takes the class of
// that carry, the recorded extent's: the fourth loader's sprite tables.
TEST(RomEnumerate, AVariantsOwnCarryNamesItsClass) {
  const std::vector<std::string> lines = enumeratedLinesBy(renderManifest(enumerating()), "sub_008B00");
  const std::optional<std::string> line = lineOf(lines, "A=$00");
  ASSERT_TRUE(line.has_value()) << lines.size();
  EXPECT_NE(line->find(" to Oam by "), std::string::npos) << *line;
}

// A value whose routine carries nothing takes the class the run's carry of
// the recorded extent gave it: reset sends the third loader's buffer to the
// palette.
TEST(RomEnumerate, ARecordedCarryNamesTheClassOfAVariantThatCarriesNothing) {
  const std::vector<std::string> lines = enumeratedLinesBy(renderManifest(enumerating()), "sub_008800");
  const std::optional<std::string> line = lineOf(lines, "A=$0000");
  ASSERT_TRUE(line.has_value()) << lines.size();
  EXPECT_NE(line->find(" to Cgram by "), std::string::npos) << *line;
}

// The bytes a routine writes that no recorded extent holds and no transfer
// of its own carried are scratch: noted once for the routine, with how many
// of its kept values wrote them, and lifted by nothing.
TEST(RomEnumerate, AnExtentTheRunNeverCarriedIsNoted) {
  EXPECT_TRUE(hasNote(enumerating().notes, "enumerate sub_008100: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0006, "
                                           "extents the run never carried; not lifted"));
  EXPECT_TRUE(hasNote(enumerating().notes, "enumerate sub_008D00: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0007, "
                                           "$7F:0420-$7F:042F, extents the run never carried; not lifted"));
}

// One note a routine for its scratch, after its values' notes: the first,
// third, fourth and fifth loaders' each once, and no note names one value's.
TEST(RomEnumerate, TheScratchIsNotedOnceARoutine) {
  const std::vector<std::string>& notes = enumerating().notes;
  for (const char* note : {
           "enumerate sub_008100: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0006, extents the run never carried; "
           "not lifted",
           "enumerate sub_008800: 4 values wrote $7E:0000-$7E:0001, extents the run never carried; not lifted",
           "enumerate sub_008B00: 4 values wrote $7E:0000-$7E:0001, extents the run never carried; not lifted",
           "enumerate sub_008D00: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0007, $7F:0420-$7F:042F, extents "
           "the run never carried; not lifted",
       }) {
    EXPECT_EQ(std::count(notes.begin(), notes.end(), std::string(note)), 1) << note;
  }
  for (const std::string& note : notes) {
    const bool perValue = note.find("=$") != std::string::npos && note.find("never carried") != std::string::npos;
    EXPECT_FALSE(perValue) << note;
  }
  const auto refused = std::find(notes.begin(), notes.end(),
                                 "enumerate sub_008100 X=$000E: wrote $7F:0020, outside what the run saw the routine "
                                 "write; not lifted");
  const auto scratch = std::find(notes.begin(), notes.end(),
                                 "enumerate sub_008100: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0006, extents "
                                 "the run never carried; not lifted");
  ASSERT_NE(refused, notes.end());
  ASSERT_NE(scratch, notes.end());
  EXPECT_LT(refused, scratch) << "after the routine's value notes";
}

// Entry 2 of the fifth loader builds forty-eight bytes and sends sixteen; the
// recorded extent holds the first thirty-two, so its one extent is those, and
// the sixteen past them are the routine's scratch.
TEST(RomEnumerate, ABytePastTheRecordedExtentIsScratch) {
  const EnumeratedRun* run = runOf(enumeratingRuns().second, 0x008D00u, 2u);
  ASSERT_NE(run, nullptr);
  ASSERT_EQ(run->extents.size(), 1u);
  EXPECT_EQ(run->extents[0].memory, 0x7F0400u);
  EXPECT_EQ(run->extents[0].bytes, 32u);
  EXPECT_EQ(run->extents[0].classes, std::vector<RegisterClass>{RegisterClass::Vram});
  const std::vector<std::string>& notes = enumeratingRuns().notes;
  const auto found = std::find_if(notes.begin(), notes.end(), [](const std::string& note) {
    return note.rfind("enumerate sub_008D00: ", 0) == 0 && note.find("never carried") != std::string::npos;
  });
  ASSERT_NE(found, notes.end());
  EXPECT_NE(found->find("$7F:0420-$7F:042F"), std::string::npos) << *found;
}

// Entry 1 of the fifth loader sends all forty-eight bytes it builds on its own
// channel: one extent of forty-eight, its class VRAM, carried by that transfer.
TEST(RomEnumerate, AValuesOwnTransferNamesItsBytesClass) {
  const EnumeratedRun* run = runOf(enumeratingRuns().second, 0x008D00u, 1u);
  ASSERT_NE(run, nullptr);
  ASSERT_EQ(run->extents.size(), 1u);
  const EnumeratedExtent& extent = run->extents[0];
  EXPECT_EQ(extent.memory, 0x7F0400u);
  EXPECT_EQ(extent.bytes, 48u);
  EXPECT_EQ(extent.classes, std::vector<RegisterClass>{RegisterClass::Vram});
  ASSERT_EQ(extent.carried.size(), 1u);
  EXPECT_EQ(extent.carried[0].cls, RegisterClass::Vram);
  EXPECT_EQ(extent.carried[0].kind, MovedKind::Dma);
  EXPECT_EQ(extent.carried[0].registerAddress, 0x002118u) << "VMDATAL";
  EXPECT_EQ(extent.carried[0].site, 0x008D54u) << "the start on channel 4";
}

// Values whose extents differ in their bytes are outcomes of their own: the
// third loader's four entries each build a different blob.
TEST(RomEnumerate, AnOutcomeWithDifferentBytesKeepsItsOwnLine) {
  const RunObservation& run = enumeratingRuns().second;
  std::vector<std::vector<std::uint32_t>> outcomes;
  for (const EnumeratedRun& r : run.enumerated) {
    if (r.routine == 0x008800u) outcomes.push_back(r.values);
  }
  EXPECT_EQ(outcomes, (std::vector<std::vector<std::uint32_t>>{{0}, {1}, {2}, {3}}));
}

// A routine the vertical-blank handler calls writes inside the handler, and
// its writes are its own: the fifth loader keeps every value the handler
// bounds, every byte it builds is inside what the run saw it write, and the
// handler's frame count is none of its.
TEST(RomEnumerate, ARoutineAHandlerCallsKeepsItsWrites) {
  const Enumerated& runs = enumeratingRuns();
  for (std::uint32_t value = 0; value < 5; ++value) {
    EXPECT_NE(runOf(runs.second, 0x008D00u, value), nullptr) << value;
  }
  const EnumeratedRun* whole = runOf(runs.second, 0x008D00u, 1u);
  ASSERT_NE(whole, nullptr);
  ASSERT_EQ(whole->extents.size(), 1u);
  EXPECT_EQ(whole->extents[0].memory, 0x7F0400u);
  EXPECT_EQ(whole->extents[0].bytes, 48u) << "$7F:0400-$7F:042F, all of it inside the footprint";
  for (const std::string& note : runs.notes) {
    if (note.rfind("enumerate sub_008D00", 0) != 0) continue;
    EXPECT_EQ(note.find("outside what the run saw"), std::string::npos) << note;
    EXPECT_EQ(note.find("never saw"), std::string::npos) << note;
    EXPECT_EQ(note.find("$7E:0020"), std::string::npos) << note;
  }
}

TEST(RomEnumerate, AReturnIsTheStackPointerAsWellAsTheAddress) {
  const std::vector<std::uint8_t> rom = reenteringImage();
  const Enumerated runs = enumerateRun(rom, disassembled(rom));
  for (const std::uint32_t value : {0u, 2u}) {
    const EnumeratedRun* run = runOf(runs.second, 0x008200u, value);
    ASSERT_NE(run, nullptr) << value;
    const EnumeratedExtent* built = extentAt(*run, 0x7F0000u);
    ASSERT_NE(built, nullptr) << value;
    EXPECT_EQ(built->values, (std::vector<std::uint8_t>{0x11u, 0x22u})) << "both stores, the second after the call";
  }
}

// The same loader with a return to an address it pushed in place of the call:
// `PEA $820D` / `RTS` jumps to the next instruction, and the loader's
// invocation goes on through it, so its second store is its own.
std::vector<std::uint8_t> pushedReturnLoaderImage() {
  std::vector<std::uint8_t> rom = reenteringImage();
  put(rom, 0x0200u, {
      0xE2u, 0x20u,                // $8200 SEP #$20
      0xBFu, 0x00u, 0x90u, 0x00u,  // $8202 LDA $00:9000,X  $11 for either entry
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8206 STA $7F:0000
      0xF4u, 0x0Du, 0x82u,         // $820A PEA $820D
      0x60u,                       // $820D RTS             a jump to $820E
      0xA9u, 0x22u,                // $820E LDA #$22
      0x8Fu, 0x01u, 0x00u, 0x7Fu,  // $8210 STA $7F:0001
      0xA9u, 0x00u,                // $8214 LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $8216 STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $821A STA $00:4302    A1T0 low
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $821E STA $00:4303    A1T0 high
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8222 STA $00:4306    DAS0 high
      0x8Fu, 0x21u, 0x21u, 0x00u,  // $8226 STA $00:2121    CGADD
      0xA9u, 0x22u,                // $822A LDA #$22
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $822C STA $00:4301    BBAD0 = CGDATA
      0xA9u, 0x7Fu,                // $8230 LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $8232 STA $00:4304    A1B0
      0xA9u, 0x02u,                // $8236 LDA #$02
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $8238 STA $00:4305    DAS0 low: 2
      0xA9u, 0x01u,                // $823C LDA #$01
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $823E STA $00:420B    MDMAEN
      0xC2u, 0x20u,                // $8242 REP #$20
      0x60u,                       // $8244 RTS
  });
  return rom;
}

TEST(RomEnumerate, AReturnThroughAPushedAddressKeepsTheFootprint) {
  const std::vector<std::uint8_t> rom = pushedReturnLoaderImage();
  const Enumerated runs = enumerateRun(rom, disassembled(rom));
  for (const std::uint32_t value : {0u, 2u}) {
    const EnumeratedRun* run = runOf(runs.second, 0x008200u, value);
    ASSERT_NE(run, nullptr) << value;
    EXPECT_EQ(run->enteredFrom, 0x00810Fu) << value;
    const EnumeratedExtent* built = extentAt(*run, 0x7F0000u);
    ASSERT_NE(built, nullptr) << value;
    EXPECT_EQ(built->values, (std::vector<std::uint8_t>{0x11u, 0x22u})) << "the store after the jump is the loader's";
  }
  for (const std::string& note : runs.notes) {
    EXPECT_EQ(note.find("outside what the run saw"), std::string::npos) << note;
  }
}

// The same loader with its second store made by a helper it calls: a value's
// writes are its frames', the helper's among them.
std::vector<std::uint8_t> calleeWriterImage() {
  std::vector<std::uint8_t> rom = reenteringImage();
  put(rom, 0x020Au, {
      0x20u, 0x50u, 0x82u,         // $820A JSR !$8250      the helper
      0xEAu, 0xEAu, 0xEAu,         // $820D NOP / NOP / NOP
      0xEAu, 0xEAu, 0xEAu,         // $8210 NOP / NOP / NOP
  });
  put(rom, 0x0250u, {
      0xA9u, 0x22u,                // $8250 LDA #$22
      0x8Fu, 0x01u, 0x00u, 0x7Fu,  // $8252 STA $7F:0001
      0x60u,                       // $8256 RTS
  });
  return rom;
}

TEST(RomEnumerate, AValuesWritesIncludeItsCalleesWrites) {
  const std::vector<std::uint8_t> rom = calleeWriterImage();
  const Enumerated runs = enumerateRun(rom, disassembled(rom));
  for (const std::uint32_t value : {0u, 2u}) {
    const EnumeratedRun* run = runOf(runs.second, 0x008200u, value);
    ASSERT_NE(run, nullptr) << value;
    const EnumeratedExtent* built = extentAt(*run, 0x7F0000u);
    ASSERT_NE(built, nullptr) << value;
    EXPECT_EQ(built->values, (std::vector<std::uint8_t>{0x11u, 0x22u})) << "the helper's store is the value's";
  }
}

// Every routine of the enumerating cartridge leaves the record when its
// invocation ends, and only then: the values refused are exactly the three
// the cartridge is built to have refused, and no other routine's footprint
// took a write that was not its frames'.
TEST(RomEnumerate, ARoutineWhoseInvocationEndsLeavesTheRecord) {
  std::vector<std::string> refused;
  for (const std::string& note : enumeratingRuns().notes) {
    // A value's note names its register and value before the colon.
    const bool value = note.substr(0, note.find(':')).find('=') != std::string::npos;
    if (value && note.find("; not lifted") != std::string::npos) refused.push_back(note);
  }
  EXPECT_EQ(refused, (std::vector<std::string>{
                         "enumerate sub_008100 X=$0006: wrote INIDISP, a register the run never saw the routine write; "
                         "not lifted",
                         "enumerate sub_008100 X=$000C: did not return within 21477272 cycles; not lifted",
                         "enumerate sub_008100 X=$000E: wrote $7F:0020, outside what the run saw the routine write; "
                         "not lifted",
                     }));
}

// ---- outcomes, lines and the files ------------------------------------------

// A loader indexed in A whose table's two entries point at one blob of four
// bytes, copied to `$7F:0000` and sent to the palette: both values build the
// same bytes from the same source.
std::vector<std::uint8_t> sharedBlobImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x01u, 0x00u,         // $8010 AND #$0001      A in {0, 1}
      0xA2u, 0x00u, 0x00u,         // $8013 LDX #$0000
      0xA0u, 0x00u, 0x00u,         // $8016 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8019 JSR !$8100
      0x80u, 0xFEu,                // $801C BRA *
  });
  put(rom, 0x0100u, {
      0x0Au,                       // $8100 ASL A           sub_008100
      0xAAu,                       // $8101 TAX
      0xBFu, 0x00u, 0x82u, 0x00u,  // $8102 LDA $00:8200,X  the blob's address
      0x85u, 0x00u,                // $8106 STA $00         the pointer; its bank at $02 powers on zero
      0xE2u, 0x20u,                // $8108 SEP #$20
      0xA0u, 0x00u, 0x00u,         // $810A LDY #$0000
      0xA2u, 0x00u, 0x00u,         // $810D LDX #$0000
      0xB7u, 0x00u,                // $8110 LDA [$00],Y
      0x9Fu, 0x00u, 0x00u, 0x7Fu,  // $8112 STA $7F:0000,X
      0xC8u,                       // $8116 INY
      0xE8u,                       // $8117 INX
      0xE0u, 0x04u, 0x00u,         // $8118 CPX #$0004
      0xD0u, 0xF3u,                // $811B BNE $8110
  });
  putPaletteSend(rom, 0x011Du, 4);  // $811D
  put(rom, 0x0149u, {0x60u});        // $8149 RTS
  put(rom, 0x0200u, {0x00u, 0x83u, 0x00u, 0x83u});           // $8200: both entries at $8300
  put(rom, 0x0300u, {0x11u, 0x22u, 0x33u, 0x44u});           // $8300: the blob
  return rom;
}

TEST(RomEnumerate, ValuesWithOneOutcomeShareALine) {
  const std::vector<std::uint8_t> rom = sharedBlobImage();
  const CartridgeDisassembly d = disassembled(rom);
  const auto outcome = std::find_if(d.enumerated.begin(), d.enumerated.end(),
                                    [](const EnumeratedRun& r) { return r.routine == 0x008100u; });
  ASSERT_NE(outcome, d.enumerated.end()) << renderManifest(d);
  EXPECT_EQ(outcome->values, (std::vector<std::uint32_t>{0, 1}));
  EXPECT_EQ(std::count_if(d.enumerated.begin(), d.enumerated.end(),
                          [](const EnumeratedRun& r) { return r.routine == 0x008100u; }),
            1);
  const std::vector<std::string> lines = enumeratedLinesBy(renderManifest(d), "sub_008100");
  ASSERT_EQ(lines.size(), 1u) << renderManifest(d);
  EXPECT_NE(lines[0].find(" A=$0000-$0001 entered from "), std::string::npos) << lines[0];
}

TEST(RomEnumerate, TheValuesOfALineAreWrittenAsRuns) {
  EXPECT_EQ(inputValuesText(16, std::vector<std::uint32_t>{0, 2, 4, 6, 8, 10, 12, 14}), "$0000-$000E/2");
  EXPECT_EQ(inputValuesText(8, std::vector<std::uint32_t>{0, 1, 2, 3}), "$00-$03");
  EXPECT_EQ(inputValuesText(8, std::vector<std::uint32_t>{0, 3}), "$00,$03");
  EXPECT_EQ(inputValuesText(8, std::vector<std::uint32_t>{1, 2, 3, 7, 9, 11, 20}), "$01-$03,$07-$0B/2,$14");
  EXPECT_EQ(inputValuesText(16, std::vector<std::uint32_t>{0, 1}), "$0000-$0001");
  EXPECT_EQ(inputValuesText(16, std::vector<std::uint32_t>{4}), "$0004");
}

// The sixth routine stores its index at `$7F:0018` before it loads it: its first
// value writes the input's bytes before reading them, and the input is refused
// once; its other values are planned and not run, nothing is kept for it, and
// the file its recorded run sent stays the run's own.
TEST(RomEnumerate, AnInputWrittenBeforeItIsReadIsRefusedOnce) {
  const Enumerated& runs = enumeratingRuns();
  const std::string refused = "enumerate sub_009200 $7F:0018: written before it is read; not run";
  EXPECT_EQ(std::count(runs.notes.begin(), runs.notes.end(), refused), 1);
  for (const std::string& note : runs.notes) {
    if (note.rfind("enumerate sub_009200 ", 0) == 0) {
      EXPECT_EQ(note, refused);
    }
  }
  EXPECT_TRUE(std::none_of(runs.second.enumerated.begin(), runs.second.enumerated.end(),
                           [](const EnumeratedRun& r) { return r.routine == 0x009200u; }));
  const std::string manifest = renderManifest(enumerating());
  EXPECT_TRUE(enumeratedLinesBy(manifest, "sub_009200").empty());
  EXPECT_NE(manifest.find("\nstaged   vram/00_9410.bin at $7F:0500 bytes 16 to Vram by sub_009200 exact\n"),
            std::string::npos)
      << manifest;
}

// A memory input's outcome names the address where a register's names the
// register, in the `by` field's one word.
TEST(RomEnumerate, AMemoryInputsLineNamesTheAddress) {
  const std::vector<std::string> lines = enumeratedLinesBy(renderManifest(enumerating()), "sub_008500");
  EXPECT_EQ(lines, (std::vector<std::string>{
                       "enumerated vram/00_8380.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0004 entered "
                       "from $00:8076 exact",
                       "enumerated vram/00_8300.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0000 entered "
                       "from $00:8076 exact",
                   }));
}

// The summary counts a memory input's values with a register input's: every
// value the plan holds is planned, and the sixth routine's three after its
// refused first are planned and not run.
TEST(RomEnumerate, TheSummaryCountsMemoryInputsWithTheRest) {
  const PlanAndNotes planned = planOf(enumerating(), enumeratingRom());
  std::uint64_t values = 0;
  std::uint64_t memory = 0;
  for (const PlannedRoutine& routine : planned.plan.routines) {
    for (const EnumerationInput& input : routine.inputs) {
      values += input.values.size();
      if (input.memory) memory += input.values.size();
    }
  }
  EXPECT_EQ(memory, 8u);
  const EnumerationCount& count = enumerating().enumeration;
  EXPECT_EQ(count.planned, values);
  EXPECT_EQ(count.planned, 29u);
  EXPECT_EQ(count.run, count.planned - 3u);
  EXPECT_EQ(count.returned, 20u);
}

// A loader indexed in X that writes `$7F:0000` and `$7F:0100` and sends one
// of them on channel 0 to the register its entry names: entry 0, the run's,
// sends `$7F:0000` to the palette; entry 1 sends `$7F:0100`, which no recorded
// extent holds, to `WMDATA`, which no file is named for.
std::vector<std::uint8_t> portSendingImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x01u, 0x00u,         // $8010 AND #$0001
      0x0Au,                       // $8013 ASL A
      0xAAu,                       // $8014 TAX             X in {0, 2}
      0xA9u, 0x00u, 0x00u,         // $8015 LDA #$0000
      0xA0u, 0x00u, 0x00u,         // $8018 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $801B JSR !$8100
      0x80u, 0xFEu,                // $801E BRA *
  });
  put(rom, 0x0100u, {
      0xE2u, 0x20u,                // $8100 SEP #$20        sub_008100
      0xBFu, 0x00u, 0x90u, 0x00u,  // $8102 LDA $00:9000,X  the entry's byte
      0x8Fu, 0x00u, 0x00u, 0x7Fu,  // $8106 STA $7F:0000
      0x8Fu, 0x00u, 0x01u, 0x7Fu,  // $810A STA $7F:0100
      0xBFu, 0x00u, 0x91u, 0x00u,  // $810E LDA $00:9100,X  the entry's register
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $8112 STA $00:4301    BBAD0
      0xBFu, 0x00u, 0x92u, 0x00u,  // $8116 LDA $00:9200,X  the entry's buffer, high byte
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $811A STA $00:4303    A1T0 high
      0xA9u, 0x00u,                // $811E LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $8120 STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $8124 STA $00:4302    A1T0 low
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8128 STA $00:4306    DAS0 high
      0xA9u, 0x7Fu,                // $812C LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $812E STA $00:4304    A1B0
      0xA9u, 0x01u,                // $8132 LDA #$01
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $8134 STA $00:4305    DAS0 low: 1
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $8138 STA $00:420B    MDMAEN
      0xC2u, 0x20u,                // $813C REP #$20
      0x60u,                       // $813E RTS
  });
  put(rom, 0x1000u, {0x5Au, 0x00u, 0xA5u});  // $9000: each entry's byte
  put(rom, 0x1100u, {0x22u, 0x00u, 0x80u});  // $9100: CGDATA for entry 0, WMDATA for entry 1
  put(rom, 0x1200u, {0x00u, 0x00u, 0x01u});  // $9200: $7F:0000 for entry 0, $7F:0100 for entry 1
  return rom;
}

TEST(RomEnumerate, ABufferSentToARegisterNoFileIsNamedForIsNoted) {
  const CartridgeDisassembly d = disassembled(portSendingImage());
  EXPECT_TRUE(hasNote(d.notes, "enumerate sub_008100 X=$0002: wrote $7F:0100 bytes 1, carried to WMDATA, which no file "
                               "is named for; not lifted"))
      << renderManifest(d);
}

// A loader indexed in X over {0, 2, 4, 6} that copies the sixteen bytes at
// `$9000` into `$7F:0000` and sends them on channel 0 to the register its
// entry names: `CGDATA` for entry 0, the run's; `OAMDATA` for entry 1;
// `VMDATAL` for entries 2 and 3.
std::vector<std::uint8_t> crossClassImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x06u, 0x00u,         // $8010 AND #$0006
      0xAAu,                       // $8013 TAX             X in {0, 2, 4, 6}
      0xA9u, 0x00u, 0x00u,         // $8014 LDA #$0000
      0xA0u, 0x00u, 0x00u,         // $8017 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $801A JSR !$8100
      0x80u, 0xFEu,                // $801D BRA *
  });
  put(rom, 0x0100u, {
      0xE2u, 0x20u,                // $8100 SEP #$20        sub_008100
      0xBFu, 0x00u, 0x91u, 0x00u,  // $8102 LDA $00:9100,X  the entry's register
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $8106 STA $00:4301    BBAD0
      0xA2u, 0x00u, 0x00u,         // $810A LDX #$0000
      0xBFu, 0x00u, 0x90u, 0x00u,  // $810D LDA $00:9000,X
      0x9Fu, 0x00u, 0x00u, 0x7Fu,  // $8111 STA $7F:0000,X
      0xE8u,                       // $8115 INX
      0xE0u, 0x10u, 0x00u,         // $8116 CPX #$0010
      0xD0u, 0xF2u,                // $8119 BNE $810D
      0xA9u, 0x00u,                // $811B LDA #$00
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $811D STA $00:4300    DMAP0
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $8121 STA $00:4302    A1T0 low
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $8125 STA $00:4303    A1T0 high
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8129 STA $00:4306    DAS0 high
      0xA9u, 0x7Fu,                // $812D LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $812F STA $00:4304    A1B0
      0xA9u, 0x10u,                // $8133 LDA #$10
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $8135 STA $00:4305    DAS0 low: 16
      0xA9u, 0x01u,                // $8139 LDA #$01
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $813B STA $00:420B    MDMAEN
      0xC2u, 0x20u,                // $813F REP #$20
      0x60u,                       // $8141 RTS
  });
  put(rom, 0x1000u, {0x10u, 0x21u, 0x32u, 0x43u, 0x54u, 0x65u, 0x76u, 0x87u,
                     0x98u, 0xA9u, 0xBAu, 0xCBu, 0xDCu, 0xEDu, 0xFEu, 0x0Fu});  // $9000: the bytes
  put(rom, 0x1100u, {0x22u, 0x00u, 0x04u, 0x00u, 0x18u, 0x00u, 0x18u, 0x00u});  // $9100: CGDATA, OAMDATA, VMDATAL twice
  return rom;
}

// The recorded palette file keeps its directory, kind and class; the classes
// the toolkit's runs built its bytes into for the other entries follow `also`
// in class order, whatever order the pieces arrived in.
TEST(RomEnumerate, AnOutcomeSentElsewhereJoinsTheRecordedFileUnderItsClass) {
  const CartridgeDisassembly d = disassembled(crossClassImage());
  const std::string manifest = renderManifest(d);
  const auto file = std::find_if(d.assets.begin(), d.assets.end(),
                                 [](const AssetFile& a) { return a.file == "cgram/00_9000.bin"; });
  ASSERT_NE(file, d.assets.end()) << manifest;
  EXPECT_EQ(file->kind, MovedKind::Staged);
  EXPECT_EQ(file->classes, (std::vector<RegisterClass>{RegisterClass::Cgram}));
  EXPECT_EQ(file->also, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Oam}));
  EXPECT_NE(manifest.find("asset    cgram/00_9000.bin Cgram as staged from $00:9000 bytes 16 also Vram+Oam\n"),
            std::string::npos)
      << manifest;
  const std::vector<std::string> lines = enumeratedLinesBy(manifest, "sub_008100");
  const auto names = [&](const std::string& to, const std::string& value) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
      return line.starts_with("enumerated cgram/00_9000.bin ") &&
             line.find(" to " + to + " by sub_008100 " + value + " ") != std::string::npos;
    });
  };
  EXPECT_TRUE(names("Cgram", "X=$0002")) << manifest;
  EXPECT_TRUE(names("Oam", "X=$0002")) << manifest;
  EXPECT_TRUE(names("Cgram", "X=$0004,$0006")) << manifest;
  EXPECT_TRUE(names("Vram", "X=$0004,$0006")) << manifest;
  const auto outcome = [&](const std::vector<std::uint32_t>& values) -> const EnumeratedRun* {
    const auto found = std::find_if(d.enumerated.begin(), d.enumerated.end(), [&](const EnumeratedRun& r) {
      return r.routine == 0x008100u && r.values == values;
    });
    return found == d.enumerated.end() ? nullptr : &*found;
  };
  const EnumeratedRun* oam = outcome({2});
  ASSERT_NE(oam, nullptr) << manifest;
  ASSERT_EQ(oam->extents.size(), 1u);
  EXPECT_EQ(oam->extents[0].classes, (std::vector<RegisterClass>{RegisterClass::Cgram, RegisterClass::Oam}));
  const EnumeratedRun* vram = outcome({4, 6});
  ASSERT_NE(vram, nullptr) << manifest;
  ASSERT_EQ(vram->extents.size(), 1u);
  EXPECT_EQ(vram->extents[0].classes, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Cgram}));
}

// A loader indexed in X over {0, 2, 4, 6} that copies sixteen bytes from the
// blob its entry points at into `$7F:0000` and sends them to the palette. Its
// table points at `$9000`, `$9014`, `$900A` and `$900A`; reset calls it for
// entries 0 and 1, so the run records two files with four bytes between them,
// and the last two entries' bytes lie across both. Sources that touch are one
// run of bytes, so the gap is what keeps the two files apart.
std::vector<std::uint8_t> spanningImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $800C LDA $7E:0010
      0x29u, 0x06u, 0x00u,         // $8010 AND #$0006
      0xAAu,                       // $8013 TAX             X in {0, 2, 4, 6}: entry 0
      0xA0u, 0x00u, 0x00u,         // $8014 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8017 JSR !$8100
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $801A LDA $7E:0010
      0x09u, 0x02u, 0x00u,         // $801E ORA #$0002
      0x29u, 0x06u, 0x00u,         // $8021 AND #$0006
      0xAAu,                       // $8024 TAX             X in {2, 6}: entry 1
      0xA0u, 0x00u, 0x00u,         // $8025 LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8028 JSR !$8100
      0x80u, 0xFEu,                // $802B BRA *
  });
  put(rom, 0x0100u, {
      0xBFu, 0x00u, 0x82u, 0x00u,  // $8100 LDA $00:8200,X  sub_008100: the blob's address
      0x85u, 0x00u,                // $8104 STA $00         the pointer; its bank at $02 powers on zero
      0xE2u, 0x20u,                // $8106 SEP #$20
      0xA0u, 0x00u, 0x00u,         // $8108 LDY #$0000
      0xA2u, 0x00u, 0x00u,         // $810B LDX #$0000
      0xB7u, 0x00u,                // $810E LDA [$00],Y
      0x9Fu, 0x00u, 0x00u, 0x7Fu,  // $8110 STA $7F:0000,X
      0xC8u,                       // $8114 INY
      0xE8u,                       // $8115 INX
      0xE0u, 0x10u, 0x00u,         // $8116 CPX #$0010
      0xD0u, 0xF3u,                // $8119 BNE $810E
  });
  putPaletteSend(rom, 0x011Bu, 16);  // $811B
  put(rom, 0x0147u, {0x60u});         // $8147 RTS
  put(rom, 0x0200u, {0x00u, 0x90u, 0x14u, 0x90u, 0x0Au, 0x90u, 0x0Au, 0x90u});  // $8200: $9000, $9014, $900A, $900A
  for (std::size_t i = 0; i < 36; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x40u + i);  // $9000: two blobs
  return rom;
}

// A piece whose bytes lie across two recorded files would merge them: it is
// refused, and both files stand as the run recorded them.
TEST(RomEnumerate, AnEnumeratedPieceAcrossTwoRecordedFilesIsRefused) {
  const CartridgeDisassembly d = disassembled(spanningImage());
  const std::string manifest = renderManifest(d);
  EXPECT_TRUE(hasNote(d.notes, "enumerate sub_008100 X=$0004,$0006: its source at $00:900A lies across "
                               "cgram/00_9000.bin and cgram/00_9014.bin; not lifted"))
      << manifest;
  for (const std::string name : {"cgram/00_9000.bin", "cgram/00_9014.bin"}) {
    const auto file = std::find_if(d.assets.begin(), d.assets.end(), [&](const AssetFile& a) { return a.file == name; });
    ASSERT_NE(file, d.assets.end()) << name << "\n" << manifest;
    EXPECT_EQ(file->bytes.size(), 16u) << name;
    EXPECT_TRUE(file->also.empty()) << name;
  }
  for (const std::string& line : enumeratedLinesBy(manifest, "sub_008100")) {
    EXPECT_EQ(line.find("X=$0004"), std::string::npos) << line;
  }
}

TEST(RomEnumerate, LandingsThatMoveAFileOrChangeItsFormAreRefused) {
  const PortLanding map{.memory = PortMemory::Vram,
                        .lowest = 0,
                        .highest = 15,
                        .shown = true,
                        .areas = kAreaTilemap1,
                        .depths = 0,
                        .palette = std::nullopt};
  PortLanding tiles2 = map;
  tiles2.areas = kAreaTiles1;
  tiles2.depths = kDepth2;
  PortLanding tiles4 = tiles2;
  tiles4.depths = kDepth4;
  PortLanding palette = map;
  palette.memory = PortMemory::Cgram;
  palette.areas = kAreaPalette;
  const std::vector<PortLanding> maps{map};
  const std::vector<PortLanding> twoBit{tiles2};
  EXPECT_FALSE(landingsKeepTheFile(maps, std::vector<PortLanding>{tiles2})) << "a map and tiles: the directory moves";
  EXPECT_FALSE(landingsKeepTheFile(twoBit, std::vector<PortLanding>{tiles4})) << "two bits and four: the form changes";
  EXPECT_TRUE(landingsKeepTheFile(twoBit, std::vector<PortLanding>{tiles2}));
  EXPECT_TRUE(landingsKeepTheFile(twoBit, std::vector<PortLanding>{palette})) << "a palette landing says nothing of VRAM";
  // A landing never drawn says nothing of what the memory was used as: it keeps
  // a map a map, tiles tiles at their depth, sprite tiles under the sprites'
  // palette and a Mode 7 file under Mode 7; and a file only such landings name
  // moves once one of its landings is drawn.
  PortLanding undrawn = map;
  undrawn.shown = false;
  undrawn.areas = 0;
  PortLanding sprites = tiles4;
  sprites.areas = kAreaSprites;
  PortLanding mode7 = map;
  mode7.areas = kAreaMode7;
  mode7.depths = kDepth8;
  const std::vector<PortLanding> never{undrawn};
  EXPECT_TRUE(landingsKeepTheFile(maps, never)) << "a map and a landing never drawn";
  EXPECT_TRUE(landingsKeepTheFile(twoBit, never)) << "tiles and a landing never drawn";
  EXPECT_TRUE(landingsKeepTheFile(std::vector<PortLanding>{sprites}, never)) << "sprite tiles and a landing never drawn";
  EXPECT_TRUE(landingsKeepTheFile(std::vector<PortLanding>{mode7}, never)) << "Mode 7 and a landing never drawn";
  EXPECT_FALSE(landingsKeepTheFile(never, std::vector<PortLanding>{tiles2})) << "never drawn, then drawn as tiles";
}

// ---- the snapshot as a run keeps it ---------------------------------------------

// A directory of this case's own, removed before and after it.
class RomKeptSnapshot : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::temp_directory_path() /
           ("snaggletooth-snapshot-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }
  std::filesystem::path dir_;
};

// The `enumerating` cartridge from power-on with a shadow beside it, each step
// followed as the toolkit's run follows one, stepped until the CPU stands at
// `sub_008100`'s first instruction.
struct SteppedToEntry {
  std::vector<std::uint8_t> rom = enumeratingImage();
  CartridgeBoard board = cartridgeBoard(rom);
  Snes machine{SnesConfig{.rom = rom}};
  ir::Provenance shadow{board, rom.size(), detail::kOriginCap};
  detail::Recorder rec{detail::MachineView{machine}, shadow};
  detail::Lockstep step{board, rom.size(), machine.state().cpu, shadow};
  std::uint64_t spent = 0;
  std::uint32_t frame = 0;
  std::vector<std::string> dropped;

  SteppedToEntry() {
    shadow.carries = &rec;
    machine.setObserver(&rec);
    while (spent < kSecond) {
      const SnesState& before = machine.state();
      const Address site = (static_cast<Address>(before.cpu.pbr) << 16) | before.cpu.pc;
      if (site == 0x008100u) break;
      const Cpu65816State cpuBefore = before.cpu;
      const std::uint16_t lineBefore = before.vpos;
      rec.stepBegan(site);
      spent += machine.step();
      if (machine.state().vpos < lineBefore) {
        ++frame;
        rec.frameBegan();
      }
      step.step(cpuBefore, machine.state().cpu, rec.cpu, dropped);
    }
    machine.setObserver(nullptr);
  }
  SteppedToEntry(const SteppedToEntry&) = delete;
  SteppedToEntry& operator=(const SteppedToEntry&) = delete;

  [[nodiscard]] bool atEntry() const {
    const SnesState& state = machine.state();
    return ((static_cast<Address>(state.cpu.pbr) << 16) | state.cpu.pc) == 0x008100u;
  }

  // The snapshot at the entry with `held` as its shadow.
  [[nodiscard]] detail::Snapshot snapshotWith(ir::Provenance held) const {
    held.carries = nullptr;
    return detail::Snapshot{.state = machine.state(),
                            .shadow = std::move(held),
                            .returnTo = 0x00804Du,
                            .enteredFrom = 0x00804Au,
                            .entryS = machine.state().cpu.s,
                            .frame = frame,
                            .spent = spent};
  }
};

// `sub_008100`'s X over three values, run from `kept` with no pads.
RunObservation valuesFrom(const SteppedToEntry& run, std::shared_ptr<const detail::KeptSnapshot> kept,
                          std::vector<std::string>& notes) {
  detail::Planned planned;
  planned.routine = PlannedRoutine{.address = 0x008100u,
                                   .label = "sub_008100",
                                   .inputs = {EnumerationInput{.reg = InputRegister::X, .bits = 16, .values = {0, 4, 8},
                                                               .memory = std::nullopt}}};
  planned.longest = kSecond;
  planned.footprint.assign(0x20000u, true);
  for (std::uint16_t r = 0x2100u; r <= 0x43FFu; ++r) planned.registers.insert(r);
  planned.snapshot = std::move(kept);
  const InputScript none;
  detail::ScriptPads pads{none};
  RunObservation observation;
  detail::runValues(observation, std::span<const detail::Planned>(&planned, 1), nullptr, {}, run.rom, run.board, pads,
                    notes, {});
  return observation;
}

std::shared_ptr<const detail::KeptSnapshot> inRam(detail::Snapshot snapshot) {
  return std::make_shared<const detail::KeptSnapshot>(std::make_shared<const detail::Snapshot>(std::move(snapshot)));
}

// The values of a routine run from a copy of the shadow, from a shadow
// restored from its bytes, and from the snapshot a store wrote to a file and
// reads back: the same outcomes, counts and notes all three ways.
TEST_F(RomKeptSnapshot, AValueRunFromARestoredShadowIsTheValueRunFromTheCopy) {
  const SteppedToEntry run;
  ASSERT_EQ(run.step.diverged, 0u);
  ASSERT_TRUE(run.atEntry()) << "the run entered the routine";

  ir::Provenance restored{run.board, run.rom.size(), detail::kOriginCap};
  ASSERT_TRUE(ir::Provenance::fromBytes(run.shadow.bytes(), restored));
  std::vector<std::string> copiedNotes;
  std::vector<std::string> restoredNotes;
  std::vector<std::string> fileNotes;
  const RunObservation copied = valuesFrom(run, inRam(run.snapshotWith(run.shadow)), copiedNotes);
  const RunObservation fromBytes = valuesFrom(run, inRam(run.snapshotWith(restored)), restoredNotes);
  detail::SnapshotStore store{dir_, 1'000'000'000u, run.board, run.rom};
  const std::shared_ptr<const detail::KeptSnapshot> filed = store.keep(run.snapshotWith(run.shadow));
  ASSERT_TRUE(filed->inFile());
  const RunObservation fromFile = valuesFrom(run, filed, fileNotes);
  ASSERT_FALSE(copied.enumerated.empty()) << (copiedNotes.empty() ? std::string() : copiedNotes.back());
  EXPECT_EQ(copied.variantsRun, 3u);
  EXPECT_TRUE(fromBytes == copied);
  EXPECT_EQ(restoredNotes, copiedNotes);
  EXPECT_TRUE(fromFile == copied);
  EXPECT_EQ(fileNotes, copiedNotes);
}

// A snapshot in a file loads as the snapshot written; one in a file cut short
// loads nothing and names the file; one in RAM answers the snapshot it holds.
TEST_F(RomKeptSnapshot, AKeptSnapshotLoadsFromItsFileAndNamesAFileThatDoesNotRead) {
  const SteppedToEntry run;
  ASSERT_TRUE(run.atEntry());
  const detail::Snapshot original = run.snapshotWith(run.shadow);
  const std::vector<std::uint8_t> bytes = detail::snapshotBytes(original);
  std::filesystem::create_directories(dir_);
  const std::filesystem::path file = dir_ / "1.snagsnap";
  {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  const detail::KeptSnapshot kept{file, bytes.size(), run.board, run.rom};
  EXPECT_TRUE(kept.inFile());
  EXPECT_EQ(kept.fileBytes(), bytes.size());
  std::string why;
  const std::shared_ptr<const detail::Snapshot> loaded = kept.load(why);
  ASSERT_NE(loaded, nullptr) << why;
  EXPECT_EQ(loaded->state.asBytes(), original.state.asBytes());
  EXPECT_TRUE(loaded->shadow == original.shadow);
  EXPECT_EQ(loaded->returnTo, original.returnTo);
  EXPECT_EQ(loaded->enteredFrom, original.enteredFrom);
  EXPECT_EQ(loaded->entryS, original.entryS);
  EXPECT_EQ(loaded->frame, original.frame);
  EXPECT_EQ(loaded->spent, original.spent);
  EXPECT_EQ(loaded->shadow.carries, nullptr);

  const std::filesystem::path shortFile = dir_ / "2.snagsnap";
  {
    std::ofstream out(shortFile, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size() - 1u));
  }
  const detail::KeptSnapshot cut{shortFile, bytes.size(), run.board, run.rom};
  std::string cutWhy;
  EXPECT_EQ(cut.load(cutWhy), nullptr);
  EXPECT_NE(cutWhy.find(shortFile.string()), std::string::npos) << cutWhy;

  // Bytes of the right length that are not a snapshot's.
  const std::filesystem::path wrongFile = dir_ / "3.snagsnap";
  std::vector<std::uint8_t> wrong = bytes;
  wrong[22] = static_cast<std::uint8_t>(wrong[22] ^ 0xFFu);  // the machine's length, after the five fields
  {
    std::ofstream out(wrongFile, std::ios::binary);
    out.write(reinterpret_cast<const char*>(wrong.data()), static_cast<std::streamsize>(wrong.size()));
  }
  const detail::KeptSnapshot notOne{wrongFile, wrong.size(), run.board, run.rom};
  std::string wrongWhy;
  EXPECT_EQ(notOne.load(wrongWhy), nullptr);
  EXPECT_NE(wrongWhy.find(wrongFile.string()), std::string::npos) << wrongWhy;

  // A snapshot's bytes with one more after them, the file as long as it says.
  const std::filesystem::path longFile = dir_ / "4.snagsnap";
  {
    std::ofstream out(longFile, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.put('\0');
  }
  const detail::KeptSnapshot tooLong{longFile, bytes.size() + 1u, run.board, run.rom};
  std::string longWhy;
  EXPECT_EQ(tooLong.load(longWhy), nullptr) << "bytes past the snapshot's end";

  // A routine whose snapshot does not read back runs none of its values, which
  // count as planned, and says why.
  std::vector<std::string> cutNotes;
  const RunObservation unread = valuesFrom(run, std::make_shared<const detail::KeptSnapshot>(cut), cutNotes);
  EXPECT_EQ(unread.variantsPlanned, 3u);
  EXPECT_EQ(unread.variantsRun, 0u);
  EXPECT_TRUE(unread.enumerated.empty());
  ASSERT_EQ(cutNotes.size(), 1u);
  EXPECT_EQ(cutNotes[0], "enumerate sub_008100: its snapshot could not be read back: " + cutWhy + "; nothing run");

  const auto held = std::make_shared<const detail::Snapshot>(run.snapshotWith(run.shadow));
  const detail::KeptSnapshot inMemory{held};
  EXPECT_FALSE(inMemory.inFile());
  EXPECT_EQ(inMemory.fileBytes(), 0u);
  std::string none;
  EXPECT_EQ(inMemory.load(none), held);
  EXPECT_TRUE(none.empty());
}

// A store keeps a snapshot in a file while the ceiling has room and in RAM
// past it, counts both, and removes its files and its directory when it goes.
TEST_F(RomKeptSnapshot, AStoreKeepsInFilesToItsCeilingAndRemovesThemWhenItGoes) {
  const SteppedToEntry run;
  ASSERT_TRUE(run.atEntry());
  const std::uint64_t size = detail::snapshotBytes(run.snapshotWith(run.shadow)).size();
  {
    detail::SnapshotStore store{dir_ / "snapshots", size + size / 2u, run.board, run.rom};
    EXPECT_EQ(store.ceiling(), size + size / 2u);
    const std::shared_ptr<const detail::KeptSnapshot> first = store.keep(run.snapshotWith(run.shadow));
    const std::shared_ptr<const detail::KeptSnapshot> second = store.keep(run.snapshotWith(run.shadow));
    EXPECT_TRUE(first->inFile());
    EXPECT_FALSE(second->inFile()) << "the second has no room under the ceiling";
    EXPECT_EQ(store.files(), 1u);
    EXPECT_EQ(store.fileBytes(), size);
    EXPECT_EQ(store.inRam(), 1u);
    EXPECT_TRUE(std::filesystem::exists(dir_ / "snapshots" / "1.snagsnap"));
    store.setCeiling(3u * size);
    const std::shared_ptr<const detail::KeptSnapshot> third = store.keep(run.snapshotWith(run.shadow));
    EXPECT_TRUE(third->inFile()) << "a raised ceiling takes the next";
    EXPECT_EQ(store.files(), 2u);
    EXPECT_EQ(store.fileBytes(), 2u * size);
    EXPECT_TRUE(std::filesystem::exists(dir_ / "snapshots" / "2.snagsnap"));
  }
  EXPECT_FALSE(std::filesystem::exists(dir_ / "snapshots")) << "the files and the directory went with the store";
}

// A store over a directory that a run ended by a forced kill left snapshot files
// in removes them as it starts, and leaves every other file there; its own
// files go when it does, and the directory stays while another file is in it.
TEST_F(RomKeptSnapshot, AStoreRemovesTheSnapshotFilesAnEarlierRunLeft) {
  const SteppedToEntry run;
  ASSERT_TRUE(run.atEntry());
  const std::filesystem::path snapshots = dir_ / "snapshots";
  std::filesystem::create_directories(snapshots);
  std::ofstream(snapshots / "1.snagsnap") << "left by a run that was killed";
  std::ofstream(snapshots / "9.snagsnap") << "left by a run that was killed";
  std::ofstream(snapshots / "notes.txt") << "not a snapshot";
  {
    detail::SnapshotStore store{snapshots, 1'000'000'000u, run.board, run.rom};
    EXPECT_FALSE(std::filesystem::exists(snapshots / "1.snagsnap"));
    EXPECT_FALSE(std::filesystem::exists(snapshots / "9.snagsnap"));
    EXPECT_TRUE(std::filesystem::exists(snapshots / "notes.txt")) << "a file of another kind is not the store's";
    EXPECT_EQ(store.files(), 0u);
    EXPECT_EQ(store.fileBytes(), 0u);
    const std::shared_ptr<const detail::KeptSnapshot> kept = store.keep(run.snapshotWith(run.shadow));
    EXPECT_TRUE(kept->inFile());
    EXPECT_TRUE(std::filesystem::exists(snapshots / "1.snagsnap"));
  }
  EXPECT_FALSE(std::filesystem::exists(snapshots / "1.snagsnap"));
  EXPECT_TRUE(std::filesystem::exists(snapshots / "notes.txt"));
}

// A snapshot whose file takes the write and reads back short is kept in RAM, and
// the file is removed: the store's first file is a link to `/dev/null`, which
// takes every byte and gives none back. The next snapshot goes to a file as
// usual. POSIX only: Windows has no `/dev/null` to link to.
TEST_F(RomKeptSnapshot, AStoreKeepsInRamASnapshotWhoseFileDoesNotReadBack) {
#if defined(_WIN32)
  GTEST_SKIP() << "Windows has no /dev/null to link a snapshot file to";
#else
  const SteppedToEntry run;
  ASSERT_TRUE(run.atEntry());
  const std::filesystem::path snapshots = dir_ / "snapshots";
  {
    detail::SnapshotStore store{snapshots, 1'000'000'000u, run.board, run.rom};
    std::filesystem::create_symlink("/dev/null", snapshots / "1.snagsnap");
    const std::shared_ptr<const detail::KeptSnapshot> first = store.keep(run.snapshotWith(run.shadow));
    EXPECT_FALSE(first->inFile()) << "the file read back nothing";
    EXPECT_EQ(store.inRam(), 1u);
    EXPECT_EQ(store.files(), 0u);
    EXPECT_EQ(store.fileBytes(), 0u);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(snapshots / "1.snagsnap")))
        << "the file that did not read back is removed";
    std::string why;
    EXPECT_NE(first->load(why), nullptr) << why;
    const std::shared_ptr<const detail::KeptSnapshot> second = store.keep(run.snapshotWith(run.shadow));
    EXPECT_TRUE(second->inFile());
    EXPECT_EQ(store.files(), 1u);
  }
  EXPECT_FALSE(std::filesystem::exists(snapshots));
#endif
}

}  // namespace
}  // namespace snaggletooth::disasm
