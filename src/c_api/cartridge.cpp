// The C API's cartridge functions: the header, the map, the declared save, the board, where a bus
// address lands and the address that reads an image offset, and the copier header with its one-line
// description. Each reads only the bytes it is handed and needs no machine; each ranges its C values,
// makes one call into the C++ library (`snaggletooth/snes/cartridge.h`), and converts what comes
// back.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string>

#include "handle.h"

using namespace snag_c;

namespace {

// An image handed over as a pointer and a length: NULL with a length of 0 is the empty image, and
// NULL with any other length is no image at all.
[[nodiscard]] std::optional<std::span<const std::uint8_t>> imageOf(const std::uint8_t* bytes,
                                                                   std::size_t size) noexcept {
  if (bytes == nullptr) {
    if (size != 0u) return std::nullopt;
    return std::span<const std::uint8_t>{};
  }
  return std::span<const std::uint8_t>(bytes, size);
}

// Copies text into a char array of N + 1 zeroed bytes, at most N characters, so the array always
// ends in a NUL.
template <std::size_t Capacity>
void copyText(const std::string& text, char (&out)[Capacity]) noexcept {
  static_assert(Capacity > 0u);
  std::memset(out, 0, Capacity);
  std::memcpy(out, text.data(), std::min(text.size(), Capacity - 1u));
}

[[nodiscard]] snag_cartridge_board boardOf(const st::CartridgeBoard& board) noexcept {
  return snag_cartridge_board{mapOf(board.map), coprocessorOf(board.coprocessor), board.saveRamBytes};
}

// The C++ board a C one names, or nothing for a map or a coprocessor out of range.
[[nodiscard]] std::optional<st::CartridgeBoard> boardOf(const snag_cartridge_board& board) noexcept {
  const std::optional<st::CartridgeMap> map = cartridgeMapOf(board.map);
  const std::optional<st::Coprocessor> coprocessor = coprocessorOf(board.coprocessor);
  if (!map || !coprocessor) return std::nullopt;
  return st::CartridgeBoard{*map, *coprocessor, board.save_ram_bytes};
}

}  // namespace

