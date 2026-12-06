// The two cartridges, the twin and the recorders every C API case drives. The lit cartridge lights
// a picture and keeps a running sum each frame; the headed one carries a HiROM header with a save.
// A Twin is one machine built through the C surface (`snaggletooth/snaggletooth.h`) and the same
// machine built through the C++ one (`snes/snes.h`), driven together and held to the same state
// bytes, audio, pictures and save reports.

#ifndef SNAGGLETOOTH_TESTS_C_API_TWIN_H
#define SNAGGLETOOTH_TESTS_C_API_TWIN_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/snaggletooth.h"
#include "snaggletooth/snes/cartridge.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snaggletooth {
namespace c_api_test {

static_assert(sizeof(snag_joypad) == kButtonCount);

inline constexpr std::uint8_t kLdaImm = 0xA9u;
inline constexpr std::uint8_t kLdaAbs = 0xADu;
inline constexpr std::uint8_t kLdaAbsX = 0xBDu;
inline constexpr std::uint8_t kStaAbs = 0x8Du;
inline constexpr std::uint8_t kStaLong = 0x8Fu;
inline constexpr std::uint8_t kStzAbs = 0x9Cu;
inline constexpr std::uint8_t kLdxImm = 0xA2u;
inline constexpr std::uint8_t kInx = 0xE8u;
inline constexpr std::uint8_t kCpxImm = 0xE0u;
inline constexpr std::uint8_t kBne = 0xD0u;
inline constexpr std::uint8_t kTxa = 0x8Au;
inline constexpr std::uint8_t kAndImm = 0x29u;
inline constexpr std::uint8_t kAslA = 0x0Au;
inline constexpr std::uint8_t kClc = 0x18u;
inline constexpr std::uint8_t kAdcAbs = 0x6Du;
inline constexpr std::uint8_t kIncAbs = 0xEEu;
inline constexpr std::uint8_t kRti = 0x40u;
inline constexpr std::uint8_t kWai = 0xCBu;
inline constexpr std::uint8_t kBra = 0x80u;

inline constexpr std::uint64_t kNtscFrame = 357366u;  // consoleClock(Region::Ntsc).masterCyclesPerFrame
inline constexpr std::uint64_t kPalFrame = 425568u;   // consoleClock(Region::Pal).masterCyclesPerFrame
inline constexpr std::uint64_t kLine = 1364u;         // one line's master cycles, the budget each run spends
inline constexpr std::size_t kStateBytesNoSave = 268858u;
inline constexpr std::uint32_t kLitSaveBytes = 2048u;
inline constexpr std::size_t kHeadedSaveBytes = 8192u;  // the headed cartridge declares 8 KB
inline constexpr std::size_t kWramInBytes = 6u;         // the state's bytes: the version (2) and the save's length (4), then work RAM
inline constexpr std::size_t kFirstOptionsBytes =
    offsetof(snag_snes_options, ppu_verify) + sizeof(snag_snes_options::ppu_verify);

// Writes a program into an image a byte at a time, at the address the CPU runs it from.
class Assembler {
 public:
  Assembler(std::vector<std::uint8_t>& image, std::size_t offset) : image_(image), at_(offset) {}

  void emit(std::initializer_list<std::uint8_t> bytes) {
    for (const std::uint8_t b : bytes) image_[at_++] = b;
  }
  void abs(std::uint8_t op, std::uint16_t address) {
    emit({op, static_cast<std::uint8_t>(address & 0xFFu), static_cast<std::uint8_t>(address >> 8)});
  }
  // A branch back to `target`, an offset in the image.
  void branchTo(std::uint8_t op, std::size_t target) {
    const auto delta = static_cast<std::ptrdiff_t>(target) - static_cast<std::ptrdiff_t>(at_ + 2u);
    emit({op, static_cast<std::uint8_t>(delta & 0xFF)});
  }
  [[nodiscard]] std::size_t here() const noexcept { return at_; }

