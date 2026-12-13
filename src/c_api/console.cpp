// The C API (`snaggletooth/snaggletooth.h`) over the C++ machine: the statuses and the versions,
// the clock, the controllers, building, running and resetting a machine, its audio, its state as
// bytes, the frame and save callbacks, and the copier header's length. Every function checks its
// handle and its pointers, converts each C value to the C++ one, makes one call into the machine,
// and converts what comes back; the machine's own behavior is all in the C++ library.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "handle.h"
#include "snaggletooth/version.h"

using namespace snag_c;

const char* snag_status_text(snag_status status) {
  switch (raw(status)) {
    case SNAG_OK: return "the call succeeded";
    case SNAG_NULL_ARGUMENT: return "a handle or a required pointer is NULL";
    case SNAG_SHORT_STRUCT: return "a struct's size is less than the first version's";
    case SNAG_BAD_ARGUMENT: return "a value is outside its range";
    case SNAG_OUT_OF_MEMORY: return "memory for the machine or its state could not be allocated";
    case SNAG_REFUSED_BYTES: return "the bytes are not a state the machine could have written";
    case SNAG_SAVE_SIZE_DIFFERS: return "the state's save is another size than the machine's";
    case SNAG_NOT_FOUND: return "nothing is at the place the arguments name";
    default: return "unknown status";
  }
}

std::uint32_t snag_api_version(void) { return SNAG_API_VERSION; }

// The version is a string literal, so the view's characters end in a NUL.
const char* snag_version(void) { return st::version().data(); }

