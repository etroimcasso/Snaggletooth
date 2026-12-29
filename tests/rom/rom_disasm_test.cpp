// A whole cartridge disassembled into a source tree. The images are the
// hand-built cartridges of `examples/example_cartridges.h` — a LoROM header, a few
// banks of 65816 code that call and jump across them, and one whose reset code
// speaks the audio upload protocol — so each case pins one rule about how the
// tree is traced, split, matched to the image, and written.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "examples/example_cartridges.h"
#include "formats/brr.h"
#include "formats/hdma.h"
#include "formats/oam.h"
#include "formats/palette.h"
#include "formats/png.h"
#include "formats/tilemap.h"
#include "formats/tiles.h"
#include "gtest/gtest.h"
#include "ir/ir_text.h"
#include "rom/rom_disasm.h"
#include "rom/rom_text.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::disasm {
namespace {

using examples::kUploadedProgram;
using examples::kUploadedTable;
using examples::liftingImage;
using examples::hiRomImage;
using examples::loRomImage;
using examples::ramCodeImage;
using examples::wrappingImage;
using examples::put;
using examples::secondPassImage;
using examples::threeBankImage;
using examples::uploadingImage;

CartridgeDisassembly disassembleWithoutSound(std::span<const std::uint8_t> rom) {
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  return disassembleCartridge(request);
}

const RegionListing& regionNamed(const CartridgeDisassembly& d, const std::string& file) {
  for (const RegionListing& region : d.regions) {
    if (region.region.file == file) return region;
  }
  ADD_FAILURE() << "no region " << file;
  return d.regions.front();
}

const Line* codeLineAt(const Listing& listing, Address address) {
  for (const Line& line : listing.lines) {
    if (line.isCode && line.address == address) return &line;
  }
  return nullptr;
}

// The notes but the ones the toolkit's runs of the routines write: what the
// lift refused.
std::vector<std::string> refusals(const std::vector<std::string>& notes) {
  std::vector<std::string> out;
  for (const std::string& note : notes) {
    if (note.rfind("enumerate ", 0) != 0) out.push_back(note);
  }
  return out;
}

}  // namespace

// ---- the file split ---------------------------------------------------------

TEST(RomDisasm, OneRegionPerBankUnderLoRom) {
  const std::vector<SourceRegion> regions = bankRegions(CartridgeMap::LoRom, 512u * 1024u);
  ASSERT_EQ(regions.size(), 16u);
  EXPECT_EQ(regions[0].file, "bank_00.asm");
  EXPECT_EQ(regions[0].first, 0x008000u);
  EXPECT_EQ(regions[0].last, 0x00FFFFu);
  EXPECT_EQ(regions[15].file, "bank_0F.asm");
  EXPECT_EQ(regions[15].first, 0x0F8000u);
  EXPECT_EQ(regions[15].last, 0x0FFFFFu);
}

TEST(RomDisasm, OneRegionPerBankUnderHiRom) {
  const std::vector<SourceRegion> regions = bankRegions(CartridgeMap::HiRom, 1024u * 1024u);
  ASSERT_EQ(regions.size(), 16u);
  EXPECT_EQ(regions[0].file, "bank_C0.asm");
  EXPECT_EQ(regions[0].first, 0xC00000u);
  EXPECT_EQ(regions[0].last, 0xC0FFFFu);
  EXPECT_EQ(regions[15].file, "bank_CF.asm");
}

TEST(RomDisasm, ExHiRomSecondHalfLandsInBank40Onward) {
  const std::vector<SourceRegion> regions = bankRegions(CartridgeMap::ExHiRom, 6u * 1024u * 1024u);
  ASSERT_EQ(regions.size(), 96u);
  EXPECT_EQ(regions[63].file, "bank_FF.asm");
  EXPECT_EQ(regions[64].file, "bank_40.asm");
  EXPECT_EQ(regions[64].first, 0x400000u);
  EXPECT_EQ(regions[95].first, 0x5F0000u);
}

// ---- the trace across banks -------------------------------------------------

TEST(RomDisasm, TheResetVectorNamesItsHandler) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.regions.size(), 3u);
  ASSERT_FALSE(d.entries.empty());
  EXPECT_EQ(d.entries[0].name, "reset");
  EXPECT_EQ(d.entries[0].address, 0x008000u);
  EXPECT_EQ(d.entries[0].mode, Cpu65816Mode::reset());
  const Listing& bank0 = regionNamed(d, "bank_00.asm").listing;
  ASSERT_TRUE(bank0.labels.count(0x008000u));
  EXPECT_EQ(bank0.labels.at(0x008000u), "reset");
  EXPECT_TRUE(d.notes.empty());
}

TEST(RomDisasm, ACallIntoAnotherBankTracesThatBank) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Listing& bank1 = regionNamed(d, "bank_01.asm").listing;
  const Line* lda = codeLineAt(bank1, 0x018000u);
  ASSERT_NE(lda, nullptr);
  EXPECT_EQ(lda->instruction.text, "LDA #$1234");
  ASSERT_TRUE(bank1.labels.count(0x018000u));
  EXPECT_EQ(bank1.labels.at(0x018000u), "sub_018000");
}

TEST(RomDisasm, TheModeCrossesWithTheCall) {
  // REP #$30 in bank $00 is what makes the immediate in bank $01 three bytes.
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Line* lda = codeLineAt(regionNamed(d, "bank_01.asm").listing, 0x018000u);
  ASSERT_NE(lda, nullptr);
  EXPECT_EQ(lda->instruction.length, 3u);
  // SEP #$20 in bank $02 narrows it again; the index stays sixteen.
  const Line* narrow = codeLineAt(regionNamed(d, "bank_02.asm").listing, 0x028002u);
  ASSERT_NE(narrow, nullptr);
  EXPECT_EQ(narrow->instruction.text, "LDA #$12");
  EXPECT_EQ(narrow->instruction.length, 2u);
  EXPECT_EQ(modeOf(narrow->context), Cpu65816Mode::native(true, false));
}

TEST(RomDisasm, ACallBackIntoAnEarlierBankTracesItAgain) {
  // Bank $00 is traced before bank $01 names $00:8100; the trace goes round
  // again until no bank has a new entry.
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Listing& bank0 = regionNamed(d, "bank_00.asm").listing;
  const Line* nop = codeLineAt(bank0, 0x008100u);
  ASSERT_NE(nop, nullptr);
  EXPECT_EQ(nop->instruction.text, "NOP");
  EXPECT_EQ(bank0.labels.at(0x008100u), "sub_008100");
}

TEST(RomDisasm, AJumpThroughAMirrorLandsInTheHomeBank) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Listing& bank2 = regionNamed(d, "bank_02.asm").listing;
  const Line* sep = codeLineAt(bank2, 0x028000u);
  ASSERT_NE(sep, nullptr);
  EXPECT_EQ(sep->instruction.text, "SEP #$20");
  ASSERT_TRUE(bank2.labels.count(0x028000u));
  EXPECT_EQ(bank2.labels.at(0x028000u), "loc_028000");
}

TEST(RomDisasm, TheStopsNameWhereTheBytesRunOut) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.stops.size(), 2u);
  EXPECT_EQ(d.stops[0].address, 0x028004u);
  EXPECT_NE(d.stops[0].reason.find("JSL $7E:2000"), std::string::npos);
  EXPECT_NE(d.stops[0].reason.find("work RAM"), std::string::npos);
  EXPECT_EQ(d.stops[1].address, 0x028008u);
  EXPECT_NE(d.stops[1].reason.find("JMP (!$8100,X)"), std::string::npos);
  EXPECT_NE(d.stops[1].reason.find("computed at run time"), std::string::npos);
  // The bytes past the table jump were never reached, so they are data.
  EXPECT_EQ(codeLineAt(regionNamed(d, "bank_02.asm").listing, 0x028100u), nullptr);
}

// A LoROM cartridge bank's lower half repeats its upper half, so a jump there names
// image bytes. The trace does not follow it on the bytes' word: it stops, saying where
// the half repeats, and a person's entry at the same address is traced at its home.
TEST(RomDisasm, AJumpIntoARepeatedLowerHalfIsAStopThatAnEntryLifts) {
  std::vector<std::uint8_t> rom = loRomImage(128);  // 4 MB, so bank $40 is its own bytes
  put(rom, 0x0000u, {0x22u, 0x34u, 0x12u, 0x40u,   // JSL $40:1234
                     0xDBu});                       // STP
  put(rom, 0x201234u, {0xEAu, 0x6Bu});             // $40:9234: NOP, RTL
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.stops.size(), 1u);
  EXPECT_EQ(d.stops[0].address, 0x008000u);
  EXPECT_NE(d.stops[0].reason.find("JSL $40:1234"), std::string::npos);
  EXPECT_NE(d.stops[0].reason.find("lower half, which repeats $40:9234"), std::string::npos);
  EXPECT_EQ(codeLineAt(regionNamed(d, "bank_40.asm").listing, 0x409234u), nullptr);

  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries.push_back(
      TraceEntry{.address = 0x401234u, .mode = Cpu65816Mode::reset(), .name = "through_the_half"});
  const CartridgeDisassembly named = disassembleCartridge(request);
  const Line* nop = codeLineAt(regionNamed(named, "bank_40.asm").listing, 0x409234u);
  ASSERT_NE(nop, nullptr);
  EXPECT_EQ(nop->instruction.text, "NOP");
}

// On a LoROM board with no save the save window's lower halves repeat their
// upper halves like every other cartridge bank's, so a jump there is the same
// stop, naming the half the target repeats; with a save behind the window the
// target is the save's, and the stop says so.
TEST(RomDisasm, AJumpIntoABareSaveWindowIsTheRepeatedHalfStop) {
  std::vector<std::uint8_t> rom = loRomImage(128);  // 4 MB and no save: bank $70 is its own bytes
  put(rom, 0x0000u, {0x22u, 0x34u, 0x12u, 0x70u,   // JSL $70:1234
                     0xDBu});                       // STP
  put(rom, 0x381234u, {0xEAu, 0x6Bu});             // $70:9234: NOP, RTL
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  EXPECT_EQ(d.board.saveRamBytes, 0u);
  ASSERT_EQ(d.stops.size(), 1u);
  EXPECT_NE(d.stops[0].reason.find("lower half, which repeats $70:9234"), std::string::npos) << d.stops[0].reason;

  rom[0x7FC0u + 0x18u] = 0x03u;  // the save-size code: 8 KB behind the window
  const CartridgeDisassembly saved = disassembleWithoutSound(rom);
  EXPECT_EQ(saved.board.saveRamBytes, 8192u);
  ASSERT_EQ(saved.stops.size(), 1u);
  EXPECT_NE(saved.stops[0].reason.find("the target $70:1234 is save RAM, not in the image"), std::string::npos)
      << saved.stops[0].reason;
}

// HiROM's save window sits in the expansion area of the system banks: on a board
// with no save nothing decodes it, and a jump there is a stop naming the
// expansion area; with a save behind it the target is the save's.
TEST(RomDisasm, AJumpIntoAHiRomWindowWithNoSaveIsAnExpansionAreaStop) {
  std::vector<std::uint8_t> rom = hiRomImage(2);
  put(rom, 0x8000u, {0x5Cu, 0x00u, 0x60u, 0x20u,   // JML $20:6000
                     0xDBu});                       // STP
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.stops.size(), 1u);
  EXPECT_NE(d.stops[0].reason.find("the target $20:6000 is the expansion area, not in the image"),
            std::string::npos)
      << d.stops[0].reason;

  rom[0xFFC0u + 0x18u] = 0x01u;  // the save-size code: 2 KB behind the window
  const CartridgeDisassembly saved = disassembleWithoutSound(rom);
  ASSERT_EQ(saved.stops.size(), 1u);
  EXPECT_NE(saved.stops[0].reason.find("the target $20:6000 is save RAM, not in the image"), std::string::npos)
      << saved.stops[0].reason;
}

// A coprocessor's LoROM board gives the lower halves of its cartridge banks to
// the chip, so a jump there names no image byte: the stop says the target is
// the chip's, and no entry lifts it.
TEST(RomDisasm, AJumpIntoACoprocessorsHalfIsAStop) {
  std::vector<std::uint8_t> rom = loRomImage(128);
  rom[0x7FC0u + 0x16u] = 0x03u;                    // the chipset byte: a DSP
  put(rom, 0x0000u, {0x22u, 0x34u, 0x12u, 0x60u,   // JSL $60:1234
                     0xDBu});                       // STP
  put(rom, 0x301234u, {0xEAu, 0x6Bu});             // $60:9234, which the half would repeat on a plain board
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  EXPECT_EQ(d.board.coprocessor, Coprocessor::Dsp);
  ASSERT_EQ(d.stops.size(), 1u);
  EXPECT_EQ(d.stops[0].address, 0x008000u);
  EXPECT_NE(d.stops[0].reason.find("the target $60:1234 is the coprocessor's, not in the image"), std::string::npos)
      << d.stops[0].reason;
  EXPECT_EQ(codeLineAt(regionNamed(d, "bank_60.asm").listing, 0x609234u), nullptr);
}

// The manifest names the board in two lines after the map, and reads them back;
// a manifest without them reads as a plain board whose map's whole window is the
// save's.
TEST(RomDisasm, TheManifestNamesTheBoardAndReadsItBack) {
  std::vector<std::uint8_t> rom = loRomImage(128);
  rom[0x7FC0u + 0x16u] = 0x05u;  // a DSP with RAM and a battery
  rom[0x7FC0u + 0x18u] = 0x03u;  // 8 KB of save
  put(rom, 0x0000u, {0xDBu});
  const std::string text = renderManifest(disassembleWithoutSound(rom));
  EXPECT_NE(text.find("map      LoROM\nsave     8192\nchip     DSP\n"), std::string::npos);

  std::string error;
  const std::optional<ManifestInput> read = parseManifest(text, error);
  ASSERT_TRUE(read.has_value()) << error;
  const CartridgeBoard board = manifestBoard(*read);
  EXPECT_EQ(board.map, CartridgeMap::LoRom);
  EXPECT_EQ(board.coprocessor, Coprocessor::Dsp);
  EXPECT_EQ(board.saveRamBytes, 8192u);

  const std::optional<ManifestInput> older = parseManifest("image 4194304\nmap LoROM\n", error);
  ASSERT_TRUE(older.has_value()) << error;
  const CartridgeBoard plain = manifestBoard(*older);
  EXPECT_EQ(plain.map, CartridgeMap::LoRom);
  EXPECT_EQ(plain.coprocessor, Coprocessor::None);
  EXPECT_NE(plain.saveRamBytes, 0u);
  EXPECT_EQ(cartridgeRegion(plain, 0x701234u), CartridgeRegion::SaveRam);
  EXPECT_EQ(cartridgeRegion(plain, 0x601234u), CartridgeRegion::Rom);

  EXPECT_FALSE(parseManifest("chip Gizmo\n", error).has_value());
  EXPECT_NE(error.find("not a coprocessor"), std::string::npos) << error;
  EXPECT_FALSE(parseManifest("save many\n", error).has_value());
  EXPECT_NE(error.find("byte count"), std::string::npos) << error;
}

// A table the bytes bound is held to the same rule: the destination in the image's
// own half is traced, and the one in a repeated half is a note.
TEST(RomDisasm, ADerivedDestinationInARepeatedLowerHalfIsANote) {
  std::vector<std::uint8_t> rom = loRomImage(128);
  put(rom, 0x0000u, {0x5Cu, 0x00u, 0x80u, 0x40u});  // JML $40:8000
  put(rom, 0x200000u, {0xA5u, 0x10u,                // $40:8000: LDA $10
                       0x29u, 0x01u,                //           AND #$01
                       0x0Au,                       //           ASL
                       0xAAu,                       //           TAX
                       0x7Cu, 0x00u, 0x81u});       //           JMP (!$8100,X)
  put(rom, 0x200100u, {0x00u, 0x90u,                // the table: $9000
                       0x34u, 0x12u});              //            $1234, in the repeated half
  put(rom, 0x201000u, {0xDBu});                     // $40:9000: STP
  put(rom, 0x201234u, {0xDBu});                     // $40:9234, which $40:1234 repeats
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Listing& bank40 = regionNamed(d, "bank_40.asm").listing;
  EXPECT_NE(codeLineAt(bank40, 0x409000u), nullptr);
  EXPECT_EQ(codeLineAt(bank40, 0x409234u), nullptr);
  const auto noted = std::count_if(d.notes.begin(), d.notes.end(), [](const std::string& note) {
    return note.find("derived $40:1234") != std::string::npos &&
           note.find("lower half; not traced") != std::string::npos;
  });
  // Said once, though every turn of the trace and the analysis derives it again.
  EXPECT_EQ(noted, 1);
}

TEST(RomDisasm, AnEntryAPersonAddsIsTracedUnderItsMode) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries.push_back(TraceEntry{.address = 0x028100u,
                                       .mode = Cpu65816Mode::native(true, false),
                                       .name = "table_target"});
  const CartridgeDisassembly d = disassembleCartridge(request);
  const Listing& bank2 = regionNamed(d, "bank_02.asm").listing;
  const Line* nop = codeLineAt(bank2, 0x028100u);
  ASSERT_NE(nop, nullptr);
  EXPECT_EQ(nop->instruction.text, "NOP");
  EXPECT_EQ(modeOf(nop->context), Cpu65816Mode::native(true, false));
  EXPECT_EQ(bank2.labels.at(0x028100u), "table_target");
  ASSERT_EQ(d.entries.size(), 2u);
  EXPECT_EQ(d.entries[1].name, "table_target");
  // The BRK after it goes through a vector, which is an entry already, not a stop.
  const Line* brk = codeLineAt(bank2, 0x028101u);
  ASSERT_NE(brk, nullptr);
  EXPECT_EQ(brk->instruction.text, "BRK #$01");
  EXPECT_EQ(d.stops.size(), 2u);
}

// A vector whose name is a mnemonic — `cop`, `brk` — cannot label its handler,
// so the label carries `_handler`; every other vector's name is its label. A
// person's entry with such a name is renamed the same way, and told.
TEST(RomDisasm, AVectorNamedLikeAMnemonicIsLabelledAsAHandler) {
  const std::vector<std::uint8_t> rom = examples::copVectorImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.entries.size(), 3u);
  EXPECT_EQ(d.entries[0].name, "reset");
  EXPECT_EQ(d.entries[1].name, "cop_handler");  // the emulation set first
  EXPECT_EQ(d.entries[2].name, "brk_native");
  const Listing& bank0 = regionNamed(d, "bank_00.asm").listing;
  EXPECT_EQ(bank0.labels.at(0x008010u), "cop_handler");
  EXPECT_EQ(bank0.labels.at(0x008012u), "brk_native");
  EXPECT_NE(renderManifest(d).find("entry    $00:8010 cop_handler e=1 m=8 x=8\n"), std::string::npos);
  EXPECT_NE(renderManifest(d).find("entry    $00:8012 brk_native e=0 m=? x=?\n"), std::string::npos);
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d).find("\ncop_handler:\n"), std::string::npos);
  EXPECT_TRUE(d.notes.empty());

  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries.push_back(
      TraceEntry{.address = 0x008012u, .mode = Cpu65816Mode::reset(), .name = "brk"});
  const CartridgeDisassembly named = disassembleCartridge(request);
  ASSERT_EQ(named.notes.size(), 1u);
  EXPECT_NE(named.notes[0].find("entry brk at $00:8012 is labelled brk_handler"), std::string::npos);
  EXPECT_EQ(named.entries.back().name, "brk_handler");
}

// The CPU takes an emulation-mode vector only with the emulation flag set, which
// fixes both widths at eight; a native vector is taken with whatever widths the
// interrupted code had. So an immediate in the emulation NMI handler reads, and
// the same instruction in the native NMI handler is reported.
TEST(RomDisasm, AnEmulationVectorIsTracedInEmulationMode) {
  std::vector<std::uint8_t> rom = loRomImage(1);
  const std::size_t site = 0x7FC0u;
  rom[site + 0x3A] = 0x10u;  // nmi (emulation) -> $8010
  rom[site + 0x3B] = 0x80u;
  rom[site + 0x2A] = 0x20u;  // nmi (native) -> $8020
  rom[site + 0x2B] = 0x80u;
  put(rom, 0x0000u, {0xDBu});                      // $8000 STP
  put(rom, 0x0010u, {0xA9u, 0x80u, 0x40u});        // $8010 LDA #$80 / RTI
  put(rom, 0x0020u, {0xA9u, 0x80u, 0x40u});        // $8020 LDA #$80 / RTI
  const CartridgeDisassembly d = disassembleWithoutSound(rom);

  ASSERT_EQ(d.entries.size(), 3u);
  EXPECT_EQ(d.entries[1].name, "nmi");
  EXPECT_EQ(d.entries[1].mode, Cpu65816Mode::reset());
  EXPECT_EQ(d.entries[2].name, "nmi_native");
  EXPECT_EQ(d.entries[2].mode, Cpu65816Mode::nativeUnknown());

  const Listing& bank0 = regionNamed(d, "bank_00.asm").listing;
  const Line* emulation = codeLineAt(bank0, 0x008010u);
  ASSERT_NE(emulation, nullptr);
  EXPECT_EQ(emulation->instruction.text, "LDA #$80");
  EXPECT_EQ(emulation->instruction.length, 2u);
  EXPECT_NE(codeLineAt(bank0, 0x008012u), nullptr) << "the handler's RTI was reached";
  EXPECT_EQ(codeLineAt(bank0, 0x008020u), nullptr) << "an immediate under an unknown width is not read";
  ASSERT_EQ(bank0.warnings.size(), 1u);
  EXPECT_NE(bank0.warnings[0].find("$00:8020"), std::string::npos);

  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("entry    $00:8010 nmi e=1 m=8 x=8\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("entry    $00:8020 nmi_native e=0 m=? x=?\n"), std::string::npos) << manifest;
}

TEST(RomDisasm, AnEntryOutsideTheImageIsANote) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries.push_back(
      TraceEntry{.address = 0x7E2000u, .mode = Cpu65816Mode::reset(), .name = "ram"});
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.notes.size(), 1u);
  EXPECT_NE(d.notes[0].find("ram at $7E:2000 is not in the image"), std::string::npos);
  EXPECT_EQ(d.entries.size(), 1u);
}

TEST(RomDisasm, ARegionSplitFromTheRequestIsTheOneWritten) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.regions = {SourceRegion{.file = "init.asm", .first = 0x008000u, .last = 0x0080FFu},
                     SourceRegion{.file = "bank_01.asm", .first = 0x018000u, .last = 0x01FFFFu}};
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.regions.size(), 2u);
  EXPECT_EQ(d.regions[0].region.file, "init.asm");
  EXPECT_NE(codeLineAt(d.regions[0].listing, 0x008000u), nullptr);
  // Bank $02 has no file and neither does $00:8100, so the jump and the call to
  // them are stops, and bank $02's bytes go unplaced.
  ASSERT_EQ(d.stops.size(), 2u);
  EXPECT_EQ(d.stops[0].address, 0x008008u);
  EXPECT_NE(d.stops[0].reason.find("lies in no region"), std::string::npos);
  EXPECT_EQ(d.stops[1].address, 0x018003u);
  EXPECT_NE(d.stops[1].reason.find("$00:8100 lies in no region"), std::string::npos);
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, rom.size() - 0x100u - 0x8000u);
}

TEST(RomDisasm, ANonContiguousRegionIsLeftOutWithANote) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.regions = {SourceRegion{.file = "low.asm", .first = 0x000000u, .last = 0x00FFFFu}};
  const CartridgeDisassembly d = disassembleCartridge(request);
  EXPECT_TRUE(d.regions.empty());
  ASSERT_FALSE(d.notes.empty());
  EXPECT_NE(d.notes[0].find("low.asm"), std::string::npos);
  EXPECT_NE(d.notes[0].find("consecutive"), std::string::npos);
}

TEST(RomDisasm, AnImageWithNoHeaderIsANote) {
  const std::vector<std::uint8_t> rom(0x100u, 0u);
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  EXPECT_TRUE(d.regions.empty());
  ASSERT_EQ(d.notes.size(), 1u);
  EXPECT_NE(d.notes[0].find("header"), std::string::npos);
}

// ---- the sound program ------------------------------------------------------

TEST(RomDisasm, TheBootUploadIsCapturedFromTheMachine) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  std::string reason;
  const std::optional<UploadCapture> capture = captureUpload(rom, 2u * 21'477'272u, reason);
  ASSERT_TRUE(capture.has_value()) << reason;
  EXPECT_EQ(capture->entry, 0x0200u);
  // The program and the table land end to end, and are told apart by where the
  // image holds them.
  ASSERT_EQ(capture->blocks.size(), 2u);
  EXPECT_EQ(capture->blocks[0].apuAddress, 0x0200u);
  EXPECT_EQ(capture->blocks[0].bytes, kUploadedProgram);
  ASSERT_TRUE(capture->blocks[0].romOffset.has_value());
  EXPECT_EQ(*capture->blocks[0].romOffset, 0xA0u);
  EXPECT_EQ(capture->blocks[1].apuAddress, 0x0218u);
  EXPECT_EQ(capture->blocks[1].bytes, kUploadedTable);
  ASSERT_TRUE(capture->blocks[1].romOffset.has_value());
  EXPECT_EQ(*capture->blocks[1].romOffset, 0x100u);
}

TEST(RomDisasm, ABlockTheImageHoldsTwiceIsNotPlaced) {
  std::vector<std::uint8_t> rom = uploadingImage();
  std::copy(kUploadedProgram.begin(), kUploadedProgram.end(), rom.begin() + 0x1000);
  std::string reason;
  const std::optional<UploadCapture> capture = captureUpload(rom, 2u * 21'477'272u, reason);
  ASSERT_TRUE(capture.has_value()) << reason;
  ASSERT_EQ(capture->blocks.size(), 2u);
  EXPECT_EQ(capture->blocks[0].bytes, kUploadedProgram);
  EXPECT_FALSE(capture->blocks[0].romOffset.has_value());
  EXPECT_EQ(capture->blocks[1].bytes, kUploadedTable);  // the table after it is still placed
  ASSERT_TRUE(capture->blocks[1].romOffset.has_value());
  EXPECT_EQ(*capture->blocks[1].romOffset, 0x100u);
  // The bank keeps both copies, and the tree is still complete.
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d).find("$E8,$5A,$C5"), std::string::npos);
  EXPECT_NE(renderManifest(d).find("block    apu/driver.asm $0200 24 unplaced\n"), std::string::npos);
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, rom);
}


TEST(RomDisasm, ACartridgeThatNeverUploadsIsReported) {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {0xDBu});  // STP
  std::string reason;
  const std::optional<UploadCapture> capture = captureUpload(rom, 200'000u, reason);
  EXPECT_FALSE(capture.has_value());
  EXPECT_NE(reason.find("did not leave the upload stub"), std::string::npos);
}

TEST(RomDisasm, TheSoundProgramIsTracedFromItsEntry) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  EXPECT_EQ(d.sound->file, "apu/driver.asm");
  const Listing& listing = d.sound->listing;
  EXPECT_EQ(listing.addressBits, 16u);
  // Twenty instructions, then the table the trace never reached, as data.
  ASSERT_EQ(listing.lines.size(), 21u);
  EXPECT_EQ(listing.lines[0].instruction.text, "MOV A,#$5A");
  EXPECT_EQ(listing.lines[1].instruction.text, "MOV !$0250,A");
  EXPECT_EQ(listing.lines[2].instruction.text, "MOV A,#$00");
  EXPECT_EQ(listing.lines[3].instruction.text, "NOP");
  EXPECT_EQ(listing.lines[19].instruction.text, "STOP");
  EXPECT_FALSE(listing.lines[20].isCode);
  EXPECT_EQ(listing.lines[20].address, 0x0218u);
  EXPECT_EQ(listing.lines[20].data, kUploadedTable);
  EXPECT_EQ(listing.labels.at(0x0200u), "entry");
}

