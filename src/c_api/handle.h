// The handle a C caller holds and the adapters that carry each callback into the machine's
// observers, shared by the sources that implement the C API (`snaggletooth/snaggletooth.h`). No
// installed consumer sees this header; everything in it is the shared library's own.

#ifndef SNAGGLETOOTH_C_API_HANDLE_H
#define SNAGGLETOOTH_C_API_HANDLE_H

#include "snaggletooth/snaggletooth.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

#include "snaggletooth/apu/dsp.h"
#include "snaggletooth/snes/cartridge.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snag_c {

namespace st = snaggletooth;

// The audio drain writes the caller's int16_t pairs as the machine's stereo frames, which is
// sound only while a frame is exactly two int16_t, left then right, with nothing between them.
static_assert(sizeof(st::StereoFrame) == 2 * sizeof(std::int16_t));
static_assert(alignof(st::StereoFrame) == alignof(std::int16_t));
static_assert(std::is_standard_layout_v<st::StereoFrame>);
static_assert(offsetof(st::StereoFrame, left) == 0);

// The options' first version ends with ppu_verify; a caller's struct shorter than that cannot
// hold every field the first version reads.
inline constexpr std::size_t kFirstOptionsBytes =
    offsetof(snag_snes_options, ppu_verify) + sizeof(snag_snes_options::ppu_verify);
// The thread-start call and its context come after the first version's fields; a caller's
// struct too short to hold both leaves the call unset.
inline constexpr std::size_t kThreadStartOptionsBytes =
    offsetof(snag_snes_options, thread_start_context) + sizeof(snag_snes_options::thread_start_context);

// An enum's value as the integer the caller stored. A C caller can hand any integer for a C
// enum, so the value is read from the object's bytes, as an integer, before it is compared with
// the enum's range.
template <class E>
[[nodiscard]] std::underlying_type_t<E> raw(const E& value) noexcept {
  std::underlying_type_t<E> out{};
  static_assert(sizeof(out) == sizeof(value));
  std::memcpy(&out, &value, sizeof(out));
  return out;
}

[[nodiscard]] inline std::optional<st::Region> regionOf(snag_region region) noexcept {
  switch (raw(region)) {
    case SNAG_REGION_NTSC: return st::Region::Ntsc;
    case SNAG_REGION_PAL: return st::Region::Pal;
    default: return std::nullopt;
  }
}

[[nodiscard]] inline std::optional<st::JoypadPort> portOf(snag_port port) noexcept {
  switch (raw(port)) {
    case SNAG_PORT_ONE: return st::JoypadPort::One;
    case SNAG_PORT_TWO: return st::JoypadPort::Two;
    default: return std::nullopt;
  }
}

[[nodiscard]] inline bool isFlag(std::uint8_t value) noexcept { return value <= 1u; }

[[nodiscard]] inline std::uint8_t flagOf(bool on) noexcept {
  return on ? std::uint8_t{1} : std::uint8_t{0};
}

// The twelve bytes of a C pad, in snag_button's order, which is st::Button's.
[[nodiscard]] inline std::array<std::uint8_t, st::kButtonCount> bytesOf(
    const snag_joypad& pad) noexcept {
  return {pad.b, pad.y, pad.select, pad.start, pad.up, pad.down,
          pad.left, pad.right, pad.a, pad.x, pad.l, pad.r};
}

[[nodiscard]] inline snag_joypad padOf(
    const std::array<std::uint8_t, st::kButtonCount>& bytes) noexcept {
  return snag_joypad{bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5],
                     bytes[6], bytes[7], bytes[8], bytes[9], bytes[10], bytes[11]};
}

// A C pad as the machine's, or nothing where a button byte is other than 0 or 1.
[[nodiscard]] inline std::optional<st::Joypad> joypadOf(const snag_joypad& pad) noexcept {
  const std::array<std::uint8_t, st::kButtonCount> bytes = bytesOf(pad);
  st::Joypad joypad;
  for (std::size_t i = 0; i < st::kButtonCount; ++i) {
    if (!isFlag(bytes[i])) return std::nullopt;
    joypad.hold(st::buttons()[i], bytes[i] == 1u);
  }
  return joypad;
}