 private:
  std::vector<std::uint8_t>& image_;
  std::size_t at_;
};

inline constexpr std::uint16_t kLitNmi = 0x8100u;
inline constexpr std::uint16_t kLitPalette = 0x8180u;
inline constexpr std::uint16_t kLitTile = 0x8190u;

// The lit cartridge: a one-bank LoROM image with no header, run in emulation mode. It lights BG1
// with one 2bpp tile in four colors, then waits for each frame's NMI, whose handler reads the
// controller, keeps a running sum and stores it to the audio port and the save window, and scrolls
// BG1 a line a frame, so every frame's picture, audio port and save differ from the one before.
//
//   $8000  LDA #$80 / STA $2100           ; forced blank while the memories are written
//          LDA #$00 / STA $2105 / STA $2107  ; mode 0; BG1's tilemap at word $0000, 32 by 32
//          LDA #$01 / STA $210B / STA $212C  ; BG1's characters at word $1000; BG1 on the main screen
//          LDA #$00 / STA $2121           ; the palette from color 0
//          LDX #$00
//   pal:   LDA $8180,X / STA $2122 / INX / CPX #$08 / BNE pal
//          LDA #$80 / STA $2115           ; the VRAM address steps after the high byte
//          LDA #$00 / STA $2116 / LDA #$10 / STA $2117  ; word $1000
//          LDX #$00
//   tile:  LDA $8190,X / STA $2118 / INX / LDA $8190,X / STA $2119 / INX / CPX #$10 / BNE tile
//          STZ $2116 / STZ $2117          ; word $0000
//          LDX #$00
//   map:   STZ $2118 / TXA / AND #$03 / ASL A / ASL A / STA $2119 / INX / CPX #$20 / BNE map
//          LDA #$0F / STA $2100           ; full brightness
//          LDA #$81 / STA $4200           ; NMI on, the controllers read once a frame
//   idle:  WAI / BRA idle
//
//   $8100  LDA $4210                      ; acknowledge the NMI
//          LDA $4218 / STA $0010          ; the controller's low byte
//          CLC / ADC $0016 / STA $0016    ; the running sum
//          STA $2140 / STA $700000        ; to the audio port and the save window's first byte
//          INC $0012 / LDA $0012 / STA $210E  ; BG1's vertical scroll follows the frame count
//          RTI
//
//   $8180  the palette: $001F, $03E0, $7C00, $7FFF
//   $8190  the tile: rows alternating planes $55/$33 and $AA/$CC
//
// Vectors (emulation mode): NMI $FFFA -> $8100, reset $FFFC -> $8000, IRQ $FFFE -> the RTI.
inline std::vector<std::uint8_t> litCartridge() {
  std::vector<std::uint8_t> rom(0x8000u, 0x00u);
  Assembler a(rom, 0x0000u);
  a.emit({kLdaImm, 0x80u});
  a.abs(kStaAbs, 0x2100u);
  a.emit({kLdaImm, 0x00u});
  a.abs(kStaAbs, 0x2105u);
  a.abs(kStaAbs, 0x2107u);
  a.emit({kLdaImm, 0x01u});
  a.abs(kStaAbs, 0x210Bu);
  a.abs(kStaAbs, 0x212Cu);
  a.emit({kLdaImm, 0x00u});
  a.abs(kStaAbs, 0x2121u);
  a.emit({kLdxImm, 0x00u});
  const std::size_t pal = a.here();
  a.abs(kLdaAbsX, kLitPalette);
  a.abs(kStaAbs, 0x2122u);
  a.emit({kInx, kCpxImm, 0x08u});
  a.branchTo(kBne, pal);
  a.emit({kLdaImm, 0x80u});
  a.abs(kStaAbs, 0x2115u);
  a.emit({kLdaImm, 0x00u});
  a.abs(kStaAbs, 0x2116u);
  a.emit({kLdaImm, 0x10u});
  a.abs(kStaAbs, 0x2117u);
  a.emit({kLdxImm, 0x00u});
  const std::size_t tile = a.here();
  a.abs(kLdaAbsX, kLitTile);
  a.abs(kStaAbs, 0x2118u);
  a.emit({kInx});
  a.abs(kLdaAbsX, kLitTile);
  a.abs(kStaAbs, 0x2119u);
  a.emit({kInx, kCpxImm, 0x10u});
  a.branchTo(kBne, tile);
  a.abs(kStzAbs, 0x2116u);
  a.abs(kStzAbs, 0x2117u);
  a.emit({kLdxImm, 0x00u});
  const std::size_t map = a.here();
  a.abs(kStzAbs, 0x2118u);
  a.emit({kTxa, kAndImm, 0x03u, kAslA, kAslA});
  a.abs(kStaAbs, 0x2119u);
  a.emit({kInx, kCpxImm, 0x20u});
  a.branchTo(kBne, map);
  a.emit({kLdaImm, 0x0Fu});
  a.abs(kStaAbs, 0x2100u);
  a.emit({kLdaImm, 0x81u});
  a.abs(kStaAbs, 0x4200u);
  const std::size_t idle = a.here();
  a.emit({kWai});
  a.branchTo(kBra, idle);
  EXPECT_LT(a.here(), std::size_t{kLitNmi - 0x8000u});

  Assembler nmi(rom, kLitNmi - 0x8000u);
  nmi.abs(kLdaAbs, 0x4210u);
  nmi.abs(kLdaAbs, 0x4218u);
  nmi.abs(kStaAbs, 0x0010u);
  nmi.emit({kClc});
  nmi.abs(kAdcAbs, 0x0016u);
  nmi.abs(kStaAbs, 0x0016u);
  nmi.abs(kStaAbs, 0x2140u);
  nmi.emit({kStaLong, 0x00u, 0x00u, 0x70u});
  nmi.abs(kIncAbs, 0x0012u);
  nmi.abs(kLdaAbs, 0x0012u);
  nmi.abs(kStaAbs, 0x210Eu);
  const std::size_t rti = nmi.here();
  nmi.emit({kRti});

  const std::array<std::uint8_t, 8> palette{0x1Fu, 0x00u, 0xE0u, 0x03u, 0x00u, 0x7Cu, 0xFFu, 0x7Fu};
  std::copy(palette.begin(), palette.end(), rom.begin() + (kLitPalette - 0x8000u));
  for (std::size_t row = 0; row < 8u; ++row) {
    rom[kLitTile - 0x8000u + 2u * row] = static_cast<std::uint8_t>(row % 2u == 0u ? 0x55u : 0xAAu);
    rom[kLitTile - 0x8000u + 2u * row + 1u] = static_cast<std::uint8_t>(row % 2u == 0u ? 0x33u : 0xCCu);
  }

  const auto rtiAddress = static_cast<std::uint16_t>(0x8000u + rti);
  rom[0x7FFAu] = kLitNmi & 0xFFu;
  rom[0x7FFBu] = kLitNmi >> 8;
  rom[0x7FFCu] = 0x00u;
  rom[0x7FFDu] = 0x80u;
  rom[0x7FFEu] = static_cast<std::uint8_t>(rtiAddress & 0xFFu);
  rom[0x7FFFu] = static_cast<std::uint8_t>(rtiAddress >> 8);
  return rom;
}

// The headed cartridge: 64 KB with a HiROM header at $FFC0 declaring a ROM with save RAM and a
// battery, 64 KB of ROM and 8 KB of save, and a reset vector to a loop at $00:8000, which HiROM
// maps to the image's offset $8000. Read as LoROM, $00:8000 is the image's first byte and the
// vectors are elsewhere, so the machine boots somewhere else.
//
//   $8000  STZ $2140 / BRA $8000
inline std::vector<std::uint8_t> headedCartridge() {
  std::vector<std::uint8_t> rom(0x10000u, 0x00u);
  Assembler a(rom, 0x8000u);
  a.abs(kStzAbs, 0x2140u);
  a.branchTo(kBra, 0x8000u);
  const char title[] = "C SURFACE CARTRIDGE  ";
  std::memcpy(rom.data() + 0xFFC0u, title, 21u);
  rom[0xFFD5u] = 0x21u;  // HiROM, slow
  rom[0xFFD6u] = 0x02u;  // ROM, save RAM, battery
  rom[0xFFD7u] = 0x06u;  // 64 KB of ROM
  rom[0xFFD8u] = 0x03u;  // 8 KB of save RAM
  rom[0xFFD9u] = 0x01u;  // North America
  rom[0xFFDAu] = 0x00u;
  rom[0xFFDBu] = 0x00u;
  rom[0xFFFCu] = 0x00u;  // reset -> $8000
  rom[0xFFFDu] = 0x80u;
  rom[0xFFDCu] = 0xFFu;  // the complement and checksum as their sum counts them, then filled in
  rom[0xFFDDu] = 0xFFu;
  rom[0xFFDEu] = 0x00u;
  rom[0xFFDFu] = 0x00u;
  std::uint32_t sum = 0u;
  for (const std::uint8_t b : rom) sum += b;
  const auto checksum = static_cast<std::uint16_t>(sum & 0xFFFFu);
  const auto complement = static_cast<std::uint16_t>(checksum ^ 0xFFFFu);
  rom[0xFFDCu] = static_cast<std::uint8_t>(complement & 0xFFu);
  rom[0xFFDDu] = static_cast<std::uint8_t>(complement >> 8);
  rom[0xFFDEu] = static_cast<std::uint8_t>(checksum & 0xFFu);
  rom[0xFFDFu] = static_cast<std::uint8_t>(checksum >> 8);
  return rom;
}

// An enum value outside the enum's range, made the way a C caller hands one over.
template <class E>
E outOfRange(int value) {
  static_assert(sizeof(E) == sizeof(int));
  E out;
  std::memcpy(&out, &value, sizeof out);
  return out;
}

inline snag_snes_options defaultOptions() {
  snag_snes_options options{};
  options.size = sizeof options;
  EXPECT_EQ(snag_snes_options_default(&options), SNAG_OK);
  return options;
}

inline snag_snes_options litOptions(const std::vector<std::uint8_t>& rom) {
  snag_snes_options options = defaultOptions();
  options.rom = rom.data();
  options.rom_size = rom.size();
  options.save_ram_set = 1u;
  options.save_ram_bytes = kLitSaveBytes;
  return options;
}

// The C++ configuration the same options name, written out here field by field.
inline SnesConfig configOf(const snag_snes_options& options) {
  SnesConfig config;
  if (options.rom != nullptr) config.rom = std::span<const std::uint8_t>(options.rom, options.rom_size);
  config.region = options.region == SNAG_REGION_PAL ? Region::Pal : Region::Ntsc;
  config.iplStub = options.ipl_stub == 1u;
  if (options.map == SNAG_MAP_LOROM) config.map = CartridgeMap::LoRom;
  if (options.map == SNAG_MAP_HIROM) config.map = CartridgeMap::HiRom;
  if (options.map == SNAG_MAP_EXHIROM) config.map = CartridgeMap::ExHiRom;
  if (options.save_ram_set == 1u) config.saveRamBytes = options.save_ram_bytes;
  if (options.boot_rom != nullptr) {
    std::array<std::uint8_t, kIplWindowBytes> image{};
    std::memcpy(image.data(), options.boot_rom, image.size());
    config.bootRom = image;
  }
  config.apuThread = options.apu_thread == 1u;
  config.ppuThread = options.ppu_thread == 1u;
  config.ppuVerify = options.ppu_verify == 1u;
  return config;
}

inline snag_joypad padHolding(std::initializer_list<snag_button> held) {
  std::array<std::uint8_t, kButtonCount> bytes{};
  for (const snag_button button : held) bytes[static_cast<std::size_t>(button)] = 1u;
  snag_joypad pad;
  std::memcpy(&pad, bytes.data(), sizeof pad);
  return pad;
}

inline Joypad cppPad(const snag_joypad& pad) {
  std::array<std::uint8_t, kButtonCount> bytes{};
  std::memcpy(bytes.data(), &pad, sizeof pad);
  Joypad out;
  for (std::size_t i = 0; i < kButtonCount; ++i) out.hold(buttons()[i], bytes[i] == 1u);
  return out;
}

inline std::array<std::uint8_t, kButtonCount> bytesOf(const snag_joypad& pad) {
  std::array<std::uint8_t, kButtonCount> bytes{};
  std::memcpy(bytes.data(), &pad, sizeof pad);
  return bytes;
}

struct Frame {
  std::vector<std::uint8_t> pixels;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint8_t field = 0;
  bool operator==(const Frame&) const = default;
};

// Every report a C machine made: each frame copied, each save copied, and the `user` each call
// was handed.
struct CReports {
  std::vector<Frame> frames;
  std::vector<std::vector<std::uint8_t>> saves;
  std::vector<void*> frameUsers;
};

inline void keepFrame(void* user, const snag_video_frame* frame) {
  auto* reports = static_cast<CReports*>(user);
  const std::size_t bytes = std::size_t{frame->width} * frame->height * 4u;
  reports->frames.push_back(
      Frame{std::vector<std::uint8_t>(frame->pixels, frame->pixels + bytes), frame->width, frame->height,
            frame->field});
  reports->frameUsers.push_back(user);
}

inline void keepSave(void* user, const std::uint8_t* save, std::size_t size) {
  static_cast<CReports*>(user)->saves.emplace_back(save, save + size);
}

// Every report a C++ machine made, the same way.
struct CppReports final : FrameObserver, SaveObserver {
  std::vector<Frame> frames;
  std::vector<std::vector<std::uint8_t>> saves;

