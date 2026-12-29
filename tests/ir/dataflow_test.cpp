// What every path proves, over one hand-built cartridge that proves each
// register the way real code does and dispatches through three tables — see
// `tools/examples/proving/`. The cases pin what is proven and what is not: an
// immediate into the direct register, an index into the stack pointer, the data
// bank through the stack both ways; a value carried across a call that gives the
// register back; a direct-page operand reaching the register the direct register
// puts it on; two paths agreeing and two disagreeing; a table an index bounded by
// a mask derives whole, one bounded by a compare and a branch derives whole, one
// nothing bounds is left alone with its stop; what a call the analysis cannot
// follow leaves behind; what the manifest writes, reads back and traces from;
// and that the rule the value facts had before is a subset of the rule they have
// now, over every example cartridge.
//
// A second cartridge, `tools/examples/running_bank/`, runs through a mirror of
// the bank the tree places it in, and its cases pin that the program bank the
// analysis carries is the bank the CPU runs in: what `PHK` proves, what a load
// through the data bank then reads, and the bank every kind of arrival — a long
// call and its return, a destination a run saw, a landing, a derived target, an
// entry a person gave, an interrupt vector — begins in; and that, over every
// example cartridge, every value a run saw is one the paths prove.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cpu65816_disasm.h"
#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "ir/cpu65816_lift.h"
#include "ir/ir_dataflow.h"
#include "rom/rom_disasm.h"
#include "rom/rom_facts.h"

namespace snaggletooth::ir {
namespace {

using disasm::CartridgeDisassembly;
using disasm::CartridgeRequest;
using disasm::Cpu65816Mode;
using disasm::HardwareAccess;
using disasm::StateFact;
using disasm::TraceEntry;
using examples::provingImage;
using examples::runningBankImage;

constexpr std::uint64_t kRunFrame = 357'954u;  // one NTSC frame of the master clock, roughly

CartridgeDisassembly disassemble(std::span<const std::uint8_t> rom, CartridgeRequest request = {}) {
  request.rom = rom;
  request.captureSound = false;
  return disasm::disassembleCartridge(request);
}

const StateFact* stateAt(const CartridgeDisassembly& d, Address address) {
  for (const StateFact& state : d.states) {
    if (state.address == address) return &state;
  }
  return nullptr;
}

const HardwareAccess* accessAt(const CartridgeDisassembly& d, Address site, std::string_view name) {
  for (const HardwareAccess& fact : d.accesses) {
    if (fact.site == site && fact.name == name) return &fact;
  }
  return nullptr;
}

std::vector<const disasm::DerivedTarget*> derivedFrom(const CartridgeDisassembly& d, Address site) {
  std::vector<const disasm::DerivedTarget*> out;
  for (const disasm::DerivedTarget& derived : d.derived) {
    if (derived.site == site) out.push_back(&derived);
  }
  return out;
}

bool stopsAt(const CartridgeDisassembly& d, Address address) {
  return std::any_of(d.stops.begin(), d.stops.end(),
                     [address](const disasm::TraceStop& stop) { return stop.address == address; });
}

std::optional<std::string> labelAt(const CartridgeDisassembly& d, Address address) {
  for (const disasm::RegionListing& region : d.regions) {
    const auto found = region.listing.labels.find(address);
    if (found != region.listing.labels.end()) return found->second;
  }
  return std::nullopt;
}

const std::vector<std::uint8_t>& proving() {
  static const std::vector<std::uint8_t> rom = provingImage();
  return rom;
}

const CartridgeDisassembly& provingTree() {
  static const CartridgeDisassembly tree = disassemble(proving());
  return tree;
}

const std::vector<std::uint8_t>& runningBank() {
  static const std::vector<std::uint8_t> rom = runningBankImage();
  return rom;
}

// The running-bank cartridge with two entries a person adds — one written in
// the mirror bank the CPU enters it in, one where the tree places it — with or
// without the run that follows its jump through work RAM.
CartridgeDisassembly runningBankTree(bool run, CartridgeRequest request = {}) {
  request.observeRun = run;
  request.runMasterCycles = kRunFrame;
  request.entries.push_back(TraceEntry{.address = 0x008600u,
                                       .mode = Cpu65816Mode::native(true, true),
                                       .name = "entered_through_the_mirror"});
  request.entries.push_back(TraceEntry{.address = 0xC08700u,
                                       .mode = Cpu65816Mode::native(true, true),
                                       .name = "entered_where_placed"});
  return disassemble(runningBank(), std::move(request));
}

const disasm::ReachedTarget* reachedFrom(const CartridgeDisassembly& d, Address site) {
  for (const disasm::ReachedTarget& r : d.reached) {
    if (r.site == site) return &r;
  }
  return nullptr;
}

const disasm::Landing* landingFrom(const CartridgeDisassembly& d, Address site) {
  for (const disasm::Landing& l : d.ran) {
    if (l.site == site) return &l;
  }
  return nullptr;
}

// One instruction placed at `address`, decoded under `mode` and lifted.
Node nodeOf(std::vector<std::uint8_t> bytes, Address address, const Cpu65816Mode& mode) {
  const std::optional<disasm::Instruction> decoded = disasm::decodeAt(bytes, address, address, mode);
  EXPECT_TRUE(decoded.has_value());
  return liftInstruction(*decoded, mode);
}

const ImageReader kNoImage = [](Address) { return std::optional<std::uint8_t>{}; };

// One instruction of a program built by hand: its bytes and the mode it is
// decoded under.
struct Built {
  std::vector<std::uint8_t> bytes;
  Cpu65816Mode mode;
};

// A program of instructions placed one after another from `origin`, the
// analysis run over it from `origin` with nothing known but the program bank,
// and loads answered from `image` and nothing else.
struct BuiltFlow {
  Program program;
  Dataflow flow;

  BuiltFlow(const std::vector<Built>& instructions, Address origin, ImageReader image = kNoImage)
      : program(programOf(instructions, origin)),
        flow(program, {FlowEntry{.address = origin, .state = entryState(origin)}}, {}, std::move(image),
             [](Address a) { return std::optional<Address>(a); }) {}

  [[nodiscard]] const State& at(Address address) const {
    const State* state = flow.before(address);
    EXPECT_NE(state, nullptr) << "no path reaches $" << std::hex << address;
    static const State nothing;
    return state ? *state : nothing;
  }

  static Program programOf(const std::vector<Built>& instructions, Address origin) {
    Program out;
    Address address = origin;
    for (const Built& built : instructions) {
      const std::optional<disasm::Instruction> decoded = disasm::decodeAt(built.bytes, address, address, built.mode);
      EXPECT_TRUE(decoded.has_value());
      out.nodes.push_back(liftInstruction(*decoded, built.mode));
      address += static_cast<Address>(built.bytes.size());
    }
    return out;
  }
};

}  // namespace

// ---- what the idioms prove ----------------------------------------------------------

TEST(Dataflow, AnImmediateTransferredIntoTheDirectRegisterProvesIt) {
  const CartridgeDisassembly& d = provingTree();
  // `LDA #$4300` / `TCD` at reset carries into the routine the reset code calls;
  // the routine's second caller brings the three values its own paths carry.
  const StateFact* routine = stateAt(d, 0x008100u);
  ASSERT_NE(routine, nullptr);
  EXPECT_EQ(routine->d, (std::vector<std::uint32_t>{0x0000u, 0x0100u, 0x0200u, 0x4300u}));
  // `LDA #$0000` / `TCD` after it is what the label at $802A sees.
  const StateFact* later = stateAt(d, 0x00802Au);
  ASSERT_NE(later, nullptr);
  EXPECT_EQ(later->d, std::vector<std::uint32_t>{0x0000u});
}

TEST(Dataflow, AnImmediateTransferredIntoTheStackPointerProvesItAndACallMovesIt) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* routine = stateAt(d, 0x008100u);
  ASSERT_NE(routine, nullptr);
  EXPECT_EQ(routine->s, std::vector<std::uint32_t>{0x1FFDu}) << "the call pushed two bytes onto $1FFF";
  const StateFact* after = stateAt(d, 0x00802Au);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->s, std::vector<std::uint32_t>{0x1FFFu}) << "the routine is balanced, so the return gives it back";
}