// The machine's pad as a C one; twelve zeros for none.
[[nodiscard]] inline snag_joypad padOf(const std::optional<st::Joypad>& pad) noexcept {
  std::array<std::uint8_t, st::kButtonCount> bytes{};
  if (pad) {
    for (std::size_t i = 0; i < st::kButtonCount; ++i) {
      bytes[i] = flagOf(pad->holds(st::buttons()[i]));
    }
  }
  return padOf(bytes);
}

// A C multitap as the machine's, or nothing where any byte is other than 0 or 1. A socket whose
// `present` is 0 is empty, its buttons checked and then disregarded.
[[nodiscard]] inline std::optional<st::Multitap> multitapOf(const snag_multitap& tap) noexcept {
  st::Multitap machine;
  for (std::size_t s = 0; s < machine.pads.size(); ++s) {
    if (!isFlag(tap.present[s])) return std::nullopt;
    const std::optional<st::Joypad> pad = joypadOf(tap.pads[s]);
    if (!pad) return std::nullopt;
    if (tap.present[s] == 1u) machine.pads[s] = pad;
  }
  return machine;
}

// The machine's multitap as a C one.
[[nodiscard]] inline snag_multitap multitapOf(const st::Multitap& machine) noexcept {
  snag_multitap tap{};
  for (std::size_t s = 0; s < machine.pads.size(); ++s) {
    tap.pads[s] = padOf(machine.pads[s]);
    tap.present[s] = flagOf(machine.pads[s].has_value());
  }
  return tap;
}

[[nodiscard]] inline snag_port_kind portKindOf(st::PortKind kind) noexcept {
  switch (kind) {
    case st::PortKind::Pad: return SNAG_PORT_PAD;
    case st::PortKind::Multitap: return SNAG_PORT_MULTITAP;
    case st::PortKind::Empty: break;
  }
  return SNAG_PORT_EMPTY;
}

// The CPU's register file crosses as its byte form, whose length the header names.
static_assert(st::Cpu65816State::byteSize() == SNAG_CPU_STATE_BYTES);
static_assert(st::kCopierHeaderBytes == SNAG_COPIER_HEADER_BYTES);

// The C value of each C++ enum, and the C++ value of each C one. A C value is read as the integer
// the caller stored and a value past the C enum's last has no C++ value.

[[nodiscard]] inline snag_space spaceOf(st::Snes::Space space) noexcept {
  switch (space) {
    case st::Snes::Space::WorkRam: return SNAG_SPACE_WORK_RAM;
    case st::Snes::Space::Register: return SNAG_SPACE_REGISTER;
    case st::Snes::Space::SaveRam: return SNAG_SPACE_SAVE_RAM;
    case st::Snes::Space::CartridgeRom: return SNAG_SPACE_CARTRIDGE_ROM;
    case st::Snes::Space::OpenBus: return SNAG_SPACE_OPEN_BUS;
  }
  return SNAG_SPACE_OPEN_BUS;
}

[[nodiscard]] inline snag_map mapOf(st::CartridgeMap map) noexcept {
  switch (map) {
    case st::CartridgeMap::LoRom: return SNAG_MAP_LOROM;
    case st::CartridgeMap::HiRom: return SNAG_MAP_HIROM;
    case st::CartridgeMap::ExHiRom: return SNAG_MAP_EXHIROM;
  }
  return SNAG_MAP_LOROM;
}

// A map a cartridge function reads: SNAG_MAP_FROM_HEADER names no map there.
[[nodiscard]] inline std::optional<st::CartridgeMap> cartridgeMapOf(snag_map map) noexcept {
  switch (raw(map)) {
    case SNAG_MAP_LOROM: return st::CartridgeMap::LoRom;
    case SNAG_MAP_HIROM: return st::CartridgeMap::HiRom;
    case SNAG_MAP_EXHIROM: return st::CartridgeMap::ExHiRom;
    default: return std::nullopt;
  }
}