snag_status snag_console_clock_of(snag_region region, snag_console_clock* out) {
  if (out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::Region> r = regionOf(region);
  if (!r) return SNAG_BAD_ARGUMENT;
  const st::ConsoleClock clock = st::consoleClock(*r);
  *out = snag_console_clock{clock.masterCyclesPerFrame, clock.hertzNumerator,
                            clock.hertzDenominator};
  return SNAG_OK;
}

std::uint64_t snag_frame_owed_at(snag_region region, std::uint64_t frames) {
  const std::optional<st::Region> r = regionOf(region);
  return r ? st::FrameDeadline(*r).owedAt(frames) : 0u;
}

std::uint64_t snag_frame_whole_nanos(snag_region region) {
  const std::optional<st::Region> r = regionOf(region);
  return r ? st::FrameDeadline(*r).wholeNanos() : 0u;
}

// The names are string literals, so each view's characters end in a NUL.
const char* snag_button_name(snag_button button) {
  const auto value = raw(button);
  if (std::cmp_less(value, 0) || std::cmp_greater_equal(value, st::kButtonCount)) return nullptr;
  return st::buttonName(static_cast<st::Button>(value)).data();
}

int snag_button_from_name(const char* name, snag_button* out) {
  if (name == nullptr || out == nullptr) return 0;
  const std::optional<st::Button> button = st::buttonFromName(std::string_view(name));
  if (!button) return 0;
  *out = static_cast<snag_button>(static_cast<int>(*button));
  return 1;
}

std::uint16_t snag_joypad_bits(const snag_joypad* pad) {
  if (pad == nullptr) return 0u;
  const std::array<std::uint8_t, st::kButtonCount> bytes = bytesOf(*pad);
  st::Joypad joypad;
  for (std::size_t i = 0; i < st::kButtonCount; ++i) {
    joypad.hold(st::buttons()[i], bytes[i] != 0u);
  }
  return joypad.bits();
}

snag_status snag_snes_options_default(snag_snes_options* options) {
  if (options == nullptr) return SNAG_NULL_ARGUMENT;
  if (options->size < kFirstOptionsBytes) return SNAG_SHORT_STRUCT;
  const st::SnesConfig defaults;
  options->rom = nullptr;
  options->rom_size = 0u;
  options->region = defaults.region == st::Region::Pal ? SNAG_REGION_PAL : SNAG_REGION_NTSC;
  options->map = SNAG_MAP_FROM_HEADER;
  options->ipl_stub = flagOf(defaults.iplStub);
  options->save_ram_set = 0u;
  options->save_ram_bytes = 0u;
  options->boot_rom = nullptr;
  options->apu_thread = flagOf(defaults.apuThread);
  options->ppu_thread = flagOf(defaults.ppuThread);
  options->ppu_verify = flagOf(defaults.ppuVerify);
  if (options->size >= kThreadStartOptionsBytes) {
    options->thread_start = nullptr;
    options->thread_start_context = nullptr;
  }
  return SNAG_OK;
}

snag_status snag_snes_create(const snag_snes_options* options, snag_snes** out) {
  if (options == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  if (options->size < kFirstOptionsBytes) return SNAG_SHORT_STRUCT;

  const std::optional<st::Region> region = regionOf(options->region);
  if (!region) return SNAG_BAD_ARGUMENT;
  std::optional<st::CartridgeMap> map;
  switch (raw(options->map)) {
    case SNAG_MAP_FROM_HEADER: break;
    case SNAG_MAP_LOROM: map = st::CartridgeMap::LoRom; break;
    case SNAG_MAP_HIROM: map = st::CartridgeMap::HiRom; break;
    case SNAG_MAP_EXHIROM: map = st::CartridgeMap::ExHiRom; break;
    default: return SNAG_BAD_ARGUMENT;
  }
  if (!isFlag(options->ipl_stub) || !isFlag(options->save_ram_set) ||
      !isFlag(options->apu_thread) || !isFlag(options->ppu_thread) ||
      !isFlag(options->ppu_verify)) {
    return SNAG_BAD_ARGUMENT;
  }
  if (options->rom == nullptr && options->rom_size != 0u) return SNAG_BAD_ARGUMENT;

  st::SnesConfig config;
  if (options->rom != nullptr) config.rom = std::span<const std::uint8_t>(options->rom, options->rom_size);
  config.region = *region;
  config.iplStub = options->ipl_stub == 1u;
  config.map = map;
  if (options->save_ram_set == 1u) config.saveRamBytes = options->save_ram_bytes;
  if (options->boot_rom != nullptr) {
    std::array<std::uint8_t, st::kIplWindowBytes> image{};
    std::memcpy(image.data(), options->boot_rom, image.size());
    config.bootRom = image;
  }
  config.apuThread = options->apu_thread == 1u;
  config.ppuThread = options->ppu_thread == 1u;
  config.ppuVerify = options->ppu_verify == 1u;
  if (options->size >= kThreadStartOptionsBytes && options->thread_start != nullptr) {
    config.threadStart = [start = options->thread_start, context = options->thread_start_context] { start(context); };
  }

  try {
    snag_snes* snes = new (std::nothrow) snag_snes(std::move(config));
    if (snes == nullptr) return SNAG_OUT_OF_MEMORY;
    *out = snes;
    return SNAG_OK;
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
}

void snag_snes_destroy(snag_snes* snes) { delete snes; }

snag_status snag_snes_region(const snag_snes* snes, snag_region* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  *out = snes->machine.region() == st::Region::Pal ? SNAG_REGION_PAL : SNAG_REGION_NTSC;
  return SNAG_OK;
}

snag_status snag_snes_reset(snag_snes* snes) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->machine.reset();
  return SNAG_OK;
}

std::uint64_t snag_snes_run(snag_snes* snes, std::uint64_t master_cycles) {
  if (snes == nullptr) return 0u;
  return snes->machine.run(master_cycles);
}

std::uint32_t snag_snes_step(snag_snes* snes) {
  if (snes == nullptr) return 0u;
  return snes->machine.step();
}

snag_status snag_snes_beam(const snag_snes* snes, std::uint16_t* hpos, std::uint16_t* vpos,
                           std::uint8_t* field) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  const st::SnesState& state = snes->machine.state();
  if (hpos != nullptr) *hpos = state.hpos;
  if (vpos != nullptr) *vpos = state.vpos;
  if (field != nullptr) *field = state.field;
  return SNAG_OK;
}

snag_status snag_snes_set_joypad(snag_snes* snes, snag_port port, const snag_joypad* pad) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::JoypadPort> p = portOf(port);
  if (!p) return SNAG_BAD_ARGUMENT;
  if (pad == nullptr) {
    snes->machine.setJoypad(*p, std::nullopt);
    return SNAG_OK;
  }
  const std::optional<st::Joypad> joypad = joypadOf(*pad);
  if (!joypad) return SNAG_BAD_ARGUMENT;
  snes->machine.setJoypad(*p, joypad);
  return SNAG_OK;
}