  void frame(const VideoFrame& picture) override {
    frames.push_back(Frame{std::vector<std::uint8_t>(picture.pixels.begin(), picture.pixels.end()),
                           static_cast<std::uint32_t>(picture.width),
                           static_cast<std::uint32_t>(picture.height), picture.field});
  }
  void changed(std::span<const std::uint8_t> save) override {
    saves.emplace_back(save.begin(), save.end());
  }
};

inline std::vector<std::uint8_t> bytesOf(snag_snes* snes) {
  std::vector<std::uint8_t> bytes(snag_snes_state_size(snes));
  EXPECT_EQ(snag_snes_state_bytes(snes, bytes.data(), bytes.size()), bytes.size());
  return bytes;
}

// Everything the C machine's audio queue holds, drained a block at a time.
inline std::vector<StereoFrame> drainC(snag_snes* snes) {
  constexpr std::size_t kBlock = 256u;
  std::vector<StereoFrame> out;
  std::array<std::int16_t, 2u * kBlock> block{};
  for (int round = 0; round < 64; ++round) {
    const std::size_t taken = snag_snes_take_audio(snes, block.data(), kBlock);
    for (std::size_t i = 0; i < taken && i < kBlock; ++i) {
      out.push_back(StereoFrame{block[2u * i], block[2u * i + 1u]});
    }
    if (taken < kBlock) break;
  }
  return out;
}

// One machine built through C and the same machine built through C++, driven together.
class Twin {
 public:
  explicit Twin(const snag_snes_options& options) : cpp(std::make_unique<Snes>(configOf(options))) {
    EXPECT_EQ(snag_snes_create(&options, &c), SNAG_OK);
  }
  ~Twin() { snag_snes_destroy(c); }
  Twin(const Twin&) = delete;
  Twin& operator=(const Twin&) = delete;

