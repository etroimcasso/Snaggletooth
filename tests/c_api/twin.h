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
#include "snaggletooth/apu/apu.h"
#include "snaggletooth/apu/spc700.h"
#include "snaggletooth/cpu/cpu65816.h"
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
inline constexpr std::size_t kStateBytesNoSave = 268956u;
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

inline constexpr std::uint16_t kTransferNmi = 0x8200u;
inline constexpr std::uint16_t kTransferTable = 0x8300u;

// The transfer cartridge: the lit cartridge's program with its handler moved whole to $8200, its
// place at $8100 left empty, and three things added before the RTI, so every frame carries a
// general-purpose transfer, an HDMA table and a byte through the work-RAM port.
//
//   $8200  LDA $4210 ... STA $210E        ; the lit cartridge's handler, as it stands at $8100
//          LDA #$80 / STA $2115           ; the VRAM address steps after the high byte
//          STZ $2116 / LDA #$10 / STA $2117  ; word $1000
//          LDA #$01 / STA $4300           ; channel 0: pattern 1, two registers
//          LDA #$18 / STA $4301           ; to $2118 and $2119
//          LDA #$90 / STA $4302 / LDA #$81 / STA $4303 / STZ $4304  ; from $00:8190, the tile
//          LDA #$10 / STA $4305 / STZ $4306  ; sixteen bytes
//          LDA #$01 / STA $420B           ; the transfer runs
//          STZ $2181 / STZ $2182 / STZ $2183  ; the work-RAM port at $7E:0000
//          LDA $0016 / STA $2180          ; the running sum through it
//          STZ $4310                      ; channel 1: one register
//          LDA #$26 / STA $4311           ; to $2126
//          STZ $4312 / LDA #$83 / STA $4313 / STZ $4314  ; its table at $00:8300
//          LDA #$02 / STA $420C           ; channel 1 runs once a line from the next frame
//          RTI
//
//   $8300  the table: $01 $05 $00, one line of $05 and then the end
//
// Vectors (emulation mode): NMI $FFFA -> $8200, reset $FFFC -> $8000, IRQ $FFFE -> the RTI.
inline std::vector<std::uint8_t> transferCartridge() {
  std::vector<std::uint8_t> rom = litCartridge();
  std::fill(rom.begin() + (kLitNmi - 0x8000u), rom.begin() + (kLitPalette - 0x8000u), std::uint8_t{0});

  Assembler nmi(rom, kTransferNmi - 0x8000u);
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
  nmi.emit({kLdaImm, 0x80u});
  nmi.abs(kStaAbs, 0x2115u);
  nmi.abs(kStzAbs, 0x2116u);
  nmi.emit({kLdaImm, 0x10u});
  nmi.abs(kStaAbs, 0x2117u);
  nmi.emit({kLdaImm, 0x01u});
  nmi.abs(kStaAbs, 0x4300u);
  nmi.emit({kLdaImm, 0x18u});
  nmi.abs(kStaAbs, 0x4301u);
  nmi.emit({kLdaImm, 0x90u});
  nmi.abs(kStaAbs, 0x4302u);
  nmi.emit({kLdaImm, 0x81u});
  nmi.abs(kStaAbs, 0x4303u);
  nmi.abs(kStzAbs, 0x4304u);
  nmi.emit({kLdaImm, 0x10u});
  nmi.abs(kStaAbs, 0x4305u);
  nmi.abs(kStzAbs, 0x4306u);
  nmi.emit({kLdaImm, 0x01u});
  nmi.abs(kStaAbs, 0x420Bu);
  nmi.abs(kStzAbs, 0x2181u);
  nmi.abs(kStzAbs, 0x2182u);
  nmi.abs(kStzAbs, 0x2183u);
  nmi.abs(kLdaAbs, 0x0016u);
  nmi.abs(kStaAbs, 0x2180u);
  nmi.abs(kStzAbs, 0x4310u);
  nmi.emit({kLdaImm, 0x26u});
  nmi.abs(kStaAbs, 0x4311u);
  nmi.abs(kStzAbs, 0x4312u);
  nmi.emit({kLdaImm, 0x83u});
  nmi.abs(kStaAbs, 0x4313u);
  nmi.abs(kStzAbs, 0x4314u);
  nmi.emit({kLdaImm, 0x02u});
  nmi.abs(kStaAbs, 0x420Cu);
  const std::size_t rti = nmi.here();
  nmi.emit({kRti});
  EXPECT_LT(nmi.here(), std::size_t{kTransferTable - 0x8000u});

  const std::array<std::uint8_t, 3> table{0x01u, 0x05u, 0x00u};
  std::copy(table.begin(), table.end(), rom.begin() + (kTransferTable - 0x8000u));

  const auto rtiAddress = static_cast<std::uint16_t>(0x8000u + rti);
  rom[0x7FFAu] = kTransferNmi & 0xFFu;
  rom[0x7FFBu] = kTransferNmi >> 8;
  rom[0x7FFEu] = static_cast<std::uint8_t>(rtiAddress & 0xFFu);
  rom[0x7FFFu] = static_cast<std::uint8_t>(rtiAddress >> 8);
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

// The C++ value of each C enum the callbacks hand over, written out here as the header lists them.
inline CycleKind cppKindOf(snag_cycle_kind kind) {
  constexpr std::array<CycleKind, 9> kinds{CycleKind::OpcodeFetch, CycleKind::OperandFetch,
                                           CycleKind::DataRead,    CycleKind::DataWrite,
                                           CycleKind::RmwRead,     CycleKind::RmwWrite,
                                           CycleKind::RmwModify,   CycleKind::RmwModifyWrite,
                                           CycleKind::VectorRead};
  return kinds.at(static_cast<std::size_t>(kind));
}

inline AccessSource cppSourceOf(snag_access_source source) {
  constexpr std::array<AccessSource, 4> sources{AccessSource::Cpu, AccessSource::Dma,
                                                AccessSource::Hdma, AccessSource::WramPort};
  return sources.at(static_cast<std::size_t>(source));
}

using CpuFile = std::array<std::uint8_t, Cpu65816State::byteSize()>;
using ApuFile = std::array<std::uint8_t, Spc700State::byteSize()>;

inline CpuFile fileOf(const Cpu65816State& state) {
  CpuFile file{};
  EXPECT_EQ(state.asBytes(std::span<std::uint8_t>(file)), file.size());
  return file;
}

inline ApuFile fileOf(const Spc700State& state) {
  ApuFile file{};
  EXPECT_EQ(state.asBytes(std::span<std::uint8_t>(file)), file.size());
  return file;
}

// One report of the bus: an access, or an internal cycle with the kind its pins named.
struct BusTold {
  bool internal = false;
  std::uint32_t address = 0;
  std::uint8_t value = 0;
  bool write = false;
  CycleKind kind = CycleKind::DataRead;
  AccessSource source = AccessSource::Cpu;
  std::uint8_t channel = 0;
  bool table = false;
  bool pastTableEnd = false;
  std::optional<std::uint16_t> landed;
  std::optional<CycleKind> internalKind;
  bool operator==(const BusTold&) const = default;
};

// One instruction boundary: the two register files as bytes and the master cycles between.
struct InstructionTold {
  CpuFile before{};
  CpuFile after{};
  std::uint32_t cycles = 0;
  bool operator==(const InstructionTold&) const = default;
};

struct ApuAccessTold {
  std::uint16_t address = 0;
  std::uint8_t value = 0;
  bool write = false;
  bool operator==(const ApuAccessTold&) const = default;
};

struct ApuInstructionTold {
  ApuFile before{};
  ApuFile after{};
  std::uint32_t cycles = 0;
  bool operator==(const ApuInstructionTold&) const = default;
};

// One watched access, as an access watcher is told it.
struct WatchTold {
  std::uint32_t address = 0;
  std::uint8_t value = 0;
  AccessSource source = AccessSource::Cpu;
  CycleKind kind = CycleKind::DataRead;
  std::uint8_t cycle = 0;
  bool write = false;
  bool operator==(const WatchTold&) const = default;
};

// Every report a C machine's callbacks made, converted to the C++ shapes, and the answer its access
// callbacks give: `answer`, with `insteadByte` left in `*instead`.
struct CTold {
  std::vector<BusTold> bus;
  std::vector<InstructionTold> instructions;
  std::vector<ApuAccessTold> apuAccesses;
  std::vector<ApuInstructionTold> apuInstructions;
  std::vector<WatchTold> watched;
  std::vector<std::uint32_t> reached;
  snag_access_action answer = SNAG_ACCESS_PROCEED;
  std::uint8_t insteadByte = 0;
};

inline void tellAccess(void* user, const snag_bus_access* access) {
  BusTold told;
  told.address = access->address;
  told.value = access->value;
  told.write = access->write == 1u;
  told.kind = cppKindOf(access->kind);
  told.source = cppSourceOf(access->source);
  told.channel = access->channel;
  told.table = access->table == 1u;
  told.pastTableEnd = access->past_table_end == 1u;
  if (access->landed_set == 1u) told.landed = access->landed;
  static_cast<CTold*>(user)->bus.push_back(told);
}

inline void tellInternal(void* user, std::uint32_t address, std::uint8_t has_kind, snag_cycle_kind kind) {
  BusTold told;
  told.internal = true;
  told.address = address;
  if (has_kind == 1u) told.internalKind = cppKindOf(kind);
  static_cast<CTold*>(user)->bus.push_back(told);
}

inline void tellInstruction(void* user, const std::uint8_t* before, const std::uint8_t* after,
                            std::uint32_t master_cycles) {
  InstructionTold told;
  std::memcpy(told.before.data(), before, told.before.size());
  std::memcpy(told.after.data(), after, told.after.size());
  told.cycles = master_cycles;
  static_cast<CTold*>(user)->instructions.push_back(told);
}

inline void tellApuAccess(void* user, std::uint16_t address, std::uint8_t value, std::uint8_t write) {
  static_cast<CTold*>(user)->apuAccesses.push_back(ApuAccessTold{address, value, write == 1u});
}

inline void tellApuInstruction(void* user, const std::uint8_t* before, const std::uint8_t* after,
                               std::uint32_t cycles) {
  ApuInstructionTold told;
  std::memcpy(told.before.data(), before, told.before.size());
  std::memcpy(told.after.data(), after, told.after.size());
  told.cycles = cycles;
  static_cast<CTold*>(user)->apuInstructions.push_back(told);
}

inline snag_access_action tellWatched(void* user, std::uint32_t address, std::uint8_t value,
                                      snag_access_source source, snag_cycle_kind kind,
                                      std::uint8_t cycle, std::uint8_t* instead, bool write) {
  auto* told = static_cast<CTold*>(user);
  told->watched.push_back(
      WatchTold{address, value, cppSourceOf(source), cppKindOf(kind), cycle, write});
  if (told->answer == SNAG_ACCESS_INSTEAD) *instead = told->insteadByte;
  return told->answer;
}

inline snag_access_action tellWatchedRead(void* user, std::uint32_t address, std::uint8_t value,
                                          snag_access_source source, snag_cycle_kind kind,
                                          std::uint8_t cycle, std::uint8_t* instead) {
  return tellWatched(user, address, value, source, kind, cycle, instead, false);
}

inline snag_access_action tellWatchedWrite(void* user, std::uint32_t address, std::uint8_t value,
                                           snag_access_source source, snag_cycle_kind kind,
                                           std::uint8_t cycle, std::uint8_t* instead) {
  return tellWatched(user, address, value, source, kind, cycle, instead, true);
}

inline void tellReached(void* user, std::uint32_t address) {
  static_cast<CTold*>(user)->reached.push_back(address);
}

// The C++ machine's recorders, one an observer or a watcher, each keeping what it is told in the
// same shapes.
struct CppBusTold final : BusObserver {
  std::vector<BusTold> told;
  void access(const BusAccess& made) override {
    BusTold one;
    one.address = made.address;
    one.value = made.value;
    one.write = made.write;
    one.kind = made.kind;
    one.source = made.source;
    one.channel = made.channel;
    one.table = made.table;
    one.pastTableEnd = made.pastTableEnd;
    one.landed = made.landed;
    told.push_back(one);
  }
  void internal(std::uint32_t address, std::optional<CycleKind> kind) override {
    BusTold one;
    one.internal = true;
    one.address = address;
    one.internalKind = kind;
    told.push_back(one);
  }
};

struct CppInstructionTold final : InstructionObserver {
  std::vector<InstructionTold> told;
  void instruction(const Cpu65816State& before, const Cpu65816State& after,
                   std::uint32_t masterCycles) override {
    told.push_back(InstructionTold{fileOf(before), fileOf(after), masterCycles});
  }
};

struct CppApuTold final : ApuObserver {
  std::vector<ApuAccessTold> accesses;
  std::vector<ApuInstructionTold> instructions;
  void access(std::uint16_t address, std::uint8_t value, bool write) override {
    accesses.push_back(ApuAccessTold{address, value, write});
  }
  void instruction(const Spc700State& before, const Spc700State& after, std::uint32_t cycles) override {
    instructions.push_back(ApuInstructionTold{fileOf(before), fileOf(after), cycles});
  }
};

struct CppWatchTold final : AccessWatcher {
  std::vector<WatchTold> told;
  AccessAnswer answer = AccessAnswer::proceed();
  AccessAnswer read(std::uint32_t address, std::uint8_t value, AccessSource source, CycleKind kind,
                    std::uint8_t cycle) override {
    told.push_back(WatchTold{address, value, source, kind, cycle, false});
    return answer;
  }
  AccessAnswer write(std::uint32_t address, std::uint8_t value, AccessSource source, CycleKind kind,
                     std::uint8_t cycle) override {
    told.push_back(WatchTold{address, value, source, kind, cycle, true});
    return answer;
  }
};

struct CppReachedTold final : InstructionWatcher {
  std::vector<std::uint32_t> told;
  void reached(std::uint32_t address) override { told.push_back(address); }
};

struct CppTold {
  CppBusTold bus;
  CppInstructionTold instructions;
  CppApuTold apu;
  CppWatchTold watched;
  CppReachedTold reached;
};

// Two sequences of reports are the same report for report; on a difference, the first is named.
template <class T>
void sameReports(const char* what, const std::vector<T>& fromC, const std::vector<T>& fromCpp) {
  EXPECT_EQ(fromC.size(), fromCpp.size()) << what;
  const std::size_t shorter = std::min(fromC.size(), fromCpp.size());
  std::size_t first = shorter;
  for (std::size_t i = 0; i < shorter; ++i) {
    if (!(fromC[i] == fromCpp[i])) {
      first = i;
      break;
    }
  }
  EXPECT_EQ(first, shorter) << what << ": the first report that differs";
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

  // A multitap in `port` on both machines, its sockets as `tap` gives them.
  void multitap(snag_port port, const snag_multitap& tap) {
    EXPECT_EQ(snag_snes_set_multitap(c, port, &tap), SNAG_OK);
    Multitap machine;
    for (std::size_t s = 0; s < machine.pads.size(); ++s) {
      if (tap.present[s] == 1u) machine.pads[s] = cppPad(tap.pads[s]);
    }
    cpp->setMultitap(port == SNAG_PORT_ONE ? JoypadPort::One : JoypadPort::Two, machine);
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
    if (everyCallback) sameTold();
  }

  // Every recorder pair the same report for report since the last call; the reports are then
  // counted into `toldTotals` and let go, so a long run holds one frame's reports at a time.
  void sameTold() {
    sameReports("bus", cTold.bus, cppTold.bus.told);
    sameReports("instruction", cTold.instructions, cppTold.instructions.told);
    sameReports("audio access", cTold.apuAccesses, cppTold.apu.accesses);
    sameReports("audio instruction", cTold.apuInstructions, cppTold.apu.instructions);
    sameReports("watched access", cTold.watched, cppTold.watched.told);
    sameReports("reached", cTold.reached, cppTold.reached.told);
    toldTotals.bus += cTold.bus.size();
    toldTotals.instructions += cTold.instructions.size();
    toldTotals.apuAccesses += cTold.apuAccesses.size();
    toldTotals.apuInstructions += cTold.apuInstructions.size();
    toldTotals.watched += cTold.watched.size();
    toldTotals.reached += cTold.reached.size();
    cTold.bus.clear();
    cTold.instructions.clear();
    cTold.apuAccesses.clear();
    cTold.apuInstructions.clear();
    cTold.watched.clear();
    cTold.reached.clear();
    cppTold.bus.told.clear();
    cppTold.instructions.told.clear();
    cppTold.apu.accesses.clear();
    cppTold.apu.instructions.clear();
    cppTold.watched.told.clear();
    cppTold.reached.told.clear();
  }

  // Every callback set on the C machine and every observer and watcher on the C++ one, each
  // recording what it is told: a watch on reads and writes of $7E:0010-$7E:001F and $00:0016, and
  // a watch with nothing standing at $00:8200, the transfer cartridge's handler.
  void setEveryCallback() {
    everyCallback = true;
    EXPECT_EQ(snag_snes_set_bus_callbacks(c, tellAccess, tellInternal, &cTold), SNAG_OK);
    EXPECT_EQ(snag_snes_set_instruction_callback(c, tellInstruction, &cTold), SNAG_OK);
    EXPECT_EQ(snag_snes_set_apu_callbacks(c, tellApuAccess, tellApuInstruction, &cTold), SNAG_OK);
    EXPECT_EQ(snag_snes_set_access_watcher(c, tellWatchedRead, tellWatchedWrite, &cTold), SNAG_OK);
    EXPECT_EQ(snag_snes_set_instruction_watcher(c, tellReached, &cTold), SNAG_OK);
    EXPECT_EQ(snag_snes_watch_access(c, 0x7E0010u, 16u, 1u, 1u), SNAG_OK);
    EXPECT_EQ(snag_snes_watch_access(c, 0x000016u, 1u, 1u, 1u), SNAG_OK);
    EXPECT_EQ(snag_snes_watch_instruction(c, 0x008200u, SNAG_STANDIN_NONE), SNAG_OK);
    cpp->setObserver(&cppTold.bus);
    cpp->setInstructionObserver(&cppTold.instructions);
    cpp->setApuObserver(&cppTold.apu);
    cpp->setAccessWatcher(&cppTold.watched);
    cpp->setInstructionWatcher(&cppTold.reached);
    cpp->watchAccess(0x7E0010u, 16u, true, true);
    cpp->watchAccess(0x000016u, 1u, true, true);
    cpp->watchInstruction(0x008200u, Standin::None);
  }

  snag_snes* c = nullptr;
  std::unique_ptr<Snes> cpp;
  CReports cReports;
  CppReports cppReports;
  std::vector<StereoFrame> cAudio;
  std::vector<StereoFrame> cppAudio;
  bool everyCallback = false;
  CTold cTold;
  CppTold cppTold;
  struct {
    std::size_t bus = 0;
    std::size_t instructions = 0;
    std::size_t apuAccesses = 0;
    std::size_t apuInstructions = 0;
    std::size_t watched = 0;
    std::size_t reached = 0;
  } toldTotals;
};
}  // namespace c_api_test
}  // namespace snaggletooth

#endif  // SNAGGLETOOTH_TESTS_C_API_TWIN_H