TEST(Dataflow, TheProgramBankPushedAndPulledIntoTheDataBankProvesIt) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* target = stateAt(d, 0x008300u);
  ASSERT_NE(target, nullptr);
  EXPECT_EQ(target->dbr, std::vector<std::uint32_t>{0x00u});
}

TEST(Dataflow, AnEffectiveAddressPushedAndPulledTwiceProvesTheDataBank) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* label = stateAt(d, 0x00802Au);
  ASSERT_NE(label, nullptr);
  EXPECT_EQ(label->dbr, std::vector<std::uint32_t>{0x7Eu}) << "PEA $7E7E, then PLB twice";
}

TEST(Dataflow, TheResetVectorBeginsWithTheDirectRegisterAndDataBankClearedAndNothingElse) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* reset = stateAt(d, 0x008000u);
  ASSERT_NE(reset, nullptr);
  EXPECT_EQ(reset->d, std::vector<std::uint32_t>{0u});
  EXPECT_EQ(reset->dbr, std::vector<std::uint32_t>{0u});
  EXPECT_TRUE(reset->s.empty()) << "the chip sets the stack pointer's high byte only";
}

// ---- what the facts gain ------------------------------------------------------------

TEST(Dataflow, ADirectPageOperandUnderAProvenDirectRegisterReachesTheRegisterItLandsOn) {
  const CartridgeDisassembly& d = provingTree();
  const HardwareAccess* dmap = accessAt(d, 0x008010u, "DMAP0");
  ASSERT_NE(dmap, nullptr) << "STA $00 with D = $4300 is DMAP0";
  EXPECT_EQ(dmap->registerAddress, 0x4300u);
  ASSERT_TRUE(dmap->value.has_value());
  EXPECT_EQ(*dmap->value, 0x01u);
  const HardwareAccess* bbad = accessAt(d, 0x008014u, "BBAD0");
  ASSERT_NE(bbad, nullptr);
  ASSERT_TRUE(bbad->value.has_value());
  EXPECT_EQ(*bbad->value, 0x18u);
}

TEST(Dataflow, AValueIsProvenAcrossACallThatGivesTheRegisterBack) {
  const CartridgeDisassembly& d = provingTree();
  // The routine pushes A, writes CGADD, pulls A and returns; the store after the
  // call writes what the load before it loaded.
  const HardwareAccess* fact = accessAt(d, 0x008019u, "A1T0L");
  ASSERT_NE(fact, nullptr);
  ASSERT_TRUE(fact->value.has_value());
  EXPECT_EQ(*fact->value, 0x18u);
  // The routine's second caller loads $80 and gets $80 back, not the meet of
  // both callers.
  const HardwareAccess* second = accessAt(d, 0x008415u, "INIDISP");
  ASSERT_NE(second, nullptr);
  ASSERT_TRUE(second->value.has_value());
  EXPECT_EQ(*second->value, 0x80u);
  // And the three writes describe one transfer, to the register BBAD0 names.
  ASSERT_FALSE(d.dmas.empty());
  EXPECT_EQ(d.dmas.front().channel, 0u);
  EXPECT_EQ(d.dmas.front().destinationName, "VMDATAL");
}

TEST(Dataflow, ADirectPageOperandUnderAnUnknownDirectRegisterProducesNothing) {
  const CartridgeDisassembly& d = provingTree();
  for (const HardwareAccess& fact : d.accesses) {
    EXPECT_NE(fact.site, 0x00860Au) << "the interrupt handler proves nothing about D";
    EXPECT_NE(fact.site, 0x008500u) << "nothing is known after the call the analysis cannot follow";
    EXPECT_NE(fact.site, 0x0083B4u) << "nothing is known after a software interrupt";
    EXPECT_NE(fact.site, 0x008380u) << "the paths disagree on D";
  }
  // The handler's absolute store keeps the rule it had.
  const HardwareAccess* screen = accessAt(d, 0x008605u, "INIDISP");
  ASSERT_NE(screen, nullptr);
  ASSERT_TRUE(screen->value.has_value());
  EXPECT_EQ(*screen->value, 0x80u);
}

// ---- paths that meet ------------------------------------------------------------

TEST(Dataflow, TwoPathsThatAgreeProveTheValue) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* agree = stateAt(d, 0x008390u);
  ASSERT_NE(agree, nullptr);
  EXPECT_EQ(agree->d, std::vector<std::uint32_t>{0x0000u});
  EXPECT_EQ(agree->dbr, std::vector<std::uint32_t>{0x00u});
  EXPECT_EQ(agree->s, std::vector<std::uint32_t>{0x1FFFu});
}

TEST(Dataflow, TwoPathsThatDisagreeAreReportedNotChosen) {
  const CartridgeDisassembly& d = provingTree();
  const StateFact* meet = stateAt(d, 0x008380u);
  ASSERT_NE(meet, nullptr);
  EXPECT_EQ(meet->d, (std::vector<std::uint32_t>{0x0100u, 0x0200u}));
  const std::string manifest = disasm::renderManifest(d);
  EXPECT_NE(manifest.find("state    $00:8380 D=$0100|$0200 DBR=$00 S=$1FFF\n"), std::string::npos) << manifest;
  // Downstream the three values stay apart rather than becoming one.
  const StateFact* after = stateAt(d, 0x0083A0u);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->d, (std::vector<std::uint32_t>{0x0000u, 0x0100u, 0x0200u}));
}

// ---- the tables -------------------------------------------------------------------

TEST(Dataflow, AMaskBoundsTheIndexAndTheTableDerivesWhole) {
  const CartridgeDisassembly& d = provingTree();
  const std::vector<const disasm::DerivedTarget*> derived = derivedFrom(d, 0x008033u);
  ASSERT_EQ(derived.size(), 8u) << "AND #$07, ASL, TAX: eight slots";
  for (std::size_t i = 0; i < derived.size(); ++i) {
    EXPECT_EQ(derived[i]->pointer, 0x008200u + 2u * i);
    EXPECT_EQ(derived[i]->target, 0x008300u + 0x10u * i);
    EXPECT_FALSE(derived[i]->call);
    EXPECT_EQ(derived[i]->name, std::string("loc_0083") + "0123456789ABCDEF"[i] + "0");
  }
  EXPECT_FALSE(stopsAt(d, 0x008033u)) << "every destination is derived, so the jump is not a stop";
}

TEST(Dataflow, ACompareAndABranchOnTheCarryBoundTheIndex) {
  const CartridgeDisassembly& d = provingTree();
  const std::vector<const disasm::DerivedTarget*> derived = derivedFrom(d, 0x0083A9u);
  ASSERT_EQ(derived.size(), 3u) << "CMP #$03 / BCS: the values below three fall through";
  EXPECT_EQ(derived[0]->target, 0x008400u);
  EXPECT_EQ(derived[1]->target, 0x008410u);
  EXPECT_EQ(derived[2]->target, 0x008420u);
  EXPECT_FALSE(stopsAt(d, 0x0083A9u));
}

TEST(Dataflow, AnIndexNothingBoundsDerivesNothingAndTheStopStands) {
  const CartridgeDisassembly& d = provingTree();
  EXPECT_TRUE(derivedFrom(d, 0x0083B1u).empty());
  EXPECT_TRUE(stopsAt(d, 0x0083B1u));
  EXPECT_FALSE(labelAt(d, 0x008430u).has_value()) << "the third table's target is never reached";
}

TEST(Dataflow, DerivedTargetsAreTracedFromAndDeriveMore) {
  const CartridgeDisassembly& d = provingTree();
  // The second table is only reached through the first table's targets, so its
  // three destinations exist because the analysis and the trace took turns.
  EXPECT_TRUE(labelAt(d, 0x008300u).has_value());
  EXPECT_TRUE(labelAt(d, 0x0083A0u).has_value());
  EXPECT_TRUE(labelAt(d, 0x008400u).has_value());
  EXPECT_TRUE(labelAt(d, 0x008500u).has_value());
  EXPECT_EQ(d.derived.size(), 11u);
  EXPECT_EQ(d.stops.size(), 2u) << "the routine's jump through work RAM, and the unbounded table";
}