TEST(RomDisasm, TheBankLeavesTheUploadedBytesToTheSoundProgram) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  const std::string bank0 = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank0.find("        ORG $00:8000\n"), std::string::npos);
  EXPECT_NE(bank0.find("; ---- $00:80A0-$00:80B7: the sound program, see apu/driver.asm\n"),
            std::string::npos);
  EXPECT_NE(bank0.find("        ORG $00:80B8\n"), std::string::npos);  // the piece after it
  EXPECT_NE(bank0.find("; ---- $00:8100-$00:8113: the sound program, see apu/driver.asm\n"),
            std::string::npos);
  EXPECT_NE(bank0.find("        ORG $00:8114\n"), std::string::npos);
  EXPECT_EQ(bank0.find("$E8,$5A,$C5"), std::string::npos);  // the program's bytes are not here
  EXPECT_EQ(bank0.find("$9C,$3D,$71"), std::string::npos);  // nor the table's
  const std::string sound = renderSoundFile(d);
  EXPECT_NE(sound.find("        ORG $0200\n"), std::string::npos);
  EXPECT_NE(sound.find("; $0200: 24 bytes, read from image offset $0000A0\n"), std::string::npos);
  EXPECT_NE(sound.find("; $0218: 20 bytes, read from image offset $000100\n"), std::string::npos);
  EXPECT_NE(sound.find("MOV !$0250,A"), std::string::npos);
  EXPECT_NE(sound.find("DB $9C,$3D"), std::string::npos);
}

TEST(RomDisasm, TheSoundProgramIsLiftedIntoTheProgram) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  // One node per code line of the sound listing, in the audio unit's order.
  std::size_t codeLines = 0;
  for (const Line& line : d.sound->listing.lines) codeLines += line.isCode ? 1u : 0u;
  ASSERT_EQ(d.program.spc700.size(), codeLines);
  EXPECT_EQ(codeLines, 20u);
  EXPECT_EQ(d.program.spc700.front().instruction.address, 0x0200u);
  EXPECT_EQ(d.program.spc700.front().instruction.mnemonic, "MOV");
  EXPECT_EQ(d.program.spc700.front().instruction.form, "A,#imm");
  EXPECT_EQ(d.program.spc700[1].instruction.form, "abs,A");
  EXPECT_EQ(d.program.spc700[1].instruction.operand, 0x0250u);
  EXPECT_EQ(d.program.spc700.back().instruction.mnemonic, "STOP");
  EXPECT_NE(d.program.findSpc700(0x0217u), nullptr);
  EXPECT_EQ(d.program.findSpc700(0x0218u), nullptr);  // the table is data
  // The main CPU's program is untouched by the sound program's presence.
  EXPECT_FALSE(d.program.nodes.empty());
  EXPECT_TRUE(disassembleWithoutSound(rom).program.spc700.empty());
}

TEST(RomDisasm, TheSoundProgramsFileReadsBackAsTheSoundProgram) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  const std::string text = renderSoundProgramFile(d);
  EXPECT_TRUE(text.starts_with("snagir 1 apu;\nimage 32768 LoROM;\n\nregion apu/driver.asm $0200-$022B {\n"
                               "  label $0200 entry;\n  $0200 MOV A,#imm operand $5A length 2 flow continue base 2 {\n"))
      << text;
  EXPECT_NE(text.find("  data $0218 9C3D71E258A706B4C91F638E2BF54AD01786EB39;\n}\n"), std::string::npos) << text;
  EXPECT_EQ(text.find("nmi"), std::string::npos);  // the sound CPU takes no interrupt
  std::string error;
  const std::optional<ir::Parsed> parsed = ir::parseProgram(text, error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_EQ(parsed->file.processor, ir::Processor::Spc700);
  ASSERT_EQ(parsed->file.regions.size(), 1u);
  EXPECT_EQ(parsed->file.regions[0].file, "apu/driver.asm");
  EXPECT_EQ(parsed->file.regions[0].first, 0x0200u);
  EXPECT_EQ(parsed->file.regions[0].last, 0x022Bu);
  ir::Program expected;
  expected.spc700 = d.program.spc700;
  EXPECT_TRUE(ir::equivalent(parsed->program, expected));
  EXPECT_TRUE(parsed->program.nodes.empty());
  EXPECT_EQ(ir::renderProgram(parsed->program, parsed->file), text);
  // What the sound trace could not settle heads the file's first region, and
  // the sound file rendered from it.
  CartridgeDisassembly warned = d;
  warned.sound->listing.warnings = {"$0210 overlaps an instruction already decoded"};
  EXPECT_NE(renderSoundProgramFile(warned).find("region apu/driver.asm $0200-$022B {\n"
                                                "  warning \"$0210 overlaps an instruction already decoded\";\n"
                                                "  label $0200 entry;\n"),
            std::string::npos);
  EXPECT_TRUE(renderSoundFile(warned).find("; warning: $0210 overlaps an instruction already decoded\n\n"
                                           "        ORG $0200\n") != std::string::npos);
  // Without a sound program there is no file to write.
  EXPECT_THROW(static_cast<void>(renderSoundProgramFile(disassembleWithoutSound(rom))), std::logic_error);
  EXPECT_THROW(static_cast<void>(renderSoundFile(disassembleWithoutSound(rom))), std::logic_error);
}

TEST(RomDisasm, TheSoundFileIsTheListingsOwnRenderUnderTheUploadHeader) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  // The two blocks land end to end, so the file is one piece: the header that
  // says what was sent, then the listing exactly as the framework renders it.
  EXPECT_EQ(renderSoundFile(d),
            "; The sound program the cartridge uploads at boot, traced from $0200.\n"
            "; $0200: 24 bytes, read from image offset $0000A0\n"
            "; $0218: 20 bytes, read from image offset $000100\n\n" +
                render(d.sound->listing));
}

TEST(RomDisasm, EveryImageByteIsPlacedOnce) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, rom);
}

TEST(RomDisasm, ABankNothingReachesIsWrittenAsData) {
  std::vector<std::uint8_t> rom = loRomImage(2);
  put(rom, 0x0000u, {0xDBu});         // STP: nothing reaches bank $01
  put(rom, 0x8000u, {0xA9u, 0x12u});  // bytes that would read as code if traced
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_EQ(d.regions.size(), 2u);
  const Listing& bank1 = regionNamed(d, "bank_01.asm").listing;
  ASSERT_EQ(bank1.lines.size(), 1u);
  EXPECT_FALSE(bank1.lines[0].isCode);
  EXPECT_EQ(bank1.lines[0].address, 0x018000u);
  EXPECT_EQ(bank1.lines[0].data.size(), 0x8000u);
  EXPECT_EQ(bank1.addressBits, 24u);
  const std::string text = renderRegion(regionNamed(d, "bank_01.asm"), d);
  EXPECT_NE(text.find("        ORG $01:8000\n"), std::string::npos);
  EXPECT_NE(text.find("DB $A9,$12"), std::string::npos);
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.image, rom);
}

TEST(RomDisasm, WithoutTheSoundProgramTheBankKeepsEveryByte) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  EXPECT_FALSE(d.sound.has_value());
  const std::string bank0 = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank0.find("$E8,$5A,$C5"), std::string::npos);
  EXPECT_NE(bank0.find("$9C,$3D,$71"), std::string::npos);
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.image, rom);
}

// ---- the manifest -----------------------------------------------------------

TEST(RomDisasm, TheManifestReadsBackItsEntriesAndFiles) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries.push_back(TraceEntry{.address = 0x028100u,
                                       .mode = Cpu65816Mode::native(true, false),
                                       .name = "table_target"});
  const CartridgeDisassembly d = disassembleCartridge(request);
  const std::string text = renderManifest(d);
  EXPECT_NE(text.find("map      LoROM\n"), std::string::npos);
  EXPECT_NE(text.find("save     0\n"), std::string::npos);
  EXPECT_NE(text.find("chip     none\n"), std::string::npos);
  EXPECT_NE(text.find("image    98304\n"), std::string::npos);
  EXPECT_NE(text.find("file     bank_01.asm 65816 $01:8000 $01:FFFF\n"), std::string::npos);
  EXPECT_NE(text.find("entry    $00:8000 reset e=1 m=8 x=8\n"), std::string::npos);
  EXPECT_NE(text.find("entry    $02:8100 table_target e=0 m=8 x=16\n"), std::string::npos);
  EXPECT_NE(text.find("stop     $02:8008 `JMP (!$8100,X)`"), std::string::npos);

  std::string error;
  const std::optional<ManifestInput> input = parseManifest(text, error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_EQ(input->regions.size(), 3u);
  EXPECT_EQ(input->regions[2].file, "bank_02.asm");
  EXPECT_EQ(input->regions[2].first, 0x028000u);
  EXPECT_EQ(input->regions[2].last, 0x02FFFFu);
  ASSERT_EQ(input->entries.size(), 2u);
  EXPECT_EQ(input->entries[0].name, "reset");
  EXPECT_EQ(input->entries[0].mode, Cpu65816Mode::reset());
  EXPECT_EQ(input->entries[1].address, 0x028100u);
  EXPECT_EQ(input->entries[1].mode, Cpu65816Mode::native(true, false));
}

TEST(RomDisasm, AnInterruptEntryReadsBackWithUnknownWidths) {
  std::string error;
  const std::optional<ManifestInput> input =
      parseManifest("entry $00:816A nmi e=0 m=? x=?\n", error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_EQ(input->entries.size(), 1u);
  EXPECT_EQ(input->entries[0].mode, Cpu65816Mode::nativeUnknown());
}

TEST(RomDisasm, ReadingTheManifestBackDoesNotDoubleTheVectors) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly first = disassembleWithoutSound(rom);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(first), error);
  ASSERT_TRUE(input.has_value()) << error;
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.entries = input->entries;
  request.regions = input->regions;
  const CartridgeDisassembly second = disassembleCartridge(request);
  EXPECT_EQ(second.entries.size(), first.entries.size());
  EXPECT_EQ(renderManifest(second), renderManifest(first));
}

namespace {

// A disassembly over what `first` wrote, nothing added: its manifest parsed and
// handed back whole, as `treeRequest` hands back a tree's.
CartridgeDisassembly againFromTheManifest(std::span<const std::uint8_t> rom, const CartridgeDisassembly& first) {
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(first), error);
  EXPECT_TRUE(input.has_value()) << error;
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  if (input) {
    request.entries = input->entries;
    request.regions = input->regions;
    request.reached = input->reached;
    request.ran = input->ran;
    request.derived = input->derived;
    request.assets = input->assets;
  }
  return disassembleCartridge(request);
}

}  // namespace

// A second disassembly over a tree, with nothing new to add, writes the same
// tree: the manifest, and every line and label of every region. `$02:8008`
// reads under the width the derivation of `$02:8004` brings in both passes,
// though the first pass finds that derivation a round after the trace carried
// bank $02 its other entry.
TEST(RomDisasm, ASecondPassOverATreeWritesTheSameTree) {
  const std::vector<std::uint8_t> rom = secondPassImage();
  const CartridgeDisassembly first = disassembleWithoutSound(rom);
  const CartridgeDisassembly second = againFromTheManifest(rom, first);
  const std::string text = renderManifest(first);
  EXPECT_EQ(renderManifest(second), text);
  ASSERT_EQ(second.regions.size(), first.regions.size());
  for (std::size_t i = 0; i < first.regions.size(); ++i) {
    EXPECT_EQ(render(second.regions[i].listing), render(first.regions[i].listing)) << first.regions[i].region.file;
  }
  std::set<std::string> lines;
  std::size_t at = 0;
  while (at < text.size()) {
    const std::size_t end = text.find('\n', at);
    const std::string line = text.substr(at, end - at);
    at = end == std::string::npos ? text.size() : end + 1;
    if (line.empty() || line[0] == '#') continue;
    EXPECT_TRUE(lines.insert(line).second) << "a line twice: " << line;
  }
  for (const CartridgeDisassembly* d : {&first, &second}) {
    const Listing& bank2 = regionNamed(*d, "bank_02.asm").listing;
    const Line* ldx = codeLineAt(bank2, 0x028008u);
    ASSERT_NE(ldx, nullptr);
    EXPECT_EQ(ldx->instruction.text, "LDX #$EA12");
    EXPECT_NE(std::find(bank2.warnings.begin(), bank2.warnings.end(),
                        "$02:8008 is reached with e=0 m=8 x=16 and with e=0 m=8 x=8"),
              bank2.warnings.end());
  }
}

// What the bytes derive stands before what the trace carried in from another
// bank, whichever was found first: one pass over `second_pass` reads `$02:8008`
// under the derived entry's width.
TEST(RomDisasm, TheDerivationsStandBeforeTheTracesOwnEntries) {
  const std::vector<std::uint8_t> rom = secondPassImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  ASSERT_NE(std::find_if(d.derived.begin(), d.derived.end(),
                         [](const DerivedTarget& t) { return t.target == 0x028004u; }),
            d.derived.end());
  const Line* ldx = codeLineAt(regionNamed(d, "bank_02.asm").listing, 0x028008u);
  ASSERT_NE(ldx, nullptr);
  EXPECT_EQ(ldx->instruction.text, "LDX #$EA12");
  EXPECT_EQ(ldx->instruction.length, 3u);
  EXPECT_EQ(modeOf(ldx->context), Cpu65816Mode::native(true, false));
}

namespace {

// One bank whose jump through the table at `$00:8100` derives `$00:8030` with
// the index registers sixteen bits; the bytes there read `LDX #$EA12` under
// that width and `LDX #$12` then `NOP` under eight, both ending in `STP`.
std::vector<std::uint8_t> twoWidthTargetImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {0x18u,                 // $00:8000 CLC
                     0xFBu,                 //          XCE
                     0xC2u, 0x30u,          //          REP #$30
                     0xE2u, 0x20u,          //          SEP #$20      (m=8, x=16)
                     0xA2u, 0x00u, 0x00u,   // $00:8006 LDX #$0000
                     0x7Cu, 0x00u, 0x81u}); // $00:8009 JMP (!$8100,X)
  put(rom, 0x0100u, {0x30u, 0x80u});        // $00:8100 the table: $00:8030
  put(rom, 0x0030u, {0xA2u, 0x12u, 0xEAu,   // $00:8030 LDX #$EA12, or LDX #$12 and NOP
                     0xDBu});               // $00:8033 STP
  return rom;
}

// The text the trace reads at `$00:8030` with `request` over the image.
std::string readingAt8030(CartridgeRequest request) {
  const std::vector<std::uint8_t> rom = twoWidthTargetImage();
  request.rom = rom;
  request.captureSound = false;
  const CartridgeDisassembly d = disassembleCartridge(request);
  const Line* line = codeLineAt(regionNamed(d, "bank_00.asm").listing, 0x008030u);
  return line != nullptr ? line->instruction.text : std::string("no line");
}

}  // namespace

// The entries stand in the order of their evidence: a person's before what a
// run reached, what a run reached before where it landed, and both before what
// the bytes derive. Each pair reaches `$00:8030` under two widths, and the
// reading that stands is the earlier class's.
TEST(RomDisasm, TheEntriesStandInTheOrderOfTheirEvidence) {
  const Cpu65816Mode narrow = Cpu65816Mode::native(true, true);  // m=8 x=8
  const Cpu65816Mode wide = Cpu65816Mode::native(true, false);   // m=8 x=16, the derived width
  const ReachedTarget reachedNarrow{.target = 0x008030u, .mode = narrow, .site = 0x008009u, .call = false, .name = {}};
  const Landing ranNarrow{.target = 0x008030u, .mode = narrow, .site = 0x008009u, .name = {}};
  const Landing ranWide{.target = 0x008030u, .mode = wide, .site = 0x008009u, .name = {}};

  EXPECT_EQ(readingAt8030({}), "LDX #$EA12") << "the derivation alone";
  CartridgeRequest reached;
  reached.reached = {reachedNarrow};
  EXPECT_EQ(readingAt8030(reached), "LDX #$12") << "a sighting before a derivation";
  CartridgeRequest ran;
  ran.ran = {ranNarrow};
  EXPECT_EQ(readingAt8030(ran), "LDX #$12") << "a landing before a derivation";
  CartridgeRequest both;
  both.reached = {reachedNarrow};
  both.ran = {ranWide};
  EXPECT_EQ(readingAt8030(both), "LDX #$12") << "a sighting before a landing";
  CartridgeRequest person;
  person.entries = {TraceEntry{.address = 0x008030u, .mode = wide, .name = "wide_entry"}};
  person.reached = {reachedNarrow};
  EXPECT_EQ(readingAt8030(person), "LDX #$EA12") << "a person's entry before a sighting";
}

// Two derived lines that differ only in their mode are written in the mode's
// order, whatever order the manifest gave them in.
TEST(RomDisasm, TwoDerivationsThatDifferOnlyInTheirModeStandInModeOrder) {
  const std::vector<std::uint8_t> rom = twoWidthTargetImage();
  DerivedTarget a{.target = 0x008030u,
                  .mode = Cpu65816Mode::native(true, true),
                  .site = 0x008009u,
                  .pointer = 0x008100u,
                  .call = false,
                  .name = {}};
  DerivedTarget b = a;
  b.mode = Cpu65816Mode::native(true, false);
  if (contextOf(a.mode).bits < contextOf(b.mode).bits) std::swap(a, b);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.derived = {a, b};  // the higher mode first
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.derived.size(), 2u) << renderManifest(d);
  EXPECT_LT(contextOf(d.derived[0].mode).bits, contextOf(d.derived[1].mode).bits);
  EXPECT_EQ(contextOf(d.derived[0].mode).bits, contextOf(b.mode).bits);
}

// An entry the trace carried into another bank from a reading a later
// derivation replaces is not kept: when the derivations grow, what the trace
// carried in is found again from what stands. Here bank $02 first reads
// `$02:8020` under eight-bit index registers, where `JML $03:80DB` follows;
// the derivation of `$02:8010` reaches it first under sixteen, where the same
// bytes end in `STP`, and bank $03 is left as data — as a pass that read the
// derivation back from the start writes it.
TEST(RomDisasm, AnEntryOnlyAReplacedReadingCarriedInIsNotKept) {
  std::vector<std::uint8_t> rom = loRomImage(4);
  put(rom, 0x0000u, {0x18u,                          // $00:8000 CLC
                     0xFBu,                          //          XCE
                     0xC2u, 0x30u,                   //          REP #$30
                     0xE2u, 0x30u,                   //          SEP #$30      (m=8, x=8)
                     0x5Cu, 0x00u, 0x80u, 0x02u});   //          JML $02:8000
  put(rom, 0x10000u, {0xA2u, 0x00u,                  // $02:8000 LDX #$00
                      0xF0u, 0x1Cu,                  // $02:8002 BEQ $02:8020
                      0x7Cu, 0x00u, 0x81u});         // $02:8004 JMP (!$8100,X)
  put(rom, 0x10010u, {0xC2u, 0x10u,                  // $02:8010 REP #$10      (x=16)
                      0x80u, 0x0Cu});                // $02:8012 BRA $02:8020
  put(rom, 0x10020u, {0xA2u, 0x12u, 0x5Cu, 0xDBu, 0x80u, 0x03u});  // $02:8020 LDX #$12, JML $03:80DB; or LDX #$5C12, STP
  put(rom, 0x10100u, {0x10u, 0x80u});                // $02:8100 the table: $02:8010
  put(rom, 0x180DBu, {0xDBu});                       // $03:80DB STP
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Line* ldx = codeLineAt(regionNamed(d, "bank_02.asm").listing, 0x028020u);
  ASSERT_NE(ldx, nullptr);
  EXPECT_EQ(ldx->instruction.text, "LDX #$5C12");
  EXPECT_EQ(codeLineAt(regionNamed(d, "bank_03.asm").listing, 0x0380DBu), nullptr) << renderManifest(d);
  const CartridgeDisassembly second = againFromTheManifest(rom, d);
  EXPECT_EQ(renderManifest(second), renderManifest(d));
  EXPECT_EQ(render(regionNamed(second, "bank_03.asm").listing), render(regionNamed(d, "bank_03.asm").listing));
}

// An address anything calls is `sub_`, whichever evidence reached it first:
// here a run's sightings of jumps to `$00:8100`, `$00:8200` and `$01:8000`,
// read before the trace decodes the `JSL $01:8000` and the `JSR !$8200` in bank
// $00 and the `JSL $00:8100` in bank $01. Bank $00 is not traced again for the
// last, which brings no new entry; its labels are named once the last trace is
// done.
TEST(RomDisasm, ANameIsSubWhenAnythingCallsTheAddress) {
  std::vector<std::uint8_t> rom = loRomImage(2);
  put(rom, 0x0000u, {0x18u,                          // $00:8000 CLC
                     0xFBu,                          //          XCE
                     0xC2u, 0x30u,                   //          REP #$30
                     0x22u, 0x00u, 0x80u, 0x01u,     // $00:8004 JSL $01:8000
                     0x20u, 0x00u, 0x82u,            // $00:8008 JSR !$8200
                     0x7Cu, 0x00u, 0x90u});          // $00:800B JMP (!$9000,X)
  put(rom, 0x0100u, {0x6Bu});                        // $00:8100 RTL
  put(rom, 0x0200u, {0x60u});                        // $00:8200 RTS
  put(rom, 0x8000u, {0x22u, 0x00u, 0x81u, 0x00u,     // $01:8000 JSL $00:8100
                     0x6Bu});                        //          RTL
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  for (const Address target : {0x008100u, 0x008200u, 0x018000u}) {
    request.reached.push_back(ReachedTarget{.target = target,
                                            .mode = Cpu65816Mode::native(false, false),
                                            .site = 0x00800Bu,
                                            .call = false,
                                            .name = {}});
  }
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.reached.size(), 3u);
  EXPECT_EQ(d.reached[0].name, "sub_008100");
  EXPECT_EQ(d.reached[1].name, "sub_008200");
  EXPECT_EQ(d.reached[2].name, "sub_018000");
  const Listing& bank0 = regionNamed(d, "bank_00.asm").listing;
  ASSERT_TRUE(bank0.labels.count(0x008100u));
  EXPECT_EQ(bank0.labels.at(0x008100u), "sub_008100");
  ASSERT_TRUE(bank0.labels.count(0x008200u));
  EXPECT_EQ(bank0.labels.at(0x008200u), "sub_008200");
  const Listing& bank1 = regionNamed(d, "bank_01.asm").listing;
  ASSERT_TRUE(bank1.labels.count(0x018000u));
  EXPECT_EQ(bank1.labels.at(0x018000u), "sub_018000");
}

// A destination the tree cannot trace is said once, after every turn of the
// trace and the analysis, in the order of the derived lines: by site. The
// jump at `$40:8806` is derived from first and the one at `$40:8406`, which
// only its target reaches, a turn later; the lower site's note stands first.
TEST(RomDisasm, ADerivedRefusalIsNotedInTheDerivedLinesOrder) {
  std::vector<std::uint8_t> rom = loRomImage(128);
  put(rom, 0x0000u, {0x5Cu, 0x00u, 0x80u, 0x40u});  // JML $40:8000
  put(rom, 0x200000u, {0x4Cu, 0x00u, 0x88u});       // $40:8000: JMP $8800
  put(rom, 0x200800u, {0xA5u, 0x10u,                // $40:8800: LDA $10
                       0x29u, 0x01u,                //           AND #$01
                       0x0Au,                       //           ASL
                       0xAAu,                       //           TAX
                       0x7Cu, 0x00u, 0x81u});       //           JMP (!$8100,X)
  put(rom, 0x200100u, {0x00u, 0x84u,                // the table: $8400
                       0x34u, 0x12u});              //            $1234, in the repeated half
  put(rom, 0x200400u, {0xA5u, 0x11u,                // $40:8400: LDA $11
                       0x29u, 0x01u,                //           AND #$01
                       0x0Au,                       //           ASL
                       0xAAu,                       //           TAX
                       0x7Cu, 0x00u, 0x82u});       //           JMP (!$8200,X)
  put(rom, 0x200200u, {0x00u, 0x90u,                // the table: $9000
                       0x78u, 0x56u});              //            $5678, in the repeated half
  put(rom, 0x201000u, {0xDBu});                     // $40:9000: STP
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const auto noteAt = [&](const std::string& text) {
    return std::find_if(d.notes.begin(), d.notes.end(),
                        [&](const std::string& note) { return note.find(text) != std::string::npos; });
  };
  const auto lower = noteAt("derived $40:5678 from $40:8406 is a LoROM bank's lower half; not traced");
  const auto higher = noteAt("derived $40:1234 from $40:8806 is a LoROM bank's lower half; not traced");
  ASSERT_NE(lower, d.notes.end()) << renderManifest(d);
  ASSERT_NE(higher, d.notes.end()) << renderManifest(d);
  EXPECT_LT(lower, higher);
}

// A refusal only an earlier turn derived is not said. Bank $02's first turn
// reads `$02:8008` under the eight-bit index registers the call from bank $00
// carries in, `LDX #$12`, and the jump at `$02:800B` reads its pointer at
// `$02:8112`, which leads to `$02:0000`, outside the image. The same turn derives
// `$02:8008` under sixteen from the jump at `$02:8005`; from then on it reads
// `LDX #$EA12`, whose pointer lies outside the image and derives nothing. The
// note is said by neither pass.
TEST(RomDisasm, ARefusalOnlyAnEarlierTurnDerivedIsNotSaid) {
  std::vector<std::uint8_t> rom = loRomImage(3);
  put(rom, 0x0000u, {0x18u,                          // $00:8000 CLC
                     0xFBu,                          //          XCE
                     0xE2u, 0x30u,                   //          SEP #$30      (m=8, x=8)
                     0x22u, 0x08u, 0x80u, 0x02u,     // $00:8004 JSL $02:8008
                     0x5Cu, 0x00u, 0x80u, 0x02u});   // $00:8008 JML $02:8000
  put(rom, 0x10000u, {0xC2u, 0x10u,                  // $02:8000 REP #$10      (x=16)
                      0xA2u, 0x00u, 0x00u,           // $02:8002 LDX #$0000
                      0x7Cu, 0x00u, 0x81u,           // $02:8005 JMP (!$8100,X)
                      0xA2u, 0x12u, 0xEAu,           // $02:8008 LDX #$EA12, or LDX #$12 and NOP
                      0x7Cu, 0x00u, 0x81u});         // $02:800B JMP (!$8100,X)
  put(rom, 0x10100u, {0x08u, 0x80u});                // $02:8100 the table: $02:8008
  put(rom, 0x10112u, {0x00u, 0x00u});                // $02:8112 $02:0000
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const Line* ldx = codeLineAt(regionNamed(d, "bank_02.asm").listing, 0x028008u);
  ASSERT_NE(ldx, nullptr);
  EXPECT_EQ(ldx->instruction.text, "LDX #$EA12");
  const auto refused = [](const CartridgeDisassembly& t) {
    return std::count_if(t.notes.begin(), t.notes.end(), [](const std::string& note) {
      return note.rfind("derived $02:0000 from $02:800B", 0) == 0;
    });
  };
  EXPECT_EQ(refused(d), 0) << renderManifest(d);
  const CartridgeDisassembly second = againFromTheManifest(rom, d);
  EXPECT_EQ(refused(second), 0);
  EXPECT_EQ(renderManifest(second), renderManifest(d));
}

TEST(RomDisasm, TheManifestNamesTheImageItWasWrittenFor) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(d), error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_TRUE(input->imageBytes.has_value());
  EXPECT_EQ(*input->imageBytes, rom.size());
  ASSERT_TRUE(input->checksum.has_value());
  EXPECT_EQ(*input->checksum, 0xEDCBu);
  EXPECT_EQ(manifestMismatch(*input, rom), "");

  const std::vector<std::uint8_t> other = uploadingImage();
  EXPECT_NE(manifestMismatch(*input, other).find("98304 bytes"), std::string::npos);
  std::vector<std::uint8_t> changed = rom;
  changed[0x7FDEu] = 0xCCu;  // the checksum's low byte
  EXPECT_NE(manifestMismatch(*input, changed).find("checksum $EDCB"), std::string::npos);
  EXPECT_NE(manifestMismatch(*input, changed).find("$EDCC"), std::string::npos);
}

// ---- what a run landed on, and what it saw ---------------------------------------

namespace {

constexpr std::uint64_t kRunFrame = 357'954u;  // one NTSC frame of the master clock, roughly

CartridgeDisassembly disassembleRamCode(bool run, std::vector<TraceEntry> entries = {}) {
  static const std::vector<std::uint8_t> rom = ramCodeImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = run;
  request.runMasterCycles = kRunFrame;
  request.entries = std::move(entries);
  return disassembleCartridge(request);
}

}  // namespace