  void watch() {
    EXPECT_EQ(snag_snes_set_frame_callback(c, keepFrame, &cReports), SNAG_OK);
    EXPECT_EQ(snag_snes_set_save_callback(c, keepSave, &cReports), SNAG_OK);
    cpp->setFrameObserver(&cppReports);
    cpp->setSaveObserver(&cppReports);
  }

  void pads(const snag_joypad* one, const snag_joypad* two) {
    EXPECT_EQ(snag_snes_set_joypad(c, SNAG_PORT_ONE, one), SNAG_OK);
    EXPECT_EQ(snag_snes_set_joypad(c, SNAG_PORT_TWO, two), SNAG_OK);
    cpp->setJoypad(JoypadPort::One, one != nullptr ? std::optional<Joypad>(cppPad(*one)) : std::nullopt);
    cpp->setJoypad(JoypadPort::Two, two != nullptr ? std::optional<Joypad>(cppPad(*two)) : std::nullopt);
  }

  // Runs both a frame's master cycles, a line's budget at a time, and drains their audio.
  void frame(std::uint64_t master = kNtscFrame) {
    for (std::uint64_t left = master; left > 0u;) {
      const std::uint64_t budget = left < kLine ? left : kLine;
      EXPECT_EQ(snag_snes_run(c, budget), budget);
      EXPECT_EQ(cpp->run(budget), budget);
      left -= budget;
    }
    const std::vector<StereoFrame> fromC = drainC(c);
    cAudio.insert(cAudio.end(), fromC.begin(), fromC.end());
    const std::vector<StereoFrame> fromCpp = cpp->takeFrames();
    cppAudio.insert(cppAudio.end(), fromCpp.begin(), fromCpp.end());
  }

  // The two machines are one machine: the same state bytes, the same audio, every picture and
  // every save report the same.
  void same(int frameNumber) {
    SCOPED_TRACE("frame " + std::to_string(frameNumber));
    EXPECT_EQ(bytesOf(c), cpp->state().asBytes());
    EXPECT_EQ(cAudio, cppAudio);
    EXPECT_EQ(cReports.frames.size(), cppReports.frames.size());
    for (std::size_t i = 0; i < cReports.frames.size() && i < cppReports.frames.size(); ++i) {
      EXPECT_EQ(cReports.frames[i], cppReports.frames[i]) << "the first picture that differs is " << i;
      if (cReports.frames[i] != cppReports.frames[i]) break;
    }
    EXPECT_EQ(cReports.saves, cppReports.saves);
  }

  snag_snes* c = nullptr;
  std::unique_ptr<Snes> cpp;
  CReports cReports;
  CppReports cppReports;
  std::vector<StereoFrame> cAudio;
  std::vector<StereoFrame> cppAudio;
};
}  // namespace c_api_test
}  // namespace snaggletooth

#endif  // SNAGGLETOOTH_TESTS_C_API_TWIN_H