// ---- what is beyond the analysis -----------------------------------------------------

TEST(Dataflow, AfterACallToARoutineTheAnalysisCannotFollowNothingIsKnown) {
  const CartridgeDisassembly& d = provingTree();
  // Two paths reach the label: one through the unfollowable call, one straight
  // from a table target with everything known. What one path does not know, the
  // label does not know.
  EXPECT_EQ(stateAt(d, 0x008500u), nullptr) << "a label at which nothing is proven has no line";
  EXPECT_TRUE(stopsAt(d, 0x008120u));
}

TEST(Dataflow, ASoftwareInterruptLeavesNothingKnownAfterIt) {
  const CartridgeDisassembly& d = provingTree();
  EXPECT_EQ(stateAt(d, 0x0083B4u), nullptr) << "the handler is beyond the analysis";
  EXPECT_FALSE(stopsAt(d, 0x00837Bu)) << "a BRK continues at its vector's handler and is no stop";
}

TEST(Dataflow, AnInterruptVectorBeginsWithNothingProven) {
  const CartridgeDisassembly& d = provingTree();
  EXPECT_EQ(stateAt(d, 0x008600u), nullptr);
}

// ---- the manifest -----------------------------------------------------------------

TEST(Dataflow, TheManifestWritesDerivedAndStateLines) {
  const CartridgeDisassembly& d = provingTree();
  const std::string manifest = disasm::renderManifest(d);
  EXPECT_NE(manifest.find("derived  $00:8300 loc_008300 e=0 m=8 x=16 from $00:8033 via $00:8200\n"),
            std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("derived  $00:8420 loc_008420 e=0 m=8 x=16 from $00:83A9 via $00:8224\n"),
            std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("state    $00:8100 D=$0000|$0100|$0200|$4300 DBR=$00 S=$1FFD\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("state    $00:802A D=$0000 DBR=$7E S=$1FFF\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("state    $00:8000 D=$0000 DBR=$00 S=?\n"), std::string::npos) << manifest;
}

TEST(Dataflow, DerivedLinesReadBackAndAreTracedFrom) {
  const CartridgeDisassembly& d = provingTree();
  std::string error;
  const std::optional<disasm::ManifestInput> input = disasm::parseManifest(disasm::renderManifest(d), error);
  ASSERT_TRUE(input.has_value()) << error;
  EXPECT_EQ(input->derived.size(), 11u);
  EXPECT_EQ(input->derived.front().site, 0x008033u);
  EXPECT_EQ(input->derived.front().pointer, 0x008200u);

  // A derived line a manifest carries for a destination the bytes here cannot
  // derive — the third table's — is traced from as an entry, keeps its line, and
  // answers the stop.
  const std::optional<disasm::ManifestInput> written = disasm::parseManifest(
      "derived  $00:8430 loc_008430 e=0 m=8 x=16 from $00:83B1 via $00:8240\n", error);
  ASSERT_TRUE(written.has_value()) << error;
  CartridgeRequest request;
  request.derived = written->derived;
  const CartridgeDisassembly again = disassemble(proving(), request);
  EXPECT_TRUE(labelAt(again, 0x008430u).has_value());
  EXPECT_EQ(derivedFrom(again, 0x0083B1u).size(), 1u);
  EXPECT_FALSE(stopsAt(again, 0x0083B1u));
  EXPECT_EQ(again.derived.size(), 12u);
}

TEST(Dataflow, AReachedAndADerivedLineForOneDestinationBothStandUnderOneName) {
  CartridgeRequest request;
  request.reached.push_back(disasm::ReachedTarget{.target = 0x008300u,
                                                  .mode = Cpu65816Mode::native(true, false),
                                                  .site = 0x008033u,
                                                  .call = false,
                                                  .name = {}});
  const CartridgeDisassembly d = disassemble(proving(), request);
  ASSERT_EQ(d.reached.size(), 1u);
  EXPECT_EQ(d.reached.front().name, "loc_008300");
  const std::vector<const disasm::DerivedTarget*> derived = derivedFrom(d, 0x008033u);
  ASSERT_EQ(derived.size(), 8u);
  EXPECT_EQ(derived.front()->name, "loc_008300") << "a run saw it and the bytes prove it: two lines, one name";
  const std::string manifest = disasm::renderManifest(d);
  EXPECT_NE(manifest.find("reached  $00:8300 loc_008300"), std::string::npos);
  EXPECT_NE(manifest.find("derived  $00:8300 loc_008300"), std::string::npos);
}

TEST(Dataflow, AnUnknownKindIsStillAnErrorAndAMalformedDerivedLineNamesItself) {
  std::string error;
  EXPECT_FALSE(disasm::parseManifest("derived  $00:8430 loc_008430 e=0 m=8 x=16 from $00:83B1\n", error).has_value());
  EXPECT_NE(error.find("via"), std::string::npos);
  EXPECT_FALSE(disasm::parseManifest("proven $00:8000 D=$0000\n", error).has_value());
  EXPECT_NE(error.find("not a manifest line"), std::string::npos);
}

// ---- the bank the CPU runs in ---------------------------------------------------------

TEST(Dataflow, ThePushedProgramBankIsTheBankTheCpuRunsInNotTheBankTheTreePlacesTheCodeIn) {
  const CartridgeDisassembly d = runningBankTree(false);
  // Reset enters at $00:8000; the tree places it at $C0:8000. PHK then PLB
  // proves the data bank $00, and a load through it from $1000 reads work RAM,
  // which the image cannot answer — where the placed bank would have read $5A.
  const StateFact* after = stateAt(d, 0xC08020u);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->dbr, std::vector<std::uint32_t>{0x00u});
  const HardwareAccess* mirror = accessAt(d, 0xC08007u, "INIDISP");
  ASSERT_NE(mirror, nullptr);
  EXPECT_FALSE(mirror->value.has_value()) << "$00:1000 is work RAM, not the image's $5A";
  // The routine called long into $C0 proves $C0, and the same load reads the image.
  const HardwareAccess* placed = accessAt(d, 0xC08205u, "INIDISP");
  ASSERT_NE(placed, nullptr);
  ASSERT_TRUE(placed->value.has_value());
  EXPECT_EQ(*placed->value, 0x5Au);
}

TEST(Dataflow, ALongCallsRoutineRunsInItsOperandsBankAndTheCallerGetsItsOwnBankBack) {
  const CartridgeDisassembly d = runningBankTree(false);
  // The caller's data bank flows into the routine as it was; the routine's own
  // PHK proves $C0 (the store above); and after the return the caller's PHK
  // proves $00 again, not the bank the routine ran in.
  const StateFact* routine = stateAt(d, 0xC08200u);
  ASSERT_NE(routine, nullptr);
  EXPECT_EQ(routine->dbr, std::vector<std::uint32_t>{0x00u});
  const StateFact* back = stateAt(d, 0xC08020u);
  ASSERT_NE(back, nullptr);
  EXPECT_EQ(back->dbr, std::vector<std::uint32_t>{0x00u});
}