TEST(RomLanding, TheManifestCarriesTheLandingsAndTheValuesSeenAndReadsTheLandingsBack) {
  const CartridgeDisassembly d = disassembleRamCode(true);
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("ran      $00:803A loc_00803A e=1 m=8 x=8 from $00:8039\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("ran      $00:804D loc_00804D e=0 m=16 x=16 from $00:804C\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("ran      $00:802C loc_00802C e=1 m=8 x=8 from $7E:2001\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("seen     $00:802C D=$4300|$4310 DBR=$00\n"), std::string::npos) << manifest;
  EXPECT_NE(manifest.find("seen     $00:803F D=$4320 DBR=$00\n"), std::string::npos) << manifest;

  std::string error;
  const std::optional<ManifestInput> input = parseManifest(manifest, error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_EQ(input->ran.size(), 3u);
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_TRUE(sameLanding(input->ran[i], d.ran[i])) << i;
    EXPECT_EQ(input->ran[i].name, d.ran[i].name);
  }
  EXPECT_TRUE(parseManifest("seen $00:802C D=$4300|$4310 DBR=$00\n", error).has_value())
      << "a seen line is read past, never read back";
  EXPECT_FALSE(parseManifest("ran $00:802C loc_00802C e=1 m=8 x=8 at $7E:2001\n", error).has_value());
  EXPECT_NE(error.find("`from`"), std::string::npos);
  EXPECT_FALSE(parseManifest("ran $00:802C loc_00802C e=1 m=8 from $7E:2001\n", error).has_value());
  EXPECT_FALSE(parseManifest("ran $802C loc_00802C e=1 m=8 x=8 from $7E:2001\n", error).has_value());
}

TEST(RomLanding, TheTraceStartsFromWhereTheRunLanded) {
  const CartridgeDisassembly without = disassembleRamCode(false);
  const Listing& before = regionNamed(without, "bank_00.asm").listing;
  EXPECT_EQ(codeLineAt(before, 0x00802Cu), nullptr) << "after an RTL the bytes name no path";
  EXPECT_EQ(codeLineAt(before, 0x00803Au), nullptr);
  EXPECT_EQ(codeLineAt(before, 0x00804Du), nullptr);

  const CartridgeDisassembly with = disassembleRamCode(true);
  const Listing& after = regionNamed(with, "bank_00.asm").listing;
  ASSERT_NE(codeLineAt(after, 0x00802Cu), nullptr);
  ASSERT_NE(codeLineAt(after, 0x00803Au), nullptr);
  ASSERT_NE(codeLineAt(after, 0x00804Du), nullptr);
  EXPECT_EQ(after.labels.at(0x00802Cu), "loc_00802C");
  EXPECT_EQ(after.labels.at(0x00803Au), "loc_00803A");
  EXPECT_EQ(after.labels.at(0x00804Du), "loc_00804D");
  EXPECT_EQ(codeLineAt(after, 0x00804Du)->instruction.text, "STP");
}

TEST(RomLanding, AnEarlierRunsLandingsAreTracedFromWithoutRunning) {
  const CartridgeDisassembly ran = disassembleRamCode(true);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(ran), error);
  ASSERT_TRUE(input.has_value()) << error;
  static const std::vector<std::uint8_t> rom = ramCodeImage();
  CartridgeRequest again;
  again.rom = rom;
  again.captureSound = false;
  again.observeRun = false;
  again.ran = input->ran;
  const CartridgeDisassembly replayed = disassembleCartridge(again);
  ASSERT_EQ(replayed.ran.size(), 3u);
  EXPECT_NE(codeLineAt(regionNamed(replayed, "bank_00.asm").listing, 0x00802Cu), nullptr);
  EXPECT_TRUE(replayed.seen.empty());
  // The same landings, once: the run's again and the manifest's are one set.
  CartridgeRequest merged = again;
  merged.observeRun = true;
  merged.runMasterCycles = kRunFrame;
  EXPECT_EQ(disassembleCartridge(merged).ran.size(), 3u);
}

TEST(RomLanding, APersonsEntryNamesTheLanding) {
  const CartridgeDisassembly d = disassembleRamCode(
      true, {TraceEntry{.address = 0x00802Cu, .mode = Cpu65816Mode::reset(), .name = "after_the_routine"}});
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("ran      $00:802C after_the_routine e=1 m=8 x=8 from $7E:2001\n"),
            std::string::npos)
      << manifest;
  EXPECT_EQ(manifest.find("loc_00802C"), std::string::npos);
}

namespace {

// The rendered line whose instruction text begins with `head`.
std::string lineOf(const std::string& file, const std::string& head) {
  const std::size_t at = file.find("        " + head);
  if (at == std::string::npos) return {};
  return file.substr(at, file.find('\n', at) - at);
}

}  // namespace

TEST(RomLanding, ADirectPageOperandUnderTheOneDirectRegisterTheRunSawNamesItsRegister) {
  const CartridgeDisassembly with = disassembleRamCode(true);
  const std::string file = renderRegion(regionNamed(with, "bank_00.asm"), with);
  const std::string one = lineOf(file, "STA $01 ");
  EXPECT_NE(one.find("BBAD2 (run)"), std::string::npos) << one;
  // Two direct registers seen: the run names nothing, since either could be it.
  const std::string two = lineOf(file, "STA $00 ");
  EXPECT_FALSE(two.empty()) << file;
  EXPECT_EQ(two.find("(run)"), std::string::npos) << two;
  EXPECT_EQ(two.find("DMAP"), std::string::npos) << two;
  // An indexed form: the run does not know X here, and names nothing.
  const std::string indexed = lineOf(file, "STA $03,X");
  EXPECT_FALSE(indexed.empty()) << file;
  EXPECT_EQ(indexed.find("(run)"), std::string::npos) << indexed;
  // The paths prove the direct register at $801D: the proven name, and not the run's.
  const std::string proven = lineOf(file, "STA $04 ");
  EXPECT_NE(proven.find("A1B0"), std::string::npos) << proven;
  EXPECT_EQ(proven.find("(run)"), std::string::npos) << proven;

  const CartridgeDisassembly without = disassembleRamCode(false);
  EXPECT_EQ(renderRegion(regionNamed(without, "bank_00.asm"), without).find("(run)"), std::string::npos);
}

TEST(RomDisasm, AManifestLineThatDoesNotParseNamesItsLine) {
  std::string error;
  EXPECT_FALSE(parseManifest("; fine\nimage 10\nentry $8000 reset e=1 m=8 x=8\n", error).has_value());
  EXPECT_NE(error.find("line 3:"), std::string::npos);
  EXPECT_NE(error.find("$BB:XXXX"), std::string::npos);
  EXPECT_FALSE(parseManifest("file a.asm 65816 $00:8000 $01:8000\n", error).has_value());
  EXPECT_NE(error.find("one bank"), std::string::npos);
  EXPECT_FALSE(parseManifest("region a.asm\n", error).has_value());
  EXPECT_NE(error.find("not a manifest line"), std::string::npos);
  EXPECT_TRUE(parseManifest("stop $00:8000 anything at all ; and a comment\nnote free text\n", error)
                  .has_value());
}

// ---- the tree on disk -------------------------------------------------------

TEST(RomDisasm, TheProjectIsWrittenAsTheTwoProgramFilesAndTheManifest) {
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "snaggletooth-rom-disasm-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::string error;
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  EXPECT_TRUE(std::filesystem::is_regular_file(dir / "program.snagir"));
  EXPECT_TRUE(std::filesystem::is_regular_file(dir / "apu.snagir"));
  EXPECT_TRUE(std::filesystem::is_regular_file(dir / "project.snagifest"));
  // The disassembler writes no bank file and no sound file: those are the
  // renderer's, from the program files.
  EXPECT_FALSE(std::filesystem::exists(dir / "bank_00.asm"));
  EXPECT_FALSE(std::filesystem::exists(dir / "apu" / "driver.asm"));
  EXPECT_FALSE(std::filesystem::exists(dir / "apu"));
  std::filesystem::remove_all(dir, ec);
  // Without a sound program there is no `apu.snagir`.
  ASSERT_TRUE(writeProject(disassembleWithoutSound(rom), dir, error)) << error;
  EXPECT_TRUE(std::filesystem::is_regular_file(dir / "program.snagir"));
  EXPECT_FALSE(std::filesystem::exists(dir / "apu.snagir"));
  std::filesystem::remove_all(dir, ec);
}

// ---- the program file --------------------------------------------------------
//
// The tree's source is `program.snagir`: the disassembler writes it beside the
// manifest and stops; the renderer reads the two files and writes the bank
// files, and what it writes is what the disassembly in memory would render.

namespace {

std::string readFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::string text;
  text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return text;
}

std::filesystem::path freshDirectory(const char* name) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  return dir;
}

constexpr std::uint64_t kRenderFrame = 357'954u;  // one NTSC frame of the master clock, roughly

// A tree written to disk and rendered from its files, compared file by file
// with the disassembly rendered in memory — the bank files and, where a sound
// program was captured, its file too.
void expectRenderedFromDiskEqualsMemory(const CartridgeDisassembly& d, const char* name) {
  const std::filesystem::path dir = freshDirectory(name);
  std::string error;
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  for (const RegionListing& region : d.regions) {
    ASSERT_FALSE(std::filesystem::exists(dir / region.region.file)) << region.region.file;
  }
  if (d.sound) {
    ASSERT_FALSE(std::filesystem::exists(dir / d.sound->file));
  }
  std::size_t rendered = 0;
  ASSERT_TRUE(renderTree(dir, rendered, error)) << error;
  EXPECT_EQ(rendered, d.regions.size() + (d.sound ? 1u : 0u));
  for (const RegionListing& region : d.regions) {
    EXPECT_EQ(readFile(dir / region.region.file), renderRegion(region, d)) << region.region.file;
  }
  if (d.sound) {
    EXPECT_EQ(readFile(dir / d.sound->file), renderSoundFile(d)) << d.sound->file;
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

}  // namespace

TEST(RomProgramFile, TheTreeCarriesTheProgramFileAndItReadsBackAsTheProgram) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const std::filesystem::path dir = freshDirectory("snaggletooth-program-file-test");
  std::string error;
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  ASSERT_TRUE(std::filesystem::is_regular_file(dir / "program.snagir"));
  const std::string text = readFile(dir / "program.snagir");
  EXPECT_EQ(text, renderProgramFile(d));
  const std::optional<ir::Parsed> parsed = ir::parseProgram(text, error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_TRUE(ir::equivalent(parsed->program, d.program));
  EXPECT_EQ(parsed->program.nodes.size(), d.program.nodes.size());
  EXPECT_EQ(ir::renderProgram(parsed->program, parsed->file), text);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(RomProgramFile, TheBankFilesAreRenderedFromTheTwoFilesAndEqualTheDisassemblysOwn) {
  expectRenderedFromDiskEqualsMemory(disassembleWithoutSound(threeBankImage()), "snaggletooth-render-three-bank");
  CartridgeRequest request;
  const std::vector<std::uint8_t> rom = uploadingImage();
  request.rom = rom;
  expectRenderedFromDiskEqualsMemory(disassembleCartridge(request), "snaggletooth-render-uploading");
}

TEST(RomProgramFile, ATreeWhoseSoundFileIsMissingOrNamesNoRegionIsRefused) {
  CartridgeRequest request;
  const std::vector<std::uint8_t> rom = uploadingImage();
  request.rom = rom;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  const std::filesystem::path dir = freshDirectory("snaggletooth-render-no-apu");
  std::string error;
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  std::size_t rendered = 0;
  // The manifest names a sound program; the file that carries it is gone.
  std::error_code ec;
  std::filesystem::remove(dir / "apu.snagir", ec);
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("apu.snagir"), std::string::npos) << error;
  // The file is back, written to another name than the manifest's.
  std::string text = renderSoundProgramFile(d);
  const std::size_t at = text.find("region apu/driver.asm");
  ASSERT_NE(at, std::string::npos);
  text.replace(at, std::string("region apu/driver.asm").size(), "region apu/other.asm");
  {
    std::ofstream out(dir / "apu.snagir", std::ios::binary);
    out << text;
  }
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("no region is written to apu/driver.asm"), std::string::npos) << error;
  // The main CPU's file in its place is not the sound program's.
  {
    std::ofstream out(dir / "apu.snagir", std::ios::binary);
    out << renderProgramFile(d);
  }
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("not the sound program's file"), std::string::npos) << error;
  std::filesystem::remove_all(dir, ec);
}

TEST(RomProgramFile, EveryExampleTreeRendersTheSameFromDiskAsFromMemory) {
  // Every example cartridge with a short run, so the trees carry accesses,
  // routines, seen registers, lifted files of every kind and sound blocks —
  // everything the renderer reads back from the manifest.
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    CartridgeRequest request;
    request.rom = rom;
    request.captureSound = example.name == "uploading" || example.name == "straddling_upload";
    request.observeRun = true;
    request.runMasterCycles = 3u * kRenderFrame;
    const CartridgeDisassembly d = disassembleCartridge(request);
    expectRenderedFromDiskEqualsMemory(d, ("snaggletooth-render-" + std::string(example.name)).c_str());
  }
}

TEST(RomProgramFile, TheProgramIsLiftedOnceInAddressOrderWithBothReadings) {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {0x18u, 0xFBu,          // $8000 CLC ; XCE
                     0xC2u, 0x20u,          // $8002 REP #$20
                     0x20u, 0x20u, 0x80u,   // $8004 JSR $8020 with m=16
                     0xE2u, 0x20u,          // $8007 SEP #$20
                     0x20u, 0x20u, 0x80u,   // $8009 JSR $8020 with m=8
                     0xDBu});               // $800C STP
  put(rom, 0x0020u, {0xA9u, 0x01u, 0x00u,   // $8020 LDA #$0001 under m=16; LDA #$01 / BRK under m=8
                     0x60u});               // $8023 RTS
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  std::size_t at8020 = 0;
  Address previous = 0;
  for (const ir::Node& node : d.program.nodes) {
    EXPECT_GE(node.instruction.address, previous);
    previous = node.instruction.address;
    if (node.instruction.address == 0x008020u) ++at8020;
  }
  EXPECT_EQ(at8020, 2u);
  // The first reading at the address is the listing's: the sixteen-bit load.
  const ir::Node* first = d.program.find(0x008020u, false, false, true);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->instruction.length, 3u);
  EXPECT_EQ(&*std::find_if(d.program.nodes.begin(), d.program.nodes.end(),
                           [](const ir::Node& n) { return n.instruction.address == 0x008020u; }),
            first);

  // The order the regions come in is not the program's: a file split given
  // highest bank first lifts to the same program, in address order.
  const std::vector<std::uint8_t> three = threeBankImage();
  CartridgeRequest forward;
  forward.rom = three;
  forward.captureSound = false;
  CartridgeRequest backward = forward;
  backward.regions = bankRegions(CartridgeMap::LoRom, three.size());
  std::reverse(backward.regions.begin(), backward.regions.end());
  const CartridgeDisassembly straight = disassembleCartridge(forward);
  const CartridgeDisassembly reversed = disassembleCartridge(backward);
  ASSERT_EQ(reversed.regions.size(), 3u);
  EXPECT_EQ(reversed.regions.front().region.file, "bank_02.asm");
  EXPECT_GT(straight.program.nodes.size(), 10u);
  EXPECT_TRUE(ir::equivalent(reversed.program, straight.program));
  EXPECT_TRUE(std::is_sorted(reversed.program.nodes.begin(), reversed.program.nodes.end(),
                             [](const ir::Node& a, const ir::Node& b) {
                               return a.instruction.address < b.instruction.address;
                             }));
  // And the renderer, reading the file back, renders the reversed tree's files
  // the same as its own in-memory rendering.
  expectRenderedFromDiskEqualsMemory(reversed, "snaggletooth-render-reversed");
}

TEST(RomProgramFile, TheProgramFileCarriesEveryLabelAndEveryDataRunOfEveryRegion) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  std::string error;
  const std::optional<ir::Parsed> parsed = ir::parseProgram(renderProgramFile(d), error);
  ASSERT_TRUE(parsed.has_value()) << error;
  ASSERT_EQ(parsed->file.regions.size(), d.regions.size());
  std::size_t labels = 0;
  std::size_t runs = 0;
  for (std::size_t i = 0; i < d.regions.size(); ++i) {
    const RegionListing& region = d.regions[i];
    const ir::ProgramRegion& written = parsed->file.regions[i];
    EXPECT_EQ(written.file, region.region.file);
    std::vector<ir::ProgramLabel> expected;
    for (const auto& [address, name] : region.listing.labels) expected.push_back({address, name});
    EXPECT_EQ(written.labels, expected) << region.region.file;
    std::vector<ir::DataRun> data;
    for (const Line& line : region.listing.lines) {
      if (!line.isCode && !line.data.empty()) data.push_back({line.address, line.data});
    }
    EXPECT_EQ(written.data, data) << region.region.file;
    labels += expected.size();
    runs += data.size();
  }
  EXPECT_GT(labels, 3u);
  EXPECT_GT(runs, 0u);
}

TEST(RomProgramFile, TheProgramFileIsWrittenBeforeAnyOtherFile) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const std::filesystem::path dir = freshDirectory("snaggletooth-program-file-first-test");
  // The manifest's path is taken by a directory, so its write fails: what is on
  // disk then is what was written before it.
  std::filesystem::create_directories(dir / "project.snagifest");
  std::string error;
  EXPECT_FALSE(writeProject(d, dir, error));
  EXPECT_NE(error.find("project.snagifest"), std::string::npos) << error;
  EXPECT_TRUE(std::filesystem::is_regular_file(dir / "program.snagir"));
  EXPECT_FALSE(std::filesystem::exists(dir / "bank_00.asm"));
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(RomProgramFile, TheRendererRefusesATreeWithoutItsFilesOrWithOneThatDoesNotRead) {
  const std::vector<std::uint8_t> rom = threeBankImage();
  const CartridgeDisassembly d = disassembleWithoutSound(rom);
  const std::filesystem::path dir = freshDirectory("snaggletooth-render-refusal-test");
  std::size_t rendered = 0;
  std::string error;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("program.snagir"), std::string::npos) << error;
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  // A program file altered so it does not read: refused by its line, and no
  // bank file written.
  std::string text = readFile(dir / "program.snagir");
  const std::size_t flow = text.find(" flow continue ");
  ASSERT_NE(flow, std::string::npos);
  text.replace(flow, 15, " flow sideways ");
  {
    std::ofstream out(dir / "program.snagir", std::ios::binary);
    out << text;
  }
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("program.snagir: line "), std::string::npos) << error;
  EXPECT_NE(error.find("`sideways` is not a flow"), std::string::npos) << error;
  EXPECT_FALSE(std::filesystem::exists(dir / "bank_00.asm"));
  // Without the manifest, the program alone is not enough to render.
  {
    std::ofstream out(dir / "program.snagir", std::ios::binary);
    out << renderProgramFile(d);
  }
  std::filesystem::remove(dir / "project.snagifest", ec);
  EXPECT_FALSE(renderTree(dir, rendered, error));
  EXPECT_NE(error.find("project.snagifest"), std::string::npos) << error;
  std::filesystem::remove_all(dir, ec);
}

// ---- the assets ---------------------------------------------------------------
//
// The lifting cartridge sends the image's bytes to the hardware every way the
// rules have a case for; a run of three frames sees all of it, the HDMA table
// included.

namespace {

constexpr std::uint64_t kFrame = 357'954u;  // one NTSC frame of the master clock, roughly

CartridgeDisassembly lifted(std::span<const std::uint8_t> rom, CartridgeRequest request = {}) {
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 3u * kFrame;
  return disassembleCartridge(request);
}

const AssetFile* assetNamed(const CartridgeDisassembly& d, const std::string& file) {
  for (const AssetFile& asset : d.assets) {
    if (asset.file == file) return &asset;
  }
  return nullptr;
}

bool anyNote(const CartridgeDisassembly& d, const std::string& text) {
  return std::any_of(d.notes.begin(), d.notes.end(),
                     [&](const std::string& note) { return note.find(text) != std::string::npos; });
}

}  // namespace

TEST(RomAssets, EveryLiftedRangeIsAFileUnderTheDirectoryOfItsMemory) {
  const std::vector<std::uint8_t> rom = liftingImage();
  const CartridgeDisassembly d = lifted(rom);
  ASSERT_EQ(d.assets.size(), 10u) << renderManifest(d);
  struct Expected {
    const char* file;
    RegisterClass cls;
    MovedKind kind;
    Address first;
    std::size_t bytes;
  };
  // The tenth is the shadow's: the transfer from `$01:FFF0` wraps into
  // `$01:0000`, which is work RAM holding the bytes the port copied there from
  // `$9900`, so those sixteen are lifted as the source they were staged from.
  const Expected expected[] = {
      {"vram/00_9000.bin", RegisterClass::Vram, MovedKind::Dma, 0x009000u, 80},
      {"cgram/00_9200.pal", RegisterClass::Cgram, MovedKind::Dma, 0x009200u, 16},
      {"oam/00_9300.oam", RegisterClass::Oam, MovedKind::Dma, 0x009300u, 544},
      {"apu/00_9600.bin", RegisterClass::Apu, MovedKind::Dma, 0x009600u, 8},
      {"hdma/00_9700.hdma", RegisterClass::Cgram, MovedKind::Table, 0x009700u, 7},
      {"hdma/00_9710.bin", RegisterClass::Cgram, MovedKind::Indirect, 0x009710u, 2},
      {"hdma/00_9712.bin", RegisterClass::Cgram, MovedKind::Indirect, 0x009712u, 2},
      {"vram/00_9900.bin", RegisterClass::Vram, MovedKind::Staged, 0x009900u, 16},
      {"vram/01_8000.bin", RegisterClass::Vram, MovedKind::Dma, 0x018000u, 32},
      {"vram/01_FFF0.bin", RegisterClass::Vram, MovedKind::Dma, 0x01FFF0u, 16},
  };
  for (std::size_t i = 0; i < 10; ++i) {
    const AssetFile& asset = d.assets[i];
    EXPECT_EQ(asset.file, expected[i].file);
    EXPECT_EQ(asset.classes, std::vector<RegisterClass>{expected[i].cls}) << asset.file;
    EXPECT_EQ(asset.kind, expected[i].kind) << asset.file;
    EXPECT_EQ(asset.first, expected[i].first) << asset.file;
    EXPECT_EQ(asset.bytes.size(), expected[i].bytes) << asset.file;
    // The bytes are the image's at the offset the address reads from.
    const std::optional<std::size_t> offset = romOffset(d.board, asset.first, rom.size());
    ASSERT_TRUE(offset.has_value());
    EXPECT_EQ(asset.romOffset, *offset);
    EXPECT_TRUE(std::equal(asset.bytes.begin(), asset.bytes.end(), rom.begin() + static_cast<std::ptrdiff_t>(*offset)))
        << asset.file;
  }
}

TEST(RomAssets, RangesThatShareBytesAreOneFileAndRangesThatTouchAreTwo) {
  const CartridgeDisassembly d = lifted(liftingImage());
  // 64 from $9000, 16 from $9010 inside it, 32 from $9030 across its end: one
  // file of 80.
  const AssetFile* tileset = assetNamed(d, "vram/00_9000.bin");
  ASSERT_NE(tileset, nullptr);
  EXPECT_EQ(tileset->bytes.size(), 80u);
  EXPECT_EQ(assetNamed(d, "vram/00_9010.bin"), nullptr);
  EXPECT_EQ(assetNamed(d, "vram/00_9030.bin"), nullptr);
  // The two blocks the indirect table points at end to end: two files.
  EXPECT_NE(assetNamed(d, "hdma/00_9710.bin"), nullptr);
  EXPECT_NE(assetNamed(d, "hdma/00_9712.bin"), nullptr);
}

TEST(RomAssets, ARangeReadDownwardIsLiftedInImageOrder) {
  const CartridgeDisassembly d = lifted(liftingImage());
  const AssetFile* palette = assetNamed(d, "cgram/00_9200.pal");
  ASSERT_NE(palette, nullptr);
  ASSERT_EQ(palette->bytes.size(), 16u);
  for (std::size_t i = 0; i < 16; ++i) {
    EXPECT_EQ(palette->bytes[i], 0xE0u + i);
  }
}

TEST(RomAssets, ARefusedRangeIsNotedAndStaysInItsBank) {
  const CartridgeDisassembly d = lifted(liftingImage());
  // Sent to VRAM and then to CGRAM.
  EXPECT_EQ(assetNamed(d, "vram/00_9800.bin"), nullptr);
  EXPECT_EQ(assetNamed(d, "cgram/00_9800.bin"), nullptr);
  EXPECT_TRUE(anyNote(d, "the bytes at $00:9800 were sent to VMDATAL and CGDATA; not lifted"));
  // The reset routine's own bytes.
  EXPECT_EQ(assetNamed(d, "vram/00_8000.bin"), nullptr);
  EXPECT_TRUE(anyNote(d, "$00:8000-$00:800F overlaps an instruction the trace decoded; not lifted"));
  const std::string bank0 = renderRegion(regionNamed(d, "bank_00.asm"), d);
  // The bytes stay as DB rows: the row that begins four bytes before them.
  EXPECT_NE(bank0.find("        DB $00,$00,$00,$00,$60,$61,$62,$63  ; $00:97FC  |"), std::string::npos) << bank0;
  EXPECT_EQ(bank0.find("INCBIN \"vram/00_9800.bin\""), std::string::npos);
  EXPECT_EQ(bank0.find("INCBIN \"cgram/00_9800.bin\""), std::string::npos);
}

TEST(RomAssets, WhatIsNotAnAssetIsLeftWithoutAWord) {
  const CartridgeDisassembly d = lifted(liftingImage());
  // A fill from one byte, and a read from a register back into the image,
  // which takes nothing. The copy into work RAM through the port is not an
  // asset for being copied; it is lifted only because the wrapped transfer
  // later sent sixteen of its bytes on to VRAM, and as that source.
  for (const AssetFile& asset : d.assets) {
    if (asset.first == 0x009900u) {
      EXPECT_EQ(asset.kind, MovedKind::Staged);
    }
    EXPECT_NE(asset.first, 0x009A00u);
    EXPECT_NE(asset.first, 0x009B00u);
  }
  EXPECT_FALSE(anyNote(d, "$00:9900"));
  EXPECT_FALSE(anyNote(d, "$00:9A00"));
  EXPECT_FALSE(anyNote(d, "$00:9B00"));
}

TEST(RomAssets, TheSameBytesSentToTwoRegistersOfOneClassAreRefused) {
  const CartridgeDisassembly d = lifted(liftingImage());
  EXPECT_EQ(assetNamed(d, "vram/00_9C00.bin"), nullptr);
  EXPECT_TRUE(anyNote(d, "the bytes at $00:9C00 were sent to VMDATAL and VMDATAH; not lifted"));
}

TEST(RomAssets, ARangeOverABlockOfTheSoundProgramIsRefused) {
  // The uploading cartridge's first block is 24 bytes at image offset $A0,
  // which is $00:80A0; a range laid over it, as an earlier run might have
  // recorded one, is not lifted.
  const std::vector<std::uint8_t> rom = uploadingImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = true;
  request.observeRun = false;
  MovedRange over{.site = 0x008000u,
                  .channel = 0,
                  .toRegister = true,
                  .registerAddress = 0x002118u,
                  .registerName = "VMDATAL",
                  .registerClass = RegisterClass::Vram,
                  .memory = 0x008098u,
                  .step = MovedStep::Increment,
                  .bytes = 16,
                  .kind = MovedKind::Dma,
                  .times = 1};
  request.moved = {over};
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_TRUE(d.sound.has_value());
  EXPECT_TRUE(d.assets.empty());
  EXPECT_TRUE(anyNote(d, "$00:8098-$00:80A7 overlaps a block of the sound program; not lifted"));
}

TEST(RomAssets, AHiRomTransferThatWrapsItsBankIsLiftedAsItsPieces) {
  const std::vector<std::uint8_t> rom = wrappingImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = kFrame;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.moved.size(), 1u);
  EXPECT_EQ(d.moved.front().memory, 0xC1FFF0u);
  EXPECT_EQ(d.moved.front().bytes, 32u);
  ASSERT_EQ(d.assets.size(), 2u) << renderManifest(d);
  EXPECT_EQ(d.assets[0].file, "vram/C1_0000.bin");
  EXPECT_EQ(d.assets[0].first, 0xC10000u);
  EXPECT_EQ(d.assets[0].bytes.size(), 16u);
  EXPECT_EQ(d.assets[0].bytes.front(), 0xB0u);
  EXPECT_EQ(d.assets[1].file, "vram/C1_FFF0.bin");
  EXPECT_EQ(d.assets[1].first, 0xC1FFF0u);
  EXPECT_EQ(d.assets[1].bytes.front(), 0xA0u);
  EXPECT_FALSE(anyNote(d, "not the image")) << "both pieces are the image";
  const std::string bank1 = renderRegion(regionNamed(d, "bank_C1.asm"), d);
  EXPECT_NE(bank1.find("        ORG $C1:0000\n\n; ---- $C1:0000-$C1:000F: 16 bytes a transfer carried to VMDATAL, in vram/C1_0000.bin\n"
                       "        INCBIN \"vram/C1_0000.bin\"\n"), std::string::npos) << bank1;
  EXPECT_NE(bank1.find("        INCBIN \"vram/C1_FFF0.bin\"\n"), std::string::npos);
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
}

