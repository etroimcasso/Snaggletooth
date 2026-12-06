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