TEST(Dataflow, TwoPathsThatRunOneRoutineInTwoBanksAreReportedAsBoth) {
  const CartridgeDisassembly d = runningBankTree(false);
  // $8A00 is called from the reset code in $00 and from the routine in $C0; its
  // PHK proves each caller's bank on each path, and the label after it holds both.
  const StateFact* both = stateAt(d, 0xC08A10u);
  ASSERT_NE(both, nullptr);
  EXPECT_EQ(both->dbr, (std::vector<std::uint32_t>{0x00u, 0xC0u}));
  const std::string manifest = disasm::renderManifest(d);
  EXPECT_NE(manifest.find("state    $C0:8A10 D=$0000 DBR=$00|$C0 S=?\n"), std::string::npos) << manifest;
  // The table the routine jumps through is read in each bank it runs in, and
  // its one slot is a destination in each: two lines, one label.
  const std::vector<const disasm::DerivedTarget*> derived = derivedFrom(d, 0xC08A04u);
  ASSERT_EQ(derived.size(), 2u);
  EXPECT_EQ(derived[0]->target, 0x008A10u);
  EXPECT_EQ(derived[0]->pointer, 0x008B00u);
  EXPECT_EQ(derived[1]->target, 0xC08A10u);
  EXPECT_EQ(derived[1]->pointer, 0xC08B00u);
  EXPECT_EQ(derived[0]->name, "loc_C08A10");
  EXPECT_EQ(derived[1]->name, "loc_C08A10");
  EXPECT_NE(manifest.find("derived  $00:8A10 loc_C08A10 e=0 m=8 x=8 from $C0:8A04 via $00:8B00\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("derived  $C0:8A10 loc_C08A10 e=0 m=8 x=8 from $C0:8A04 via $C0:8B00\n"), std::string::npos)
      << manifest;
  // Each caller gets its own bank back, not the meet of both.
  const StateFact* reset = stateAt(d, 0xC08020u);
  ASSERT_NE(reset, nullptr);
  EXPECT_EQ(reset->dbr, std::vector<std::uint32_t>{0x00u});
}

TEST(Dataflow, ADestinationTheRunSawBeginsInTheBankTheCpuArrivedIn) {
  const CartridgeDisassembly d = runningBankTree(true);
  // The jump long through a pointer in work RAM: the bytes cannot say where it
  // goes, the run saw $00:8400, and the analysis arrives there in bank $00. The
  // run names the site as the CPU ran it, in the mirror.
  const disasm::ReachedTarget* seen = reachedFrom(d, 0x00802Fu);
  ASSERT_NE(seen, nullptr);
  EXPECT_EQ(seen->target, 0x008400u) << "the bank the CPU arrived in, not the bank the tree places";
  EXPECT_EQ(seen->name, "loc_C08400");
  const StateFact* proven = stateAt(d, 0xC08410u);
  ASSERT_NE(proven, nullptr);
  EXPECT_EQ(proven->dbr, std::vector<std::uint32_t>{0x00u});
  EXPECT_EQ(stateAt(runningBankTree(false), 0xC08410u), nullptr) << "without the run nothing reaches it";
}

TEST(Dataflow, ATableReadInTheBankTheCpuRunsInDerivesItsTargetThere) {
  const CartridgeDisassembly d = runningBankTree(true);
  const std::vector<const disasm::DerivedTarget*> derived = derivedFrom(d, 0xC08412u);
  ASSERT_EQ(derived.size(), 1u);
  EXPECT_EQ(derived[0]->target, 0x008900u) << "the slot names an address in the bank the CPU runs in";
  EXPECT_EQ(derived[0]->pointer, 0x008300u) << "read where the CPU reads it";
  EXPECT_EQ(derived[0]->name, "loc_C08900");
  const StateFact* target = stateAt(d, 0xC08900u);
  ASSERT_NE(target, nullptr);
  EXPECT_EQ(target->dbr, std::vector<std::uint32_t>{0x00u});
  EXPECT_FALSE(stopsAt(d, 0xC08412u));
}

TEST(Dataflow, ALandingBeginsWithWhatTheReturnThatTookItThereProvesInTheBankTheCpuArrivedIn) {
  const CartridgeDisassembly d = runningBankTree(true);
  const disasm::Landing* landed = landingFrom(d, 0xC08905u);
  ASSERT_NE(landed, nullptr);
  EXPECT_EQ(landed->target, 0x008500u) << "the frame the code built names $84FF in the bank it runs in";
  EXPECT_EQ(landed->name, "loc_C08500");
  // The RTS carries the registers as they are: the direct register and the data
  // bank the derived target's code left, in bank $00, where the landing's own
  // PHK proves the bank again for the label after it.
  const StateFact* arrived = stateAt(d, 0xC08500u);
  ASSERT_NE(arrived, nullptr);
  EXPECT_EQ(arrived->d, std::vector<std::uint32_t>{0x0000u});
  EXPECT_EQ(arrived->dbr, std::vector<std::uint32_t>{0x00u});
  const StateFact* proven = stateAt(d, 0xC08510u);
  ASSERT_NE(proven, nullptr);
  EXPECT_EQ(proven->dbr, std::vector<std::uint32_t>{0x00u});
  EXPECT_EQ(proven->d, std::vector<std::uint32_t>{0x0000u});
}

TEST(Dataflow, AnEntryAPersonAddsBeginsInTheBankTheyWrote) {
  const CartridgeDisassembly d = runningBankTree(false);
  const StateFact* mirror = stateAt(d, 0xC08610u);
  ASSERT_NE(mirror, nullptr);
  EXPECT_EQ(mirror->dbr, std::vector<std::uint32_t>{0x00u}) << "entered as $00:8600";
  const StateFact* placed = stateAt(d, 0xC08710u);
  ASSERT_NE(placed, nullptr);
  EXPECT_EQ(placed->dbr, std::vector<std::uint32_t>{0xC0u}) << "entered as $C0:8700";
  EXPECT_EQ(stateAt(d, 0xC08600u), nullptr) << "the entry itself proves nothing else";
}

TEST(Dataflow, AnInterruptVectorBeginsInBankZeroAndProvesNothingElse) {
  const CartridgeDisassembly d = runningBankTree(false);
  EXPECT_EQ(stateAt(d, 0xC08800u), nullptr);
  const StateFact* handler = stateAt(d, 0xC08810u);
  ASSERT_NE(handler, nullptr);
  EXPECT_EQ(handler->dbr, std::vector<std::uint32_t>{0x00u}) << "the chip clears the program bank to take an interrupt";
  EXPECT_TRUE(handler->d.empty());
  EXPECT_TRUE(handler->s.empty());
}

TEST(Dataflow, TheManifestKeepsEveryArrivalInTheBankTheCpuArrivedInAndPlacesItToTraceFrom) {
  const CartridgeDisassembly d = runningBankTree(true);
  const std::string manifest = disasm::renderManifest(d);
  EXPECT_NE(manifest.find("entry    $C0:8000 reset e=1 m=8 x=8\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("entry    $00:8600 entered_through_the_mirror e=0 m=8 x=8\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("entry    $C0:8700 entered_where_placed e=0 m=8 x=8\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("reached  $00:8400 loc_C08400 e=0 m=8 x=8 from $00:802F\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("reached  $00:8900 loc_C08900 e=0 m=8 x=8 from $00:8412\n"), std::string::npos)
      << "the run saw the table jump too: a destination both saw has both lines";
  EXPECT_NE(manifest.find("ran      $00:8500 loc_C08500 e=0 m=8 x=8 from $C0:8905\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("derived  $00:8900 loc_C08900 e=0 m=8 x=8 from $C0:8412 via $00:8300\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("state    $C0:8410 D=$0000 DBR=$00 S=?\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("state    $C0:8510 D=$0000 DBR=$00 S=?\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("state    $C0:8710 D=? DBR=$C0 S=?\n"), std::string::npos) << manifest;

  // Read back without a run, the same lines trace the same code and carry the
  // same banks, once.
  std::string error;
  const std::optional<disasm::ManifestInput> input = disasm::parseManifest(manifest, error);
  ASSERT_TRUE(input.has_value()) << error;
  CartridgeRequest request;
  request.reached = input->reached;
  request.ran = input->ran;
  request.derived = input->derived;
  const CartridgeDisassembly again = runningBankTree(false, request);
  EXPECT_EQ(again.reached.size(), 4u) << "the pointer jump, the table jump, and the shared table jump in two banks";
  EXPECT_EQ(again.ran.size(), 1u);
  EXPECT_EQ(again.derived.size(), 3u);
  EXPECT_EQ(again.reached.front().target, 0x008400u);
  EXPECT_EQ(again.reached.back().target, 0xC08A10u);
  EXPECT_EQ(again.ran.front().target, 0x008500u);
  EXPECT_TRUE(labelAt(again, 0xC08400u).has_value());
  EXPECT_TRUE(labelAt(again, 0xC08500u).has_value());
  EXPECT_TRUE(labelAt(again, 0xC08900u).has_value());
  const StateFact* proven = stateAt(again, 0xC08410u);
  ASSERT_NE(proven, nullptr);
  EXPECT_EQ(proven->dbr, std::vector<std::uint32_t>{0x00u});
  const StateFact* landed = stateAt(again, 0xC08510u);
  ASSERT_NE(landed, nullptr);
  EXPECT_EQ(landed->dbr, std::vector<std::uint32_t>{0x00u});
}

// The measure the run gives the analysis: at every site a run saw and every
// path proves, the values the run saw are among the values proven.
TEST(Dataflow, EveryValueARunSawIsOneThePathsProveOnEveryExampleCartridge) {
  std::size_t compared = 0;
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    CartridgeRequest request;
    request.observeRun = true;
    request.runMasterCycles = 4u * kRunFrame;
    const CartridgeDisassembly d = disassemble(rom, std::move(request));
    for (const disasm::SeenState& seen : d.seen) {
      const StateFact* state = stateAt(d, seen.address);
      if (!state) continue;
      ++compared;
      if (!state->dbr.empty()) {
        for (const std::uint8_t bank : seen.dbr) {
          EXPECT_NE(std::find(state->dbr.begin(), state->dbr.end(), bank), state->dbr.end())
              << example.name << ": the run saw DBR $" << std::hex << unsigned{bank} << " at $" << seen.address
              << " and the paths do not prove it";
        }
      }
      if (!state->d.empty()) {
        for (const std::uint16_t direct : seen.d) {
          EXPECT_NE(std::find(state->d.begin(), state->d.end(), direct), state->d.end())
              << example.name << ": the run saw D $" << std::hex << direct << " at $" << seen.address
              << " and the paths do not prove it";
        }
      }
    }
  }
  EXPECT_GT(compared, 20u);
}

// ---- the rule before is inside the rule now -------------------------------------------

TEST(Dataflow, TheValueRuleBeforeIsASubsetOfTheValueRuleNow) {
  std::size_t compared = 0;
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    const CartridgeDisassembly d = disassemble(rom);
    const std::vector<HardwareAccess> before = disasm::hardwareAccesses(d);  // no proof: the rule before
    for (const HardwareAccess& old : before) {
      const HardwareAccess* now = accessAt(d, old.site, old.name);
      ASSERT_NE(now, nullptr) << example.name << ": a fact the rule before produced is gone";
      EXPECT_EQ(now->kind, old.kind);
      if (old.value) {
        ASSERT_TRUE(now->value.has_value()) << example.name;
        EXPECT_EQ(*now->value, *old.value) << example.name;
      }
      ++compared;
    }
  }
  EXPECT_GT(compared, 40u);
}

// ---- the effects over a state ------------------------------------------------------

TEST(Dataflow, AnEightBitLoadKeepsTheHighByteAndAnIndexLoadClearsIt) {
  State before;
  before.registers.aHigh = Values::one(0x12u);
  before.registers.xHigh = Values::one(0x34u);
  const Cpu65816Mode narrow = Cpu65816Mode::native(true, false);
  const Evaluation lda = evaluate(nodeOf({0xA9u, 0x56u}, 0x008000u, narrow), before, kNoImage);
  EXPECT_EQ(lda.after.registers.aLow, Values::one(0x56u));
  EXPECT_EQ(lda.after.registers.aHigh, Values::one(0x12u));
  const Evaluation ldx = evaluate(nodeOf({0xA2u, 0x78u}, 0x008000u, Cpu65816Mode::native(true, true)), before, kNoImage);
  EXPECT_EQ(ldx.after.registers.xLow, Values::one(0x78u));
  EXPECT_EQ(ldx.after.registers.xHigh, Values::one(0u));
}

// The chip holds the index high bytes at zero while the index registers are
// eight bits wide, whatever a path left there; the analysis re-establishes it
// before every node, and leaves the bytes alone under sixteen-bit indexes.
TEST(Dataflow, TheIndexHighBytesAreHeldZeroUnderEightBitIndexRegisters) {
  State before;  // X and Y not known at all
  const Evaluation narrow = evaluate(nodeOf({0xEAu}, 0x008000u, Cpu65816Mode::native(true, true)), before, kNoImage);
  EXPECT_EQ(narrow.after.registers.xHigh, Values::one(0u));
  EXPECT_EQ(narrow.after.registers.yHigh, Values::one(0u));
  EXPECT_FALSE(narrow.after.registers.xLow.known);
  const Evaluation wide = evaluate(nodeOf({0xEAu}, 0x008000u, Cpu65816Mode::native(true, false)), before, kNoImage);
  EXPECT_FALSE(wide.after.registers.xHigh.known);
}

// A program fetch and an idle move no value, so a node's derived state is the
// same whether or not it carries them.
TEST(Dataflow, FetchAndIdleLeaveTheDerivedStateUnchanged) {
  State before;
  before.registers.aHigh = Values::one(0x12u);
  const Node node = nodeOf({0xBDu, 0x00u, 0x20u}, 0x008000u,
                           Cpu65816Mode::native(true, true));  // LDA $2000,X
  Node stripped = node;
  std::erase_if(stripped.effects,
                [](const Effect& e) { return e.op == Op::Fetch || e.op == Op::Idle; });
  ASSERT_LT(stripped.effects.size(), node.effects.size());
  EXPECT_EQ(evaluate(node, before, kNoImage).after, evaluate(stripped, before, kNoImage).after);
}

TEST(Dataflow, AMaskOverAValueNotKnownBoundsItToTheMasksSubsets) {
  const Evaluation ev = evaluate(nodeOf({0x29u, 0x05u}, 0x008000u, Cpu65816Mode::native(true, true)), State{}, kNoImage);
  EXPECT_EQ(ev.after.registers.aLow, (Values{true, {0u, 1u, 4u, 5u}, std::nullopt, 0, std::nullopt}));
  const Evaluation wide = evaluate(nodeOf({0x29u, 0xFFu, 0x03u}, 0x008000u, Cpu65816Mode::native(false, true)), State{}, kNoImage);
  EXPECT_FALSE(wide.after.registers.aLow.known) << "a ten-bit mask admits more values than are worth knowing";
}

// `XCE` leaves the stack pointer as it was or with its high byte one: the two
// sets together, each value once and in order, and not known once they are
// more values than are worth knowing.
TEST(Dataflow, TwoSetsTogetherAreEachValueOnceAndNotKnownPastTheMost) {
  const Node xce = nodeOf({0xFBu}, 0x008000u, Cpu65816Mode::native(true, true));
  State shared;
  shared.registers.s = Values{true, {0x0100u, 0x0105u, 0x0205u}, std::nullopt, 0, std::nullopt};
  EXPECT_EQ(evaluate(xce, shared, kNoImage).after.registers.s, (Values{true, {0x0100u, 0x0105u, 0x0205u}, std::nullopt, 0, std::nullopt}))
      << "$0205 pinned is $0105, which the set holds";
  State apart;
  apart.registers.s = Values{true, {0x0203u, 0x0301u}, std::nullopt, 0, std::nullopt};
  EXPECT_EQ(evaluate(xce, apart, kNoImage).after.registers.s,
            (Values{true, {0x0101u, 0x0103u, 0x0203u, 0x0301u}, std::nullopt, 0, std::nullopt}));
  // 256 values and the 256 they pin to: the most a set holds.
  State most;
  most.registers.s.known = true;
  for (std::uint32_t v = 0x0200u; v <= 0x02FFu; ++v) most.registers.s.values.push_back(v);
  const Values atMost = evaluate(xce, most, kNoImage).after.registers.s;
  ASSERT_TRUE(atMost.known);
  ASSERT_EQ(atMost.values.size(), kMostValues);
  EXPECT_EQ(atMost.values.front(), 0x0100u);
  EXPECT_EQ(atMost.values.back(), 0x02FFu);
  // One value more, under another page: 257 values and the 256 they pin to.
  most.registers.s.values.push_back(0x0300u);
  EXPECT_FALSE(evaluate(xce, most, kNoImage).after.registers.s.known) << "513 values";
}

// `ASL` then `AND #$01FF` over a value nothing knows admits the even values under
// the mask and no others — a table indexed by it has no odd slot.
TEST(Dataflow, AShiftBeforeAMaskKeepsTheBitItClearedOutOfTheBound) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const Evaluation shifted = evaluate(nodeOf({0x0Au}, 0x008000u, wide), State{}, kNoImage);
  EXPECT_FALSE(shifted.after.registers.aLow.known);
  EXPECT_EQ(shifted.after.registers.aLow.zeroBits & 1u, 1u);
  const Evaluation masked = evaluate(nodeOf({0x29u, 0xFFu, 0x01u}, 0x008000u, wide), shifted.after, kNoImage);
  const Values a = masked.after.registers.a();
  ASSERT_TRUE(a.known);
  EXPECT_EQ(a.values.size(), 256u);
  for (const std::uint32_t v : a.values) EXPECT_EQ(v & 1u, 0u);
  EXPECT_EQ(a.values.back(), 0x1FEu);
}

TEST(Dataflow, AStoreCarriesTheAddressesAndValuesItCanMove) {
  State before = resetState();
  before.registers.d = Values::one(0x4300u);
  before.registers.aLow = Values::one(0x18u);
  before.registers.xLow = Values{true, {0u, 1u}, std::nullopt, 0, std::nullopt};
  before.registers.xHigh = Values::one(0u);
  // STA $00,X under D = $4300 with X one of two values reaches two addresses.
  const Evaluation ev = evaluate(nodeOf({0x95u, 0x00u}, 0x008000u, Cpu65816Mode::native(true, true)), before, kNoImage);
  ASSERT_EQ(ev.accesses.size(), 1u);
  EXPECT_EQ(ev.accesses[0].op, Op::Store);
  EXPECT_EQ(ev.accesses[0].address, (Values{true, {0x4300u, 0x4301u}, std::nullopt, 0, std::nullopt}));
  EXPECT_EQ(ev.accesses[0].value, Values::one(0x18u));
}

// `PEA $1234` pushes $12 then $34, so the first `PLB` pulls $34 and the second $12.
TEST(Dataflow, APullTakesTheLastBytePushedAndASixteenBitPushPutsTheLowByteOnTop) {
  const Cpu65816Mode mode = Cpu65816Mode::native(true, true);
  State state = resetState();
  state.registers.s = Values::one(0x1FFFu);
  state = evaluate(nodeOf({0xF4u, 0x34u, 0x12u}, 0x008000u, mode), state, kNoImage).after;
  EXPECT_EQ(state.registers.s, Values::one(0x1FFDu));
  ASSERT_EQ(state.pushed.size(), 2u);
  state = evaluate(nodeOf({0xABu}, 0x008003u, mode), state, kNoImage).after;
  EXPECT_EQ(state.registers.dbr, Values::one(0x34u)) << "the low byte was pushed last";
  state = evaluate(nodeOf({0xABu}, 0x008004u, mode), state, kNoImage).after;
  EXPECT_EQ(state.registers.dbr, Values::one(0x12u));
  EXPECT_EQ(state.registers.s, Values::one(0x1FFFu));
  EXPECT_TRUE(state.pushed.empty());
}

// A store to the byte under the stack pointer, or to an address that could be
// anywhere when the stack pointer is not known, leaves nothing a pull can trust.
TEST(Dataflow, AStoreTheStackCouldBeUnderForgetsWhatWasPushed) {
  const Cpu65816Mode mode = Cpu65816Mode::native(true, true);
  State known = resetState();
  known.registers.s = Values::one(0x1FFFu);
  known.registers.aLow = Values::one(0x55u);
  known = evaluate(nodeOf({0x48u}, 0x008000u, mode), known, kNoImage).after;  // PHA: $55 at $1FFF
  State aside = evaluate(nodeOf({0x8Du, 0x00u, 0x10u}, 0x008001u, mode), known, kNoImage).after;  // STA !$1000
  EXPECT_EQ(aside.pushed.size(), 1u) << "$1000 is not under the stack";
  State under = evaluate(nodeOf({0x8Du, 0xFFu, 0x1Fu}, 0x008001u, mode), known, kNoImage).after;  // STA !$1FFF
  EXPECT_TRUE(under.pushed.empty()) << "$1FFF is the byte just pushed";
  under = evaluate(nodeOf({0x68u}, 0x008004u, mode), under, kNoImage).after;  // PLA
  EXPECT_FALSE(under.registers.aLow.known);

  State unknownStack;
  unknownStack.registers.aLow = Values::one(0x55u);
  unknownStack = evaluate(nodeOf({0x48u}, 0x008000u, mode), unknownStack, kNoImage).after;
  unknownStack = evaluate(nodeOf({0x8Du, 0x00u, 0x10u}, 0x008001u, mode), unknownStack, kNoImage).after;
  EXPECT_TRUE(unknownStack.pushed.empty()) << "with S not known, any store could reach the stack";
}

TEST(Dataflow, AnArithmeticResultWithTheCarryInItIsNotKnown) {
  State before;
  before.registers.aLow = Values::one(0x10u);
  before.registers.aHigh = Values::one(0u);
  const Evaluation adc = evaluate(nodeOf({0x69u, 0x01u}, 0x008000u, Cpu65816Mode::native(true, true)), before, kNoImage);
  EXPECT_FALSE(adc.after.registers.aLow.known) << "the carry is not followed";
  const Evaluation inc = evaluate(nodeOf({0x1Au}, 0x008000u, Cpu65816Mode::native(true, true)), before, kNoImage);
  EXPECT_EQ(inc.after.registers.aLow, Values::one(0x11u)) << "an increment has no carry in";
}

// ---- a sixteen-bit register held whole ------------------------------------------------

// `CMP #$0180 ; BCS` bounds A to the 384 values below the immediate on the edge
// not taken. The two bytes alone are 0-255 and 0-1, whose product is 512 values;
// the whole set is what the register holds.
TEST(Dataflow, ASixteenBitCompareBoundHoldsTheValuesBelowIt) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const BuiltFlow built({{{0xC9u, 0x80u, 0x01u}, wide},  // $8000 CMP #$0180
                         {{0xB0u, 0x01u}, wide},         // $8003 BCS $8006
                         {{0xEAu}, wide},                // $8005 NOP
                         {{0xEAu}, wide}},               // $8006 NOP
                        0x008000u);
  const RegisterState& below = built.at(0x008005u).registers;
  const Values a = below.a();
  ASSERT_TRUE(a.known);
  EXPECT_EQ(a.values.size(), 384u);
  EXPECT_EQ(a.values.front(), 0u);
  EXPECT_EQ(a.values.back(), 0x17Fu);
  EXPECT_EQ(below.aLow.values.size(), 256u);
  EXPECT_EQ(below.aHigh, (Values{true, {0u, 1u}, std::nullopt, 0, std::nullopt}));
  EXPECT_FALSE(built.at(0x008006u).registers.a().known) << "the edge taken proves nothing, and the meet with it is not known";
}

// An eight-bit compare over a register held whole keeps the values whose low
// byte passes, and the high byte follows them: of 0-383, the values whose low
// byte is $80 or more are $80-$FF alone, with the high byte zero — not the 256
// values the bytes would hold apart, which reach $180-$1FF.
TEST(Dataflow, AnEightBitCompareFiltersTheWholeByItsLowByte) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const Cpu65816Mode narrow = Cpu65816Mode::native(true, false);
  const BuiltFlow built({{{0xC9u, 0x80u, 0x01u}, wide},  // $8000 CMP #$0180
                         {{0xB0u, 0x08u}, wide},         // $8003 BCS $800D
                         {{0xE2u, 0x20u}, wide},         // $8005 SEP #$20
                         {{0xC9u, 0x80u}, narrow},       // $8007 CMP #$80
                         {{0xB0u, 0x01u}, narrow},       // $8009 BCS $800C
                         {{0x60u}, narrow},              // $800B RTS
                         {{0xEAu}, narrow},              // $800C NOP
                         {{0xEAu}, wide}},               // $800D NOP
                        0x008000u);
  const RegisterState& passed = built.at(0x00800Cu).registers;
  const Values a = passed.a();
  ASSERT_TRUE(a.known);
  EXPECT_EQ(a.values.size(), 128u);
  EXPECT_EQ(a.values.front(), 0x80u);
  EXPECT_EQ(a.values.back(), 0xFFu);
  EXPECT_EQ(passed.aHigh, (Values{true, {0u}, std::nullopt, 0, std::nullopt}));
  EXPECT_FALSE(passed.aWhole.has_value()) << "the bytes hold $80-$FF, so no whole is kept";

  const RegisterState& failed = built.at(0x00800Bu).registers;
  const Values below = failed.a();
  ASSERT_TRUE(below.known);
  EXPECT_EQ(below.values.size(), 256u) << "0-$7F and $100-$17F";
  EXPECT_EQ(below.values.back(), 0x17Fu);
  EXPECT_EQ(failed.aHigh, (Values{true, {0u, 1u}, std::nullopt, 0, std::nullopt}));
}

// A whole index register under `SEP #$10` holds its values and their low bytes
// together, since the node does not say which way the width went; the node after,
// run under eight-bit index registers, holds the low bytes alone; and `REP #$10`
// keeps what the eight-bit register held.
TEST(Dataflow, TheWholeSetFollowsAnEightBitIndexAndANarrowing) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const Cpu65816Mode narrow = Cpu65816Mode::native(false, true);
  const BuiltFlow built({{{0xE0u, 0x80u, 0x01u}, wide},  // $8000 CPX #$0180
                         {{0xB0u, 0x06u}, wide},         // $8003 BCS $800B
                         {{0xE2u, 0x10u}, wide},         // $8005 SEP #$10
                         {{0xEAu}, narrow},              // $8007 NOP
                         {{0xC2u, 0x10u}, narrow},       // $8008 REP #$10
                         {{0xEAu}, wide},                // $800A NOP
                         {{0xEAu}, wide}},               // $800B NOP
                        0x008000u);
  const Values before = built.at(0x008005u).registers.x();
  ASSERT_TRUE(before.known);
  EXPECT_EQ(before.values.size(), 384u);

  const Node sep = nodeOf({0xE2u, 0x10u}, 0x008005u, wide);
  const Values atTheNarrowing = evaluate(sep, built.at(0x008005u), kNoImage).after.registers.x();
  ASSERT_TRUE(atTheNarrowing.known);
  EXPECT_EQ(atTheNarrowing.values.size(), 384u) << "0-383 and their low bytes, 0-255, together";
  EXPECT_EQ(atTheNarrowing.values.back(), 0x17Fu);

  const Node nop = nodeOf({0xEAu}, 0x008007u, narrow);
  const Values eight = evaluate(nop, built.at(0x008007u), kNoImage).after.registers.x();
  ASSERT_TRUE(eight.known);
  EXPECT_EQ(eight.values.size(), 256u);
  EXPECT_EQ(eight.values.back(), 0xFFu);

  const Values widened = built.at(0x00800Au).registers.x();
  ASSERT_TRUE(widened.known);
  EXPECT_EQ(widened.values.size(), 256u);
  EXPECT_EQ(widened.values.back(), 0xFFu);
}