TEST(RomAssets, ATransferThatLeavesTheImageIsLiftedAsFarAsItWasInIt) {
  const CartridgeDisassembly d = lifted(liftingImage());
  const AssetFile* edge = assetNamed(d, "vram/01_FFF0.bin");
  ASSERT_NE(edge, nullptr);
  EXPECT_EQ(edge->bytes.size(), 16u);
  EXPECT_TRUE(anyNote(d, "memory $01:FFF0 bytes 32: 16 of its bytes are not the image and are not lifted"));
}

TEST(RomAssets, TheBankFileIncludesEachFileWhereItsBytesWere) {
  const CartridgeDisassembly d = lifted(liftingImage());
  const std::string bank0 = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank0.find("\n; ---- $00:9000-$00:904F: 80 bytes a transfer carried to VMDATAL, in vram/00_9000.bin\n"
                       "        INCBIN \"vram/00_9000.bin\"\n"),
            std::string::npos) << bank0;
  // An encoded file's include carries the length: the form decodes to whole
  // units, and the length is what clips it to the file.
  EXPECT_NE(bank0.find("; ---- $00:9700-$00:9706: an HDMA table walked to CGADD, in hdma/00_9700.hdma\n"
                       "        INCBIN \"hdma/00_9700.hdma\", 0, 7\n"),
            std::string::npos) << bank0;
  EXPECT_NE(bank0.find("; ---- $00:9710-$00:9711: a block an HDMA entry pointed at, sent to CGADD, in hdma/00_9710.bin\n"),
            std::string::npos);
  EXPECT_EQ(bank0.find("; $00:9000  |"), std::string::npos) << "the lifted bytes are not DB rows";
  EXPECT_EQ(bank0.find("; $00:9040  |"), std::string::npos);
  EXPECT_NE(bank0.find("; $00:9050  |"), std::string::npos) << "the byte after the file is";
  // An INCBIN continues the range: one ORG per bank still.
  EXPECT_EQ(std::count(bank0.begin(), bank0.end(), '\n') > 0, true);
  std::size_t orgs = 0;
  for (std::size_t at = bank0.find("        ORG "); at != std::string::npos; at = bank0.find("        ORG ", at + 1)) ++orgs;
  EXPECT_EQ(orgs, 1u);
  // A file at the very end of a bank is included after the last data row.
  const std::string bank1 = renderRegion(regionNamed(d, "bank_01.asm"), d);
  const std::size_t include = bank1.find("        INCBIN \"vram/01_FFF0.bin\"\n");
  ASSERT_NE(include, std::string::npos);
  EXPECT_EQ(bank1.find("        DB ", include), std::string::npos);
}

TEST(RomAssets, EveryByteIsPlacedOnce) {
  const CartridgeDisassembly d = lifted(liftingImage());
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, liftingImage());
}

TEST(RomAssets, TheAssetLineIsWrittenAndReadBack) {
  const CartridgeDisassembly d = lifted(liftingImage());
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("asset    vram/00_9000.bin Vram as dma from $00:9000 bytes 80\n"), std::string::npos);
  EXPECT_NE(manifest.find("asset    hdma/00_9712.bin Cgram as indirect from $00:9712 bytes 2\n"), std::string::npos);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(manifest, error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_EQ(input->assets.size(), 10u);
  EXPECT_EQ(input->assets[0].file, "vram/00_9000.bin");
  EXPECT_EQ(input->assets[0].first, 0x009000u);
  EXPECT_EQ(input->assets[0].bytes, 80u);

  EXPECT_FALSE(parseManifest("asset vram/x.bin Vram dma from $00:9000 bytes 80\n", error).has_value());
  EXPECT_NE(error.find("an asset is a path"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset vram/x.bin Tiles as dma from $00:9000 bytes 80\n", error).has_value());
  EXPECT_NE(error.find("not a register class"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset vram/x.bin Vram as copy from $00:9000 bytes 80\n", error).has_value());
  EXPECT_NE(error.find("not dma, table, indirect, stream, staged or proven"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset vram/x.bin Vram as dma from $9000 bytes 80\n", error).has_value());
  EXPECT_NE(error.find("$BB:XXXX"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset vram/x.bin Vram as dma from $00:9000 bytes 0\n", error).has_value());
  EXPECT_NE(error.find("not a byte count"), std::string::npos);

  // The classes after `also`, read in class order whatever order they are written in.
  const std::optional<ManifestInput> also =
      parseManifest("asset cgram/x.bin Cgram as staged from $00:8A12 bytes 32 also Oam+Vram\n", error);
  ASSERT_TRUE(also.has_value()) << error;
  ASSERT_EQ(also->assets.size(), 1u);
  EXPECT_EQ(also->assets[0].classes, (std::vector<RegisterClass>{RegisterClass::Cgram}));
  EXPECT_EQ(also->assets[0].also, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Oam}));
  EXPECT_FALSE(parseManifest("asset cgram/x.bin Cgram as staged from $00:8A12 bytes 32 also Tiles\n", error).has_value());
  EXPECT_NE(error.find("not a register class"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset cgram/x.bin Cgram as staged from $00:8A12 bytes 32 also Cgram\n", error).has_value());
  EXPECT_NE(error.find("the file's own class"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset cgram/x.bin Cgram as staged from $00:8A12 bytes 32 also\n", error).has_value());
  EXPECT_NE(error.find("an asset is a path"), std::string::npos);
  EXPECT_FALSE(parseManifest("asset cgram/x.bin Cgram as staged from $00:8A12 bytes 32 more Oam\n", error).has_value());
  EXPECT_NE(error.find("an asset is a path"), std::string::npos);
  // A parsed `also` renders back in class order.
  CartridgeDisassembly withAlso = d;
  const auto table = std::find_if(withAlso.assets.begin(), withAlso.assets.end(),
                                  [](const AssetFile& a) { return a.file == "hdma/00_9712.bin"; });
  ASSERT_NE(table, withAlso.assets.end());
  table->also = also->assets[0].also;
  EXPECT_NE(renderManifest(withAlso).find(
                "asset    hdma/00_9712.bin Cgram as indirect from $00:9712 bytes 2 also Vram+Oam\n"),
            std::string::npos);
}

TEST(RomAssets, APersonsPathSurvivesARunAndAnOrphanIsDropped) {
  CartridgeRequest request;
  request.assets = {ManifestAsset{.file = "vram/tiles.bin", .first = 0x009000u, .bytes = 80,
                                  .classes = {RegisterClass::Vram}, .also = {}, .kind = MovedKind::Dma},
                    ManifestAsset{.file = "vram/nowhere.bin", .first = 0x00C000u, .bytes = 5,
                                  .classes = {RegisterClass::Vram}, .also = {}, .kind = MovedKind::Dma},
                    ManifestAsset{.file = "vram/short.bin", .first = 0x009000u, .bytes = 64,
                                  .classes = {RegisterClass::Vram}, .also = {}, .kind = MovedKind::Dma}};
  const CartridgeDisassembly d = lifted(liftingImage(), request);
  EXPECT_NE(assetNamed(d, "vram/tiles.bin"), nullptr);
  EXPECT_EQ(assetNamed(d, "vram/00_9000.bin"), nullptr);
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d).find("        INCBIN \"vram/tiles.bin\"\n"),
            std::string::npos);
  EXPECT_NE(renderManifest(d).find("asset    vram/tiles.bin Vram as dma from $00:9000 bytes 80\n"),
            std::string::npos);
  EXPECT_TRUE(anyNote(d, "asset vram/nowhere.bin at $00:C000 names no range this run lifted; dropped"));
  // The same first byte with another length is another range, not this file.
  EXPECT_EQ(assetNamed(d, "vram/short.bin"), nullptr);
  EXPECT_TRUE(anyNote(d, "asset vram/short.bin at $00:9000 names no range this run lifted; dropped"));
}

TEST(RomAssets, ATreeWithoutARunLiftsWhatItReadBack) {
  const std::vector<std::uint8_t> rom = liftingImage();
  const CartridgeDisassembly first = lifted(rom);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = false;
  request.moved = first.moved;
  // The shadow's file is kept by its own line; the rest follow from `moved`.
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(first), error);
  ASSERT_TRUE(input.has_value()) << error;
  request.assets = input->assets;
  // Without a run, a table's unit is read from the file on disk: the tree
  // the first pass wrote.
  request.readFile = [&](const std::string& file) -> std::optional<std::string> {
    for (const AssetFile& asset : first.assets) {
      if (asset.file == file) return std::string(asset.written.begin(), asset.written.end());
    }
    return std::nullopt;
  };
  const CartridgeDisassembly again = disassembleCartridge(request);
  ASSERT_EQ(again.assets.size(), first.assets.size());
  for (std::size_t i = 0; i < first.assets.size(); ++i) {
    EXPECT_EQ(again.assets[i].file, first.assets[i].file);
    EXPECT_EQ(again.assets[i].bytes, first.assets[i].bytes);
    EXPECT_EQ(again.assets[i].written, first.assets[i].written) << again.assets[i].file;
  }
  EXPECT_EQ(renderRegion(regionNamed(again, "bank_00.asm"), again),
            renderRegion(regionNamed(first, "bank_00.asm"), first));
  EXPECT_FALSE(anyNote(again, "written as bytes"));
}

TEST(RomAssets, WithoutARunAndWithoutTheFileOnDiskATableIsBytesAndSaysSo) {
  const std::vector<std::uint8_t> rom = liftingImage();
  const CartridgeDisassembly first = lifted(rom);
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = false;
  request.moved = first.moved;
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(first), error);
  ASSERT_TRUE(input.has_value()) << error;
  request.assets = input->assets;
  const CartridgeDisassembly again = disassembleCartridge(request);
  const AssetFile* table = assetNamed(again, "hdma/00_9700.bin");
  ASSERT_NE(table, nullptr) << renderManifest(again);
  EXPECT_EQ(table->written, table->bytes);
  EXPECT_TRUE(anyNote(again, "hdma/00_9700.bin: the tree holds no such file to take the unit from; written as bytes"))
      << (again.notes.empty() ? std::string("no notes") : again.notes.front());
  // The forms that need no fact from the run are written either way.
  EXPECT_NE(assetNamed(again, "cgram/00_9200.pal"), nullptr);
  EXPECT_NE(assetNamed(again, "oam/00_9300.oam"), nullptr);
}

// ---- what the shadow lifts ---------------------------------------------------
//
// The staging cartridge builds ranges in work RAM and sends them; the cases pin
// that each is lifted as its source, that a computed range is not, that a
// stream is lifted as the run its carrier read, that a buffer the CPU carries
// out is lifted as its source, that a source built into data for two classes
// is one file under `staged/`, that the lines survive a pass without a run,
// and that the tree still assembles.

namespace {

using examples::stagingImage;

CartridgeDisassembly stagedLift(CartridgeRequest request = {}) {
  static const std::vector<std::uint8_t> rom = stagingImage();
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 4u * kFrame;
  return disassembleCartridge(request);
}

}  // namespace

TEST(RomAssets, AStagedRangeIsLiftedAsItsSourceWhole) {
  const CartridgeDisassembly d = stagedLift();
  ASSERT_EQ(d.assets.size(), 7u) << renderManifest(d);
  // The decoder's stream: the counts, the values and the terminator, eleven bytes.
  const AssetFile* stream = assetNamed(d, "vram/00_9000.bin");
  ASSERT_NE(stream, nullptr);
  EXPECT_EQ(stream->kind, MovedKind::Staged);
  EXPECT_EQ(stream->classes, std::vector<RegisterClass>{RegisterClass::Vram});
  EXPECT_EQ(stream->first, 0x009000u);
  EXPECT_EQ(stream->bytes, (std::vector<std::uint8_t>{0x08u, 0x11u, 0x08u, 0x22u, 0x04u, 0x33u, 0x04u, 0x44u,
                                                      0x08u, 0x55u, 0x00u}));
  // The copied block, and the two bytes the port stores took from it: one file.
  const AssetFile* copy = assetNamed(d, "vram/00_9100.bin");
  ASSERT_NE(copy, nullptr);
  EXPECT_EQ(copy->bytes.size(), 32u);
  EXPECT_EQ(copy->kind, MovedKind::Staged);
  // The bytes the engine carried in through the port and out again: the
  // engine's, and exact.
  const AssetFile* port = assetNamed(d, "vram/00_9300.bin");
  ASSERT_NE(port, nullptr);
  EXPECT_EQ(port->bytes.size(), 32u);
  EXPECT_EQ(port->kind, MovedKind::Staged);
  EXPECT_NE(renderManifest(d).find("staged   vram/00_9300.bin at $7E:0400 bytes 32 to Vram by none exact\n"),
            std::string::npos);
}

TEST(RomAssets, AStagedTableIsPlacedWhereItsUseWent) {
  // A table copied into work RAM and walked by HDMA to a display register: the
  // source is placed as a table is, under `hdma/`, and named `staged`.
  const CartridgeDisassembly d = stagedLift();
  const AssetFile* table = assetNamed(d, "hdma/00_9400.bin");
  ASSERT_NE(table, nullptr);
  EXPECT_EQ(table->kind, MovedKind::Staged);
  EXPECT_EQ(table->classes, std::vector<RegisterClass>{RegisterClass::Display});
  EXPECT_EQ(table->bytes, (std::vector<std::uint8_t>{0x01u, 0x0Fu, 0x00u}));
  EXPECT_NE(renderManifest(d).find("asset    hdma/00_9400.bin Display as staged from $00:9400 bytes 3\n"),
            std::string::npos);
}

TEST(RomAssets, AComputedRangeIsNotLifted) {
  const CartridgeDisassembly d = stagedLift();
  for (const AssetFile& asset : d.assets) {
    EXPECT_EQ(asset.file.rfind("oam/", 0), std::string::npos) << asset.file;
  }
  // And says nothing of it: no note, since nothing was refused.
  EXPECT_FALSE(anyNote(d, "$7F:0300"));
}

TEST(RomAssets, AStreamIsLiftedAsTheRunItsInvocationRead) {
  // The loop carried sixteen bytes and read the end mark after them: the file
  // is the seventeen, and the `streamed` line still says sixteen.
  const CartridgeDisassembly d = stagedLift();
  // The file is wider than the stream, so its bytes are not all palette and
  // it stays bytes.
  const AssetFile* palette = assetNamed(d, "cgram/00_9200.bin");
  ASSERT_NE(palette, nullptr) << renderManifest(d);
  EXPECT_EQ(palette->kind, MovedKind::Stream);
  EXPECT_EQ(palette->classes, std::vector<RegisterClass>{RegisterClass::Cgram});
  EXPECT_EQ(palette->first, 0x009200u);
  EXPECT_EQ(palette->bytes.size(), 17u);
  EXPECT_EQ(palette->bytes[0], 0xE0u);
  EXPECT_EQ(palette->bytes[16], 0xFFu);
  EXPECT_EQ(palette->written, palette->bytes);
  EXPECT_NE(renderManifest(d).find("asset    cgram/00_9200.bin Cgram as stream from $00:9200 bytes 17\n"),
            std::string::npos);
  EXPECT_NE(renderManifest(d).find("streamed $00:818F $00:2122 CGDATA Cgram from $00:9200 bytes 16 times 1 at $00-$07 in palette depth none\n"),
            std::string::npos);
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d)
                .find("; ---- $00:9200-$00:9210: 17 bytes a routine carried Cgram data from, in cgram/00_9200.bin\n"
                      "        INCBIN \"cgram/00_9200.bin\"\n"),
            std::string::npos);
}

TEST(RomAssets, ABufferTheCpuCarriesOutIsLiftedAsItsSourceNotAsAStream) {
  const CartridgeDisassembly d = stagedLift();
  const AssetFile* buffer = assetNamed(d, "vram/00_9600.bin");
  ASSERT_NE(buffer, nullptr);
  EXPECT_EQ(buffer->kind, MovedKind::Staged);
  EXPECT_EQ(buffer->classes, std::vector<RegisterClass>{RegisterClass::Vram});
  EXPECT_EQ(buffer->bytes.size(), 16u);
  EXPECT_EQ(buffer->bytes[0], 0xB0u);
  for (const AssetFile& asset : d.assets) {
    EXPECT_FALSE(asset.first == 0x009600u && asset.kind == MovedKind::Stream) << asset.file;
  }
  EXPECT_EQ(refusals(d.notes), std::vector<std::string>{});  // and nothing was refused in its place
  EXPECT_NE(renderManifest(d).find("asset    vram/00_9600.bin Vram as staged from $00:9600 bytes 16\n"),
            std::string::npos);
}

TEST(RomAssets, ASourceSentToTwoClassesIsOneFileUnderStaged) {
  const CartridgeDisassembly d = stagedLift();
  const AssetFile* both = assetNamed(d, "staged/00_9500.bin");
  ASSERT_NE(both, nullptr);
  EXPECT_EQ(both->kind, MovedKind::Staged);
  EXPECT_EQ(both->classes, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Cgram}));
  EXPECT_EQ(both->first, 0x009500u);
  EXPECT_EQ(both->bytes.size(), 8u);
  EXPECT_EQ(assetNamed(d, "vram/00_9500.bin"), nullptr);
  EXPECT_EQ(assetNamed(d, "cgram/00_9500.bin"), nullptr);
  EXPECT_FALSE(anyNote(d, "$00:9500"));
  EXPECT_NE(renderManifest(d).find("asset    staged/00_9500.bin Vram+Cgram as staged from $00:9500 bytes 8\n"),
            std::string::npos);
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d)
                .find("; ---- $00:9500-$00:9507: 8 bytes a routine built Vram and Cgram data from, in staged/00_9500.bin\n"
                      "        INCBIN \"staged/00_9500.bin\"\n"),
            std::string::npos);
}

TEST(RomAssets, TheStagedAndStreamLinesAreReadBackAndKeptWithoutARun) {
  const CartridgeDisassembly ran = stagedLift();
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(ran), error);
  ASSERT_TRUE(input.has_value()) << error;
  ASSERT_EQ(input->assets.size(), 7u);
  EXPECT_EQ(input->assets[0].kind, MovedKind::Staged);
  EXPECT_EQ(input->assets[0].classes, std::vector<RegisterClass>{RegisterClass::Vram});
  EXPECT_EQ(input->assets[2].kind, MovedKind::Stream);
  EXPECT_EQ(input->assets[2].classes, std::vector<RegisterClass>{RegisterClass::Cgram});
  EXPECT_EQ(input->assets[4].classes, std::vector<RegisterClass>{RegisterClass::Display});
  EXPECT_EQ(input->assets[5].classes, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Cgram}));
  EXPECT_EQ(input->assets[5].file, "staged/00_9500.bin");
  EXPECT_FALSE(parseManifest("asset staged/x.bin Vram+Nowhere as staged from $00:9500 bytes 8\n", error).has_value());
  EXPECT_NE(error.find("Nowhere"), std::string::npos);

  CartridgeRequest again;
  static const std::vector<std::uint8_t> rom = stagingImage();
  again.rom = rom;
  again.captureSound = false;
  again.observeRun = false;
  again.moved = input->moved;
  again.assets = input->assets;
  const CartridgeDisassembly kept = disassembleCartridge(again);
  ASSERT_EQ(kept.assets.size(), 7u) << renderManifest(kept);
  for (std::size_t i = 0; i < 7; ++i) {
    EXPECT_EQ(kept.assets[i].file, ran.assets[i].file);
    EXPECT_EQ(kept.assets[i].kind, ran.assets[i].kind);
    EXPECT_EQ(kept.assets[i].bytes, ran.assets[i].bytes);
  }
  // The bank file reads the same either way: the comment names the class,
  // which the line keeps, not the register, which only the run knows.
  EXPECT_EQ(renderRegion(regionNamed(kept, "bank_00.asm"), kept),
            renderRegion(regionNamed(ran, "bank_00.asm"), ran));
  EXPECT_FALSE(anyNote(kept, "names no range this run lifted"));
}

TEST(RomAssets, AStagedFileTheNextRunLiftsWiderIsTheWiderFile) {
  // A person's line for a staged file is read back; a run that lifts a wider
  // file over the same bytes names the wider file, and no note is owed.
  CartridgeRequest request;
  request.assets = {ManifestAsset{.file = "vram/two.bin", .first = 0x009100u, .bytes = 2,
                                  .classes = {RegisterClass::Vram}, .also = {}, .kind = MovedKind::Staged}};
  const CartridgeDisassembly d = stagedLift(request);
  EXPECT_EQ(assetNamed(d, "vram/two.bin"), nullptr);
  EXPECT_NE(assetNamed(d, "vram/00_9100.bin"), nullptr);
  EXPECT_FALSE(anyNote(d, "vram/two.bin"));
}

TEST(RomAssets, TheStagedTreeStillAssemblesToItsImage) {
  const CartridgeDisassembly d = stagedLift();
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, stagingImage());
}

// ---- where the files landed --------------------------------------------------
//
// The landing cartridge uploads to every video memory and sets the bases
// afterwards; the cases pin the `landed` line as written, the directory a
// VRAM file takes from its landings, a staged file placed by the landing of
// the range built from it, the widened `streamed` line, that a name and a
// tree without a run keep the path, and that the tree still assembles.

namespace {

using examples::landingImage;

CartridgeDisassembly landingLift(CartridgeRequest request = {}) {
  static const std::vector<std::uint8_t> rom = landingImage();
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 8u * kFrame;
  return disassembleCartridge(request);
}

}  // namespace

TEST(RomLandedFiles, TheLandedLineIsWrittenBesideItsMovedLineAndIsAKnownKind) {
  const CartridgeDisassembly d = landingLift();
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("landed   $00:8034 channel 0 memory $00:9000 bytes 64 as dma at $3000-$301F in tiles1+tiles2 times 1 depth 4\n"),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find("landed   $00:8129 channel 0 memory $00:9500 bytes 32 as dma at $10-$1F in palette times 1 depth none\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:8430 channel 0 memory $00:A000 bytes 544 as dma at $000-$21F in oam times 2 depth none\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:8430 channel 0 memory $00:A000 bytes 544 as dma at $010-$21F in oam times 1 depth none\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:8401 channel 0 memory $00:9A00 bytes 64 as dma at $0100-$011F in unshown times 1 depth none\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:80CA channel 0 memory $00:9300 bytes 32 as dma at $5000-$500F in none times 1 depth none\n"),
            std::string::npos);
  // The depth: the tile areas' when they agree, `none` when they differ or
  // there are none; Mode 7 is eight.
  EXPECT_NE(manifest.find("landed   $00:8098 channel 0 memory $00:9200 bytes 64 as dma at $0FF0-$100F in tilemap3+tiles1+tiles2+tiles3 times 1 depth none\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:80FC channel 0 memory $00:9400 bytes 64 as dma at $6000-$601F in sprites times 1 depth 4\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:83BE channel 0 memory $00:9800 bytes 64 as dma at $0000-$001F in mode7 times 1 depth 8\n"),
            std::string::npos);
  // The copy into work RAM through the port lands in no memory, and has no line.
  EXPECT_EQ(manifest.find("landed   $00:8200"), std::string::npos);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(manifest, error);
  ASSERT_TRUE(input.has_value()) << error;
}

TEST(RomLandedFiles, AVramFileTakesTheDirectoryItsLandingsName) {
  const CartridgeDisassembly d = landingLift();
  std::vector<std::string> files;
  for (const AssetFile& asset : d.assets) files.push_back(asset.file);
  EXPECT_EQ(files, (std::vector<std::string>{
                       "tiles/00_9000.png",   // the name base BG1 and BG2 share, 4 bits a pixel
                       "maps/00_9100.map",    // BG1's screen
                       "vram/00_9200.bin",    // across a screen and the name bases
                       "vram/00_9300.bin",    // no base reaches it
                       "tiles/00_9400.png",   // the sprite tiles
                       "cgram/00_9500.pal",   // the palette
                       "maps/00_9700.map",    // BG2's screen, after the flip
                       "vram/00_9800.bin",    // under Mode 7
                       "tiles/00_9900.bin",   // the rotated words, in name bases of two depths
                       "vram/00_9A00.bin",    // no frame drew it
                       "maps/00_9B00.bin",    // staged through work RAM into BG1's screen: a source
                       "maps/00_9D00.map",    // BG2's screen through its wrap round the end of VRAM
                       "oam/00_A000.oam",     // the sprite table
                   }))
      << renderManifest(d);
  EXPECT_TRUE(anyNote(d, "tiles/00_9900.bin: its landings were read at two depths; written as bytes"));
}

TEST(RomLandedFiles, AStagedFileIsPlacedByWhereTheRangeBuiltFromItLanded) {
  const CartridgeDisassembly d = landingLift();
  const AssetFile* staged = assetNamed(d, "maps/00_9B00.bin");
  ASSERT_NE(staged, nullptr);
  EXPECT_EQ(staged->kind, MovedKind::Staged);
  EXPECT_EQ(staged->bytes.size(), 32u);
  EXPECT_NE(renderManifest(d).find("asset    maps/00_9B00.bin Vram as staged from $00:9B00 bytes 32\n"),
            std::string::npos);
}

TEST(RomLandedFiles, TheBankFileIncludesAFileByThePathItsLandingsGaveIt) {
  const CartridgeDisassembly d = landingLift();
  const std::string bank = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank.find("        INCBIN \"tiles/00_9000.png\", 0, 64\n"), std::string::npos) << bank;
  EXPECT_NE(bank.find("        INCBIN \"maps/00_9100.map\", 0, 64\n"), std::string::npos);
  EXPECT_NE(bank.find("        INCBIN \"vram/00_9300.bin\"\n"), std::string::npos);
}

TEST(RomLandedFiles, ANameAndATreeWithoutARunKeepThePath) {
  const CartridgeDisassembly ran = landingLift();
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(ran), error);
  ASSERT_TRUE(input.has_value()) << error;
  CartridgeRequest again;
  static const std::vector<std::uint8_t> rom = landingImage();
  again.rom = rom;
  again.captureSound = false;
  again.observeRun = false;
  again.moved = input->moved;
  again.assets = input->assets;
  again.assets[0].file = "tiles/font.png";  // a person's name for the tileset
  // Without a run a sheet's depth and palette and a table's unit are read
  // from the files on disk: the tree the run wrote, the tileset under its
  // new name.
  again.readFile = [&](const std::string& file) -> std::optional<std::string> {
    for (std::size_t i = 0; i < ran.assets.size(); ++i) {
      if ((i == 0 ? std::string("tiles/font.png") : ran.assets[i].file) == file) {
        return std::string(ran.assets[i].written.begin(), ran.assets[i].written.end());
      }
    }
    return std::nullopt;
  };
  const CartridgeDisassembly kept = disassembleCartridge(again);
  ASSERT_EQ(kept.assets.size(), ran.assets.size()) << renderManifest(kept);
  EXPECT_EQ(kept.assets[0].file, "tiles/font.png");
  EXPECT_EQ(kept.assets[0].depth, 4u);
  EXPECT_EQ(kept.assets[0].written, ran.assets[0].written);
  for (std::size_t i = 1; i < ran.assets.size(); ++i) EXPECT_EQ(kept.assets[i].file, ran.assets[i].file);
  EXPECT_TRUE(kept.landed.empty()) << "nothing is read back";
  EXPECT_FALSE(anyNote(kept, "names no range this run lifted"));
}

TEST(RomLandedFiles, TheStreamedLineCarriesTheLanding) {
  const CartridgeDisassembly d = stagedLift();
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("streamed $00:818F $00:2122 CGDATA Cgram from $00:9200 bytes 16 times 1 at $00-$07 in palette depth none\n"),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find("streamed $00:84C8 $00:2118 VMDATAL Vram from $7F:0800 bytes 16 times 1 at $"),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find(" in unshown depth none\n"), std::string::npos);
}

TEST(RomLandedFiles, TheLandingTreeStillAssemblesToItsImage) {
  const CartridgeDisassembly d = landingLift();
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, landingImage());
}

TEST(RomAssets, TheInstructionsTextDoesNotChange) {
  const std::vector<std::uint8_t> rom = liftingImage();
  const CartridgeDisassembly with = lifted(rom);
  const CartridgeDisassembly without = disassembleWithoutSound(rom);
  // Without a run the code's own word lifts what it proves: the six files the
  // sixteen starts declare, less the fill, the copy, the read-back and the
  // refusals.
  EXPECT_EQ(without.assets.size(), 6u) << renderManifest(without);
  for (const AssetFile& asset : without.assets) {
    EXPECT_EQ(asset.kind, MovedKind::Proven) << asset.file;
  }
  const std::string lifted0 = renderRegion(regionNamed(with, "bank_00.asm"), with);
  const std::string plain0 = renderRegion(regionNamed(without, "bank_00.asm"), without);
  // The reset routine runs from $8000 to the first data run; that whole prefix
  // is identical, and only what follows — the cuts — differs.
  const std::size_t liftedData = lifted0.find("\n; ---- ");
  const std::size_t plainData = plain0.find("\n; ---- ");
  ASSERT_NE(liftedData, std::string::npos);
  ASSERT_EQ(liftedData, plainData);
  EXPECT_EQ(lifted0.substr(0, liftedData), plain0.substr(0, plainData));
  EXPECT_NE(lifted0, plain0);
}

