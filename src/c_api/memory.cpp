// The C API's reach into the machine: its memory by bus address, a register's value, the three
// video memories and the four memories the bus cannot name, the audio unit's port, RAM and DSP
// register, and the CPU's register file as bytes. Every function checks its handle and its
// pointers, ranges each C value, makes one call into the machine, and converts what comes back.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "handle.h"

using namespace snag_c;

namespace {

// A byte the machine answers or does not: the byte into `out` and SNAG_OK, or SNAG_NOT_FOUND with
// `out` untouched.
[[nodiscard]] snag_status byteOrNothing(std::optional<std::uint8_t> byte, std::uint8_t* out) noexcept {
  if (!byte) return SNAG_NOT_FOUND;
  *out = *byte;
  return SNAG_OK;
}

}  // namespace

snag_status snag_snes_peek(const snag_snes* snes, std::uint32_t address, std::uint8_t* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  return byteOrNothing(snes->machine.peek(address), out);
}

int snag_snes_poke(snag_snes* snes, std::uint32_t address, std::uint8_t value) {
  if (snes == nullptr) return 0;
  return snes->machine.poke(address, value) ? 1 : 0;
}

int snag_snes_addressable(const snag_snes* snes, std::uint32_t address, std::size_t bytes) {
  if (snes == nullptr) return 0;
  return snes->machine.addressable(address, bytes) ? 1 : 0;
}

snag_status snag_snes_peek_register(const snag_snes* snes, std::uint32_t address, std::uint8_t* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  return byteOrNothing(snes->machine.peekRegister(address), out);
}

snag_status snag_snes_physical(const snag_snes* snes, std::uint32_t address, snag_physical* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const st::Snes::Physical place = snes->machine.physical(address);
  *out = snag_physical{spaceOf(place.space), place.index};
  return SNAG_OK;
}

const std::uint8_t* snag_snes_vram(const snag_snes* snes) {
  return snes != nullptr ? snes->machine.vram().data() : nullptr;
}

const std::uint8_t* snag_snes_cgram(const snag_snes* snes) {
  return snes != nullptr ? snes->machine.cgram().data() : nullptr;
}

const std::uint8_t* snag_snes_oam(const snag_snes* snes) {
  return snes != nullptr ? snes->machine.oam().data() : nullptr;
}

snag_status snag_snes_write_vram(snag_snes* snes, std::uint16_t address, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->machine.writeVram(address, value);
  return SNAG_OK;
}

snag_status snag_snes_write_cgram(snag_snes* snes, std::uint16_t address, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if (address >= SNAG_CGRAM_BYTES) return SNAG_BAD_ARGUMENT;
  snes->machine.writeCgram(address, value);
  return SNAG_OK;
}

snag_status snag_snes_write_oam(snag_snes* snes, std::uint16_t address, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if (address >= SNAG_OAM_BYTES) return SNAG_BAD_ARGUMENT;
  snes->machine.writeOam(address, value);
  return SNAG_OK;
}

snag_status snag_snes_write_apu_ram(snag_snes* snes, std::uint16_t address, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->machine.writeApuRam(address, value);
  return SNAG_OK;
}

// The machine takes the index modulo 4 itself, so the index is handed over as it came.
snag_status snag_snes_write_apu_port(snag_snes* snes, std::uint8_t index, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->machine.writeApuPort(index, value);
  return SNAG_OK;
}

snag_status snag_snes_write_apu_dsp_register(snag_snes* snes, std::uint8_t index, std::uint8_t value) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if (index > 0x7Fu) return SNAG_BAD_ARGUMENT;
  snes->machine.writeApuDspRegister(index, value);
  return SNAG_OK;
}

snag_status snag_snes_peek_apu(const snag_snes* snes, std::uint16_t address, std::uint8_t* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  *out = snes->machine.peekApu(address);
  return SNAG_OK;
}

snag_status snag_snes_peek_apu_register(const snag_snes* snes, std::uint16_t address,
                                        std::uint8_t* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  return byteOrNothing(snes->machine.peekApuRegister(address), out);
}

std::size_t snag_snes_cpu_state(const snag_snes* snes, std::uint8_t* out, std::size_t size) {
  if (snes == nullptr || out == nullptr) return 0u;
  return snes->machine.cpuState().asBytes(std::span<std::uint8_t>(out, size));
}

snag_status snag_snes_set_cpu_state(snag_snes* snes, const std::uint8_t* bytes, std::size_t size) {
  if (snes == nullptr || bytes == nullptr) return SNAG_NULL_ARGUMENT;
  st::Cpu65816State file;
  if (!st::Cpu65816State::fromBytes(std::span<const std::uint8_t>(bytes, size), file)) {
    return SNAG_REFUSED_BYTES;
  }
  snes->machine.setCpuState(file);
  return SNAG_OK;
}