// The stack holds bytes. A sixteen-bit set its two bytes cannot hold is pushed as
// two bytes not known, so the pull after it knows nothing rather than the product.
TEST(Dataflow, APushedSetThatIsNotAProductIsNotKnownWhenPulled) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const BuiltFlow built({{{0xC9u, 0x80u, 0x01u}, wide},  // $8000 CMP #$0180
                         {{0xB0u, 0x03u}, wide},         // $8003 BCS $8008
                         {{0x48u}, wide},                // $8005 PHA
                         {{0x68u}, wide},                // $8006 PLA
                         {{0xEAu}, wide},                // $8007 NOP
                         {{0xEAu}, wide}},               // $8008 NOP
                        0x008000u);
  EXPECT_EQ(built.at(0x008005u).registers.a().values.size(), 384u);
  const RegisterState& pulled = built.at(0x008007u).registers;
  EXPECT_FALSE(pulled.a().known);
  EXPECT_FALSE(pulled.aLow.known);
  EXPECT_FALSE(pulled.aHigh.known);
}

// `AND #$01FE ; TAX ; CPX #$0180 ; BCS` bounds X to the 192 even values below
// $180, and a jump through a table indexed by it derives one destination per
// slot those values select — not the 256 the product of the bytes would, which
// reach the 64 words past the table.
TEST(Dataflow, AJumpTableIsDerivedForTheValuesBelowTheBoundAlone) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  std::vector<std::uint8_t> table;
  for (std::uint32_t slot = 0; slot < 192u; ++slot) {
    const std::uint32_t target = 0xA000u + 4u * slot;
    table.push_back(static_cast<std::uint8_t>(target & 0xFFu));
    table.push_back(static_cast<std::uint8_t>(target >> 8));
  }
  for (std::uint32_t past = 0; past < 64u; ++past) {  // the words after the table
    table.push_back(static_cast<std::uint8_t>(past));
    table.push_back(0xB0u);
  }
  const ImageReader image = [table](Address address) -> std::optional<std::uint8_t> {
    if (address < 0x009000u || address >= 0x009000u + table.size()) return std::nullopt;
    return table[address - 0x009000u];
  };
  const BuiltFlow built({{{0x29u, 0xFEu, 0x01u}, wide},  // $8000 AND #$01FE
                         {{0xAAu}, wide},                // $8003 TAX
                         {{0xE0u, 0x80u, 0x01u}, wide},  // $8004 CPX #$0180
                         {{0xB0u, 0x03u}, wide},         // $8007 BCS $800C
                         {{0x7Cu, 0x00u, 0x90u}, wide},  // $8009 JMP ($9000,X)
                         {{0xEAu}, wide}},               // $800C NOP
                        0x008000u, image);
  const std::vector<DerivedTarget>& derived = built.flow.derived();
  EXPECT_EQ(derived.size(), 192u);
  for (const DerivedTarget& d : derived) {
    EXPECT_EQ(d.site, 0x008009u);
    EXPECT_LT(d.target & 0xFFFFu, 0xB000u) << "a word past the table";
  }
}