[[nodiscard]] inline snag_coprocessor coprocessorOf(st::Coprocessor coprocessor) noexcept {
  switch (coprocessor) {
    case st::Coprocessor::None: return SNAG_COPROCESSOR_NONE;
    case st::Coprocessor::Dsp: return SNAG_COPROCESSOR_DSP;
    case st::Coprocessor::Gsu: return SNAG_COPROCESSOR_GSU;
    case st::Coprocessor::Obc1: return SNAG_COPROCESSOR_OBC1;
    case st::Coprocessor::Sa1: return SNAG_COPROCESSOR_SA1;
    case st::Coprocessor::Sdd1: return SNAG_COPROCESSOR_SDD1;
    case st::Coprocessor::Srtc: return SNAG_COPROCESSOR_SRTC;
    case st::Coprocessor::Other: return SNAG_COPROCESSOR_OTHER;
    case st::Coprocessor::Spc7110: return SNAG_COPROCESSOR_SPC7110;
    case st::Coprocessor::St010: return SNAG_COPROCESSOR_ST010;
    case st::Coprocessor::St018: return SNAG_COPROCESSOR_ST018;
    case st::Coprocessor::Cx4: return SNAG_COPROCESSOR_CX4;
    case st::Coprocessor::Unknown: return SNAG_COPROCESSOR_UNKNOWN;
  }
  return SNAG_COPROCESSOR_UNKNOWN;
}

[[nodiscard]] inline std::optional<st::Coprocessor> coprocessorOf(snag_coprocessor coprocessor) noexcept {
  switch (raw(coprocessor)) {
    case SNAG_COPROCESSOR_NONE: return st::Coprocessor::None;
    case SNAG_COPROCESSOR_DSP: return st::Coprocessor::Dsp;
    case SNAG_COPROCESSOR_GSU: return st::Coprocessor::Gsu;
    case SNAG_COPROCESSOR_OBC1: return st::Coprocessor::Obc1;
    case SNAG_COPROCESSOR_SA1: return st::Coprocessor::Sa1;
    case SNAG_COPROCESSOR_SDD1: return st::Coprocessor::Sdd1;
    case SNAG_COPROCESSOR_SRTC: return st::Coprocessor::Srtc;
    case SNAG_COPROCESSOR_OTHER: return st::Coprocessor::Other;
    case SNAG_COPROCESSOR_SPC7110: return st::Coprocessor::Spc7110;
    case SNAG_COPROCESSOR_ST010: return st::Coprocessor::St010;
    case SNAG_COPROCESSOR_ST018: return st::Coprocessor::St018;
    case SNAG_COPROCESSOR_CX4: return st::Coprocessor::Cx4;
    case SNAG_COPROCESSOR_UNKNOWN: return st::Coprocessor::Unknown;
    default: return std::nullopt;
  }
}

[[nodiscard]] inline snag_video_standard videoOf(st::VideoStandard video) noexcept {
  switch (video) {
    case st::VideoStandard::Ntsc: return SNAG_VIDEO_NTSC;
    case st::VideoStandard::Pal: return SNAG_VIDEO_PAL;
    case st::VideoStandard::Unknown: return SNAG_VIDEO_UNKNOWN;
  }
  return SNAG_VIDEO_UNKNOWN;
}

[[nodiscard]] inline snag_copier copierOf(st::Copier copier) noexcept {
  switch (copier) {
    case st::Copier::SuperWildCard: return SNAG_COPIER_SUPER_WILD_CARD;
    case st::Copier::ProFighter: return SNAG_COPIER_PRO_FIGHTER;
    case st::Copier::GameDoctor: return SNAG_COPIER_GAME_DOCTOR;
    case st::Copier::SuperUfo: return SNAG_COPIER_SUPER_UFO;
    case st::Copier::Unnamed: return SNAG_COPIER_UNNAMED;
  }
  return SNAG_COPIER_UNNAMED;
}

[[nodiscard]] inline std::optional<st::Copier> copierOf(snag_copier copier) noexcept {
  switch (raw(copier)) {
    case SNAG_COPIER_SUPER_WILD_CARD: return st::Copier::SuperWildCard;
    case SNAG_COPIER_PRO_FIGHTER: return st::Copier::ProFighter;
    case SNAG_COPIER_GAME_DOCTOR: return st::Copier::GameDoctor;
    case SNAG_COPIER_SUPER_UFO: return st::Copier::SuperUfo;
    case SNAG_COPIER_UNNAMED: return st::Copier::Unnamed;
    default: return std::nullopt;
  }
}

[[nodiscard]] inline snag_cartridge_region cartridgeRegionOf(st::CartridgeRegion region) noexcept {
  switch (region) {
    case st::CartridgeRegion::System: return SNAG_CARTRIDGE_SYSTEM;
    case st::CartridgeRegion::WorkRam: return SNAG_CARTRIDGE_WORK_RAM;
    case st::CartridgeRegion::Rom: return SNAG_CARTRIDGE_ROM;
    case st::CartridgeRegion::SaveRam: return SNAG_CARTRIDGE_SAVE_RAM;
    case st::CartridgeRegion::Coprocessor: return SNAG_CARTRIDGE_COPROCESSOR;
  }
  return SNAG_CARTRIDGE_SYSTEM;
}

