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

}  // namespace snag_c

// A handle: the machine, the two callbacks' adapters, and the state a restore reads bytes into,
// allocated at the first restore and kept for the handle's life.
struct snag_snes {
  explicit snag_snes(snaggletooth::SnesConfig config) : machine(std::move(config)) {}

  snaggletooth::Snes machine;
  snag_c::FrameAdapter frames;
  snag_c::SaveAdapter saves;
  std::unique_ptr<snaggletooth::SnesState> scratch;
};

#endif  // SNAGGLETOOTH_C_API_HANDLE_H