// ---- where a value was loaded from -----------------------------------------------------

// `LDA !$0012` under the data bank `$7F` loads from one work-RAM address every
// path proves: each byte carries its own address and the register whole the
// first, at sixteen bits. A bank the paths do not prove, and a pointer read from
// work RAM, name nothing; a bank that mirrors work RAM names the address in
// bank `$7E`.
TEST(Dataflow, ALoadFromOneProvenWorkRamAddressCarriesIt) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const Node load = nodeOf({0xADu, 0x12u, 0x00u}, 0x008000u, wide);  // LDA !$0012
  State proven;
  proven.registers.dbr = Values::one(0x7Fu);
  const RegisterState& r = evaluate(load, proven, kNoImage).after.registers;
  EXPECT_EQ(r.aLow.from, (Loaded{.address = 0x7F0012u, .bits = 8}));
  EXPECT_EQ(r.aHigh.from, (Loaded{.address = 0x7F0013u, .bits = 8}));
  EXPECT_EQ(r.a().from, (Loaded{.address = 0x7F0012u, .bits = 16}));
  EXPECT_FALSE(r.a().known);

  EXPECT_FALSE(evaluate(load, State{}, kNoImage).after.registers.a().from.has_value()) << "the data bank not known";

  State mirror;
  mirror.registers.dbr = Values::one(0x00u);
  EXPECT_EQ(evaluate(load, mirror, kNoImage).after.registers.a().from, (Loaded{.address = 0x7E0012u, .bits = 16}));

  State direct;
  direct.registers.d = Values::one(0u);
  direct.registers.dbr = Values::one(0x7Fu);
  const Node indirect = nodeOf({0xA7u, 0x00u}, 0x008000u, wide);  // LDA [$00]
  EXPECT_FALSE(evaluate(indirect, direct, kNoImage).after.registers.a().from.has_value()) << "a load through a pointer";
}