snag_status snag_cartridge_header_of(const std::uint8_t* rom, std::size_t size,
                                     snag_cartridge_header* out) {
  const std::optional<std::span<const std::uint8_t>> image = imageOf(rom, size);
  if (!image || out == nullptr) return SNAG_NULL_ARGUMENT;
  try {
    const std::optional<st::CartridgeHeader> read = st::parseCartridgeHeader(*image);
    if (!read) return SNAG_NOT_FOUND;
    const st::CartridgeHeader& h = *read;
    snag_cartridge_header header{};
    header.offset = h.offset;
    header.map = mapOf(h.map);
    copyText(h.title, header.title);  // the title is 21 bytes (cartridge.h)
    header.map_mode = h.mapMode;
    header.fast_rom = flagOf(h.fastRom);
    header.chipset = h.chipset;
    header.coprocessor = coprocessorOf(h.coprocessor);
    header.has_ram = flagOf(h.hasRam);
    header.has_battery = flagOf(h.hasBattery);
    header.has_clock = flagOf(h.hasClock);
    header.chipset_subtype = h.chipsetSubtype;
    header.rom_size_code = h.romSizeCode;
    header.rom_size_bytes = h.romSizeBytes;
    header.save_size_code = h.saveSizeCode;
    header.save_ram_bytes = h.saveRamBytes;
    header.country = h.country;
    header.video = videoOf(h.video);
    header.developer = h.developer;
    header.version = h.version;
    header.complement = h.complement;
    header.checksum = h.checksum;
    header.checksum_agrees = flagOf(h.checksumAgrees);
    if (h.extended) {
      header.extended_set = 1u;
      copyText(h.extended->makerCode, header.extended.maker_code);  // two characters (cartridge.h)
      copyText(h.extended->gameCode, header.extended.game_code);    // four characters (cartridge.h)
      header.extended.expansion_flash_size_code = h.extended->expansionFlashSizeCode;
      header.extended.expansion_ram_size_code = h.extended->expansionRamSizeCode;
      header.extended.expansion_ram_bytes = h.extended->expansionRamBytes;
      header.extended.special_version = h.extended->specialVersion;
    }
    header.native = snag_native_vectors{h.native.cop, h.native.brk, h.native.abort, h.native.nmi,
                                        h.native.irq};
    header.emulation = snag_emulation_vectors{h.emulation.cop, h.emulation.abort, h.emulation.nmi,
                                              h.emulation.reset, h.emulation.irq};
    *out = header;
    return SNAG_OK;
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
}

snag_status snag_cartridge_map(const std::uint8_t* rom, std::size_t size, snag_map* out) {
  const std::optional<std::span<const std::uint8_t>> image = imageOf(rom, size);
  if (!image || out == nullptr) return SNAG_NULL_ARGUMENT;
  *out = mapOf(st::detectCartridgeMap(*image));
  return SNAG_OK;
}

std::size_t snag_declared_save_ram_bytes(const std::uint8_t* rom, std::size_t size) {
  const std::optional<std::span<const std::uint8_t>> image = imageOf(rom, size);
  if (!image) return 0u;
  return st::declaredSaveRamBytes(*image);
}

snag_status snag_copier_header_of(const std::uint8_t* file, std::size_t size,
                                  snag_copier_header* out) {
  const std::optional<std::span<const std::uint8_t>> bytes = imageOf(file, size);
  if (!bytes || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::CopierHeader> read = st::readCopierHeader(*bytes);
  if (!read) return SNAG_NOT_FOUND;
  snag_copier_header header{};
  header.copier = copierOf(read->copier);
  header.declared_rom_bytes = read->declaredRomBytes;
  if (read->programMapping) {
    header.program_mapping_set = 1u;
    header.program_mapping = mapOf(*read->programMapping);
  }
  if (read->saveMapping) {
    header.save_mapping_set = 1u;
    header.save_mapping = mapOf(*read->saveMapping);
  }
  if (read->saveRamBytes) {
    header.save_ram_set = 1u;
    header.save_ram_bytes = *read->saveRamBytes;
  }
  header.jump_entry = flagOf(read->jumpEntry);
  header.multi_file = flagOf(read->multiFile);
  header.file_type = read->fileType;
  header.mode_word = read->modeWord;
  header.dsp1 = flagOf(read->dsp1);
  header.has_save_ram = flagOf(read->hasSaveRam);
  *out = header;
  return SNAG_OK;
}

snag_status snag_copier_header_text(const snag_copier_header* header, std::size_t image_bytes,
                                    char* out, std::size_t size, std::size_t* length) {
  if (header == nullptr || (out == nullptr && size != 0u)) return SNAG_NULL_ARGUMENT;
  const std::optional<st::Copier> copier = copierOf(header->copier);
  if (!copier) return SNAG_BAD_ARGUMENT;
  if (!isFlag(header->program_mapping_set) || !isFlag(header->save_mapping_set) ||
      !isFlag(header->save_ram_set) || !isFlag(header->jump_entry) ||
      !isFlag(header->multi_file) || !isFlag(header->dsp1) || !isFlag(header->has_save_ram)) {
    return SNAG_BAD_ARGUMENT;
  }
  st::CopierHeader read;
  read.copier = *copier;
  read.declaredRomBytes = header->declared_rom_bytes;
  if (header->program_mapping_set == 1u) {
    read.programMapping = cartridgeMapOf(header->program_mapping);
    if (!read.programMapping) return SNAG_BAD_ARGUMENT;
  }
  if (header->save_mapping_set == 1u) {
    read.saveMapping = cartridgeMapOf(header->save_mapping);
    if (!read.saveMapping) return SNAG_BAD_ARGUMENT;
  }
  if (header->save_ram_set == 1u) read.saveRamBytes = header->save_ram_bytes;
  // The description names a Super Wild Card's save mapping whenever its save size is other than
  // 0, so that header cannot leave the mapping out.
  if (read.copier == st::Copier::SuperWildCard && read.saveRamBytes.value_or(0u) != 0u &&
      !read.saveMapping) {
    return SNAG_BAD_ARGUMENT;
  }
  read.jumpEntry = header->jump_entry == 1u;
  read.multiFile = header->multi_file == 1u;
  read.fileType = header->file_type;
  read.modeWord = header->mode_word;
  read.dsp1 = header->dsp1 == 1u;
  read.hasSaveRam = header->has_save_ram == 1u;
  try {
    const std::string text = st::describeCopierHeader(read, image_bytes);
    if (length != nullptr) *length = text.size();
    if (size > 0u) {
      const std::size_t kept = std::min(text.size(), size - 1u);
      std::memcpy(out, text.data(), kept);
      out[kept] = '\0';
    }
    return SNAG_OK;
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
}

snag_status snag_cartridge_board_of(const std::uint8_t* rom, std::size_t size,
                                    snag_cartridge_board* out) {
  const std::optional<std::span<const std::uint8_t>> image = imageOf(rom, size);
  if (!image || out == nullptr) return SNAG_NULL_ARGUMENT;
  *out = boardOf(st::cartridgeBoard(*image));
  return SNAG_OK;
}

snag_status snag_cartridge_region_of(const snag_cartridge_board* board, std::uint32_t address,
                                     snag_cartridge_region* out) {
  if (board == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::CartridgeBoard> b = boardOf(*board);
  if (!b) return SNAG_BAD_ARGUMENT;
  *out = cartridgeRegionOf(st::cartridgeRegion(*b, address));
  return SNAG_OK;
}

snag_status snag_rom_offset(const snag_cartridge_board* board, std::uint32_t address,
                            std::size_t image_bytes, std::size_t* out) {
  if (board == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::CartridgeBoard> b = boardOf(*board);
  if (!b) return SNAG_BAD_ARGUMENT;
  const std::optional<std::size_t> offset = st::romOffset(*b, address, image_bytes);
  if (!offset) return SNAG_NOT_FOUND;
  *out = *offset;
  return SNAG_OK;
}

snag_status snag_rom_address(snag_map map, std::size_t offset, std::uint32_t* out) {
  if (out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::CartridgeMap> m = cartridgeMapOf(map);
  if (!m) return SNAG_BAD_ARGUMENT;
  const std::optional<std::uint32_t> address = st::romAddress(*m, offset);
  if (!address) return SNAG_NOT_FOUND;
  *out = *address;
  return SNAG_OK;
}

snag_status snag_save_ram_offset(const snag_cartridge_board* board, std::uint32_t address,
                                 std::size_t* out) {
  if (board == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::CartridgeBoard> b = boardOf(*board);
  if (!b) return SNAG_BAD_ARGUMENT;
  const std::optional<std::size_t> offset = st::saveRamOffset(*b, address);
  if (!offset) return SNAG_NOT_FOUND;
  *out = *offset;
  return SNAG_OK;
}