snag_status snag_snes_joypad(const snag_snes* snes, snag_port port, snag_joypad* out,
                             std::uint8_t* present) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::JoypadPort> p = portOf(port);
  if (!p) return SNAG_BAD_ARGUMENT;
  const std::optional<st::Joypad> pad = snes->machine.joypad(*p);
  if (out != nullptr) *out = padOf(pad);
  if (present != nullptr) *present = flagOf(pad.has_value());
  return SNAG_OK;
}

snag_status snag_snes_set_multitap(snag_snes* snes, snag_port port, const snag_multitap* tap) {
  if (snes == nullptr || tap == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::JoypadPort> p = portOf(port);
  if (!p) return SNAG_BAD_ARGUMENT;
  const std::optional<st::Multitap> machine = multitapOf(*tap);
  if (!machine) return SNAG_BAD_ARGUMENT;
  snes->machine.setMultitap(*p, *machine);
  return SNAG_OK;
}

snag_status snag_snes_port_kind(const snag_snes* snes, snag_port port, snag_port_kind* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::JoypadPort> p = portOf(port);
  if (!p) return SNAG_BAD_ARGUMENT;
  *out = portKindOf(snes->machine.portKind(*p));
  return SNAG_OK;
}

snag_status snag_snes_multitap(const snag_snes* snes, snag_port port, snag_multitap* out) {
  if (snes == nullptr || out == nullptr) return SNAG_NULL_ARGUMENT;
  const std::optional<st::JoypadPort> p = portOf(port);
  if (!p) return SNAG_BAD_ARGUMENT;
  *out = multitapOf(snes->machine.multitap(*p));
  return SNAG_OK;
}

std::size_t snag_snes_take_audio(snag_snes* snes, std::int16_t* out, std::size_t max_frames) {
  if (snes == nullptr || out == nullptr) return 0u;
  auto* frames = reinterpret_cast<st::StereoFrame*>(out);
  return snes->machine.takeFrames(std::span<st::StereoFrame>(frames, max_frames));
}

std::size_t snag_snes_state_size(const snag_snes* snes) {
  if (snes == nullptr) return 0u;
  return snes->machine.state().byteSize();
}

std::size_t snag_snes_state_bytes(const snag_snes* snes, std::uint8_t* out, std::size_t size) {
  if (snes == nullptr || out == nullptr) return 0u;
  return snes->machine.state().asBytes(std::span<std::uint8_t>(out, size));
}

snag_status snag_snes_restore_bytes(snag_snes* snes, const std::uint8_t* bytes, std::size_t size) {
  if (snes == nullptr || bytes == nullptr) return SNAG_NULL_ARGUMENT;
  try {
    if (!snes->scratch) snes->scratch = std::make_unique<st::SnesState>();
    if (!st::SnesState::fromBytes(std::span<const std::uint8_t>(bytes, size), *snes->scratch)) {
      return SNAG_REFUSED_BYTES;
    }
    if (!snes->machine.restore(*snes->scratch)) return SNAG_SAVE_SIZE_DIFFERS;
    return SNAG_OK;
  } catch (const std::bad_alloc&) {
    return SNAG_OUT_OF_MEMORY;
  }
}

snag_status snag_snes_set_frame_callback(snag_snes* snes, snag_frame_callback callback,
                                         void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->frames.callback = callback;
  snes->frames.user = user;
  snes->machine.setFrameObserver(callback != nullptr ? &snes->frames : nullptr);
  return SNAG_OK;
}

snag_status snag_snes_set_save_callback(snag_snes* snes, snag_save_callback callback, void* user) {
  if (snes == nullptr) return SNAG_NULL_ARGUMENT;
  snes->saves.callback = callback;
  snes->saves.user = user;
  snes->machine.setSaveObserver(callback != nullptr ? &snes->saves : nullptr);
  return SNAG_OK;
}

std::size_t snag_copier_header_bytes(const std::uint8_t* file, std::size_t size) {
  if (file == nullptr) return 0u;
  return st::readCopierHeader(std::span<const std::uint8_t>(file, size)).has_value()
             ? st::kCopierHeaderBytes
             : 0u;
}