[[nodiscard]] inline snag_cycle_kind kindOf(st::CycleKind kind) noexcept {
  switch (kind) {
    case st::CycleKind::OpcodeFetch: return SNAG_CYCLE_OPCODE_FETCH;
    case st::CycleKind::OperandFetch: return SNAG_CYCLE_OPERAND_FETCH;
    case st::CycleKind::DataRead: return SNAG_CYCLE_DATA_READ;
    case st::CycleKind::DataWrite: return SNAG_CYCLE_DATA_WRITE;
    case st::CycleKind::RmwRead: return SNAG_CYCLE_RMW_READ;
    case st::CycleKind::RmwWrite: return SNAG_CYCLE_RMW_WRITE;
    case st::CycleKind::RmwModify: return SNAG_CYCLE_RMW_MODIFY;
    case st::CycleKind::RmwModifyWrite: return SNAG_CYCLE_RMW_MODIFY_WRITE;
    case st::CycleKind::VectorRead: return SNAG_CYCLE_VECTOR_READ;
  }
  return SNAG_CYCLE_DATA_READ;
}

[[nodiscard]] inline snag_access_source sourceOf(st::AccessSource source) noexcept {
  switch (source) {
    case st::AccessSource::Cpu: return SNAG_SOURCE_CPU;
    case st::AccessSource::Dma: return SNAG_SOURCE_DMA;
    case st::AccessSource::Hdma: return SNAG_SOURCE_HDMA;
    case st::AccessSource::WramPort: return SNAG_SOURCE_WRAM_PORT;
  }
  return SNAG_SOURCE_CPU;
}

[[nodiscard]] inline std::optional<st::Standin> standinOf(snag_standin standin) noexcept {
  switch (raw(standin)) {
    case SNAG_STANDIN_NONE: return st::Standin::None;
    case SNAG_STANDIN_NEAR: return st::Standin::Near;
    case SNAG_STANDIN_LONG: return st::Standin::Long;
    default: return std::nullopt;
  }
}

// What a C callback's action answers: SNAG_ACCESS_VETO a veto, SNAG_ACCESS_INSTEAD the byte the
// callback left, and any other value, the header's own three among them, the access as it would
// happen.
[[nodiscard]] inline st::AccessAnswer answerOf(snag_access_action action, std::uint8_t instead) noexcept {
  switch (raw(action)) {
    case SNAG_ACCESS_VETO: return st::AccessAnswer::veto();
    case SNAG_ACCESS_INSTEAD: return st::AccessAnswer::instead(instead);
    default: return st::AccessAnswer::proceed();
  }
}

// The sound CPU's register file crosses as its byte form too.
static_assert(st::Spc700State::byteSize() == SNAG_SPC700_STATE_BYTES);

// Hands each finished frame to the C callback, and does nothing else.
class FrameAdapter final : public st::FrameObserver {
 public:
  snag_frame_callback callback = nullptr;
  void* user = nullptr;

  void frame(const st::VideoFrame& picture) override {
    const snag_video_frame view{picture.pixels.data(), static_cast<std::uint32_t>(picture.width),
                                static_cast<std::uint32_t>(picture.height), picture.field};
    callback(user, &view);
  }
};

// Hands each changed save window to the C callback, and does nothing else.
class SaveAdapter final : public st::SaveObserver {
 public:
  snag_save_callback callback = nullptr;
  void* user = nullptr;

  void changed(std::span<const std::uint8_t> save) override {
    callback(user, save.data(), save.size());
  }
};

// Hands each bus access and each internal cycle to the C callback set for it, either of which may
// be absent.
class BusAdapter final : public st::BusObserver {
 public:
  snag_bus_access_callback onAccess = nullptr;
  snag_bus_internal_callback onInternal = nullptr;
  void* user = nullptr;

