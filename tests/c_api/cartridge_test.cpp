// The C API's cartridge functions (`snaggletooth/snaggletooth.h`): the header, the map, the declared
// save, the board, the copier header with its description, and where a bus address lands, both
// ways. Each case hands the same bytes to the C function and to the C++ one it forwards to
// (`snes/cartridge.h`) and holds the two to the same answer, field for field.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/cartridge.h"
#include "twin.h"

namespace snaggletooth {
namespace {

using namespace c_api_test;

constexpr std::size_t kLoRomSite = 0x7FC0u;

// Each C++ enum's C value, written out here rather than taken from the library.
snag_map cMap(CartridgeMap map) {
  switch (map) {
    case CartridgeMap::LoRom: return SNAG_MAP_LOROM;
    case CartridgeMap::HiRom: return SNAG_MAP_HIROM;
    case CartridgeMap::ExHiRom: return SNAG_MAP_EXHIROM;
  }
  return SNAG_MAP_FROM_HEADER;
}

constexpr std::array<snag_coprocessor, 13> kCoprocessors{
    SNAG_COPROCESSOR_NONE,  SNAG_COPROCESSOR_DSP,     SNAG_COPROCESSOR_GSU,   SNAG_COPROCESSOR_OBC1,
    SNAG_COPROCESSOR_SA1,   SNAG_COPROCESSOR_SDD1,    SNAG_COPROCESSOR_SRTC,  SNAG_COPROCESSOR_OTHER,
    SNAG_COPROCESSOR_SPC7110, SNAG_COPROCESSOR_ST010, SNAG_COPROCESSOR_ST018, SNAG_COPROCESSOR_CX4,
    SNAG_COPROCESSOR_UNKNOWN};

snag_coprocessor cCoprocessor(Coprocessor coprocessor) {
  return kCoprocessors[static_cast<std::size_t>(coprocessor)];
}

snag_video_standard cVideo(VideoStandard video) {
  switch (video) {
    case VideoStandard::Ntsc: return SNAG_VIDEO_NTSC;
    case VideoStandard::Pal: return SNAG_VIDEO_PAL;
    case VideoStandard::Unknown: return SNAG_VIDEO_UNKNOWN;
  }
  return SNAG_VIDEO_UNKNOWN;
}

snag_copier cCopier(Copier copier) {
  switch (copier) {
    case Copier::SuperWildCard: return SNAG_COPIER_SUPER_WILD_CARD;
    case Copier::ProFighter: return SNAG_COPIER_PRO_FIGHTER;
    case Copier::GameDoctor: return SNAG_COPIER_GAME_DOCTOR;
    case Copier::SuperUfo: return SNAG_COPIER_SUPER_UFO;
    case Copier::Unnamed: return SNAG_COPIER_UNNAMED;
  }
  return SNAG_COPIER_UNNAMED;
}

snag_cartridge_region cRegion(CartridgeRegion region) {
  switch (region) {
    case CartridgeRegion::System: return SNAG_CARTRIDGE_SYSTEM;
    case CartridgeRegion::WorkRam: return SNAG_CARTRIDGE_WORK_RAM;
    case CartridgeRegion::Rom: return SNAG_CARTRIDGE_ROM;
    case CartridgeRegion::SaveRam: return SNAG_CARTRIDGE_SAVE_RAM;
    case CartridgeRegion::Coprocessor: return SNAG_CARTRIDGE_COPROCESSOR;
  }
  return SNAG_CARTRIDGE_SYSTEM;
}

std::uint8_t flag(bool on) { return on ? 1u : 0u; }

void put16(std::vector<std::uint8_t>& rom, std::size_t at, std::uint16_t value) {
  rom[at] = static_cast<std::uint8_t>(value & 0xFFu);
  rom[at + 1] = static_cast<std::uint8_t>(value >> 8);
}

// A 512 KB LoROM image, every byte naming its own offset, with a header at $7FC0: the title
// "C API HEADER", the fast LoROM map mode, a DSP with RAM and a battery, 8 KB of save, country $01,
// developer $33 with an extended header ("XY", "GAME", expansion codes $02 and $03, special version
// $01), a checksum agreeing with its complement, and the ten vectors each naming its slot.
std::vector<std::uint8_t> authoredLoRom() {
  std::vector<std::uint8_t> rom(512u * 1024u);
  for (std::size_t i = 0; i < rom.size(); ++i) {
    rom[i] = static_cast<std::uint8_t>(i ^ (i >> 8) ^ (i >> 16));
  }
  const std::size_t site = kLoRomSite;
  const char title[] = "C API HEADER         ";
  std::memcpy(rom.data() + site, title, 21u);
  rom[site + 0x15] = 0x30u;  // LoROM, fast
  rom[site + 0x16] = 0x05u;  // a DSP, RAM and a battery
  rom[site + 0x17] = 0x09u;  // 512 KB of ROM
  rom[site + 0x18] = 0x03u;  // 8 KB of save
  rom[site + 0x19] = 0x01u;
  rom[site + 0x1A] = 0x33u;
  rom[site + 0x1B] = 0x02u;
  put16(rom, site + 0x1C, 0x1234u);
  put16(rom, site + 0x1E, 0xEDCBu);
  put16(rom, site + 0x24, 0x8E04u);
  put16(rom, site + 0x26, 0x8E06u);
  put16(rom, site + 0x28, 0x8E08u);
  put16(rom, site + 0x2A, 0x8E0Au);
  put16(rom, site + 0x2E, 0x8E0Eu);
  put16(rom, site + 0x34, 0x8F04u);
  put16(rom, site + 0x38, 0x8F08u);
  put16(rom, site + 0x3A, 0x8F0Au);
  put16(rom, site + 0x3C, 0x8F0Cu);
  put16(rom, site + 0x3E, 0x8F0Eu);
  const std::size_t extended = site - 0x10u;
  const char codes[] = "XYGAME";
  std::memcpy(rom.data() + extended, codes, 6u);
  for (std::size_t i = 0x6u; i < 0xCu; ++i) rom[extended + i] = 0u;
  rom[extended + 0xC] = 0x02u;
  rom[extended + 0xD] = 0x03u;
  rom[extended + 0xE] = 0x01u;
  rom[extended + 0xF] = 0x00u;
  return rom;
}

// Holds every field of a C header to the C++ header's.
void expectSameHeader(const snag_cartridge_header& c, const CartridgeHeader& cpp) {
  EXPECT_EQ(c.offset, cpp.offset);
  EXPECT_EQ(c.map, cMap(cpp.map));
  EXPECT_EQ(std::string(c.title), cpp.title);
  EXPECT_EQ(c.map_mode, cpp.mapMode);
  EXPECT_EQ(c.fast_rom, flag(cpp.fastRom));
  EXPECT_EQ(c.chipset, cpp.chipset);
  EXPECT_EQ(c.coprocessor, cCoprocessor(cpp.coprocessor));
  EXPECT_EQ(c.has_ram, flag(cpp.hasRam));
  EXPECT_EQ(c.has_battery, flag(cpp.hasBattery));
  EXPECT_EQ(c.has_clock, flag(cpp.hasClock));
  EXPECT_EQ(c.chipset_subtype, cpp.chipsetSubtype);
  EXPECT_EQ(c.rom_size_code, cpp.romSizeCode);
  EXPECT_EQ(c.rom_size_bytes, cpp.romSizeBytes);
  EXPECT_EQ(c.save_size_code, cpp.saveSizeCode);
  EXPECT_EQ(c.save_ram_bytes, cpp.saveRamBytes);
  EXPECT_EQ(c.country, cpp.country);
  EXPECT_EQ(c.video, cVideo(cpp.video));
  EXPECT_EQ(c.developer, cpp.developer);
  EXPECT_EQ(c.version, cpp.version);
  EXPECT_EQ(c.complement, cpp.complement);
  EXPECT_EQ(c.checksum, cpp.checksum);
  EXPECT_EQ(c.checksum_agrees, flag(cpp.checksumAgrees));
  EXPECT_EQ(c.extended_set, flag(cpp.extended.has_value()));
  const ExtendedHeader extended = cpp.extended.value_or(ExtendedHeader{});
  EXPECT_EQ(std::string(c.extended.maker_code), extended.makerCode);
  EXPECT_EQ(std::string(c.extended.game_code), extended.gameCode);
  EXPECT_EQ(c.extended.expansion_flash_size_code, extended.expansionFlashSizeCode);
  EXPECT_EQ(c.extended.expansion_ram_size_code, extended.expansionRamSizeCode);
  EXPECT_EQ(c.extended.expansion_ram_bytes, extended.expansionRamBytes);
  EXPECT_EQ(c.extended.special_version, extended.specialVersion);
  EXPECT_EQ(c.native.cop, cpp.native.cop);
  EXPECT_EQ(c.native.brk, cpp.native.brk);
  EXPECT_EQ(c.native.abort, cpp.native.abort);
  EXPECT_EQ(c.native.nmi, cpp.native.nmi);
  EXPECT_EQ(c.native.irq, cpp.native.irq);
  EXPECT_EQ(c.emulation.cop, cpp.emulation.cop);
  EXPECT_EQ(c.emulation.abort, cpp.emulation.abort);
  EXPECT_EQ(c.emulation.nmi, cpp.emulation.nmi);
  EXPECT_EQ(c.emulation.reset, cpp.emulation.reset);
  EXPECT_EQ(c.emulation.irq, cpp.emulation.irq);
}

void expectSameCopierHeader(const snag_copier_header& c, const CopierHeader& cpp) {
  EXPECT_EQ(c.copier, cCopier(cpp.copier));
  EXPECT_EQ(c.declared_rom_bytes, cpp.declaredRomBytes);
  EXPECT_EQ(c.program_mapping_set, flag(cpp.programMapping.has_value()));
  EXPECT_EQ(c.program_mapping, cpp.programMapping ? cMap(*cpp.programMapping) : SNAG_MAP_FROM_HEADER);
  EXPECT_EQ(c.save_mapping_set, flag(cpp.saveMapping.has_value()));
  EXPECT_EQ(c.save_mapping, cpp.saveMapping ? cMap(*cpp.saveMapping) : SNAG_MAP_FROM_HEADER);
  EXPECT_EQ(c.save_ram_set, flag(cpp.saveRamBytes.has_value()));
  EXPECT_EQ(c.save_ram_bytes, cpp.saveRamBytes.value_or(0u));
  EXPECT_EQ(c.jump_entry, flag(cpp.jumpEntry));
  EXPECT_EQ(c.multi_file, flag(cpp.multiFile));
  EXPECT_EQ(c.file_type, cpp.fileType);
  EXPECT_EQ(c.mode_word, cpp.modeWord);
  EXPECT_EQ(c.dsp1, flag(cpp.dsp1));
  EXPECT_EQ(c.has_save_ram, flag(cpp.hasSaveRam));
}

// ---- the header ----------------------------------------------------------------------------

TEST(SnagCartridge, TheHeaderIsReadAsTheCppReadsIt) {
  const std::vector<std::uint8_t> authored = authoredLoRom();
  const std::vector<std::uint8_t> headed = headedCartridge();

  snag_cartridge_header c{};
  EXPECT_EQ(snag_cartridge_header_of(authored.data(), authored.size(), &c), SNAG_OK);
  const std::optional<CartridgeHeader> cpp = parseCartridgeHeader(authored);
  ASSERT_TRUE(cpp.has_value());
  expectSameHeader(c, *cpp);
  EXPECT_EQ(std::string(c.title), "C API HEADER");
  EXPECT_EQ(c.fast_rom, 1u);
  EXPECT_EQ(c.coprocessor, SNAG_COPROCESSOR_DSP);
  EXPECT_EQ(c.extended_set, 1u);
  EXPECT_EQ(std::string(c.extended.maker_code), "XY");
  EXPECT_EQ(std::string(c.extended.game_code), "GAME");
  EXPECT_EQ(c.native.nmi, 0x8E0Au);
  EXPECT_EQ(c.emulation.reset, 0x8F0Cu);

  snag_cartridge_header h{};
  EXPECT_EQ(snag_cartridge_header_of(headed.data(), headed.size(), &h), SNAG_OK);
  const std::optional<CartridgeHeader> hpp = parseCartridgeHeader(headed);
  ASSERT_TRUE(hpp.has_value());
  expectSameHeader(h, *hpp);
  EXPECT_EQ(h.map, SNAG_MAP_HIROM);
  EXPECT_EQ(h.extended_set, 0u);
  EXPECT_EQ(std::string(h.extended.maker_code), "");

  const std::vector<std::uint8_t> small(100u, 0u);
  snag_cartridge_header untouched{};
  untouched.offset = 77u;
  EXPECT_EQ(snag_cartridge_header_of(small.data(), small.size(), &untouched), SNAG_NOT_FOUND);
  EXPECT_EQ(untouched.offset, 77u);
  EXPECT_EQ(snag_cartridge_header_of(nullptr, 0u, &untouched), SNAG_NOT_FOUND);
  EXPECT_EQ(snag_cartridge_header_of(nullptr, 5u, &untouched), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_cartridge_header_of(authored.data(), authored.size(), nullptr), SNAG_NULL_ARGUMENT);
}

TEST(SnagCartridge, TheMapTheSaveAndTheBoardAreTheHeaders) {
  const std::vector<std::vector<std::uint8_t>> images{authoredLoRom(), headedCartridge(), litCartridge(),
                                                      std::vector<std::uint8_t>{}};
  for (std::size_t i = 0; i < images.size(); ++i) {
    SCOPED_TRACE("image " + std::to_string(i));
    const std::vector<std::uint8_t>& rom = images[i];
    const std::uint8_t* bytes = rom.empty() ? nullptr : rom.data();
    snag_map map = SNAG_MAP_FROM_HEADER;
    EXPECT_EQ(snag_cartridge_map(bytes, rom.size(), &map), SNAG_OK);
    EXPECT_EQ(map, cMap(detectCartridgeMap(rom)));
    EXPECT_EQ(snag_declared_save_ram_bytes(bytes, rom.size()), declaredSaveRamBytes(rom));
    snag_cartridge_board board{};
    EXPECT_EQ(snag_cartridge_board_of(bytes, rom.size(), &board), SNAG_OK);
    const CartridgeBoard cpp = cartridgeBoard(rom);
    EXPECT_EQ(board.map, cMap(cpp.map));
    EXPECT_EQ(board.coprocessor, cCoprocessor(cpp.coprocessor));
    EXPECT_EQ(board.save_ram_bytes, cpp.saveRamBytes);
  }

  snag_map map = SNAG_MAP_FROM_HEADER;
  EXPECT_EQ(snag_cartridge_map(images[2].data(), images[2].size(), &map), SNAG_OK);
  EXPECT_EQ(map, SNAG_MAP_LOROM);
  EXPECT_EQ(snag_cartridge_map(nullptr, 0u, &map), SNAG_OK);
  EXPECT_EQ(map, SNAG_MAP_LOROM);
  EXPECT_EQ(snag_declared_save_ram_bytes(images[1].data(), images[1].size()), kHeadedSaveBytes);
  snag_cartridge_board board{};
  EXPECT_EQ(snag_cartridge_board_of(images[0].data(), images[0].size(), &board), SNAG_OK);
  EXPECT_EQ(board.coprocessor, SNAG_COPROCESSOR_DSP);

  EXPECT_EQ(snag_cartridge_map(nullptr, 5u, &map), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_cartridge_map(images[0].data(), images[0].size(), nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_declared_save_ram_bytes(nullptr, 5u), 0u);
  EXPECT_EQ(snag_cartridge_board_of(nullptr, 5u, &board), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_cartridge_board_of(images[0].data(), images[0].size(), nullptr), SNAG_NULL_ARGUMENT);
}

// ---- the copier header ---------------------------------------------------------------------

// A Super Wild Card file: its ID at bytes 8-9, 64 KB declared in 8 KB units, the mode byte naming a
// HiROM program, a save mapped HiROM, 8 KB of save (bits 3-2 01) and further files, a program.
std::vector<std::uint8_t> superWildCardFile() {
  std::vector<std::uint8_t> file(1024u, 0u);
  file[0] = 8u;
  file[1] = 0u;
  file[2] = 0x10u | 0x20u | 0x04u | 0x40u;
  file[8] = 0xAAu;
  file[9] = 0xBBu;
  file[10] = 0x04u;
  return file;
}

// A Pro Fighter file: 32 KB declared, more files to follow, the HiROM ROM-mode byte, and the mode
// word naming ROM, a DSP-1 and save RAM.
std::vector<std::uint8_t> proFighterFile() {
  std::vector<std::uint8_t> file(512u + 32768u, 0u);
  file[0] = 4u;
  file[2] = 0x40u;
  file[3] = 0x80u;
  put16(file, 4u, 0x82FDu);
  return file;
}

TEST(SnagCartridge, TheCopierHeaderIsReadWhole) {
  EXPECT_EQ(SNAG_COPIER_HEADER_BYTES, kCopierHeaderBytes);
  const std::vector<std::uint8_t> lit = litCartridge();
  std::vector<std::uint8_t> unnamed(512u, 0u);
  unnamed.insert(unnamed.end(), lit.begin(), lit.end());
  const std::vector<std::vector<std::uint8_t>> files{superWildCardFile(), proFighterFile(), unnamed};
  const std::array<snag_copier, 3> named{SNAG_COPIER_SUPER_WILD_CARD, SNAG_COPIER_PRO_FIGHTER,
                                         SNAG_COPIER_UNNAMED};

  for (std::size_t i = 0; i < files.size(); ++i) {
    SCOPED_TRACE("file " + std::to_string(i));
    const std::vector<std::uint8_t>& file = files[i];
    snag_copier_header c{};
    EXPECT_EQ(snag_copier_header_of(file.data(), file.size(), &c), SNAG_OK);
    const std::optional<CopierHeader> cpp = readCopierHeader(file);
    ASSERT_TRUE(cpp.has_value());
    expectSameCopierHeader(c, *cpp);
    EXPECT_EQ(c.copier, named[i]);

    const std::size_t imageBytes = file.size() - kCopierHeaderBytes;
    const std::string text = describeCopierHeader(*cpp, imageBytes);
    std::array<char, 256> out{};
    std::size_t length = 0;
    EXPECT_EQ(snag_copier_header_text(&c, imageBytes, out.data(), out.size(), &length), SNAG_OK);
    EXPECT_EQ(length, text.size());
    EXPECT_EQ(std::string(out.data()), text);

    std::array<char, 10> cut{};
    cut.fill('#');
    length = 0;
    EXPECT_EQ(snag_copier_header_text(&c, imageBytes, cut.data(), cut.size(), &length), SNAG_OK);
    EXPECT_EQ(std::string(cut.data()), text.substr(0, 9));
    EXPECT_EQ(length, text.size());

    length = 0;
    EXPECT_EQ(snag_copier_header_text(&c, imageBytes, nullptr, 0u, &length), SNAG_OK);
    EXPECT_EQ(length, text.size());
  }

  // The Super Wild Card's fields as the file writes them.
  snag_copier_header swc{};
  EXPECT_EQ(snag_copier_header_of(files[0].data(), files[0].size(), &swc), SNAG_OK);
  EXPECT_EQ(swc.declared_rom_bytes, 65536u);
  EXPECT_EQ(swc.program_mapping, SNAG_MAP_HIROM);
  EXPECT_EQ(swc.save_mapping, SNAG_MAP_HIROM);
  EXPECT_EQ(swc.save_ram_bytes, 8192u);
  EXPECT_EQ(swc.multi_file, 1u);
  EXPECT_EQ(swc.file_type, 0x04u);
  snag_copier_header fig{};
  EXPECT_EQ(snag_copier_header_of(files[1].data(), files[1].size(), &fig), SNAG_OK);
  EXPECT_EQ(fig.program_mapping_set, 1u);
  EXPECT_EQ(fig.save_mapping_set, 0u);
  EXPECT_EQ(fig.mode_word, 0x82FDu);
  EXPECT_EQ(fig.has_save_ram, 1u);

  snag_copier_header none{};
  none.declared_rom_bytes = 77u;
  EXPECT_EQ(snag_copier_header_of(lit.data(), lit.size(), &none), SNAG_NOT_FOUND);
  EXPECT_EQ(none.declared_rom_bytes, 77u);

  std::size_t length = 0;
  snag_copier_header bad = swc;
  bad.copier = outOfRange<snag_copier>(5);
  EXPECT_EQ(snag_copier_header_text(&bad, 0u, nullptr, 0u, &length), SNAG_BAD_ARGUMENT);
  bad = swc;
  bad.save_mapping_set = 0u;
  EXPECT_EQ(snag_copier_header_text(&bad, 0u, nullptr, 0u, &length), SNAG_BAD_ARGUMENT);
  bad = swc;
  bad.jump_entry = 2u;
  EXPECT_EQ(snag_copier_header_text(&bad, 0u, nullptr, 0u, &length), SNAG_BAD_ARGUMENT);
  bad = swc;
  bad.program_mapping = SNAG_MAP_FROM_HEADER;
  EXPECT_EQ(snag_copier_header_text(&bad, 0u, nullptr, 0u, &length), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_copier_header_text(nullptr, 0u, nullptr, 0u, &length), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_copier_header_text(&swc, 0u, nullptr, 5u, &length), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_copier_header_of(nullptr, 5u, &none), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_copier_header_of(lit.data(), lit.size(), nullptr), SNAG_NULL_ARGUMENT);
}

// ---- where an address lands ----------------------------------------------------------------

TEST(SnagCartridge, AnAddressLandsWhereTheBoardSaysIt) {
  const std::vector<std::uint8_t> headed = headedCartridge();
  const std::vector<std::uint8_t> lit = litCartridge();
  snag_cartridge_board headedBoard{};
  snag_cartridge_board litBoard{};
  EXPECT_EQ(snag_cartridge_board_of(headed.data(), headed.size(), &headedBoard), SNAG_OK);
  EXPECT_EQ(snag_cartridge_board_of(lit.data(), lit.size(), &litBoard), SNAG_OK);
  const snag_cartridge_board chipBoard{SNAG_MAP_LOROM, SNAG_COPROCESSOR_DSP, 0u};
  const std::array<snag_cartridge_board, 3> boards{headedBoard, litBoard, chipBoard};
  const std::array<CartridgeBoard, 3> cppBoards{cartridgeBoard(headed), cartridgeBoard(lit),
                                                CartridgeBoard{CartridgeMap::LoRom, Coprocessor::Dsp, 0u}};
  constexpr std::size_t kImageBytes = 65536u;

  for (std::size_t b = 0; b < boards.size(); ++b) {
    SCOPED_TRACE("board " + std::to_string(b));
    std::size_t regions = 0, offsets = 0, saves = 0;
    std::uint32_t firstRegion = 0, firstOffset = 0, firstSave = 0;
    const std::uint32_t every = b == 0 ? 1u : 251u;
    for (std::uint32_t address = 0; address <= 0xFFFFFFu; ++address) {
      snag_cartridge_region region = SNAG_CARTRIDGE_SYSTEM;
      if (snag_cartridge_region_of(&boards[b], address, &region) != SNAG_OK ||
          region != cRegion(cartridgeRegion(cppBoards[b], address))) {
        if (regions++ == 0) firstRegion = address;
      }
      if (address % every != 0u) continue;
      std::size_t offset = 0;
      const snag_status found = snag_rom_offset(&boards[b], address, kImageBytes, &offset);
      const std::optional<std::size_t> cppOffset = romOffset(cppBoards[b], address, kImageBytes);
      if ((found == SNAG_OK ? std::optional<std::size_t>(offset) : std::nullopt) != cppOffset ||
          (found != SNAG_OK && found != SNAG_NOT_FOUND)) {
        if (offsets++ == 0) firstOffset = address;
      }
      std::size_t save = 0;
      const snag_status saved = snag_save_ram_offset(&boards[b], address, &save);
      const std::optional<std::size_t> cppSave = saveRamOffset(cppBoards[b], address);
      if ((saved == SNAG_OK ? std::optional<std::size_t>(save) : std::nullopt) != cppSave ||
          (saved != SNAG_OK && saved != SNAG_NOT_FOUND)) {
        if (saves++ == 0) firstSave = address;
      }
    }
    EXPECT_EQ(regions, 0u) << "the first address whose region disagrees is " << firstRegion;
    EXPECT_EQ(offsets, 0u) << "the first address whose image offset disagrees is " << firstOffset;
    EXPECT_EQ(saves, 0u) << "the first address whose save offset disagrees is " << firstSave;
  }

  std::size_t addresses = 0;
  std::size_t firstAddress = 0;
  for (const CartridgeMap map : {CartridgeMap::LoRom, CartridgeMap::HiRom, CartridgeMap::ExHiRom}) {
    for (std::size_t offset = 0; offset <= 8u * 1024u * 1024u; offset += 4096u) {
      std::uint32_t address = 0;
      const snag_status found = snag_rom_address(cMap(map), offset, &address);
      const std::optional<std::uint32_t> cpp = romAddress(map, offset);
      if ((found == SNAG_OK ? std::optional<std::uint32_t>(address) : std::nullopt) != cpp ||
          (found != SNAG_OK && found != SNAG_NOT_FOUND)) {
        if (addresses++ == 0) firstAddress = offset;
      }
    }
  }
  EXPECT_EQ(addresses, 0u) << "the first offset whose address disagrees is " << firstAddress;

  // The headed board's save window and its image under HiROM.
  snag_cartridge_region region = SNAG_CARTRIDGE_SYSTEM;
  EXPECT_EQ(snag_cartridge_region_of(&headedBoard, 0x206000u, &region), SNAG_OK);
  EXPECT_EQ(region, SNAG_CARTRIDGE_SAVE_RAM);
  std::size_t offset = 77u;
  EXPECT_EQ(snag_rom_offset(&headedBoard, 0x206000u, kImageBytes, &offset), SNAG_NOT_FOUND);
  EXPECT_EQ(offset, 77u);
  EXPECT_EQ(snag_rom_offset(&headedBoard, 0xC01234u, kImageBytes, &offset), SNAG_OK);
  EXPECT_EQ(offset, 0x1234u);
  std::uint32_t address = 0;
  EXPECT_EQ(snag_rom_address(SNAG_MAP_HIROM, 0x1234u, &address), SNAG_OK);
  EXPECT_EQ(address, 0xC01234u);

  snag_cartridge_board unread = headedBoard;
  unread.map = SNAG_MAP_FROM_HEADER;
  std::size_t save = 0;
  EXPECT_EQ(snag_cartridge_region_of(&unread, 0u, &region), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_rom_offset(&unread, 0u, kImageBytes, &offset), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_save_ram_offset(&unread, 0u, &save), SNAG_BAD_ARGUMENT);
  snag_cartridge_board pastLast = headedBoard;
  pastLast.coprocessor = outOfRange<snag_coprocessor>(13);
  EXPECT_EQ(snag_cartridge_region_of(&pastLast, 0u, &region), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_rom_offset(&pastLast, 0u, kImageBytes, &offset), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_save_ram_offset(&pastLast, 0u, &save), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_rom_address(SNAG_MAP_FROM_HEADER, 0u, &address), SNAG_BAD_ARGUMENT);

  EXPECT_EQ(snag_cartridge_region_of(nullptr, 0u, &region), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_cartridge_region_of(&headedBoard, 0u, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_rom_offset(nullptr, 0u, kImageBytes, &offset), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_rom_offset(&headedBoard, 0u, kImageBytes, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_save_ram_offset(nullptr, 0u, &save), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_save_ram_offset(&headedBoard, 0u, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_rom_address(SNAG_MAP_LOROM, 0u, nullptr), SNAG_NULL_ARGUMENT);
}

}  // namespace
}  // namespace snaggletooth