// A mask over the loaded value bounds it to the mask's subsets, and the set
// keeps the address, at sixteen bits and at eight.
TEST(Dataflow, TheAddressStaysOnTheSetAMaskBoundsTheValueTo) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  State state;
  state.registers.dbr = Values::one(0x7Fu);
  state = evaluate(nodeOf({0xADu, 0x12u, 0x00u}, 0x008000u, wide), state, kNoImage).after;  // LDA !$0012
  state = evaluate(nodeOf({0x29u, 0x06u, 0x00u}, 0x008003u, wide), state, kNoImage).after;  // AND #$0006
  const Values a = state.registers.a();
  EXPECT_EQ(a.values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  EXPECT_EQ(a.from, (Loaded{.address = 0x7F0012u, .bits = 16}));

  const Cpu65816Mode narrow = Cpu65816Mode::native(true, false);
  State byte;
  byte.registers.dbr = Values::one(0x7Fu);
  byte = evaluate(nodeOf({0xADu, 0x12u, 0x00u}, 0x008000u, narrow), byte, kNoImage).after;  // LDA !$0012
  byte = evaluate(nodeOf({0x29u, 0x06u}, 0x008003u, narrow), byte, kNoImage).after;         // AND #$06
  EXPECT_EQ(byte.registers.aLow.values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  EXPECT_EQ(byte.registers.aLow.from, (Loaded{.address = 0x7F0012u, .bits = 8}));
}

// `CMP #$0004 ; BCS` after the load bounds A to 0-3 on the edge not taken, and
// the set keeps the address; the edge taken proves nothing.
TEST(Dataflow, AndOnTheSetACompareBoundsItTo) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const BuiltFlow built({{{0xAFu, 0x12u, 0x00u, 0x7Fu}, wide},  // $8000 LDA $7F:0012
                         {{0xC9u, 0x04u, 0x00u}, wide},         // $8004 CMP #$0004
                         {{0xB0u, 0x01u}, wide},                // $8007 BCS $800A
                         {{0xEAu}, wide},                       // $8009 NOP
                         {{0xEAu}, wide}},                      // $800A NOP
                        0x008000u);
  const RegisterState& below = built.at(0x008009u).registers;
  EXPECT_EQ(below.aLow.values, (std::vector<std::uint32_t>{0u, 1u, 2u, 3u}));
  EXPECT_EQ(below.aLow.from, (Loaded{.address = 0x7F0012u, .bits = 8}));
  EXPECT_EQ(below.a().values, (std::vector<std::uint32_t>{0u, 1u, 2u, 3u}));
  EXPECT_EQ(below.a().from, (Loaded{.address = 0x7F0012u, .bits = 16}));
  EXPECT_FALSE(built.at(0x00800Au).registers.a().known);
}