  void access(const st::BusAccess& made) override {
    if (onAccess == nullptr) return;
    const snag_bus_access view{made.address,
                               made.value,
                               flagOf(made.write),
                               kindOf(made.kind),
                               sourceOf(made.source),
                               made.channel,
                               flagOf(made.table),
                               flagOf(made.pastTableEnd),
                               flagOf(made.landed.has_value()),
                               made.landed.value_or(std::uint16_t{0})};
    onAccess(user, &view);
  }
  void internal(std::uint32_t address, std::optional<st::CycleKind> kind) override {
    if (onInternal == nullptr) return;
    onInternal(user, address, flagOf(kind.has_value()),
             kind ? kindOf(*kind) : SNAG_CYCLE_OPCODE_FETCH);
  }
};

// Hands each instruction boundary to the C callback, the two register files as their bytes.
class InstructionAdapter final : public st::InstructionObserver {
 public:
  snag_instruction_callback callback = nullptr;
  void* user = nullptr;

  void instruction(const st::Cpu65816State& before, const st::Cpu65816State& after,
                   std::uint32_t masterCycles) override {
    std::array<std::uint8_t, SNAG_CPU_STATE_BYTES> was{};
    std::array<std::uint8_t, SNAG_CPU_STATE_BYTES> is{};
    (void)before.asBytes(std::span<std::uint8_t>(was));
    (void)after.asBytes(std::span<std::uint8_t>(is));
    callback(user, was.data(), is.data(), masterCycles);
  }
};

// Hands each of the sound CPU's accesses and boundaries to the C callback set for it, either of
// which may be absent; the two register files as their bytes.
class ApuAdapter final : public st::ApuObserver {
 public:
  snag_apu_access_callback onAccess = nullptr;
  snag_apu_instruction_callback onInstruction = nullptr;
  void* user = nullptr;

  void access(std::uint16_t address, std::uint8_t value, bool write) override {
    if (onAccess != nullptr) onAccess(user, address, value, flagOf(write));
  }
  void instruction(const st::Spc700State& before, const st::Spc700State& after,
                   std::uint32_t cycles) override {
    if (onInstruction == nullptr) return;
    std::array<std::uint8_t, SNAG_SPC700_STATE_BYTES> was{};
    std::array<std::uint8_t, SNAG_SPC700_STATE_BYTES> is{};
    (void)before.asBytes(std::span<std::uint8_t>(was));
    (void)after.asBytes(std::span<std::uint8_t>(is));
    onInstruction(user, was.data(), is.data(), cycles);
  }
};

// Asks the C callbacks what each watched access does. `instead` starts as the access's own byte,
// so a callback that answers SNAG_ACCESS_INSTEAD without writing it puts the same byte back.
class AccessAdapter final : public st::AccessWatcher {
 public:
  snag_access_read_callback onRead = nullptr;
  snag_access_write_callback onWrite = nullptr;
  void* user = nullptr;

  st::AccessAnswer read(std::uint32_t address, std::uint8_t value, st::AccessSource source,
                        st::CycleKind kind, std::uint8_t cycle) override {
    std::uint8_t instead = value;
    const snag_access_action action =
        onRead(user, address, value, sourceOf(source), kindOf(kind), cycle, &instead);
    return answerOf(action, instead);
  }
  st::AccessAnswer write(std::uint32_t address, std::uint8_t value, st::AccessSource source,
                         st::CycleKind kind, std::uint8_t cycle) override {
    std::uint8_t instead = value;
    const snag_access_action action =
        onWrite(user, address, value, sourceOf(source), kindOf(kind), cycle, &instead);
    return answerOf(action, instead);
  }
};

// Tells the C callback each watched instruction the CPU reaches.
class ReachedAdapter final : public st::InstructionWatcher {
 public:
  snag_reached_callback callback = nullptr;
  void* user = nullptr;

  void reached(std::uint32_t address) override { callback(user, address); }
};

}  // namespace snag_c

// A handle: the machine, the callbacks' adapters, and the state a restore reads bytes into,
// allocated at the first restore and kept for the handle's life.
struct snag_snes {
  explicit snag_snes(snaggletooth::SnesConfig config) : machine(std::move(config)) {}

  snaggletooth::Snes machine;
  snag_c::FrameAdapter frames;
  snag_c::SaveAdapter saves;
  snag_c::BusAdapter bus;
  snag_c::InstructionAdapter instructions;
  snag_c::ApuAdapter apu;
  snag_c::AccessAdapter accesses;
  snag_c::ReachedAdapter reached;
  std::unique_ptr<snaggletooth::SnesState> scratch;
};

#endif  // SNAGGLETOOTH_C_API_HANDLE_H