// ---- what the code proves ------------------------------------------------------
//
// The declaring cartridge starts channel 0 four times from one stretch of code
// and, behind a button the run never presses, sets five more channels up whole;
// the cases pin that a transfer the code proves whole is lifted as a file of
// kind `proven`, that a fill, an unproven source and a table are not, that a
// proven piece and the run's piece of the same bytes are one file of the run's
// kind, that the run confirms every proven transfer it took and a
// contradiction is noted, and that the line is read back for its path.

namespace {

using examples::declaringImage;

CartridgeDisassembly declared(CartridgeRequest request = {}, bool run = true) {
  static const std::vector<std::uint8_t> rom = declaringImage();
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = run;
  request.runMasterCycles = 3u * kFrame;
  return disassembleCartridge(request);
}

}  // namespace

TEST(RomAssets, AProvenTransferIsLiftedAsItsFile) {
  const CartridgeDisassembly d = declared();
  ASSERT_EQ(d.assets.size(), 5u) << renderManifest(d);
  struct Expected {
    const char* file;
    RegisterClass cls;
    MovedKind kind;
    Address first;
    std::size_t bytes;
  };
  // The 48 bytes at `$9100` are proven by channel 1's routine, and the run
  // sent sixteen of them on channel 7: one file, the run's kind.
  const Expected expected[] = {
      {"vram/00_9000.bin", RegisterClass::Vram, MovedKind::Dma, 0x009000u, 32},
      {"vram/00_9040.bin", RegisterClass::Vram, MovedKind::Dma, 0x009040u, 16},
      {"vram/00_9100.bin", RegisterClass::Vram, MovedKind::Dma, 0x009100u, 48},
      {"cgram/00_9200.pal", RegisterClass::Cgram, MovedKind::Dma, 0x009200u, 16},
      {"oam/00_9300.oam", RegisterClass::Oam, MovedKind::Proven, 0x009300u, 544},
  };
  const std::vector<std::uint8_t> rom = declaringImage();
  for (std::size_t i = 0; i < 5; ++i) {
    const AssetFile& asset = d.assets[i];
    EXPECT_EQ(asset.file, expected[i].file);
    EXPECT_EQ(asset.classes, std::vector<RegisterClass>{expected[i].cls}) << asset.file;
    EXPECT_EQ(asset.kind, expected[i].kind) << asset.file;
    EXPECT_EQ(asset.first, expected[i].first) << asset.file;
    EXPECT_EQ(asset.bytes.size(), expected[i].bytes) << asset.file;
    const std::optional<std::size_t> offset = romOffset(d.board, asset.first, rom.size());
    ASSERT_TRUE(offset.has_value());
    EXPECT_TRUE(std::equal(asset.bytes.begin(), asset.bytes.end(), rom.begin() + static_cast<std::ptrdiff_t>(*offset)))
        << asset.file;
  }
  // The run confirmed the five it took, so nothing is noted.
  EXPECT_TRUE(d.notes.empty()) << d.notes.front();
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("asset    oam/00_9300.oam Oam as proven from $00:9300 bytes 544\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("asset    vram/00_9100.bin Vram as dma from $00:9100 bytes 48\n"), std::string::npos)
      << "the proven piece joins the run's, and the file is the run's kind";
  EXPECT_NE(manifest.find("asset    vram/00_9000.bin Vram as dma from $00:9000 bytes 32\n"), std::string::npos);
  const std::string bank0 = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank0.find("\n; ---- $00:9300-$00:951F: 544 bytes a transfer the code sets up to carry to OAMDATA, in oam/00_9300.oam\n"
                       "        INCBIN \"oam/00_9300.oam\", 0, 544\n"),
            std::string::npos)
      << bank0;
  EXPECT_NE(bank0.find("\n; ---- $00:9100-$00:912F: 48 bytes a transfer carried to VMDATAL, in vram/00_9100.bin\n"),
            std::string::npos)
      << bank0;
}

TEST(RomAssets, WhatTheCodeDoesNotProveWholeIsNotLifted) {
  const CartridgeDisassembly d = declared();
  for (const AssetFile& asset : d.assets) {
    EXPECT_NE(asset.first, 0x009080u) << "a transfer set up whole and never started";
    EXPECT_NE(asset.first, 0x009600u) << "a fill";
    EXPECT_NE(asset.first, 0x009700u) << "a table, whose count is not a length";
    EXPECT_NE(asset.first, 0x009800u) << "a source the code does not prove";
  }
  EXPECT_TRUE(d.notes.empty());
}

TEST(RomAssets, WithoutARunEveryProvenTransferIsLifted) {
  const CartridgeDisassembly d = declared({}, false);
  ASSERT_EQ(d.assets.size(), 5u) << renderManifest(d);
  for (const AssetFile& asset : d.assets) {
    EXPECT_EQ(asset.kind, MovedKind::Proven) << asset.file;
  }
  // Channel 7's sixteen bytes lie inside channel 1's forty-eight: one file.
  const AssetFile* block = assetNamed(d, "vram/00_9100.bin");
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(block->bytes.size(), 48u);
  EXPECT_EQ(assetNamed(d, "vram/00_9120.bin"), nullptr);
  // Without a run and without a manifest, nothing names a form: bytes.
  const AssetFile* palette = assetNamed(d, "cgram/00_9200.bin");
  ASSERT_NE(palette, nullptr) << renderManifest(d);
  ASSERT_EQ(palette->bytes.size(), 16u);
  EXPECT_EQ(palette->bytes[0], 0xE0u) << "read downward from $920F, lifted in image order";
  EXPECT_TRUE(d.notes.empty());
}

TEST(RomAssets, AProvenTransferTheRunContradictsIsNotedAndTheRunsRangeIsLifted) {
  // A range read back as an earlier run's record: the same start, a shorter
  // count. The code's word and the run's stand beside each other, and the
  // run's is the file — sixteen bytes, not the thirty-two the proof would add.
  CartridgeRequest request;
  request.moved = {MovedRange{.site = 0x008025u,
                              .channel = 0,
                              .toRegister = true,
                              .registerAddress = 0x002118u,
                              .registerName = "VMDATAL",
                              .registerClass = RegisterClass::Vram,
                              .memory = 0x009000u,
                              .step = MovedStep::Increment,
                              .bytes = 16,
                              .kind = MovedKind::Dma,
                              .times = 1}};
  const CartridgeDisassembly d = declared(request, false);
  const AssetFile* tileset = assetNamed(d, "vram/00_9000.bin");
  ASSERT_NE(tileset, nullptr);
  EXPECT_EQ(tileset->kind, MovedKind::Dma);
  EXPECT_EQ(tileset->bytes.size(), 16u);
  EXPECT_TRUE(anyNote(d, "dma $00:8007 channel 0: the code proves $00:9000 increment bytes 32; "
                         "the run moved $00:9000 increment bytes 16"))
      << (d.notes.empty() ? std::string("no notes") : d.notes.front());
  EXPECT_EQ(assetNamed(d, "vram/00_9040.bin")->kind, MovedKind::Proven) << "the others are untouched";
}

TEST(RomAssets, AProvenFilesPathSurvivesAndAnOrphanIsDropped) {
  CartridgeRequest request;
  request.assets = {ManifestAsset{.file = "oam/sprites.bin", .first = 0x009300u, .bytes = 544,
                                  .classes = {RegisterClass::Oam}, .also = {}, .kind = MovedKind::Proven},
                    ManifestAsset{.file = "oam/gone.bin", .first = 0x009500u, .bytes = 5,
                                  .classes = {RegisterClass::Oam}, .also = {}, .kind = MovedKind::Proven}};
  const CartridgeDisassembly d = declared(request);
  // The name is the person's; the extension is the form's, and the change is said.
  EXPECT_NE(assetNamed(d, "oam/sprites.oam"), nullptr) << renderManifest(d);
  EXPECT_EQ(assetNamed(d, "oam/00_9300.oam"), nullptr);
  EXPECT_NE(renderRegion(regionNamed(d, "bank_00.asm"), d).find("        INCBIN \"oam/sprites.oam\", 0, 544\n"),
            std::string::npos);
  EXPECT_TRUE(anyNote(d, "asset oam/sprites.bin is written as oam/sprites.oam: the extension is the form's"));
  EXPECT_TRUE(anyNote(d, "asset oam/gone.bin at $00:9500 names no range this run lifted; dropped"));
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(d), error);
  ASSERT_TRUE(input.has_value()) << error;
  const auto sprites = std::find_if(input->assets.begin(), input->assets.end(),
                                    [](const ManifestAsset& a) { return a.file == "oam/sprites.oam"; });
  ASSERT_NE(sprites, input->assets.end());
  EXPECT_EQ(sprites->kind, MovedKind::Proven);
}

TEST(RomAssets, TheProvenTreeStillAssemblesToItsImage) {
  const CartridgeDisassembly d = declared();
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, declaringImage());
}

// ---- the forms ---------------------------------------------------------------
//
// The drawing cartridge sends one of everything an editable form has a grammar
// for; the cases pin which form each lifted file is written in, what a tile
// sheet carries, what a table is written under, the previews beside a source
// and a Mode 7 file, the new manifest lines, and that the tree still assembles.

namespace {

using examples::drawingImage;

CartridgeDisassembly drawingLift(CartridgeRequest request = {}) {
  static const std::vector<std::uint8_t> rom = drawingImage();
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 4u * kFrame;
  return disassembleCartridge(request);
}

std::string textOf(const std::vector<std::uint8_t>& bytes) { return std::string(bytes.begin(), bytes.end()); }

}  // namespace

TEST(RomLandedFiles, EachFileIsWrittenInItsFormAndGivesItsBytesBack) {
  const CartridgeDisassembly d = drawingLift();
  std::vector<std::string> files;
  for (const AssetFile& asset : d.assets) files.push_back(asset.file);
  EXPECT_EQ(files, (std::vector<std::string>{
                       "tiles/00_9000.png",    // four bits a pixel, three tiles and a half
                       "tiles/00_9100.png",    // two bits a pixel
                       "tiles/00_9200.png",    // the sprite sheet
                       "cgram/00_9300.pal",    // the palette
                       "maps/00_9400.map",     // BG1's screen
                       "oam/00_9C00.oam",      // the sprite table
                       "hdma/00_A400.hdma",    // the direct table
                       "hdma/00_A410.hdma",    // the indirect table
                       "hdma/00_A420.bin",     // the block its entries point at: data, not a table
                       "staged/00_A500.bin",   // a source a routine built its data from: the blob sent to the tiles
                       "staged/00_A520.bin",   // the blob sent to the palette
                       "staged/00_A540.bin",   // the blob of two parts
                       "staged/00_A560.bin",   // the blob of eight
                       "staged/00_A580.bin",   // and of twenty-four, sent with it
                       "staged/00_A5A0.bin",   // the two blobs of sixteen
                       "staged/00_A5B0.bin",
                       "staged/00_A5C0.bin",   // the blob of two parts sent at two depths
                       "staged/00_A5E0.bin",   // the eight bytes after twenty-four the routine cleared
                       "staged/00_A5E8.bin",   // two bytes of every summed byte
                       "staged/00_A5F4.bin",   // and the third
                       "vram/00_A600.bin",     // the Mode 7 block
                   }))
      << renderManifest(d);
  EXPECT_EQ(refusals(d.notes), std::vector<std::string>{});
  for (const AssetFile& asset : d.assets) {
    const std::string extension = asset.file.substr(asset.file.find_last_of('.') + 1);
    formats::Bytes back;
    if (extension == "png") back = formats::decodeTiles(asset.written);
    else if (extension == "pal") back = formats::decodePalette(textOf(asset.written));
    else if (extension == "map") back = formats::decodeTilemap(textOf(asset.written));
    else if (extension == "oam") back = formats::decodeOam(textOf(asset.written));
    else if (extension == "hdma") back = formats::decodeHdma(textOf(asset.written));
    else back.bytes = asset.written;
    ASSERT_TRUE(back.ok()) << asset.file << ": " << back.error;
    ASSERT_GE(back.bytes.size(), asset.bytes.size()) << asset.file;
    EXPECT_TRUE(std::equal(asset.bytes.begin(), asset.bytes.end(), back.bytes.begin())) << asset.file;
    if (extension != "png") {
      EXPECT_EQ(back.bytes.size(), asset.bytes.size()) << asset.file;
    }
  }
}

TEST(RomLandedFiles, ATileSheetCarriesItsDepthAndTheRunsPalette) {
  const CartridgeDisassembly d = drawingLift();
  const AssetFile* fourBit = assetNamed(d, "tiles/00_9000.png");
  const AssetFile* twoBit = assetNamed(d, "tiles/00_9100.png");
  const AssetFile* sprites = assetNamed(d, "tiles/00_9200.png");
  ASSERT_NE(fourBit, nullptr);
  ASSERT_NE(twoBit, nullptr);
  ASSERT_NE(sprites, nullptr);
  EXPECT_EQ(fourBit->depth, 4u);
  EXPECT_EQ(twoBit->depth, 2u);
  EXPECT_EQ(sprites->depth, 4u);
  // Palette 0 of the depth, as the run held it: sixteen grays, five bits
  // spread to eight, the top bit of entry five ignored.
  ASSERT_EQ(fourBit->palette.size(), 16u * 4u);
  for (std::size_t i = 0; i < 16; ++i) {
    const std::uint8_t level = static_cast<std::uint8_t>((i << 3) | (i >> 2));
    EXPECT_EQ(fourBit->palette[4u * i], level) << i;
    EXPECT_EQ(fourBit->palette[4u * i + 1u], level) << i;
    EXPECT_EQ(fourBit->palette[4u * i + 2u], level) << i;
    EXPECT_EQ(fourBit->palette[4u * i + 3u], 255u) << i;
  }
  ASSERT_EQ(twoBit->palette.size(), 4u * 4u);
  EXPECT_EQ(twoBit->palette[4u * 3u], 3u << 3 | 0u);
  // The sprite sheet's is entries 128–143, which the run never wrote: black.
  ASSERT_EQ(sprites->palette.size(), 16u * 4u);
  for (std::size_t i = 0; i < 16; ++i) EXPECT_EQ(sprites->palette[4u * i], 0u) << i;
  // The PNG on disk says the same.
  const formats::PngImage image = formats::decodePng(fourBit->written);
  ASSERT_TRUE(image.ok()) << image.error;
  EXPECT_EQ(image.image.bitDepth, 4u);
  EXPECT_EQ(image.image.palette, fourBit->palette);
  EXPECT_EQ(image.image.width, 32u) << "as wide as its tiles: three and a half is four";
  EXPECT_EQ(image.image.height, 8u) << "on one row";
  // A file the palette RAM colors the other way stays exact: every other
  // entry of the sprite palette is one color, and every pixel keeps its index.
  const formats::Bytes back = formats::decodeTiles(sprites->written);
  ASSERT_TRUE(back.ok());
  EXPECT_TRUE(std::equal(sprites->bytes.begin(), sprites->bytes.end(), back.bytes.begin()));
}

TEST(RomLandedFiles, ATableIsWrittenUnderTheUnitAndTheFormItWasWalked) {
  const CartridgeDisassembly d = drawingLift();
  const AssetFile* direct = assetNamed(d, "hdma/00_A400.hdma");
  const AssetFile* indirect = assetNamed(d, "hdma/00_A410.hdma");
  const AssetFile* block = assetNamed(d, "hdma/00_A420.bin");
  ASSERT_NE(direct, nullptr);
  ASSERT_NE(indirect, nullptr);
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(direct->unit, 2u);
  EXPECT_FALSE(direct->indirect);
  EXPECT_EQ(textOf(direct->written),
            "unit 2 direct\n"
            "lines 2 $AA $BB\n"
            "lines 3 repeat $01 $02 $03 $04 $05 $06\n"
            "end\n");
  EXPECT_EQ(indirect->unit, 1u);
  EXPECT_TRUE(indirect->indirect);
  EXPECT_EQ(textOf(indirect->written),
            "unit 1 indirect\n"
            "lines 3 $A420\n"
            "lines 3 repeat $A421\n"
            "end\n");
  EXPECT_EQ(block->written, block->bytes);
  EXPECT_EQ(block->unit, 1u);
}

TEST(RomLandedFiles, TheWalkedAndPreviewLinesAreWrittenAndAreKnownKinds) {
  const CartridgeDisassembly d = drawingLift();
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("walked   $00:81CC channel 1 memory $00:A400 bytes 11 as table unit 2 direct times "),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find("walked   $00:81CC channel 2 memory $00:A410 bytes 7 as table unit 1 indirect times "),
            std::string::npos);
  EXPECT_NE(manifest.find("walked   $00:81CC channel 2 memory $00:A420 bytes 4 as indirect unit 1 indirect times "),
            std::string::npos);
  EXPECT_NE(manifest.find("preview  staged/00_A500-tiles.png of staged/00_A500.bin as tiles contents 1\n"),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find("preview  staged/00_A520-palette.pal of staged/00_A520.bin as palette contents 1\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("preview  staged/00_A540-tiles.png of staged/00_A540.bin as tiles contents 2\n"),
            std::string::npos);
  EXPECT_NE(manifest.find("preview  vram/00_A600-tiles.png of vram/00_A600.bin as mode7-tiles\n"), std::string::npos);
  EXPECT_NE(manifest.find("preview  vram/00_A600-map.map of vram/00_A600.bin as mode7-map\n"), std::string::npos);
  EXPECT_NE(manifest.find("landed   $00:8070 channel 0 memory $00:9100 bytes 64 as dma at $5000-$501F in tiles3 times 1 depth 2\n"),
            std::string::npos);
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(manifest, error);
  ASSERT_TRUE(input.has_value()) << error;
  EXPECT_TRUE(parseManifest("walked   $00:81A8 channel 1 memory $00:A400 bytes 11 as table unit 2 direct times 60\n", error)
                  .has_value())
      << error;
  EXPECT_TRUE(parseManifest("preview  vram/x-map.map of vram/x.bin as mode7-map\n", error).has_value()) << error;
  EXPECT_TRUE(parseManifest("preview  staged/x-tiles.png of staged/x.bin as tiles contents 3\n", error).has_value())
      << error;
  EXPECT_FALSE(parseManifest("walk     $00:81A8\n", error).has_value());
}

namespace {

const PreviewFile* previewNamed(const CartridgeDisassembly& d, std::string_view file) {
  for (const PreviewFile& preview : d.previews) {
    if (preview.file == file) return &preview;
  }
  return nullptr;
}

std::vector<std::string> previewFiles(const CartridgeDisassembly& d) {
  std::vector<std::string> files;
  for (const PreviewFile& preview : d.previews) files.push_back(preview.file);
  return files;
}

}  // namespace

TEST(RomLandedFiles, APreviewIsWrittenPerSourceAndFormBesideItsSource) {
  const CartridgeDisassembly d = drawingLift();
  EXPECT_EQ(previewFiles(d), (std::vector<std::string>{
                                 "staged/00_A500-tiles.png",    // the blob sent to the tiles
                                 "staged/00_A520-palette.pal",  // the blob sent to the palette
                                 "staged/00_A540-tiles.png",    // the blob of two parts: one sheet of both
                                 "staged/00_A580-tiles.png",    // the blob of twenty-four owns the content it shared
                                 "staged/00_A5A0-tiles.png",    // of the two blobs of sixteen, the lower address
                                 "staged/00_A5C0-tiles.png",    // the blob sent at two depths: one sheet at the deeper
                                 "staged/00_A5E8-tiles.png",    // the blob two of every summed byte's three came from
                                 "vram/00_A600-tiles.png",      // the Mode 7 block
                                 "vram/00_A600-map.map",
                             }))
      << renderManifest(d);
  // The first blob's content went to tiles: an indexed PNG of the thirty-two
  // bytes it was unpacked into, at BG1's depth, the palette the run held, one
  // tile wide.
  const PreviewFile* tiles = previewNamed(d, "staged/00_A500-tiles.png");
  ASSERT_NE(tiles, nullptr);
  EXPECT_EQ(tiles->of, "staged/00_A500.bin");
  EXPECT_EQ(tiles->form, "tiles");
  EXPECT_EQ(tiles->contents, 1u);
  const formats::PngImage one = formats::decodePng(tiles->written);
  ASSERT_TRUE(one.ok()) << one.error;
  EXPECT_EQ(one.image.bitDepth, 4u);
  EXPECT_EQ(one.image.width, 8u) << "one 4bpp tile";
  const formats::Bytes unpacked = formats::decodeTiles(tiles->written);
  ASSERT_TRUE(unpacked.ok()) << unpacked.error;
  ASSERT_EQ(unpacked.bytes.size(), 32u);
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(unpacked.bytes[i], 0x11u * (i / 8u + 1u)) << i;
  // The second blob's went to the palette.
  const PreviewFile* palette = previewNamed(d, "staged/00_A520-palette.pal");
  ASSERT_NE(palette, nullptr);
  EXPECT_EQ(palette->of, "staged/00_A520.bin");
  EXPECT_EQ(palette->form, "palette");
  EXPECT_EQ(palette->contents, 1u);
  const formats::Bytes words = formats::decodePalette(textOf(palette->written));
  ASSERT_TRUE(words.ok());
  ASSERT_EQ(words.bytes.size(), 32u);
  EXPECT_EQ(words.bytes[0], 0x1Fu);
  EXPECT_EQ(words.bytes[4], 0x7Cu);
  // The Mode 7 block: its odd bytes as an 8-bit sheet, its even bytes as
  // tile numbers thirty-two a line; neither counts contents.
  const PreviewFile* mode7Tiles = previewNamed(d, "vram/00_A600-tiles.png");
  ASSERT_NE(mode7Tiles, nullptr);
  EXPECT_EQ(mode7Tiles->form, "mode7-tiles");
  EXPECT_EQ(mode7Tiles->contents, 0u);
  const formats::PngImage sheet = formats::decodePng(mode7Tiles->written);
  ASSERT_TRUE(sheet.ok()) << sheet.error;
  EXPECT_EQ(sheet.image.bitDepth, 8u);
  EXPECT_EQ(sheet.image.indices[0], static_cast<std::uint8_t>((1u * 71u + 3u) & 0xFFu)) << "the first odd byte";
  EXPECT_EQ(sheet.image.indices[1], static_cast<std::uint8_t>((3u * 71u + 3u) & 0xFFu));
  const PreviewFile* mode7Map = previewNamed(d, "vram/00_A600-map.map");
  ASSERT_NE(mode7Map, nullptr);
  EXPECT_EQ(mode7Map->form, "mode7-map");
  EXPECT_EQ(mode7Map->contents, 0u);
  EXPECT_EQ(textOf(mode7Map->written).substr(0, 12), "$00 $01 $02 ");
  EXPECT_EQ(std::count(mode7Map->written.begin(), mode7Map->written.end(), '\n'), 2) << "sixty-four entries, two rows";
  // Nothing is placed twice: a preview is not a source.
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.placedTwice, 0u);
}

TEST(RomLandedFiles, ASourcesContentsOfOneFormCombineInTheOrderCarried) {
  const CartridgeDisassembly d = drawingLift();
  // The blob of two parts was unpacked a part at a time into one buffer and
  // each part sent to the tiles: two contents, one sheet, the first part's
  // tile then the second's.
  const PreviewFile* both = previewNamed(d, "staged/00_A540-tiles.png");
  ASSERT_NE(both, nullptr);
  EXPECT_EQ(both->contents, 2u);
  const formats::PngImage image = formats::decodePng(both->written);
  ASSERT_TRUE(image.ok()) << image.error;
  EXPECT_EQ(image.image.width, 16u) << "two tiles side by side";
  EXPECT_EQ(image.image.height, 8u);
  const formats::Bytes back = formats::decodeTiles(both->written);
  ASSERT_TRUE(back.ok()) << back.error;
  ASSERT_EQ(back.bytes.size(), 64u);
  const std::uint8_t first[4] = {0x12u, 0x34u, 0x56u, 0x78u};
  const std::uint8_t second[4] = {0x9Au, 0xBCu, 0xDEu, 0xF0u};
  for (std::size_t i = 0; i < 32; ++i) {
    EXPECT_EQ(back.bytes[i], first[i / 8u]) << i;
    EXPECT_EQ(back.bytes[32u + i], second[i / 8u]) << i;
  }
}

TEST(RomLandedFiles, AContentBelongsToTheSourceThatSuppliedMostOfIt) {
  const CartridgeDisassembly d = drawingLift();
  // Twenty-four bytes from one blob and eight from another were sent
  // together: the content is the first blob's, whose bytes are three of its
  // four, and the second blob — at the lower address, so first by address —
  // has no preview.
  const PreviewFile* most = previewNamed(d, "staged/00_A580-tiles.png");
  ASSERT_NE(most, nullptr) << renderManifest(d);
  EXPECT_EQ(most->contents, 1u);
  EXPECT_EQ(previewNamed(d, "staged/00_A560-tiles.png"), nullptr);
  const formats::Bytes back = formats::decodeTiles(most->written);
  ASSERT_TRUE(back.ok()) << back.error;
  ASSERT_EQ(back.bytes.size(), 32u);
  EXPECT_EQ(back.bytes[0], 0x21u);
  EXPECT_EQ(back.bytes[23], 0x65u);
  EXPECT_EQ(back.bytes[24], 0x87u) << "the eight bytes the other blob supplied are in the picture";
  // Sixteen from each of two blobs: equal shares go to the lower address.
  const PreviewFile* lower = previewNamed(d, "staged/00_A5A0-tiles.png");
  ASSERT_NE(lower, nullptr);
  EXPECT_EQ(lower->contents, 1u);
  EXPECT_EQ(previewNamed(d, "staged/00_A5B0-tiles.png"), nullptr);
  const formats::Bytes tied = formats::decodeTiles(lower->written);
  ASSERT_TRUE(tied.ok());
  ASSERT_EQ(tied.bytes.size(), 32u);
  EXPECT_EQ(tied.bytes[0], 0xA9u);
  EXPECT_EQ(tied.bytes[16], 0xEDu);
  // Twenty-four bytes the routine cleared itself and eight from a blob: the
  // routine made more of the content than the blob did, so it is the
  // routine's and the blob shows nothing.
  EXPECT_EQ(previewNamed(d, "staged/00_A5E0-tiles.png"), nullptr) << renderManifest(d);
  // Every byte of the summed buffer came from three image bytes, two in one
  // blob and one in another, at the higher address: byte by byte the first
  // blob holds the most of the origin, so the content is its.
  const PreviewFile* summed = previewNamed(d, "staged/00_A5E8-tiles.png");
  ASSERT_NE(summed, nullptr) << renderManifest(d);
  EXPECT_EQ(summed->contents, 1u);
  EXPECT_EQ(previewNamed(d, "staged/00_A5F4-tiles.png"), nullptr);
  const formats::Bytes sums = formats::decodeTiles(summed->written);
  ASSERT_TRUE(sums.ok());
  ASSERT_EQ(sums.bytes.size(), 32u);
  EXPECT_EQ(sums.bytes[0], 0x03u);
  EXPECT_EQ(sums.bytes[7], 0x88u);
  // Every source is still lifted: a source without a preview is a file all the same.
  EXPECT_NE(assetNamed(d, "staged/00_A560.bin"), nullptr);
  EXPECT_NE(assetNamed(d, "staged/00_A5B0.bin"), nullptr);
  EXPECT_NE(assetNamed(d, "staged/00_A5E0.bin"), nullptr);
}