// A shift, an increment or an addition computes with the value, and the set a
// mask then bounds the result to names no address.
TEST(Dataflow, ArithmeticDropsTheAddress) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  State loaded;
  loaded.registers.dbr = Values::one(0x7Fu);
  loaded = evaluate(nodeOf({0xADu, 0x12u, 0x00u}, 0x008000u, wide), loaded, kNoImage).after;  // LDA !$0012
  ASSERT_TRUE(loaded.registers.a().from.has_value());
  const Node mask = nodeOf({0x29u, 0x06u, 0x00u}, 0x008004u, wide);  // AND #$0006
  for (const std::vector<std::uint8_t>& computes : {std::vector<std::uint8_t>{0x0Au},                // ASL A
                                                    std::vector<std::uint8_t>{0x1Au},                // INC A
                                                    std::vector<std::uint8_t>{0x69u, 0x01u, 0x00u}}) {  // ADC #$0001
    const State computed = evaluate(nodeOf(computes, 0x008003u, wide), loaded, kNoImage).after;
    const Values a = evaluate(mask, computed, kNoImage).after.registers.a();
    EXPECT_TRUE(a.known);
    EXPECT_FALSE(a.from.has_value()) << "opcode $" << std::hex << static_cast<unsigned>(computes.front());
  }
}

// A transfer, a push and the pull of it, and `XBA` twice carry the address with
// the value; between the two `XBA`s the bytes are swapped and the register
// whole names nothing.
TEST(Dataflow, ACopyAPushAndAPullKeepTheAddress) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const Loaded whole{.address = 0x7F0012u, .bits = 16};
  State state;
  state.registers.dbr = Values::one(0x7Fu);
  state = evaluate(nodeOf({0xADu, 0x12u, 0x00u}, 0x008000u, wide), state, kNoImage).after;  // LDA !$0012
  state = evaluate(nodeOf({0x29u, 0x06u, 0x00u}, 0x008003u, wide), state, kNoImage).after;  // AND #$0006
  state = evaluate(nodeOf({0xAAu}, 0x008006u, wide), state, kNoImage).after;                // TAX
  EXPECT_EQ(state.registers.x().from, whole);
  EXPECT_EQ(state.registers.x().values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  state = evaluate(nodeOf({0x48u}, 0x008007u, wide), state, kNoImage).after;  // PHA
  state = evaluate(nodeOf({0xA9u, 0x00u, 0x00u}, 0x008008u, wide), state, kNoImage).after;  // LDA #$0000
  EXPECT_FALSE(state.registers.a().from.has_value());
  state = evaluate(nodeOf({0x68u}, 0x00800Bu, wide), state, kNoImage).after;  // PLA
  EXPECT_EQ(state.registers.a().from, whole);
  EXPECT_EQ(state.registers.a().values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  state = evaluate(nodeOf({0xEBu}, 0x00800Cu, wide), state, kNoImage).after;  // XBA
  EXPECT_FALSE(state.registers.a().from.has_value());
  EXPECT_EQ(state.registers.aHigh.from, (Loaded{.address = 0x7F0012u, .bits = 8}));
  state = evaluate(nodeOf({0xEBu}, 0x00800Du, wide), state, kNoImage).after;  // XBA
  EXPECT_EQ(state.registers.a().from, whole);
}

// A routine entered with a bounded index knows the values and not where the
// caller loaded them from; a routine that loads and masks a value and returns
// it gives the caller the address with the set.
TEST(Dataflow, ACallsEntryDropsTheAddressAndAReturnKeepsIt) {
  const Cpu65816Mode wide = Cpu65816Mode::native(false, false);
  const BuiltFlow caller({{{0xAFu, 0x12u, 0x00u, 0x7Fu}, wide},  // $8000 LDA $7F:0012
                          {{0x29u, 0x06u, 0x00u}, wide},         // $8004 AND #$0006
                          {{0xAAu}, wide},                       // $8007 TAX
                          {{0x20u, 0x0Du, 0x80u}, wide},         // $8008 JSR !$800D
                          {{0x80u, 0xFEu}, wide},                // $800B BRA *
                          {{0xEAu}, wide},                       // $800D NOP   the routine
                          {{0x60u}, wide}},                      // $800E RTS
                         0x008000u);
  const Values entered = caller.at(0x00800Du).registers.x();
  EXPECT_EQ(entered.values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  EXPECT_FALSE(entered.from.has_value());

  const BuiltFlow returned({{{0x20u, 0x06u, 0x80u}, wide},          // $8000 JSR !$8006
                            {{0xEAu}, wide},                        // $8003 NOP
                            {{0x80u, 0xFEu}, wide},                 // $8004 BRA *
                            {{0xAFu, 0x12u, 0x00u, 0x7Fu}, wide},   // $8006 LDA $7F:0012  the routine
                            {{0x29u, 0x06u, 0x00u}, wide},          // $800A AND #$0006
                            {{0xAAu}, wide},                        // $800D TAX
                            {{0x60u}, wide}},                       // $800E RTS
                           0x008000u);
  const Values back = returned.at(0x008003u).registers.x();
  EXPECT_EQ(back.values, (std::vector<std::uint32_t>{0u, 2u, 4u, 6u}));
  EXPECT_EQ(back.from, (Loaded{.address = 0x7F0012u, .bits = 16}));
}

}  // namespace snaggletooth::ir
