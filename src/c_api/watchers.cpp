// The C API's watchers and calls into the guest: the access watcher and the watches it is told,
// the instruction watcher with what stands at each watched instruction, and the two calls that run
// one of the guest's routines. Every function checks its handle, ranges each C value, makes one
// call into the machine, and converts what comes back; arming allocates the machine's table, and an
// allocation that fails answers SNAG_OUT_OF_MEMORY.

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>

#include "handle.h"

using namespace snag_c;

snag_status snag_snes_set_access_watcher(snag_snes* snes, snag_access_read_callback read,
                                         snag_access_write_callback write, void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if ((read == nullptr) != (write == nullptr)) return SNAG_BAD_ARGUMENT;
  snes->accesses.onRead = read;
  snes->accesses.onWrite = write;
  snes->accesses.user = user;
  snes->machine.setAccessWatcher(read != nullptr ? &snes->accesses : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_watch_access(snag_snes* snes, std::uint32_t address, std::size_t bytes,
                                   std::uint8_t on_read, std::uint8_t on_write) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if (!isFlag(on_read) || !isFlag(on_write)) return SNAG_BAD_ARGUMENT;
  try {
    snes->machine.watchAccess(address, bytes, on_read == 1u, on_write == 1u);
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
  return SNAG_OK;
}

snag_status snag_snes_unwatch_access(snag_snes* snes, std::uint32_t address, std::size_t bytes,
                                     std::uint8_t on_read, std::uint8_t on_write) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  if (!isFlag(on_read) || !isFlag(on_write)) return SNAG_BAD_ARGUMENT;
  try {
    snes->machine.unwatchAccess(address, bytes, on_read == 1u, on_write == 1u);
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
  return SNAG_OK;
}

snag_status snag_snes_set_instruction_watcher(snag_snes* snes, snag_reached_callback callback,
                                              void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->reached.callback = callback;
  snes->reached.user = user;
  snes->machine.setInstructionWatcher(callback != nullptr ? &snes->reached : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_watch_instruction(snag_snes* snes, std::uint32_t address,
                                        snag_standin standin) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::Standin> stands = standinOf(standin);
  if (!stands) return SNAG_BAD_ARGUMENT;
  try {
    snes->machine.watchInstruction(address, *stands);
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
  return SNAG_OK;
}

snag_status snag_snes_unwatch_instruction(snag_snes* snes, std::uint32_t address) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->machine.unwatchInstruction(address);
  return SNAG_OK;
}

int snag_snes_call_in_context(snag_snes* snes, std::uint32_t entry, snag_standin returns,
                              std::size_t guard) {
  if (snes == nullptr) return 0;
  const std::optional<st::Standin> landing = standinOf(returns);
  if (!landing) return 0;
  return snes->machine.callInContext(entry, *landing, guard) ? 1 : 0;
}

int snag_snes_call_on_stack(snag_snes* snes, std::uint32_t entry, std::uint16_t stack_top,
                            snag_standin returns, std::size_t guard) {
  if (snes == nullptr) return 0;
  const std::optional<st::Standin> landing = standinOf(returns);
  if (!landing) return 0;
  return snes->machine.callOnStack(entry, stack_top, *landing, guard) ? 1 : 0;
}