TEST(RomLandedFiles, ContentsOfTwoDepthsShareOneSheetAtTheDeeper) {
  const CartridgeDisassembly d = drawingLift();
  // The blob's first part went to BG3's name base at two bits — two tiles —
  // and its second to BG1's at four — one tile: one sheet of three 4bpp
  // tiles, the two-bit tiles' planes above their own zero, with the palette
  // of the four-bit content.
  const PreviewFile* sheet = previewNamed(d, "staged/00_A5C0-tiles.png");
  ASSERT_NE(sheet, nullptr) << renderManifest(d);
  EXPECT_EQ(sheet->contents, 2u);
  const formats::PngImage image = formats::decodePng(sheet->written);
  ASSERT_TRUE(image.ok()) << image.error;
  EXPECT_EQ(image.image.bitDepth, 4u);
  EXPECT_EQ(image.image.width, 24u) << "three tiles";
  EXPECT_EQ(image.image.height, 8u);
  const AssetFile* fourBit = assetNamed(d, "tiles/00_9000.png");
  ASSERT_NE(fourBit, nullptr);
  EXPECT_EQ(image.image.palette, fourBit->palette) << "palette 0 of four bits, as the run held it";
  const formats::Bytes back = formats::decodeTiles(sheet->written);
  ASSERT_TRUE(back.ok()) << back.error;
  ASSERT_EQ(back.bytes.size(), 96u);
  const std::uint8_t first[4] = {0x0Au, 0x0Bu, 0x0Cu, 0x0Du};
  const std::uint8_t second[4] = {0x1Eu, 0x2Fu, 0x3Au, 0x4Bu};
  for (std::size_t i = 0; i < 16; ++i) {
    EXPECT_EQ(back.bytes[i], first[i / 8u]) << i << ": the first two-bit tile's planes 0 and 1";
    EXPECT_EQ(back.bytes[16u + i], 0u) << i << ": its planes 2 and 3";
    EXPECT_EQ(back.bytes[32u + i], first[2u + i / 8u]) << i << ": the second two-bit tile";
    EXPECT_EQ(back.bytes[48u + i], 0u) << i;
  }
  for (std::size_t i = 0; i < 32; ++i) EXPECT_EQ(back.bytes[64u + i], second[i / 8u]) << i << ": the four-bit tile whole";
}

TEST(RomLandedFiles, TheBankFileIncludesAnEncodedFileWithItsLength) {
  const CartridgeDisassembly d = drawingLift();
  const std::string bank = renderRegion(regionNamed(d, "bank_00.asm"), d);
  EXPECT_NE(bank.find("        INCBIN \"tiles/00_9000.png\", 0, 112\n"), std::string::npos) << bank;
  EXPECT_NE(bank.find("        INCBIN \"maps/00_9400.map\", 0, 2048\n"), std::string::npos);
  EXPECT_NE(bank.find("        INCBIN \"hdma/00_A400.hdma\", 0, 11\n"), std::string::npos);
  EXPECT_NE(bank.find("        INCBIN \"hdma/00_A420.bin\"\n"), std::string::npos) << "bytes as they are: no length";
  EXPECT_NE(bank.find("        INCBIN \"vram/00_A600.bin\"\n"), std::string::npos);
  EXPECT_EQ(bank.find("-tiles.png"), std::string::npos) << "nothing includes a preview";
}

TEST(RomLandedFiles, TheDrawingTreeStillAssemblesToItsImage) {
  const CartridgeDisassembly d = drawingLift();
  const Placement placement = placeBytes(d);
  EXPECT_EQ(placement.unplaced, 0u);
  EXPECT_EQ(placement.placedTwice, 0u);
  EXPECT_EQ(placement.image, drawingImage());
}

namespace {

using examples::imageWithNmi;

// A cartridge whose one HDMA table is walked under two units: channel 1 walks
// it to the brightness register a byte a line from the start, and the
// second frame's handler changes the channel's pattern to two bytes a line.
std::vector<std::uint8_t> twoUnitsImage() {
  std::vector<std::uint8_t> rom = imageWithNmi();
  put(rom, 0x0000u, {
      0xA9u, 0x0Fu, 0x8Du, 0x00u, 0x21u,       // $8000 INIDISP = $0F: the screen on
      0xA9u, 0x00u, 0x8Du, 0x10u, 0x43u,       // $8005 DMAP1 = $00: direct, pattern 0, a byte a line
      0xA9u, 0x00u, 0x8Du, 0x11u, 0x43u,       // $800A BBAD1 = $00: INIDISP
      0xA9u, 0x00u, 0x8Du, 0x12u, 0x43u,       // $800F A1T1 low
      0xA9u, 0x90u, 0x8Du, 0x13u, 0x43u,       // $8014 A1T1 high: $9000
      0xA9u, 0x00u, 0x8Du, 0x14u, 0x43u,       // $8019 A1B1 = $00
      0xA9u, 0x02u, 0x8Du, 0x0Cu, 0x42u,       // $801E HDMAEN = $02 (the write at $8020)
      0xA9u, 0x80u, 0x8Du, 0x00u, 0x42u,       // $8023 NMITIMEN = $80
      0x80u, 0xFEu,                            // $8028 BRA $8028
  });
  put(rom, 0x0310u, {                            // the emulation handler
      0xEEu, 0x10u, 0x00u,                     // $8310 INC !$0010
      0xADu, 0x10u, 0x00u,                     // $8313 LDA !$0010
      0xC9u, 0x02u,                            // $8316 CMP #$02
      0xD0u, 0x05u,                            // $8318 BNE $831F
      0xA9u, 0x01u, 0x8Du, 0x10u, 0x43u,       // $831A DMAP1 = $01: pattern 1, two bytes a line, from the next frame
      0xADu, 0x10u, 0x42u,                     // $831F LDA !$4210
      0x40u,                                   // $8322 RTI
  });
  put(rom, 0x1000u, {0x01u, 0x0Fu, 0x01u, 0x0Eu, 0x00u, 0x00u, 0x00u});  // $9000: two entries of one line, then the end
  return rom;
}

}  // namespace

TEST(RomLandedFiles, ATableWalkedUnderTwoUnitsIsBytesAndSaysSo) {
  static const std::vector<std::uint8_t> rom = twoUnitsImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 5u * kFrame;
  const CartridgeDisassembly d = disassembleCartridge(request);
  // Two walks of the one table, the ranges sharing bytes: one file, two units.
  std::vector<unsigned> units;
  for (const WalkedRange& walk : d.walked) {
    if (walk.memory == 0x009000u && walk.kind == MovedKind::Table &&
        std::find(units.begin(), units.end(), walk.unit) == units.end()) {
      units.push_back(walk.unit);
    }
  }
  std::sort(units.begin(), units.end());
  EXPECT_EQ(units, (std::vector<unsigned>{1u, 2u})) << renderManifest(d);
  const AssetFile* table = assetNamed(d, "hdma/00_9000.bin");
  ASSERT_NE(table, nullptr) << renderManifest(d);
  EXPECT_EQ(table->written, table->bytes);
  EXPECT_EQ(assetNamed(d, "hdma/00_9000.hdma"), nullptr);
  EXPECT_TRUE(anyNote(d, "hdma/00_9000.bin: the engine walked it under two units; written as bytes"))
      << (d.notes.empty() ? std::string("no notes") : d.notes.front());
}

// ---- the samples' listening copies ------------------------------------------------
//
// The drawing cartridge's sound program keys two voices on: one on a sample the
// boot captures inside an uploaded block, one on a sample the program built,
// which the image holds nowhere. The cases pin where each WAV is written and
// what it holds, the `sample` line, and the numbering of a second sample at one
// address.

namespace {

CartridgeDisassembly drawingSoundLift() {
  static const std::vector<std::uint8_t> rom = drawingImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = true;
  request.observeRun = true;
  request.runMasterCycles = 4u * kFrame;
  return disassembleCartridge(request);
}

const SampleFile* sampleNamed(const CartridgeDisassembly& d, std::string_view file) {
  for (const SampleFile& sample : d.samples) {
    if (sample.file == file) return &sample;
  }
  return nullptr;
}

}  // namespace

TEST(RomSamples, ASampleTheSoundProgramsBlockHoldsIsWrittenBesideIt) {
  const CartridgeDisassembly d = drawingSoundLift();
  ASSERT_EQ(d.samples.size(), 2u) << renderManifest(d);
  const SampleFile* uploaded = sampleNamed(d, "apu/driver-0308.wav");
  ASSERT_NE(uploaded, nullptr) << renderManifest(d);
  EXPECT_EQ(uploaded->start, 0x0308u);
  EXPECT_EQ(uploaded->loop, 0x0311u);
  EXPECT_EQ(uploaded->bytes.size(), 18u);
  EXPECT_EQ(uploaded->in, "apu/driver.asm");
  ASSERT_TRUE(uploaded->romOffset.has_value());
  EXPECT_EQ(*uploaded->romOffset, 0x2788u) << "eight bytes into the block uploaded from $A780";
  EXPECT_EQ(uploaded->times, 1u);
  const formats::Bytes wav = formats::encodeBrrWav(uploaded->bytes);
  ASSERT_TRUE(wav.ok()) << wav.error;
  EXPECT_EQ(uploaded->written, wav.bytes) << "the machine's own decode";
  EXPECT_EQ(uploaded->written.size(), 44u + 32u * 4u);
}

TEST(RomSamples, ASampleTheImageHoldsNowhereIsWrittenUnderSamples) {
  const CartridgeDisassembly d = drawingSoundLift();
  const SampleFile* built = sampleNamed(d, "apu/samples/0330.wav");
  ASSERT_NE(built, nullptr) << renderManifest(d);
  EXPECT_EQ(built->start, 0x0330u);
  EXPECT_EQ(built->loop, 0x0330u);
  EXPECT_FALSE(built->romOffset.has_value());
  EXPECT_TRUE(built->in.empty());
  EXPECT_EQ(built->written, formats::encodeBrrWav(built->bytes).bytes);
}

TEST(RomSamples, TheSampleLineIsWrittenAndIsAKnownKind) {
  const CartridgeDisassembly d = drawingSoundLift();
  const std::string manifest = renderManifest(d);
  EXPECT_NE(manifest.find("sample   apu/driver-0308.wav of $0308 bytes 18 loop $0311 in apu/driver.asm at $002788 times 1\n"),
            std::string::npos) << manifest;
  EXPECT_NE(manifest.find("sample   apu/samples/0330.wav of $0330 bytes 18 loop $0330 unplaced times 1\n"),
            std::string::npos) << manifest;
  std::string error;
  EXPECT_TRUE(parseManifest(manifest, error).has_value()) << error;
  EXPECT_TRUE(parseManifest("sample   apu/x-0308.wav of $0308 bytes 18 loop $0311 unplaced times 3\n", error).has_value())
      << error;
  EXPECT_FALSE(parseManifest("sampled  apu/x-0308.wav\n", error).has_value());
}

TEST(RomSamples, WithoutTheSoundCaptureTheBankFileHoldsTheBytes) {
  const CartridgeDisassembly d = drawingLift();
  const SampleFile* uploaded = sampleNamed(d, "apu/bank_00-0308.wav");
  ASSERT_NE(uploaded, nullptr) << renderManifest(d);
  EXPECT_EQ(uploaded->in, "bank_00.asm");
  ASSERT_TRUE(uploaded->romOffset.has_value());
  EXPECT_EQ(*uploaded->romOffset, 0x2788u);
  EXPECT_NE(renderManifest(d).find("sample   apu/bank_00-0308.wav of $0308 bytes 18 loop $0311 in bank_00.asm at $002788 times 1\n"),
            std::string::npos) << renderManifest(d);
}

TEST(RomSamples, ASecondSampleAtOneAddressTakesANumber) {
  // The program goes on after the key-on: it rewrites the built sample's
  // second byte and keys both voices on again, so the address $0330 names two
  // samples the image holds nowhere.
  std::vector<std::uint8_t> rom = drawingImage();
  put(rom, 0x2758u, {
      0xE8u, 0x11u, 0xC5u, 0x31u, 0x03u,  // $0258 MOV A,#$11 / MOV !$0331,A
      0x8Fu, 0x03u, 0xF3u,                // $025D KON = $03 again
      0x2Fu, 0xFEu,                       // $0260 BRA $0260
  });
  rom[0x024Bu] = 0x62u;  // CPX #$62 at $824A: the program is 98 bytes now
  rom[0x0261u] = 0x63u;  // LDA #$63 at $8260: the next block's index is two past its last
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = true;
  request.observeRun = true;
  request.runMasterCycles = 4u * kFrame;
  const CartridgeDisassembly d = disassembleCartridge(request);
  std::vector<std::string> files;
  for (const SampleFile& sample : d.samples) files.push_back(sample.file);
  EXPECT_EQ(files, (std::vector<std::string>{"apu/driver-0308.wav", "apu/samples/0330.wav", "apu/samples/0330-2.wav"}))
      << renderManifest(d);
  const SampleFile* uploaded = sampleNamed(d, "apu/driver-0308.wav");
  ASSERT_NE(uploaded, nullptr);
  EXPECT_EQ(uploaded->times, 2u);
}

TEST(RomSamples, TheProjectWritesEveryWav) {
  const CartridgeDisassembly d = drawingSoundLift();
  const std::filesystem::path directory = std::filesystem::temp_directory_path() / "snaggletooth-samples-test";
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  std::string error;
  ASSERT_TRUE(writeProject(d, directory, error)) << error;
  ASSERT_EQ(d.samples.size(), 2u);
  for (const SampleFile& sample : d.samples) {
    std::ifstream in(directory / sample.file, std::ios::binary);
    ASSERT_TRUE(in.is_open()) << sample.file;
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    EXPECT_EQ(bytes, sample.written) << sample.file;
  }
  std::filesystem::remove_all(directory, ec);
}

// ---- the board's cartridges ------------------------------------------------------
//
// The two cartridges the pages' board examples come from, each run for three
// frames: one reads, sends and calls through a LoROM save window with no save
// behind it, the other calls into a DSP board's lower half.

// On a board with no save the window is the image: the call into it is the
// repeated-half stop, and the transfer through it is lifted as the image range
// at its home. A run with no button down never takes the call.
TEST(RomDisasm, TheBareWindowCartridgeReadsSendsAndCallsThroughItsWindow) {
  const std::vector<std::uint8_t> rom = examples::bareWindowImage();
  const CartridgeDisassembly d = lifted(rom);
  EXPECT_EQ(d.board.map, CartridgeMap::LoRom);
  EXPECT_EQ(d.board.coprocessor, Coprocessor::None);
  EXPECT_EQ(d.board.saveRamBytes, 0u);
  ASSERT_EQ(d.stops.size(), 1u) << renderManifest(d);
  EXPECT_EQ(d.stops[0].address, 0x00803Eu);
  EXPECT_NE(d.stops[0].reason.find("the target $70:1340 is a LoROM bank's lower half, which repeats $70:9340"),
            std::string::npos)
      << d.stops[0].reason;
  ASSERT_EQ(d.assets.size(), 1u) << renderManifest(d);
  EXPECT_EQ(d.assets[0].file, "vram/00_9300.bin");
  EXPECT_EQ(d.assets[0].first, 0x009300u);
  EXPECT_EQ(d.assets[0].romOffset, 0x1300u);
  ASSERT_EQ(d.assets[0].bytes.size(), 32u);
  EXPECT_TRUE(std::equal(d.assets[0].bytes.begin(), d.assets[0].bytes.end(), rom.begin() + 0x1300));
  const std::string text = renderManifest(d);
  EXPECT_NE(text.find("map      LoROM\nsave     0\nchip     none\n"), std::string::npos);
  EXPECT_EQ(text.find("\nran "), std::string::npos) << "the run did not take the call";
  const Line* stp = codeLineAt(regionNamed(d, "bank_00.asm").listing, 0x008042u);
  ASSERT_NE(stp, nullptr);
  EXPECT_EQ(stp->instruction.text, "STP");
}

// On a coprocessor's board the half is the chip's: the call into it and the jump
// into the expansion area are stops naming what each target is, and a run with
// no button down takes neither.
TEST(RomDisasm, TheChipHalfCartridgeCallsIntoTheChipsHalf) {
  const std::vector<std::uint8_t> rom = examples::chipHalfImage();
  const CartridgeDisassembly d = lifted(rom);
  EXPECT_EQ(d.board.coprocessor, Coprocessor::Dsp);
  EXPECT_EQ(d.board.saveRamBytes, 0u);
  ASSERT_EQ(d.stops.size(), 2u) << renderManifest(d);
  EXPECT_EQ(d.stops[0].address, 0x008016u);
  EXPECT_NE(d.stops[0].reason.find("the target $60:1000 is the coprocessor's, not in the image"), std::string::npos)
      << d.stops[0].reason;
  EXPECT_EQ(d.stops[1].address, 0x00801Au);
  EXPECT_NE(d.stops[1].reason.find("the target $20:6000 is the expansion area, not in the image"), std::string::npos)
      << d.stops[1].reason;
  EXPECT_TRUE(d.assets.empty());
  const std::string text = renderManifest(d);
  EXPECT_NE(text.find("map      LoROM\nsave     0\nchip     DSP\n"), std::string::npos);
  EXPECT_EQ(text.find("\nran "), std::string::npos) << "the run took neither the call nor the jump";
  const Line* stp = codeLineAt(regionNamed(d, "bank_00.asm").listing, 0x00801Eu);
  ASSERT_NE(stp, nullptr);
  EXPECT_EQ(stp->instruction.text, "STP");
}

// ---- what the toolkit ran ---------------------------------------------------

namespace {

// The `enumerating` cartridge with a run of one second, disassembled once.
const CartridgeDisassembly& enumeratingLift() {
  static const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  static const CartridgeDisassembly d = [] {
    CartridgeRequest request;
    request.rom = rom;
    request.captureSound = false;
    request.observeRun = true;
    request.runMasterCycles = 21'477'272u;
    return disassembleCartridge(request);
  }();
  return d;
}

// The lines of a manifest that begin with `head`.
std::vector<std::string> linesStarting(const std::string& manifest, std::string_view head) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (at < manifest.size()) {
    const std::size_t end = manifest.find('\n', at);
    const std::string line = manifest.substr(at, end - at);
    if (line.rfind(head, 0) == 0) out.push_back(line);
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

// A cartridge that copies sixteen bytes from `$9000` to `$7E:2000` and sends
// them to VRAM, then, on a branch the run never falls through, sets up and
// starts two more transfers: the same sixteen bytes to CGRAM, and eight bytes
// from `$7E:3000`, which nothing writes, to OAM.
std::vector<std::uint8_t> provenFromWorkRamImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xE2u, 0x30u,                // $8002 SEP #$30
      0xA2u, 0x00u,                // $8004 LDX #$00
      0xBFu, 0x00u, 0x90u, 0x00u,  // $8006 LDA $00:9000,X
      0x9Fu, 0x00u, 0x20u, 0x7Eu,  // $800A STA $7E:2000,X
      0xE8u,                       // $800E INX
      0xE0u, 0x10u,                // $800F CPX #$10
      0xD0u, 0xF3u,                // $8011 BNE $8006
  });
  const auto transfer = [&](std::size_t at, std::uint8_t channel, std::uint8_t dmap, std::uint8_t bbad,
                            std::uint8_t high, std::uint8_t length) {
    const auto reg = [&](std::uint8_t offset) { return static_cast<std::uint8_t>((channel << 4) | offset); };
    put(rom, at, {
        0xA9u, dmap,   0x8Fu, reg(0), 0x43u, 0x00u,  // DMAPn
        0xA9u, bbad,   0x8Fu, reg(1), 0x43u, 0x00u,  // BBADn
        0xA9u, 0x00u,  0x8Fu, reg(2), 0x43u, 0x00u,  // A1Tn low
        0xA9u, high,   0x8Fu, reg(3), 0x43u, 0x00u,  // A1Tn high
        0xA9u, 0x7Eu,  0x8Fu, reg(4), 0x43u, 0x00u,  // A1Bn = $7E
        0xA9u, length, 0x8Fu, reg(5), 0x43u, 0x00u,  // DASn low
        0xA9u, 0x00u,  0x8Fu, reg(6), 0x43u, 0x00u,  // DASn high
        0xA9u, static_cast<std::uint8_t>(1u << channel), 0x8Fu, 0x0Bu, 0x42u, 0x00u,  // MDMAEN
    });
  };
  transfer(0x0013u, 0, 0x01u, 0x18u, 0x20u, 0x10u);  // $8013: $7E:2000, 16 -> VMDATAL; the run takes it
  put(rom, 0x0043u, {
      0xA9u, 0x00u, 0x8Fu, 0x10u, 0x00u, 0x7Eu,  // $8043 STA $7E:0010 = 0
      0xAFu, 0x10u, 0x00u, 0x7Eu,              // $8049 LDA $7E:0010
      0xF0u, 0x60u,                            // $804D BEQ $80AF
  });
  transfer(0x004Fu, 1, 0x00u, 0x22u, 0x20u, 0x10u);  // $804F: $7E:2000, 16 -> CGDATA; never started
  transfer(0x007Fu, 2, 0x00u, 0x04u, 0x30u, 0x08u);  // $807F: $7E:3000, 8 -> OAMDATA; never started
  put(rom, 0x00AFu, {0x80u, 0xFEu});                // $80AF BRA *
  for (std::size_t i = 0; i < 16; ++i) rom[0x1000u + i] = static_cast<std::uint8_t>(0x30u + i);
  return rom;
}

const CartridgeDisassembly& provenFromWorkRam() {
  static const std::vector<std::uint8_t> rom = provenFromWorkRamImage();
  static const CartridgeDisassembly d = [] {
    CartridgeRequest request;
    request.rom = rom;
    request.captureSound = false;
    request.observeRun = true;
    request.runMasterCycles = 357'954u;
    return disassembleCartridge(request);
  }();
  return d;
}

const DmaTransfer* dmaOnChannel(const CartridgeDisassembly& d, std::uint8_t channel) {
  for (const DmaTransfer& dma : d.dmas) {
    if (dma.channel == channel) return &dma;
  }
  return nullptr;
}

}  // namespace

// What a routine builds for an entry the run did not select is lifted as the
// image bytes it read, a file of its own kind, written as the bytes.
TEST(RomDisasm, AnEnumeratedSourceIsAFileOfItsKind) {
  const CartridgeDisassembly& d = enumeratingLift();
  const AssetFile* blob = assetNamed(d, "vram/00_8300.bin");
  ASSERT_NE(blob, nullptr) << renderManifest(d);
  EXPECT_EQ(blob->kind, MovedKind::Enumerated);
  EXPECT_EQ(blob->classes, std::vector<RegisterClass>{RegisterClass::Vram});
  EXPECT_EQ(blob->bytes.size(), 34u) << "the kind, the length and the thirty-two bytes";
  EXPECT_EQ(blob->written, blob->bytes);
  EXPECT_NE(renderManifest(d).find("asset    vram/00_8300.bin Vram as enumerated from $00:8300 bytes 34\n"),
            std::string::npos);
}

// The entries the run selected are the run's files: the toolkit's pieces of
// the same bytes join them, and the kind stays `staged`.
TEST(RomDisasm, AnEnumeratedPieceJoinsAStagedFile) {
  const CartridgeDisassembly& d = enumeratingLift();
  for (const char* file :
       {"vram/00_8380.bin", "vram/00_8440.bin", "cgram/00_8A10.bin", "oam/00_8A40.bin", "vram/00_9100.bin"}) {
    const AssetFile* asset = assetNamed(d, file);
    ASSERT_NE(asset, nullptr) << file << "\n" << renderManifest(d);
    EXPECT_EQ(asset->kind, MovedKind::Staged) << file;
  }
  for (const char* file : {"staged/00_8A00.bin", "staged/00_8A60.bin"}) {
    const AssetFile* both = assetNamed(d, file);
    ASSERT_NE(both, nullptr) << file;
    EXPECT_EQ(both->kind, MovedKind::Enumerated) << file << ": a group of the toolkit's pieces alone";
    EXPECT_EQ(both->classes, (std::vector<RegisterClass>{RegisterClass::Cgram, RegisterClass::Oam})) << file;
  }
}

// A recorded file a routine the toolkit ran builds another class's data from
// keeps its directory, kind and class, widens to every byte its pieces read,
// and names the other classes after `also`. A piece that would change the
// file's form, or that lies across two recorded files, is refused.
TEST(RomDisasm, AnEnumeratedPieceOfAnotherClassJoinsTheRecordedFile) {
  const CartridgeDisassembly& d = enumeratingLift();
  const std::string manifest = renderManifest(d);
  const AssetFile* palette = assetNamed(d, "cgram/00_8A10.bin");
  ASSERT_NE(palette, nullptr) << manifest;
  EXPECT_EQ(palette->kind, MovedKind::Staged);
  EXPECT_EQ(palette->classes, (std::vector<RegisterClass>{RegisterClass::Cgram}));
  EXPECT_EQ(palette->also, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Oam}));
  EXPECT_EQ(palette->first, 0x008A10u);
  EXPECT_EQ(palette->bytes.size(), 34u) << "the fifth loader's entry 3, its two header bytes and thirty-two";
  const AssetFile* sprites = assetNamed(d, "oam/00_8A40.bin");
  ASSERT_NE(sprites, nullptr) << manifest;
  EXPECT_EQ(sprites->kind, MovedKind::Staged);
  EXPECT_EQ(sprites->classes, (std::vector<RegisterClass>{RegisterClass::Oam}));
  EXPECT_EQ(sprites->also, (std::vector<RegisterClass>{RegisterClass::Cgram}));
  EXPECT_EQ(sprites->first, 0x008A40u);
  EXPECT_EQ(sprites->bytes.size(), 16u);
  for (const char* file : {"vram/00_8380.bin", "staged/00_8A00.bin"}) {
    const AssetFile* asset = assetNamed(d, file);
    ASSERT_NE(asset, nullptr) << file;
    EXPECT_TRUE(asset->also.empty()) << file;
  }
  for (const std::string& note : d.notes) EXPECT_EQ(note.find("would add"), std::string::npos) << note;
  EXPECT_NE(std::find(d.notes.begin(), d.notes.end(),
                      "enumerate sub_008D00 A=$0003: its source at $00:8A10 would change the form of "
                      "cgram/00_8A10.bin; not lifted"),
            d.notes.end())
      << "the piece carrying the recorded VRAM extent's landings into a file with none";
  EXPECT_NE(std::find(d.notes.begin(), d.notes.end(),
                      "enumerate sub_008D00 A=$0004: its source at $00:8A30 lies across cgram/00_8A10.bin and "
                      "oam/00_8A40.bin; not lifted"),
            d.notes.end());
  for (const char* line : {
           "asset    cgram/00_8A10.bin Cgram as staged from $00:8A10 bytes 34 also Vram+Oam\n",
           "asset    oam/00_8A40.bin Oam as staged from $00:8A40 bytes 16 also Cgram\n",
           "enumerated cgram/00_8A10.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$01 entered from $00:80DD exact\n",
           "enumerated cgram/00_8A10.bin at $7F:0400 bytes 32 to Vram by sub_008D00 A=$0003 entered from $00:8E29 "
           "exact\n",
           "enumerated oam/00_8A40.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0002 entered from $00:8096 "
           "exact\n",
       }) {
    EXPECT_NE(manifest.find(line), std::string::npos) << line;
  }
  EXPECT_EQ(manifest.find(" by sub_008D00 A=$0004 "), std::string::npos);
}

// A refused piece's note names a file as the tree finally writes it. Over the
// lifting cartridge's run, a kept line from `$00:9040` lies across the VRAM
// file at `$00:9000` and the palette at `$00:9200`, and is refused; a kept line
// from `$00:9100` then joins the palette and widens it to start at `$00:9100`,
// which renames it, and its form names it a palette again. The note names the
// file under that path, once.
TEST(RomDisasm, ARefusedPieceNamesTheFileTheTreeFinallyWrites) {
  const std::vector<std::uint8_t> rom = liftingImage();
  CartridgeRequest request;
  request.assets = {
      ManifestAsset{.file = "enumerated/00_9040.bin",
                    .first = 0x009040u,
                    .bytes = 0x1C8u,
                    .classes = {RegisterClass::Vram},
                    .also = {},
                    .kind = MovedKind::Enumerated},
      ManifestAsset{.file = "enumerated/00_9100.bin",
                    .first = 0x009100u,
                    .bytes = 0x108u,
                    .classes = {RegisterClass::Vram},
                    .also = {},
                    .kind = MovedKind::Enumerated},
  };
  const CartridgeDisassembly d = lifted(rom, request);
  const AssetFile* widened = assetNamed(d, "cgram/00_9100.pal");
  ASSERT_NE(widened, nullptr) << renderManifest(d);
  EXPECT_EQ(widened->first, 0x009100u);
  EXPECT_EQ(assetNamed(d, "cgram/00_9200.pal"), nullptr);
  const auto refused = std::count_if(d.notes.begin(), d.notes.end(),
                                     [](const std::string& note) { return note.find("lies across") != std::string::npos; });
  EXPECT_EQ(refused, 1);
  EXPECT_NE(std::find(d.notes.begin(), d.notes.end(),
                      "asset enumerated/00_9040.bin: its source at $00:9040 lies across vram/00_9000.bin and "
                      "cgram/00_9100.pal; not lifted"),
            d.notes.end())
      << renderManifest(d);
}

