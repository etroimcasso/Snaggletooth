// The C API's observers: the bus callbacks, the instruction callback, the audio unit's callbacks,
// and the counts of how the last frame's picture lines were drawn. Each setter checks its handle,
// stores the callbacks in the handle's adapter, and sets the adapter on the machine while any
// callback is set and none while every one is NULL.

#include <cstdint>

#include "handle.h"

using namespace snag_c;

snag_status snag_snes_set_bus_callbacks(snag_snes* snes, snag_bus_access_callback access,
                                        snag_bus_internal_callback internal, void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->bus.onAccess = access;
  snes->bus.onInternal = internal;
  snes->bus.user = user;
  snes->machine.setObserver(access != nullptr || internal != nullptr ? &snes->bus : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_set_instruction_callback(snag_snes* snes, snag_instruction_callback callback,
                                               void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->instructions.callback = callback;
  snes->instructions.user = user;
  snes->machine.setInstructionObserver(callback != nullptr ? &snes->instructions : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_set_apu_callbacks(snag_snes* snes, snag_apu_access_callback access,
                                        snag_apu_instruction_callback instruction, void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->apu.onAccess = access;
  snes->apu.onInstruction = instruction;
  snes->apu.user = user;
  snes->machine.setApuObserver(access != nullptr || instruction != nullptr ? &snes->apu : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_line_reuse(snag_snes* snes, snag_line_reuse* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const st::Snes::LineReuse counts = snes->machine.lineReuse();
  *out = snag_line_reuse{static_cast<std::uint32_t>(counts.reused),
                         static_cast<std::uint32_t>(counts.drawn),
                         static_cast<std::uint32_t>(counts.firstDrawn),
                         static_cast<std::uint32_t>(counts.registers),
                         static_cast<std::uint32_t>(counts.scrollOnly),
                         static_cast<std::uint32_t>(counts.sprites),
                         static_cast<std::uint32_t>(counts.vram),
                         static_cast<std::uint32_t>(counts.cgram),
                         static_cast<std::uint32_t>(counts.midLine),
                         static_cast<std::uint32_t>(counts.returned),
                         static_cast<std::uint32_t>(counts.mismatches)};
  return SNAG_OK;
}