TEST(RomDisasm, AnEnumeratedLineIsWrittenPerFileExtentClassAndOutcome) {
  const std::vector<std::string> lines = linesStarting(renderManifest(enumeratingLift()), "enumerated ");
  EXPECT_EQ(lines.size(), 19u);
  for (const char* line : {
           "enumerated vram/00_8300.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0000 entered from "
           "$00:8076 exact",
           "enumerated vram/00_8380.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0004 entered from "
           "$00:8076 exact",
           "enumerated vram/00_8300.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0000 entered from $00:804A exact",
           "enumerated vram/00_8380.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0004 entered from $00:804A exact",
           "enumerated staged/00_8A00.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0000 entered from $00:8096 "
           "exact",
           "enumerated staged/00_8A00.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$00 entered from $00:80DD exact",
           "enumerated cgram/00_8A10.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0001 entered from $00:8096 "
           "exact",
           "enumerated cgram/00_8A10.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$01 entered from $00:80DD exact",
           "enumerated cgram/00_8A10.bin at $7F:0400 bytes 32 to Vram by sub_008D00 A=$0003 entered from $00:8E29 exact",
           "enumerated oam/00_8A40.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0002 entered from $00:8096 exact",
       }) {
    EXPECT_NE(std::find(lines.begin(), lines.end(), line), lines.end()) << line;
  }
}

// Without a run, an `enumerated` asset line keeps its file whole, as a
// `staged` one does: the evidence is a run's, and the line is what keeps it.
TEST(RomDisasm, AnEnumeratedAssetLineIsKeptWithoutARun) {
  const CartridgeDisassembly& ran = enumeratingLift();
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(ran), error);
  ASSERT_TRUE(input.has_value()) << error;
  const auto kept = std::find_if(input->assets.begin(), input->assets.end(),
                                 [](const ManifestAsset& a) { return a.file == "vram/00_8300.bin"; });
  ASSERT_NE(kept, input->assets.end());
  EXPECT_EQ(kept->kind, MovedKind::Enumerated);
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  CartridgeRequest again;
  again.rom = rom;
  again.captureSound = false;
  again.observeRun = false;
  again.moved = input->moved;
  again.assets = input->assets;
  const CartridgeDisassembly d = disassembleCartridge(again);
  const AssetFile* blob = assetNamed(d, "vram/00_8300.bin");
  ASSERT_NE(blob, nullptr) << renderManifest(d);
  EXPECT_EQ(blob->kind, MovedKind::Enumerated);
  EXPECT_EQ(blob->bytes.size(), 34u);
  EXPECT_TRUE(d.enumerated.empty()) << "the runs themselves are a run's";
}

// Without a run, a `staged` line's `also` classes are kept with its file, as
// the rest of the line is.
TEST(RomAssets, AnAlsoClassIsKeptWithTheLineWithoutARun) {
  std::string error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(enumeratingLift()), error);
  ASSERT_TRUE(input.has_value()) << error;
  const auto kept = std::find_if(input->assets.begin(), input->assets.end(),
                                 [](const ManifestAsset& a) { return a.file == "cgram/00_8A10.bin"; });
  ASSERT_NE(kept, input->assets.end());
  EXPECT_EQ(kept->kind, MovedKind::Staged);
  EXPECT_EQ(kept->also, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Oam}));
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  CartridgeRequest again;
  again.rom = rom;
  again.captureSound = false;
  again.observeRun = false;
  again.moved = input->moved;
  again.assets = input->assets;
  const CartridgeDisassembly d = disassembleCartridge(again);
  const AssetFile* palette = assetNamed(d, "cgram/00_8A10.bin");
  ASSERT_NE(palette, nullptr) << renderManifest(d);
  EXPECT_EQ(palette->bytes.size(), 34u);
  EXPECT_EQ(palette->also, (std::vector<RegisterClass>{RegisterClass::Vram, RegisterClass::Oam}));
  const AssetFile* sprites = assetNamed(d, "oam/00_8A40.bin");
  ASSERT_NE(sprites, nullptr) << renderManifest(d);
  EXPECT_EQ(sprites->also, (std::vector<RegisterClass>{RegisterClass::Cgram}));
  EXPECT_NE(renderManifest(d).find("asset    cgram/00_8A10.bin Cgram as staged from $00:8A10 bytes 34 also Vram+Oam\n"),
            std::string::npos)
      << renderManifest(d);
}

// Beside a file what the kept values built is a preview of its own, after the
// run's, and the run's preview stays as it was.
TEST(RomDisasm, AnEnumeratedFileHasItsOwnPreview) {
  const CartridgeDisassembly& d = enumeratingLift();
  const PreviewFile* recorded = previewNamed(d, "cgram/00_8A10-palette.pal");
  ASSERT_NE(recorded, nullptr) << renderManifest(d);
  EXPECT_EQ(recorded->of, "cgram/00_8A10.bin");
  EXPECT_EQ(recorded->contents, 1u);
  // What the sprite loader's second entry built from the palette file's bytes,
  // in the form its class gives.
  const PreviewFile* sprites = previewNamed(d, "cgram/00_8A10-enumerated-oam.oam");
  ASSERT_NE(sprites, nullptr) << renderManifest(d);
  EXPECT_EQ(sprites->of, "cgram/00_8A10.bin");
  EXPECT_EQ(sprites->form, "oam");
  EXPECT_EQ(sprites->contents, 1u);
  const std::vector<std::uint8_t> image = examples::enumeratingImage();
  const std::vector<std::uint8_t> second(image.begin() + 0x0A20, image.begin() + 0x0A30);  // $8A20: sixteen bytes
  EXPECT_EQ(textOf(sprites->written), formats::encodeOam(second).text);
  const PreviewFile* palette = previewNamed(d, "staged/00_8A00-enumerated-palette.pal");
  ASSERT_NE(palette, nullptr) << renderManifest(d);
  EXPECT_EQ(palette->of, "staged/00_8A00.bin");
  EXPECT_EQ(palette->contents, 1u);
  std::vector<std::uint8_t> blob(16);
  for (std::size_t i = 0; i < 16; ++i) blob[i] = static_cast<std::uint8_t>(0x40u + i);
  EXPECT_EQ(textOf(palette->written), formats::encodePalette(blob).text);
  const std::vector<std::string> files = previewFiles(d);
  const auto firstEnumerated = std::find_if(files.begin(), files.end(), [](const std::string& f) {
    return f.find("-enumerated-") != std::string::npos;
  });
  EXPECT_TRUE(std::all_of(files.begin(), firstEnumerated,
                          [](const std::string& f) { return f.find("-enumerated-") == std::string::npos; }));
  EXPECT_TRUE(std::all_of(firstEnumerated, files.end(),
                          [](const std::string& f) { return f.find("-enumerated-") != std::string::npos; }))
      << "the run's previews first";
}

// A transfer the code proves from an extent the run wrote, and never started:
// noted with where its sources are. The one the run started is not.
TEST(RomDisasm, AProvenTransferFromAWrittenExtentIsNoted) {
  const CartridgeDisassembly& d = provenFromWorkRam();
  const DmaTransfer* started = dmaOnChannel(d, 0);
  const DmaTransfer* never = dmaOnChannel(d, 1);
  ASSERT_NE(started, nullptr);
  ASSERT_NE(never, nullptr);
  EXPECT_NE(std::find(d.notes.begin(), d.notes.end(),
                      "dma " + text::address24(never->site) +
                          " channel 1: the code proves $7E:2000 increment bytes 16; the run wrote the extent and "
                          "never started this transfer; its sources are the staged lines at $7E:2000"),
            d.notes.end())
      << renderManifest(d);
  for (const std::string& note : d.notes) {
    EXPECT_EQ(note.find("dma " + text::address24(started->site) + " channel 0"), std::string::npos) << note;
  }
}

TEST(RomDisasm, AProvenTransferFromAnUnwrittenExtentIsNoted) {
  const CartridgeDisassembly& d = provenFromWorkRam();
  const DmaTransfer* never = dmaOnChannel(d, 2);
  ASSERT_NE(never, nullptr);
  EXPECT_NE(std::find(d.notes.begin(), d.notes.end(),
                      "dma " + text::address24(never->site) +
                          " channel 2: the code proves $7E:3000 increment bytes 8; nothing wrote the extent in the "
                          "run; nothing to run from"),
            d.notes.end())
      << renderManifest(d);
}

TEST(RomDisasm, TheSummaryCountsTheVariants) {
  const EnumerationCount& count = enumeratingLift().enumeration;
  EXPECT_EQ(count.planned, 29u);
  EXPECT_EQ(count.run, 26u);
  EXPECT_EQ(count.returned, 20u);
  EXPECT_EQ(count.confined, 20u);
  EXPECT_GT(count.cycles, 21'477'272u);
}

namespace {

// A loader that copies a blob of thirty-two bytes from the table at `$8200` to
// `$7F:0000` and sends it to VRAM, reading each blob from its length byte; the
// run selects the blob at `$8410`, and the other entry's blob at `$8400` runs
// on into it.
std::vector<std::uint8_t> overlappingBlobsImage() {
  std::vector<std::uint8_t> rom = loRomImage(1);
  put(rom, 0x0000u, {
      0x18u, 0xFBu,                // $8000 CLC / XCE
      0xC2u, 0x30u,                // $8002 REP #$30
      0xA2u, 0xFFu, 0x1Fu,         // $8004 LDX #$1FFF
      0x9Au,                       // $8007 TXS
      0xA9u, 0x00u, 0x00u,         // $8008 LDA #$0000
      0x5Bu,                       // $800B TCD
      0x85u, 0x02u,                // $800C STA $02         the pointer's bank
      0x8Fu, 0x10u, 0x00u, 0x7Eu,  // $800E STA $7E:0010
      0xAFu, 0x10u, 0x00u, 0x7Eu,  // $8012 LDA $7E:0010
      0x29u, 0x01u, 0x00u,         // $8016 AND #$0001
      0x0Au,                       // $8019 ASL A
      0xAAu,                       // $801A TAX
      0xA9u, 0x00u, 0x00u,         // $801B LDA #$0000
      0xA0u, 0x00u, 0x00u,         // $801E LDY #$0000
      0x20u, 0x00u, 0x81u,         // $8021 JSR !$8100
      0x80u, 0xFEu,                // $8024 BRA *
  });
  put(rom, 0x0100u, {
      0xBFu, 0x00u, 0x82u, 0x00u,  // $8100 LDA $00:8200,X  sub_008100
      0x85u, 0x00u,                // $8104 STA $00
      0xE2u, 0x20u,                // $8106 SEP #$20
      0x64u, 0x05u,                // $8108 STZ $05
      0xA0u, 0x01u, 0x00u,         // $810A LDY #$0001
      0xB7u, 0x00u,                // $810D LDA [$00],Y     the length
      0x85u, 0x04u,                // $810F STA $04
      0xA2u, 0x00u, 0x00u,         // $8111 LDX #$0000
      0xA0u, 0x02u, 0x00u,         // $8114 LDY #$0002
      0xB7u, 0x00u,                // $8117 LDA [$00],Y
      0x9Fu, 0x00u, 0x00u, 0x7Fu,  // $8119 STA $7F:0000,X
      0xE8u,                       // $811D INX
      0xC8u,                       // $811E INY
      0xE4u, 0x04u,                // $811F CPX $04
      0xD0u, 0xF4u,                // $8121 BNE $8117
      0xA9u, 0x01u,                // $8123 LDA #$01
      0x8Fu, 0x00u, 0x43u, 0x00u,  // $8125 STA $00:4300    DMAP0
      0xA9u, 0x18u,                // $8129 LDA #$18
      0x8Fu, 0x01u, 0x43u, 0x00u,  // $812B STA $00:4301    BBAD0 = VMDATAL
      0xA9u, 0x00u,                // $812F LDA #$00
      0x8Fu, 0x02u, 0x43u, 0x00u,  // $8131 STA $00:4302
      0x8Fu, 0x03u, 0x43u, 0x00u,  // $8135 STA $00:4303
      0x8Fu, 0x06u, 0x43u, 0x00u,  // $8139 STA $00:4306
      0xA9u, 0x7Fu,                // $813D LDA #$7F
      0x8Fu, 0x04u, 0x43u, 0x00u,  // $813F STA $00:4304
      0xA5u, 0x04u,                // $8143 LDA $04
      0x8Fu, 0x05u, 0x43u, 0x00u,  // $8145 STA $00:4305    DAS0 low: the length
      0xA9u, 0x01u,                // $8149 LDA #$01
      0x8Fu, 0x0Bu, 0x42u, 0x00u,  // $814B STA $00:420B
      0xC2u, 0x20u,                // $814F REP #$20
      0x60u,                       // $8151 RTS
  });
  put(rom, 0x0200u, {0x10u, 0x84u, 0x00u, 0x84u});  // $8200: entry 0 at $8410, entry 1 at $8400
  rom[0x0400u] = 0x00u;                               // $8400: raw, 32 bytes, running on into the next blob
  rom[0x0401u] = 0x20u;
  for (std::size_t i = 0; i < 14; ++i) rom[0x0402u + i] = static_cast<std::uint8_t>(0x80u + i);
  rom[0x0410u] = 0x00u;  // $8410: raw, 32 bytes
  rom[0x0411u] = 0x20u;
  for (std::size_t i = 0; i < 32; ++i) rom[0x0412u + i] = static_cast<std::uint8_t>(0xA0u + i);
  return rom;
}

}  // namespace

// A file is led by what the run recorded: the blob the run selected is a
// staged source, and the blob the toolkit's run reads, which starts below it
// and runs on into it, joins it as one file of the run's kind.
TEST(RomDisasm, AnEnumeratedPieceNeverLeadsARecordedOne) {
  const std::vector<std::uint8_t> rom = overlappingBlobsImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 21'477'272u;
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_EQ(d.enumerated.size(), 2u) << renderManifest(d);
  // The loader reads a blob from its length byte on.
  const AssetFile* file = assetNamed(d, "vram/00_8401.bin");
  ASSERT_NE(file, nullptr) << renderManifest(d);
  EXPECT_EQ(file->kind, MovedKind::Staged);
  EXPECT_EQ(file->bytes.size(), 49u) << "$8401 through the selected blob's last byte at $8431";
}

// What the run saw stands after the toolkit's second run: a range an earlier
// manifest kept, which neither run saw, is still among the ranges, with its
// count.
TEST(RomDisasm, TheToolkitsRunsLeaveTheRecordedRangesAsTheyWere) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const MovedRange earlier{.site = 0x00800Cu,
                           .channel = 7,
                           .toRegister = true,
                           .registerAddress = 0x002118u,
                           .registerName = "VMDATAL",
                           .registerClass = RegisterClass::Vram,
                           .memory = 0x009000u,
                           .step = MovedStep::Increment,
                           .bytes = 16,
                           .kind = MovedKind::Dma,
                           .times = 3};
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 21'477'272u;
  request.moved = {earlier};
  const CartridgeDisassembly d = disassembleCartridge(request);
  ASSERT_FALSE(d.enumerated.empty());
  const auto kept = std::find_if(d.moved.begin(), d.moved.end(), [&](const MovedRange& m) { return sameRange(m, earlier); });
  ASSERT_NE(kept, d.moved.end());
  EXPECT_EQ(kept->times, 3u);
  EXPECT_EQ(d.moved.size(), enumeratingLift().moved.size() + 1u);
}

// ---- a disassembly handed a host's run ---------------------------------------------
//
// A host that ran the cartridge itself hands the disassembly its ObservedRun's
// observation: the program file and the manifest are the ones the disassembly
// writes making the same run itself, the plan of routines to run again and its
// notes among them, but for the values a planned routine is run for, since no
// routine is run again over a handed run.

namespace {

// One script for every example: buttons pressed and let go over the first
// frames. No example has a script of its own.
InputScript handedScript() {
  std::string error;
  const std::optional<InputScript> parsed =
      parseInputScript("frame 2 1 b\nframe 4 1 none\nframe 6 1 start\nframe 8 1 start b\nframe 10 1 none\n", error);
  EXPECT_TRUE(parsed.has_value()) << error;
  return parsed.value_or(InputScript{});
}

struct HandedRun {
  RunObservation observation;
  std::vector<std::string> notes;
};

// A host's run: the machine stepped for `cycles`, each frame's pads presented
// after the step that wrapped the beam, as the disassembly's own run presents them.
HandedRun hostsRun(std::span<const std::uint8_t> rom, std::uint64_t cycles, const InputScript& input) {
  Snes machine{SnesConfig{.rom = rom}};
  ObservedRun run{machine, rom};
  const auto present = [&](std::uint32_t frame) {
    machine.setJoypad(JoypadPort::One, input.padAt(JoypadPort::One, frame));
    machine.setJoypad(JoypadPort::Two, input.padAt(JoypadPort::Two, frame));
  };
  std::uint32_t frame = 0;
  present(frame);
  std::uint64_t spent = 0;
  while (spent < cycles) {
    spent += machine.step();
    if (run.frame() != frame) {
      frame = run.frame();
      present(frame);
    }
  }
  HandedRun out;
  out.observation = run.finish(out.notes);
  return out;
}

CartridgeRequest exampleRequest(std::span<const std::uint8_t> rom) {
  CartridgeRequest request;
  request.rom = rom;
  request.bootMasterCycles = 20u * kRunFrame;
  request.runMasterCycles = 12u * kRunFrame;
  return request;
}

// A disassembly handed `handed`. Asked for a run of its own as well, that run
// would see nothing, so a tree that matches was not made from it; not asked,
// the handed run is the disassembly's run all the same.
CartridgeDisassembly disassembleHanded(std::span<const std::uint8_t> rom, const HandedRun& handed,
                                       bool askedToRun = true) {
  CartridgeRequest given = exampleRequest(rom);
  given.observeRun = askedToRun;
  given.runMasterCycles = 1;
  given.observed = std::make_shared<RunObservation>(handed.observation);
  given.observedNotes = handed.notes;
  return disassembleCartridge(given);
}

}  // namespace

TEST(RomDisasm, AHostsRunWritesTheTreeTheDisassemblysOwnRunWrites) {
  const InputScript script = handedScript();
  std::vector<std::string> unplanned;
  for (const examples::Example& example : examples::examples()) {
    const std::vector<std::uint8_t> rom = example.build();
    CartridgeRequest own = exampleRequest(rom);
    own.observeRun = true;
    own.input = script;
    const CartridgeDisassembly ran = disassembleCartridge(own);
    if (ran.enumeration.planned != 0) continue;
    unplanned.emplace_back(example.name);
    const HandedRun hosted = hostsRun(rom, own.runMasterCycles, script);
    const CartridgeDisassembly handed = disassembleHanded(rom, hosted);
    EXPECT_EQ(renderProgramFile(handed), renderProgramFile(ran)) << example.name;
    const std::string manifest = renderManifest(handed);
    EXPECT_EQ(manifest, renderManifest(ran)) << example.name;
    ASSERT_EQ(handed.sound.has_value(), ran.sound.has_value()) << example.name;
    if (ran.sound) {
      EXPECT_EQ(renderSoundProgramFile(handed), renderSoundProgramFile(ran)) << example.name;
    }
    const CartridgeDisassembly unasked = disassembleHanded(rom, hosted, false);
    EXPECT_EQ(renderProgramFile(unasked), renderProgramFile(handed)) << example.name << ", not asked to run";
    EXPECT_EQ(renderManifest(unasked), manifest) << example.name << ", not asked to run";
  }
  EXPECT_EQ(unplanned, (std::vector<std::string>{"three_bank", "uploading", "cop_vector", "straddling_upload", "dispatching",
                                                 "stalled_jump", "unreadable_pointer", "button_dispatch", "mixed", "waiting",
                                                 "transfer", "ram_code", "hdma", "irq", "frame_press", "proving", "moving",
                                                 "lifting", "wrapping", "mirrored", "running_bank", "staging", "declaring",
                                                 "landing", "drawing", "bare_window", "chip_half", "second_pass"}));
}

TEST(RomDisasm, AHostsRunPlansNoRoutine) {
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  CartridgeRequest own = exampleRequest(rom);
  own.observeRun = true;
  const CartridgeDisassembly ran = disassembleCartridge(own);
  ASSERT_GT(ran.enumeration.planned, 0u) << "the disassembly's own run plans the loaders";
  ASSERT_FALSE(ran.enumerated.empty());
  const CartridgeDisassembly handed = disassembleHanded(rom, hostsRun(rom, own.runMasterCycles, InputScript{}));
  EXPECT_EQ(handed.enumeration.planned, 0u);
  EXPECT_EQ(handed.enumeration.run, 0u);
  EXPECT_TRUE(handed.enumerated.empty());
  EXPECT_EQ(renderManifest(handed).find("\nenumerated "), std::string::npos);
  EXPECT_FALSE(handed.moved.empty()) << "the handed run's findings are there all the same";
}

// A host's run, handed over owned, is read in place: kept as the record, it is
// moved into the record whole and the host's observation is left empty; not
// kept, it is left as it was handed over.
TEST(RomDisasm, AHostsObservationIsReadInPlaceAndKeptAsTheRecord) {
  const std::vector<std::uint8_t> rom = examples::stagingImage();
  CartridgeRequest given = exampleRequest(rom);
  const HandedRun hosted = hostsRun(rom, given.runMasterCycles, InputScript{});
  ASSERT_FALSE(hosted.observation.staged.empty()) << "the run carries staged contents";
  given.observed = std::make_shared<RunObservation>(hosted.observation);
  given.observedNotes = hosted.notes;
  const std::shared_ptr<RunObservation> handed = given.observed;
  const CartridgeDisassembly kept = disassembleCartridge(given);
  ASSERT_TRUE(kept.record.has_value());
  EXPECT_TRUE(kept.record->observation == hosted.observation) << "the record is the run as it was handed over";
  EXPECT_EQ(kept.record->notes, hosted.notes);
  EXPECT_TRUE(handed->staged.empty()) << "the run is moved into the record, not copied";
  EXPECT_TRUE(handed->seen.empty()) << "the run is moved into the record, not copied";

  given.observed = std::make_shared<RunObservation>(hosted.observation);
  given.recordRun = false;
  const std::shared_ptr<RunObservation> left = given.observed;
  const CartridgeDisassembly unkept = disassembleCartridge(given);
  EXPECT_FALSE(unkept.record.has_value());
  EXPECT_TRUE(*left == hosted.observation) << "a run not kept is left as it was handed over";
  EXPECT_EQ(renderManifest(unkept), renderManifest(kept)) << "the tree is the same either way";

  // A run not kept whose values the host runs is left as it was handed over
  // too: the values' outcomes go to the tree alone.
  const std::vector<std::uint8_t> planned = examples::enumeratingImage();
  CartridgeRequest asking = exampleRequest(planned);
  const HandedRun played = hostsRun(planned, asking.runMasterCycles, InputScript{});
  asking.observed = std::make_shared<RunObservation>(played.observation);
  asking.observedNotes = played.notes;
  asking.recordRun = false;
  bool asked = false;
  asking.enumerate = [&](const EnumerationPlan&, std::vector<std::string>&, const ProgressSink&) {
    asked = true;
    RunObservation values;
    values.variantsPlanned = 3;
    values.variantsRun = 2;
    return values;
  };
  const std::shared_ptr<RunObservation> untouched = asking.observed;
  const CartridgeDisassembly valued = disassembleCartridge(asking);
  ASSERT_TRUE(asked) << "the run plans a routine";
  EXPECT_EQ(valued.enumeration.planned, 3u);
  EXPECT_TRUE(*untouched == played.observation) << "the values' outcomes are not written into a run not kept";
}

TEST(RomDisasm, TheTreesRequestIsReadFromItsDirectory) {
  const std::vector<std::uint8_t> rom = examples::dispatchingImage();
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-tree-request-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);

  // An empty directory: no manifest, the defaults, and a reader over it.
  bool found = true;
  std::string error;
  std::optional<CartridgeRequest> empty = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(empty.has_value()) << error;
  EXPECT_FALSE(found);
  EXPECT_EQ(empty->rom.data(), rom.data());
  EXPECT_TRUE(empty->entries.empty());
  EXPECT_TRUE(empty->regions.empty());
  EXPECT_FALSE(empty->observeRun);
  ASSERT_TRUE(static_cast<bool>(empty->readFile));
  EXPECT_FALSE(empty->readFile("project.snagifest").has_value());

  // A tree: the manifest's entries, file split and earlier runs' findings.
  CartridgeRequest first;
  first.rom = rom;
  first.captureSound = false;
  first.observeRun = true;
  first.runMasterCycles = 4u * kRunFrame;
  first.entries = {TraceEntry{.address = 0x008000u, .mode = Cpu65816Mode::reset(), .name = "a_person_named_it"}};
  const CartridgeDisassembly d = disassembleCartridge(first);
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  const std::optional<ManifestInput> input = parseManifest(renderManifest(d), error);
  ASSERT_TRUE(input.has_value()) << error;
  found = false;
  const std::optional<CartridgeRequest> tree = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(tree.has_value()) << error;
  EXPECT_TRUE(found);
  ASSERT_EQ(tree->entries.size(), input->entries.size());
  ASSERT_FALSE(tree->entries.empty());
  for (std::size_t i = 0; i < input->entries.size(); ++i) {
    EXPECT_EQ(tree->entries[i].address, input->entries[i].address);
    EXPECT_EQ(tree->entries[i].name, input->entries[i].name);
  }
  ASSERT_EQ(tree->regions.size(), input->regions.size());
  ASSERT_FALSE(tree->regions.empty());
  for (std::size_t i = 0; i < input->regions.size(); ++i) EXPECT_EQ(tree->regions[i].file, input->regions[i].file);
  ASSERT_EQ(tree->reached.size(), input->reached.size());
  ASSERT_FALSE(tree->reached.empty()) << "every indirect form the cartridge takes";
  for (std::size_t i = 0; i < input->reached.size(); ++i) EXPECT_TRUE(sameSighting(tree->reached[i], input->reached[i]));
  EXPECT_EQ(tree->ran.size(), input->ran.size());
  EXPECT_EQ(tree->moved.size(), input->moved.size());
  EXPECT_EQ(tree->assets.size(), input->assets.size());
  EXPECT_EQ(tree->derived.size(), input->derived.size());
  ASSERT_TRUE(static_cast<bool>(tree->readFile));
  const std::optional<std::string> manifest = tree->readFile("project.snagifest");
  ASSERT_TRUE(manifest.has_value());
  EXPECT_EQ(*manifest, renderManifest(d));

  // A manifest that does not parse.
  {
    std::ofstream out(dir / "project.snagifest", std::ios::binary | std::ios::trunc);
    out << "entry nowhere\n";
  }
  error.clear();
  EXPECT_FALSE(treeRequest(rom, dir, found, error).has_value());
  EXPECT_TRUE(found);
  EXPECT_EQ(error.rfind((dir / "project.snagifest").string() + ": ", 0), 0u) << error;
  EXPECT_GT(error.size(), (dir / "project.snagifest").string().size() + 2u);

  // One written for another image.
  ASSERT_TRUE(writeProject(d, dir, error)) << error;
  std::vector<std::uint8_t> other = rom;
  other[0x7FDEu] = static_cast<std::uint8_t>(other[0x7FDEu] + 1u);  // the checksum's low byte
  error.clear();
  EXPECT_FALSE(treeRequest(other, dir, found, error).has_value());
  EXPECT_EQ(error, (dir / "project.snagifest").string() + ": " + manifestMismatch(*input, other)) << error;
  EXPECT_FALSE(manifestMismatch(*input, other).empty());

  // The records under `runs/`: the run's own, read with the manifest and
  // without it, and one written for another image refused by its path.
  ASSERT_TRUE(d.record.has_value());
  const std::optional<CartridgeRequest> recorded = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(recorded.has_value()) << error;
  ASSERT_TRUE(recorded->records != nullptr);
  ASSERT_EQ(recorded->records->heads.size(), 1u);
  EXPECT_TRUE(recorded->records->folded == foldRecords(std::vector<RunRecord>{*d.record}));
  EXPECT_EQ(recorded->records->heads.front().file, dir / "runs" / "0001.snagrun.zst");
  std::filesystem::remove(dir / "project.snagifest", ec);
  const std::optional<CartridgeRequest> unnamed = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(unnamed.has_value()) << error;
  EXPECT_FALSE(found);
  ASSERT_TRUE(unnamed->records != nullptr) << "read with no manifest";
  EXPECT_EQ(unnamed->records->heads.size(), 1u);
  // Only checked, the records are not read, and the request holds none.
  const std::optional<CartridgeRequest> checked = treeRequest(rom, dir, found, error, {}, TreeRecords::Checked);
  ASSERT_TRUE(checked.has_value()) << error;
  EXPECT_TRUE(checked->records == nullptr);
  // Each record decompressed is told.
  std::vector<std::string> told;
  ASSERT_TRUE(treeRequest(rom, dir, found, error, [&](const Progress& p) { told.emplace_back(p.stage); }).has_value());
  ASSERT_EQ(told.size(), 1u);
  // The size is the file's, in whole kB under a megabyte.
  const std::uintmax_t packed = std::filesystem::file_size(dir / "runs" / "0001.snagrun.zst");
  ASSERT_LT(packed, 1'000'000u);
  EXPECT_EQ(told[0], "decompressing runs/0001.snagrun.zst (" + std::to_string((packed + 500u) / 1000u) + " kB)");
  ASSERT_TRUE(writeRecord(*d.record, other, dir, error)) << error;
  error.clear();
  EXPECT_FALSE(treeRequest(rom, dir, found, error, {}, TreeRecords::Checked).has_value());
  EXPECT_EQ(error.rfind((dir / "runs" / "0002.snagrun.zst").string() + ": the record was written for an image with", 0), 0u)
      << error;
  error.clear();
  EXPECT_FALSE(treeRequest(rom, dir, found, error).has_value());
  EXPECT_EQ(error.rfind((dir / "runs" / "0002.snagrun.zst").string() + ": the record was written for an image with", 0), 0u)
      << error;

  std::filesystem::remove_all(dir, ec);
}

TEST(RomDisasm, AHandedRunNotesTheProvenTransfersItNeverStarted) {
  // The transfers the code proves from work RAM are read against the handed
  // run's findings as against the disassembly's own.
  const std::vector<std::uint8_t> rom = provenFromWorkRamImage();
  const CartridgeDisassembly d = disassembleHanded(rom, hostsRun(rom, 357'954u, InputScript{}), false);
  const auto noted = [&](std::string_view text) {
    return std::any_of(d.notes.begin(), d.notes.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
  };
  EXPECT_TRUE(noted("channel 1: the code proves $7E:2000 increment bytes 16; the run wrote the extent and never started"))
      << renderManifest(d);
  EXPECT_TRUE(noted("channel 2: the code proves $7E:3000 increment bytes 8; nothing wrote the extent in the run"))
      << renderManifest(d);
}

TEST(RomDisasm, TheTreesRequestCarriesEveryLineTheManifestKeeps) {
  // Three trees between them hold every kind of line the request reads back.
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-tree-lines-test";
  std::size_t ran = 0, moved = 0, assets = 0, derived = 0;
  for (const std::vector<std::uint8_t>& rom :
       {examples::runningBankImage(), examples::movingImage(), examples::provingImage()}) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    CartridgeRequest first;
    first.rom = rom;
    first.captureSound = false;
    first.observeRun = true;
    first.runMasterCycles = 4u * kRunFrame;
    const CartridgeDisassembly d = disassembleCartridge(first);
    std::string error;
    ASSERT_TRUE(writeProject(d, dir, error)) << error;
    const std::optional<ManifestInput> input = parseManifest(renderManifest(d), error);
    ASSERT_TRUE(input.has_value()) << error;
    bool found = false;
    const std::optional<CartridgeRequest> tree = treeRequest(rom, dir, found, error);
    ASSERT_TRUE(tree.has_value()) << error;
    ASSERT_TRUE(found);
    ASSERT_EQ(tree->ran.size(), input->ran.size());
    for (std::size_t i = 0; i < input->ran.size(); ++i) EXPECT_TRUE(sameLanding(tree->ran[i], input->ran[i]));
    ASSERT_EQ(tree->moved.size(), input->moved.size());
    for (std::size_t i = 0; i < input->moved.size(); ++i) {
      EXPECT_TRUE(sameRange(tree->moved[i], input->moved[i]));
      EXPECT_EQ(tree->moved[i].times, input->moved[i].times);
    }
    ASSERT_EQ(tree->assets.size(), input->assets.size());
    for (std::size_t i = 0; i < input->assets.size(); ++i) EXPECT_EQ(tree->assets[i].file, input->assets[i].file);
    ASSERT_EQ(tree->derived.size(), input->derived.size());
    for (std::size_t i = 0; i < input->derived.size(); ++i) {
      EXPECT_EQ(tree->derived[i].target, input->derived[i].target);
      EXPECT_EQ(tree->derived[i].site, input->derived[i].site);
    }
    ran += input->ran.size();
    moved += input->moved.size();
    assets += input->assets.size();
    derived += input->derived.size();
    std::filesystem::remove_all(dir, ec);
  }
  EXPECT_GT(ran, 0u);
  EXPECT_GT(moved, 0u);
  EXPECT_GT(assets, 0u);
  EXPECT_GT(derived, 0u);
}

// ---- the records a tree keeps ---------------------------------------------------

namespace {

// Every file under `dir` by its path relative to it, and its bytes.
std::map<std::string, std::string> filesUnder(const std::filesystem::path& dir) {
  std::map<std::string, std::string> files;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
    if (!entry.is_regular_file()) continue;
    std::ifstream in(entry.path(), std::ios::binary);
    files[std::filesystem::relative(entry.path(), dir).generic_string()] =
        std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
  return files;
}

// The records under a tree's `runs/`.
std::size_t recordsUnder(const std::filesystem::path& dir) {
  std::size_t count = 0;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(dir / "runs", ec), end; !ec && it != end; it.increment(ec)) ++count;
  return count;
}

// A disassembly over the tree in `dir`, made from its request as the tools
// make one, with a run of `runFrames` under `script` — none for zero — and
// written there.
CartridgeDisassembly intoTree(const std::vector<std::uint8_t>& rom, const std::filesystem::path& dir,
                              const InputScript& script, std::uint64_t runFrames = 12u) {
  bool found = false;
  std::string error;
  std::optional<CartridgeRequest> request = treeRequest(rom, dir, found, error);
  EXPECT_TRUE(request.has_value()) << error;
  if (!request) return {};
  request->bootMasterCycles = 20u * kRunFrame;
  request->observeRun = runFrames != 0u;
  request->runMasterCycles = std::max<std::uint64_t>(runFrames * kRunFrame, 1u);
  request->input = script;
  const CartridgeDisassembly d = disassembleCartridge(*request);
  EXPECT_TRUE(writeProject(d, dir, error)) << error;
  return d;
}

InputScript scriptOf(std::string_view text) {
  std::string error;
  const std::optional<InputScript> parsed = parseInputScript(text, error);
  EXPECT_TRUE(parsed.has_value()) << error;
  return parsed.value_or(InputScript{});
}

// A manifest's lines of the kinds the runs found, each without its count.
std::vector<std::string> foundLines(const std::string& manifest) {
  static const std::set<std::string> kKinds = {"reached", "ran",    "moved",    "seen",   "landed", "walked",
                                               "staged",  "origin", "streamed", "sample", "asset"};
  std::vector<std::string> lines;
  std::size_t at = 0;
  while (at < manifest.size()) {
    const std::size_t end = manifest.find('\n', at);
    std::string line = manifest.substr(at, end == std::string::npos ? std::string::npos : end - at);
    at = end == std::string::npos ? manifest.size() : end + 1u;
    const std::vector<std::string> words = text::tokens(line);
    if (words.empty() || kKinds.count(words[0]) == 0) continue;
    std::string kept;
    for (std::size_t i = 0; i < words.size(); ++i) {
      if (words[i] == "times" && i + 1u < words.size()) {
        ++i;
        continue;
      }
      kept += (kept.empty() ? "" : " ") + words[i];
    }
    lines.push_back(kept);
  }
  return lines;
}

// Whether `joined` holds the line, or, for a `seen` line, a line of its site
// holding every value it names.
bool holdsLine(const std::vector<std::string>& joined, const std::string& line) {
  if (std::find(joined.begin(), joined.end(), line) != joined.end()) return true;
  const std::vector<std::string> words = text::tokens(line);
  if (words.size() != 4u || words[0] != "seen") return false;
  const auto values = [](const std::string& field) {
    std::set<std::string> out;
    const std::size_t equals = field.find('=');
    std::size_t from = equals + 1u;
    while (from <= field.size()) {
      const std::size_t bar = field.find('|', from);
      out.insert(field.substr(from, bar == std::string::npos ? std::string::npos : bar - from));
      if (bar == std::string::npos) break;
      from = bar + 1u;
    }
    return out;
  };
  return std::any_of(joined.begin(), joined.end(), [&](const std::string& other) {
    const std::vector<std::string> theirs = text::tokens(other);
    if (theirs.size() != 4u || theirs[0] != "seen" || theirs[1] != words[1]) return false;
    for (std::size_t f = 2; f < 4; ++f) {
      const std::set<std::string> mine = values(words[f]);
      const std::set<std::string> held = values(theirs[f]);
      if (!std::includes(held.begin(), held.end(), mine.begin(), mine.end())) return false;
    }
    return true;
  });
}

// Every image byte a disassembly lifts into a file.
std::set<std::size_t> liftedBytes(const CartridgeDisassembly& d) {
  std::set<std::size_t> bytes;
  for (const AssetFile& asset : d.assets) {
    for (std::size_t i = 0; i < asset.bytes.size(); ++i) bytes.insert(asset.romOffset + i);
  }
  return bytes;
}

}  // namespace

TEST(RomRecords, TheSameRunTwiceIntoOneDirectoryWritesTheSameTreeAndOneRecord) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-same-test";
  for (const examples::Example& example : examples::examples()) {
    const std::string name(example.name);
    if (name != "enumerating" && name != "drawing" && name != "button_dispatch") continue;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const std::vector<std::uint8_t> rom = example.build();
    const InputScript script = scriptOf("frame 2 1 start\nframe 4 1 none\n");
    const CartridgeDisassembly first = intoTree(rom, dir, script);
    ASSERT_TRUE(first.record.has_value()) << name;
    const std::map<std::string, std::string> before = filesUnder(dir);
    EXPECT_EQ(recordsUnder(dir), 1u) << name;
    const CartridgeDisassembly second = intoTree(rom, dir, script);
    const std::map<std::string, std::string> after = filesUnder(dir);
    EXPECT_EQ(after.size(), before.size()) << name;
    for (const auto& [file, bytes] : before) {
      const auto again = after.find(file);
      ASSERT_NE(again, after.end()) << name << ": " << file;
      EXPECT_EQ(again->second, bytes) << name << ": " << file;
    }
    EXPECT_EQ(recordsUnder(dir), 1u) << name;
    if (name == "enumerating") {
      EXPECT_FALSE(second.enumerated.empty()) << "the outcomes are joined once";
      EXPECT_EQ(before.count("runs/0001.snagrun.zst"), 1u);
      EXPECT_FALSE(first.record->enumerationNotes.empty());
    }
    std::filesystem::remove_all(dir, ec);
  }
}

TEST(RomRecords, ATreeOfTwoRunsHoldsWhatEachRunFound) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-two-test";
  const std::filesystem::path alone = std::filesystem::temp_directory_path() / "snaggletooth-records-alone-test";
  struct Pair {
    std::vector<std::uint8_t> rom;
    std::string first;
    std::string second;
    std::uint64_t secondFrames;
  };
  const std::vector<Pair> pairs = {
      {examples::buttonDispatchImage(), "frame 2 1 start\nframe 4 1 none\n", "frame 2 1 a\nframe 4 1 none\n", 12u},
      {examples::drawingImage(), "", "", 3u},
      {examples::enumeratingImage(), "", "", 3u},
  };
  bool differed = false;
  for (const Pair& pair : pairs) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(alone, ec);
    // Each run alone, then both into one directory.
    const CartridgeDisassembly firstAlone = intoTree(pair.rom, alone, scriptOf(pair.first));
    std::filesystem::remove_all(alone, ec);
    const CartridgeDisassembly secondAlone = intoTree(pair.rom, alone, scriptOf(pair.second), pair.secondFrames);
    intoTree(pair.rom, dir, scriptOf(pair.first));
    const CartridgeDisassembly joined = intoTree(pair.rom, dir, scriptOf(pair.second), pair.secondFrames);
    EXPECT_EQ(recordsUnder(dir), 2u);
    const std::vector<std::string> joinedLines = foundLines(renderManifest(joined));
    const std::set<std::size_t> joinedBytes = liftedBytes(joined);
    for (const CartridgeDisassembly* own : {&firstAlone, &secondAlone}) {
      for (const std::string& line : foundLines(renderManifest(*own))) {
        const bool asset = line.rfind("asset ", 0) == 0;
        EXPECT_TRUE(holdsLine(joinedLines, line) || asset) << line;
      }
      for (const std::size_t byte : liftedBytes(*own)) EXPECT_EQ(joinedBytes.count(byte), 1u) << byte;
    }
    differed = differed || foundLines(renderManifest(firstAlone)) != foundLines(renderManifest(secondAlone));
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(alone, ec);
  }
  EXPECT_TRUE(differed) << "two of the runs found different things";
}

TEST(RomRecords, ARecordsOutcomesAndTheEnumerationsNotesStandInTheTree) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-outcomes-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const CartridgeDisassembly first = intoTree(rom, dir, InputScript{});
  ASSERT_TRUE(first.record.has_value());
  ASSERT_FALSE(first.record->enumerationNotes.empty());
  ASSERT_FALSE(first.enumerated.empty());
  // The enumeration's notes stand in the tree of the run that made them.
  for (const std::string& note : first.record->enumerationNotes) EXPECT_TRUE(anyNote(first, note)) << note;

  // A record whose first outcome holds a value no run gives: the next tree's
  // outcome holds it beside the second run's own.
  std::string error;
  const std::optional<FoldedRecords> records = readRecords(dir, rom, error);
  ASSERT_TRUE(records.has_value()) << error;
  ASSERT_EQ(records->heads.size(), 1u);
  std::optional<RunRecord> record = readRecord(records->heads.front().file, rom, error);
  ASSERT_TRUE(record.has_value()) << error;
  RunRecord edited = *record;
  EnumeratedRun& outcome = edited.observation.enumerated.front();
  const std::uint32_t extra = outcome.bits == 8u ? 0xFEu : 0xFFFEu;
  ASSERT_EQ(std::find(outcome.values.begin(), outcome.values.end(), extra), outcome.values.end());
  outcome.values.push_back(extra);
  edited.enumerationNotes.push_back("enumerate sub_008100: a note only the record holds");
  std::filesystem::remove(dir / "runs" / "0001.snagrun.zst", ec);
  ASSERT_TRUE(writeRecord(edited, rom, dir, error)) << error;

  const CartridgeDisassembly again = intoTree(rom, dir, InputScript{});
  ASSERT_GT(again.enumeration.planned, 0u) << "the second run ran";
  const auto held = std::find_if(again.enumerated.begin(), again.enumerated.end(), [&](const EnumeratedRun& run) {
    return run.routine == outcome.routine && run.extents == outcome.extents;
  });
  ASSERT_NE(held, again.enumerated.end());
  EXPECT_NE(std::find(held->values.begin(), held->values.end(), extra), held->values.end());
  EXPECT_TRUE(anyNote(again, "enumerate sub_008100: a note only the record holds"));
  for (const std::string& note : first.record->enumerationNotes) EXPECT_TRUE(anyNote(again, note)) << note;

  // Made from the records alone, the tree says both the records' notes.
  const CartridgeDisassembly kept = intoTree(rom, dir, InputScript{}, 0u);
  EXPECT_TRUE(anyNote(kept, "enumerate sub_008100: a note only the record holds"));
  for (const std::string& note : first.record->enumerationNotes) EXPECT_TRUE(anyNote(kept, note)) << note;
  std::filesystem::remove_all(dir, ec);
}

TEST(RomRecords, ATreeOverTheFoldAndItsOwnRunIsTheTreeOverEveryRecordAndTheRun) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-fold-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  intoTree(rom, dir, InputScript{}, 3u);
  intoTree(rom, dir, InputScript{});
  ASSERT_EQ(recordsUnder(dir), 2u);

  // The tree's request, its records folded as they were read, and the same
  // request with the fold built by `foldRecords` over the records read one by one.
  bool found = false;
  std::string error;
  std::optional<CartridgeRequest> folded = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(folded.has_value()) << error;
  ASSERT_TRUE(folded->records != nullptr);
  ASSERT_EQ(folded->records->heads.size(), 2u);
  std::vector<RunRecord> each;
  for (const RecordHead& head : folded->records->heads) {
    std::optional<RunRecord> one = readRecord(head.file, rom, error);
    ASSERT_TRUE(one.has_value()) << error;
    each.push_back(std::move(*one));
  }
  CartridgeRequest byHand = *folded;
  byHand.records = std::make_shared<const FoldedRecords>(
      FoldedRecords{.folded = foldRecords(each), .heads = folded->records->heads});
  for (CartridgeRequest* request : {&*folded, &byHand}) {
    request->bootMasterCycles = 20u * kRunFrame;
    request->observeRun = true;
    request->runMasterCycles = 12u * kRunFrame;
    request->input = InputScript{};
  }
  const CartridgeDisassembly atRead = disassembleCartridge(*folded);
  const CartridgeDisassembly overEach = disassembleCartridge(byHand);
  EXPECT_EQ(renderManifest(atRead), renderManifest(overEach));
  EXPECT_EQ(renderProgramFile(atRead), renderProgramFile(overEach));
  ASSERT_TRUE(atRead.record.has_value());
  ASSERT_TRUE(overEach.record.has_value());
  EXPECT_TRUE(*atRead.record == *overEach.record);
  // The run is the second record's run, compared whole and counted once.
  EXPECT_TRUE(sameRun(atRead.record->observation, each[1].observation));
  std::filesystem::remove_all(dir, ec);
}

TEST(RomRecords, ATreeSharesTheFoldsContents) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-shared-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  intoTree(rom, dir, InputScript{}, 3u);
  intoTree(rom, dir, InputScript{});
  ASSERT_EQ(recordsUnder(dir), 2u);

  // The tree's request over its fold, and the same request over the records
  // read one by one, held as values and folded with `foldRecords`; each with a
  // run of its own that no record holds, so the run is joined whole.
  bool found = false;
  std::string error;
  std::optional<CartridgeRequest> folded = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(folded.has_value()) << error;
  ASSERT_TRUE(folded->records != nullptr);
  std::vector<RunRecord> each;
  for (const RecordHead& head : folded->records->heads) {
    std::optional<RunRecord> one = readRecord(head.file, rom, error);
    ASSERT_TRUE(one.has_value()) << error;
    each.push_back(std::move(*one));
  }
  CartridgeRequest byHand = *folded;
  byHand.records = std::make_shared<const FoldedRecords>(
      FoldedRecords{.folded = foldRecords(each), .heads = folded->records->heads});
  for (CartridgeRequest* request : {&*folded, &byHand}) {
    request->bootMasterCycles = 20u * kRunFrame;
    request->observeRun = true;
    request->runMasterCycles = 6u * kRunFrame;
    request->input = InputScript{};
  }
  const CartridgeDisassembly tree = disassembleCartridge(*folded);
  const CartridgeDisassembly overValues = disassembleCartridge(byHand);
  ASSERT_TRUE(tree.record.has_value());
  for (const RunRecord& record : each) EXPECT_FALSE(sameRun(tree.record->observation, record.observation));

  // Every content the fold holds is the tree's by handle, in its place in its
  // extent; a content the run adds follows them.
  const RunObservation& fold = folded->records->folded.observation;
  ASSERT_FALSE(fold.staged.empty());
  std::size_t shared = 0;
  for (const StagedRange& range : fold.staged) {
    const auto held = std::find_if(tree.staged.begin(), tree.staged.end(), [&](const StagedRange& r) {
      return r.memory == range.memory && r.bytes == range.bytes;
    });
    ASSERT_NE(held, tree.staged.end()) << range.memory;
    ASSERT_GE(held->contents.size(), range.contents.size()) << range.memory;
    for (std::size_t c = 0; c < range.contents.size(); ++c) {
      EXPECT_EQ(held->contents[c].get(), range.contents[c].get()) << range.memory << " " << c;
      ++shared;
    }
  }
  EXPECT_GT(shared, 0u);
  EXPECT_EQ(tree.origins.base().get(), &fold.origins);

  // The tree is the tree over the records as values.
  EXPECT_EQ(renderManifest(tree), renderManifest(overValues));
  ASSERT_EQ(tree.previews.size(), overValues.previews.size());
  ASSERT_FALSE(tree.previews.empty());
  for (std::size_t i = 0; i < tree.previews.size(); ++i) {
    EXPECT_EQ(tree.previews[i].file, overValues.previews[i].file) << i;
    EXPECT_EQ(tree.previews[i].contents, overValues.previews[i].contents) << i;
    EXPECT_EQ(tree.previews[i].written, overValues.previews[i].written) << i;
  }
  std::filesystem::remove_all(dir, ec);
}

TEST(RomRecords, ARunARecordAlreadyHoldsIsCountedOnce) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-once-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const std::vector<std::uint8_t> rom = examples::enumeratingImage();
  const CartridgeDisassembly first = intoTree(rom, dir, InputScript{});
  ASSERT_TRUE(first.record.has_value());
  ASSERT_FALSE(first.moved.empty());
  ASSERT_FALSE(first.enumerated.empty());

  // The record of the same run with another outcome: a value no run gives.
  std::string error;
  std::optional<RunRecord> edited = readRecord(dir / "runs" / "0001.snagrun.zst", rom, error);
  ASSERT_TRUE(edited.has_value()) << error;
  EnumeratedRun& outcome = edited->observation.enumerated.front();
  const std::uint32_t extra = outcome.bits == 8u ? 0xFEu : 0xFFFEu;
  ASSERT_EQ(std::find(outcome.values.begin(), outcome.values.end(), extra), outcome.values.end());
  outcome.values.push_back(extra);
  std::filesystem::remove(dir / "runs" / "0001.snagrun.zst", ec);
  ASSERT_TRUE(writeRecord(*edited, rom, dir, error)) << error;

  const CartridgeDisassembly again = intoTree(rom, dir, InputScript{});
  ASSERT_TRUE(again.record.has_value());
  EXPECT_TRUE(sameRun(again.record->observation, edited->observation));
  // The ranges count as the record counts them, not twice.
  ASSERT_EQ(again.moved.size(), first.moved.size());
  for (std::size_t i = 0; i < first.moved.size(); ++i) {
    EXPECT_EQ(again.moved[i].site, first.moved[i].site) << i;
    EXPECT_EQ(again.moved[i].times, first.moved[i].times) << i;
  }
  // The outcomes are the record's and the run's joined.
  const auto held = std::find_if(again.enumerated.begin(), again.enumerated.end(), [&](const EnumeratedRun& run) {
    return run.routine == outcome.routine && run.extents == outcome.extents;
  });
  ASSERT_NE(held, again.enumerated.end());
  EXPECT_NE(std::find(held->values.begin(), held->values.end(), extra), held->values.end());
  for (const std::uint32_t value : first.enumerated.front().values) {
    EXPECT_NE(std::find(held->values.begin(), held->values.end(), value), held->values.end()) << value;
  }
  std::filesystem::remove_all(dir, ec);
}

TEST(RomRecords, ATreeMadeFromItsRecordsAloneIsTheTreeTheRunWrote) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-norun-test";
  for (const std::vector<std::uint8_t>& rom : {examples::buttonDispatchImage(), examples::enumeratingImage()}) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const CartridgeDisassembly ran = intoTree(rom, dir, scriptOf("frame 2 1 start\nframe 4 1 none\n"));
    const std::map<std::string, std::string> before = filesUnder(dir);
    const CartridgeDisassembly kept = intoTree(rom, dir, InputScript{}, 0u);
    EXPECT_FALSE(kept.record.has_value()) << "a disassembly with no run of its own keeps no record";
    EXPECT_EQ(kept.enumeration.planned, 0u);
    EXPECT_EQ(filesUnder(dir), before);
    EXPECT_EQ(renderManifest(kept), renderManifest(ran));
    std::filesystem::remove_all(dir, ec);
  }
}

TEST(RomRecords, AKeptStagedLineWiderThanThePieceTheRunLiftsKeepsItsBytes) {
  const CartridgeDisassembly ran = stagedLift();
  const AssetFile* narrow = assetNamed(ran, "vram/00_9100.bin");
  ASSERT_NE(narrow, nullptr) << renderManifest(ran);
  CartridgeRequest request;
  request.assets = {ManifestAsset{.file = "vram/wide.bin",
                                  .first = 0x009100u,
                                  .bytes = narrow->bytes.size() + 4u,
                                  .classes = {RegisterClass::Vram},
                                  .also = {},
                                  .kind = MovedKind::Staged}};
  const CartridgeDisassembly d = stagedLift(request);
  const AssetFile* wide = assetNamed(d, "vram/wide.bin");
  ASSERT_NE(wide, nullptr) << renderManifest(d);
  EXPECT_EQ(wide->first, 0x009100u);
  EXPECT_GE(wide->bytes.size(), narrow->bytes.size() + 4u);
  EXPECT_EQ(assetNamed(d, "vram/00_9100.bin"), nullptr) << "the two are one file";
}

TEST(RomRecords, ASheetNoLandingAndATableNoWalkDescribesKeepTheFormTheyHaveOnDisk) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "snaggletooth-records-sheet-test";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const std::vector<std::uint8_t> rom = examples::drawingImage();
  const CartridgeDisassembly drawn = intoTree(rom, dir, InputScript{});
  std::vector<const AssetFile*> sheets;
  std::vector<const AssetFile*> tables;
  for (const AssetFile& asset : drawn.assets) {
    if (asset.file.rfind("tiles/", 0) == 0 && asset.file.ends_with(".png")) sheets.push_back(&asset);
    if (asset.file.rfind("hdma/", 0) == 0 && asset.file.ends_with(".hdma")) tables.push_back(&asset);
  }
  ASSERT_FALSE(sheets.empty()) << renderManifest(drawn);
  ASSERT_FALSE(tables.empty()) << renderManifest(drawn);
  std::filesystem::remove_all(dir / "runs", ec);
  ASSERT_FALSE(std::filesystem::exists(dir / "runs"));

  // A run too short to carry anything: the sheets' lines are all that is left.
  bool found = false;
  std::string error;
  std::optional<CartridgeRequest> request = treeRequest(rom, dir, found, error);
  ASSERT_TRUE(request.has_value()) << error;
  request->observeRun = true;
  request->runMasterCycles = 1u;
  request->bootMasterCycles = 20u * kRunFrame;
  const CartridgeDisassembly uncarried = disassembleCartridge(*request);
  EXPECT_TRUE(uncarried.landed.empty());
  EXPECT_TRUE(uncarried.walked.empty());
  for (const AssetFile* table : tables) {
    const AssetFile* kept = assetNamed(uncarried, table->file);
    ASSERT_NE(kept, nullptr) << table->file << "\n" << renderManifest(uncarried);
    EXPECT_EQ(kept->unit, table->unit) << table->file;
    EXPECT_EQ(kept->indirect, table->indirect) << table->file;
    EXPECT_EQ(kept->written, table->written) << table->file;
    EXPECT_FALSE(anyNote(uncarried, table->file)) << table->file;
  }
  for (const AssetFile* sheet : sheets) {
    const AssetFile* kept = assetNamed(uncarried, sheet->file);
    ASSERT_NE(kept, nullptr) << sheet->file << "\n" << renderManifest(uncarried);
    EXPECT_EQ(kept->depth, sheet->depth) << sheet->file;
    EXPECT_EQ(kept->palette, sheet->palette) << sheet->file;
    EXPECT_EQ(kept->written, sheet->written) << sheet->file;
    EXPECT_FALSE(anyNote(uncarried, sheet->file)) << sheet->file;
  }
  // Without the file on disk the sheet and the table are bytes, and say why.
  for (const AssetFile* sheet : sheets) std::filesystem::remove(dir / sheet->file, ec);
  for (const AssetFile* table : tables) std::filesystem::remove(dir / table->file, ec);
  const CartridgeDisassembly missing = disassembleCartridge(*request);
  for (const AssetFile* sheet : sheets) {
    const std::string bin = sheet->file.substr(0, sheet->file.size() - 4u) + ".bin";
    EXPECT_NE(assetNamed(missing, bin), nullptr) << bin;
    EXPECT_TRUE(anyNote(missing, bin + ": no landing names its depth; written as bytes")) << bin;
  }
  for (const AssetFile* table : tables) {
    const std::string bin = table->file.substr(0, table->file.size() - 5u) + ".bin";
    EXPECT_NE(assetNamed(missing, bin), nullptr) << bin;
    EXPECT_TRUE(anyNote(missing, bin + ": no walk names its unit; written as bytes")) << bin;
  }
  std::filesystem::remove_all(dir, ec);
}

}  // namespace snaggletooth::disasm
