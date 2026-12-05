// The C API over the console (`snaggletooth/snaggletooth.h`). Each case builds a machine through
// the C surface and, beside it, the same machine through the C++ one (`snes/snes.h`), drives both
// the same way, and holds them to the same bytes: the state at every return, the audio, every
// picture and every save report. The rest hold each function to the C++ call it forwards to: the
// defaults and the size rule, the refusals and their statuses, the controllers, the button
// vocabulary, the clock and the copier header.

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
#include "snaggletooth/version.h"

namespace snaggletooth {
namespace {

static_assert(sizeof(snag_joypad) == kButtonCount);

constexpr std::uint8_t kLdaImm = 0xA9u;
constexpr std::uint8_t kLdaAbs = 0xADu;
constexpr std::uint8_t kLdaAbsX = 0xBDu;
constexpr std::uint8_t kStaAbs = 0x8Du;
constexpr std::uint8_t kStaLong = 0x8Fu;
constexpr std::uint8_t kStzAbs = 0x9Cu;
constexpr std::uint8_t kLdxImm = 0xA2u;
constexpr std::uint8_t kInx = 0xE8u;
constexpr std::uint8_t kCpxImm = 0xE0u;
constexpr std::uint8_t kBne = 0xD0u;
constexpr std::uint8_t kTxa = 0x8Au;
constexpr std::uint8_t kAndImm = 0x29u;
constexpr std::uint8_t kAslA = 0x0Au;
constexpr std::uint8_t kClc = 0x18u;
constexpr std::uint8_t kAdcAbs = 0x6Du;
constexpr std::uint8_t kIncAbs = 0xEEu;
constexpr std::uint8_t kRti = 0x40u;
constexpr std::uint8_t kWai = 0xCBu;
constexpr std::uint8_t kBra = 0x80u;

constexpr std::uint64_t kNtscFrame = 357366u;  // consoleClock(Region::Ntsc).masterCyclesPerFrame
constexpr std::uint64_t kPalFrame = 425568u;   // consoleClock(Region::Pal).masterCyclesPerFrame
constexpr std::uint64_t kLine = 1364u;         // one line's master cycles, the budget each run spends
constexpr std::size_t kStateBytesNoSave = 268858u;
constexpr std::uint32_t kLitSaveBytes = 2048u;
constexpr std::size_t kHeadedSaveBytes = 8192u;  // the headed cartridge declares 8 KB
constexpr std::size_t kWramInBytes = 6u;         // the state's bytes: the version (2) and the save's length (4), then work RAM
constexpr std::size_t kFirstOptionsBytes =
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

constexpr std::uint16_t kLitNmi = 0x8100u;
constexpr std::uint16_t kLitPalette = 0x8180u;
constexpr std::uint16_t kLitTile = 0x8190u;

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
std::vector<std::uint8_t> litCartridge() {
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
std::vector<std::uint8_t> headedCartridge() {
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

snag_snes_options defaultOptions() {
  snag_snes_options options{};
  options.size = sizeof options;
  EXPECT_EQ(snag_snes_options_default(&options), SNAG_OK);
  return options;
}

snag_snes_options litOptions(const std::vector<std::uint8_t>& rom) {
  snag_snes_options options = defaultOptions();
  options.rom = rom.data();
  options.rom_size = rom.size();
  options.save_ram_set = 1u;
  options.save_ram_bytes = kLitSaveBytes;
  return options;
}

// The C++ configuration the same options name, written out here field by field.
SnesConfig configOf(const snag_snes_options& options) {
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

snag_joypad padHolding(std::initializer_list<snag_button> held) {
  std::array<std::uint8_t, kButtonCount> bytes{};
  for (const snag_button button : held) bytes[static_cast<std::size_t>(button)] = 1u;
  snag_joypad pad;
  std::memcpy(&pad, bytes.data(), sizeof pad);
  return pad;
}

Joypad cppPad(const snag_joypad& pad) {
  std::array<std::uint8_t, kButtonCount> bytes{};
  std::memcpy(bytes.data(), &pad, sizeof pad);
  Joypad out;
  for (std::size_t i = 0; i < kButtonCount; ++i) out.hold(buttons()[i], bytes[i] == 1u);
  return out;
}

std::array<std::uint8_t, kButtonCount> bytesOf(const snag_joypad& pad) {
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

void keepFrame(void* user, const snag_video_frame* frame) {
  auto* reports = static_cast<CReports*>(user);
  const std::size_t bytes = std::size_t{frame->width} * frame->height * 4u;
  reports->frames.push_back(
      Frame{std::vector<std::uint8_t>(frame->pixels, frame->pixels + bytes), frame->width, frame->height,
            frame->field});
  reports->frameUsers.push_back(user);
}

void keepSave(void* user, const std::uint8_t* save, std::size_t size) {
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

std::vector<std::uint8_t> bytesOf(snag_snes* snes) {
  std::vector<std::uint8_t> bytes(snag_snes_state_size(snes));
  EXPECT_EQ(snag_snes_state_bytes(snes, bytes.data(), bytes.size()), bytes.size());
  return bytes;
}

// Everything the C machine's audio queue holds, drained a block at a time.
std::vector<StereoFrame> drainC(snag_snes* snes) {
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

// ---- the options -------------------------------------------------------------------------

TEST(SnagConsole, TheDefaultsAreTheConfigurations) {
  snag_snes_options options;
  std::memset(&options, 0xA5, sizeof options);
  options.size = sizeof options;
  ASSERT_EQ(snag_snes_options_default(&options), SNAG_OK);
  const SnesConfig defaults;
  EXPECT_EQ(options.size, sizeof options);
  EXPECT_EQ(options.rom, nullptr);
  EXPECT_EQ(options.rom_size, 0u);
  EXPECT_EQ(options.region, SNAG_REGION_NTSC);
  EXPECT_EQ(options.map, SNAG_MAP_FROM_HEADER);
  EXPECT_EQ(options.ipl_stub, 1u);
  EXPECT_EQ(options.ipl_stub == 1u, defaults.iplStub);
  EXPECT_EQ(options.save_ram_set, 0u);
  EXPECT_EQ(options.save_ram_bytes, 0u);
  EXPECT_EQ(options.boot_rom, nullptr);
  EXPECT_EQ(options.apu_thread, 0u);
  EXPECT_EQ(options.ppu_thread, 0u);
  EXPECT_EQ(options.ppu_verify, 0u);

  // A size shorter than the first version's is refused, and nothing past `size` is written.
  snag_snes_options short_;
  std::memset(&short_, 0xA5, sizeof short_);
  short_.size = 8u;
  snag_snes_options before = short_;
  EXPECT_EQ(snag_snes_options_default(&short_), SNAG_SHORT_STRUCT);
  EXPECT_EQ(std::memcmp(&short_, &before, sizeof short_), 0);
  short_.size = kFirstOptionsBytes - 1u;
  EXPECT_EQ(snag_snes_options_default(&short_), SNAG_SHORT_STRUCT);
  std::vector<std::uint8_t> rom = litCartridge();
  short_.rom = rom.data();
  short_.rom_size = rom.size();
  snag_snes* none = nullptr;
  EXPECT_EQ(snag_snes_create(&short_, &none), SNAG_SHORT_STRUCT);
  EXPECT_EQ(none, nullptr);

  // Exactly the first version's size is enough.
  snag_snes_options exact;
  std::memset(&exact, 0xA5, sizeof exact);
  exact.size = kFirstOptionsBytes;
  EXPECT_EQ(snag_snes_options_default(&exact), SNAG_OK);
  EXPECT_EQ(exact.ppu_verify, 0u);

  // A size past the library's is read as the library's: the fields are filled and the bytes past
  // them are left alone.
  struct Longer {
    snag_snes_options options;
    std::array<std::uint8_t, 64> after;
  };
  Longer longer;
  std::memset(&longer, 0xA5, sizeof longer);
  longer.options.size = sizeof(snag_snes_options) + 64u;
  EXPECT_EQ(snag_snes_options_default(&longer.options), SNAG_OK);
  EXPECT_EQ(longer.options.size, sizeof(snag_snes_options) + 64u);
  EXPECT_EQ(longer.options.region, SNAG_REGION_NTSC);
  EXPECT_EQ(longer.options.ipl_stub, 1u);
  EXPECT_EQ(longer.options.ppu_verify, 0u);
  for (const std::uint8_t b : longer.after) EXPECT_EQ(b, 0xA5u);
  longer.options.rom = rom.data();
  longer.options.rom_size = rom.size();
  snag_snes* built = nullptr;
  EXPECT_EQ(snag_snes_create(&longer.options, &built), SNAG_OK);
  EXPECT_NE(built, nullptr);
  snag_snes_destroy(built);
}

// ---- one machine, two surfaces --------------------------------------------------------------

TEST(SnagConsole, AMachineDrivenThroughCIsTheMachineDrivenThroughCpp) {
  const std::vector<std::uint8_t> rom = litCartridge();
  constexpr int kFrames = 120;
  const std::uint8_t offOn[] = {0u, 1u};
  for (const std::uint8_t apuThread : offOn) {
    for (const std::uint8_t ppuThread : offOn) {
      SCOPED_TRACE("apu_thread " + std::to_string(apuThread) + ", ppu_thread " +
                   std::to_string(ppuThread));
      snag_snes_options options = litOptions(rom);
      options.apu_thread = apuThread;
      options.ppu_thread = ppuThread;
      Twin twin(options);
      twin.watch();
      for (int n = 0; n < kFrames; ++n) {
        const snag_joypad one = padHolding({static_cast<snag_button>(n % 12)});
        const snag_joypad two = padHolding({});
        twin.pads(&one, n % 2 == 1 ? nullptr : &two);
        twin.frame();
        twin.same(n);
      }
      EXPECT_EQ(twin.cReports.frames.size(), std::size_t{kFrames});
      for (const Frame& frame : twin.cReports.frames) {
        EXPECT_EQ(frame.width, 256u);
        EXPECT_EQ(frame.height, 224u);
      }
      // The handler stores in every frame's NMI, which follows that frame's report, so every
      // report but the first carries the store before it.
      EXPECT_EQ(twin.cReports.saves.size(), std::size_t{kFrames - 1});
      for (const std::vector<std::uint8_t>& save : twin.cReports.saves) {
        EXPECT_EQ(save.size(), kLitSaveBytes);
      }
    }
  }

  // The headed cartridge, its map and its save read from its own header on both sides.
  const std::vector<std::uint8_t> headed = headedCartridge();
  snag_snes_options options = defaultOptions();
  options.rom = headed.data();
  options.rom_size = headed.size();
  Twin twin(options);
  for (int n = 0; n < 10; ++n) {
    twin.frame();
    twin.same(n);
  }
  EXPECT_EQ(snag_snes_state_size(twin.c), kStateBytesNoSave + kHeadedSaveBytes);
  EXPECT_EQ(cartridgeBoard(headed).map, CartridgeMap::HiRom);
}

TEST(SnagConsole, RunAndStepAnswerWhatTheMachineAnswers) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::vector<std::uint8_t> atStart = bytesOf(twin.c);
  EXPECT_EQ(snag_snes_run(twin.c, 0u), 0u);
  EXPECT_EQ(bytesOf(twin.c), atStart);
  EXPECT_EQ(snag_snes_run(twin.c, kNtscFrame), kNtscFrame);
  EXPECT_EQ(twin.cpp->run(kNtscFrame), kNtscFrame);
  EXPECT_EQ(snag_snes_run(twin.c, 1000u), 1000u);
  EXPECT_EQ(twin.cpp->run(1000u), 1000u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
  for (int i = 0; i < 40; ++i) {
    SCOPED_TRACE("step " + std::to_string(i));
    const std::uint32_t fromC = snag_snes_step(twin.c);
    EXPECT_GT(fromC, 0u);
    EXPECT_EQ(fromC, twin.cpp->step());
    EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
    std::uint16_t hpos = 0xFFFFu;
    std::uint16_t vpos = 0xFFFFu;
    std::uint8_t field = 0xFFu;
    ASSERT_EQ(snag_snes_beam(twin.c, &hpos, &vpos, &field), SNAG_OK);
    EXPECT_EQ(hpos, twin.cpp->state().hpos);
    EXPECT_EQ(vpos, twin.cpp->state().vpos);
    EXPECT_EQ(field, twin.cpp->state().field);
  }
  // Any of the three may be left out.
  std::uint16_t vpos = 0xFFFFu;
  EXPECT_EQ(snag_snes_beam(twin.c, nullptr, &vpos, nullptr), SNAG_OK);
  EXPECT_EQ(vpos, twin.cpp->state().vpos);
  EXPECT_EQ(snag_snes_beam(twin.c, nullptr, nullptr, nullptr), SNAG_OK);
}

// ---- the state as bytes --------------------------------------------------------------------

TEST(SnagConsole, TheStateBytesRoundTripAndTheWrongOnesAreRefused) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::size_t size = snag_snes_state_size(twin.c);
  EXPECT_EQ(size, twin.cpp->state().byteSize());
  EXPECT_EQ(size, kStateBytesNoSave + kLitSaveBytes);

  std::vector<std::uint8_t> exact(size);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, exact.data(), exact.size()), size);
  EXPECT_EQ(exact, twin.cpp->state().asBytes());

  std::vector<std::uint8_t> shortBuffer(size - 1u, 0xA5u);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, shortBuffer.data(), shortBuffer.size()), 0u);
  for (const std::uint8_t b : shortBuffer) {
    if (b != 0xA5u) {
      ADD_FAILURE() << "a short buffer was written";
      break;
    }
  }

  std::vector<std::uint8_t> atTen;
  std::vector<std::uint8_t> atThirty;
  for (int n = 1; n <= 30; ++n) {
    twin.frame();
    if (n == 10) atTen = bytesOf(twin.c);
  }
  atThirty = bytesOf(twin.c);
  EXPECT_NE(atTen, atThirty);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, atTen.data(), atTen.size()), SNAG_OK);
  EXPECT_EQ(bytesOf(twin.c), atTen);
  for (int n = 11; n <= 30; ++n) EXPECT_EQ(snag_snes_run(twin.c, kNtscFrame), kNtscFrame);
  EXPECT_EQ(bytesOf(twin.c), atThirty);

  // Another layout version is not bytes this library writes.
  std::vector<std::uint8_t> otherVersion = atTen;
  otherVersion[0] = static_cast<std::uint8_t>(otherVersion[0] + 1u);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, otherVersion.data(), otherVersion.size()),
            SNAG_REFUSED_BYTES);
  EXPECT_EQ(bytesOf(twin.c), atThirty);

  // A state of a machine whose save is another size.
  const std::vector<std::uint8_t> rom2 = litCartridge();
  snag_snes_options larger = litOptions(rom2);
  larger.save_ram_bytes = 8192u;
  snag_snes* other = nullptr;
  ASSERT_EQ(snag_snes_create(&larger, &other), SNAG_OK);
  const std::vector<std::uint8_t> otherBytes = bytesOf(other);
  snag_snes_destroy(other);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, otherBytes.data(), otherBytes.size()),
            SNAG_SAVE_SIZE_DIFFERS);
  EXPECT_EQ(bytesOf(twin.c), atThirty);
}

// ---- the controllers -----------------------------------------------------------------------

TEST(SnagConsole, AControllerIsPresentedAndPulled) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  const std::array<std::uint8_t, kButtonCount> zeros{};
  for (const snag_port port : {SNAG_PORT_ONE, SNAG_PORT_TWO}) {
    snag_joypad out;
    std::memset(&out, 0xA5, sizeof out);
    std::uint8_t present = 0xA5u;
    ASSERT_EQ(snag_snes_joypad(twin.c, port, &out, &present), SNAG_OK);
    EXPECT_EQ(present, 0u);
    EXPECT_EQ(bytesOf(out), zeros);
  }

  const snag_joypad held = padHolding({SNAG_BUTTON_B, SNAG_BUTTON_START, SNAG_BUTTON_A});
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_TWO, &held), SNAG_OK);
  snag_joypad out{};
  std::uint8_t present = 0u;
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_TWO, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(bytesOf(out), bytesOf(held));
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_ONE, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 0u);

  // A NULL pad pulls it.
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_TWO, nullptr), SNAG_OK);
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_TWO, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(bytesOf(out), zeros);

  // A port past the second, and a button byte other than 0 or 1, are refused and change nothing.
  EXPECT_EQ(snag_snes_set_joypad(twin.c, outOfRange<snag_port>(2), &held), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(snag_snes_joypad(twin.c, outOfRange<snag_port>(2), &out, &present), SNAG_BAD_ARGUMENT);
  ASSERT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_ONE, &held), SNAG_OK);
  snag_joypad two = held;
  two.x = 2u;
  EXPECT_EQ(snag_snes_set_joypad(twin.c, SNAG_PORT_ONE, &two), SNAG_BAD_ARGUMENT);
  ASSERT_EQ(snag_snes_joypad(twin.c, SNAG_PORT_ONE, &out, &present), SNAG_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(bytesOf(out), bytesOf(held));

  // The program reads what the C++ machine's program reads with the same pad.
  twin.pads(&held, nullptr);
  for (int n = 0; n < 3; ++n) twin.frame();
  const std::vector<std::uint8_t> bytes = bytesOf(twin.c);
  const std::optional<std::uint8_t> read = twin.cpp->peek(0x7E0010u);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(bytes[kWramInBytes + 0x0010u], *read);
  EXPECT_EQ(bytes, twin.cpp->state().asBytes());
}

TEST(SnagConsole, TheButtonVocabularyIsTheCores) {
  for (std::size_t i = 0; i < kButtonCount; ++i) {
    const char* name = snag_button_name(static_cast<snag_button>(i));
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(std::string(name), std::string(buttonName(buttons()[i])));
  }
  EXPECT_EQ(snag_button_name(outOfRange<snag_button>(12)), nullptr);
  EXPECT_EQ(snag_button_name(outOfRange<snag_button>(-1)), nullptr);

  for (const char* spelling : {"Select", "SELECT", "select"}) {
    snag_button button = SNAG_BUTTON_B;
    EXPECT_EQ(snag_button_from_name(spelling, &button), 1) << spelling;
    EXPECT_EQ(button, SNAG_BUTTON_SELECT) << spelling;
  }
  snag_button untouched = SNAG_BUTTON_X;
  EXPECT_EQ(snag_button_from_name("turbo", &untouched), 0);
  EXPECT_EQ(snag_button_from_name("", &untouched), 0);
  EXPECT_EQ(snag_button_from_name(nullptr, &untouched), 0);
  EXPECT_EQ(snag_button_from_name("r", nullptr), 0);
  EXPECT_EQ(untouched, SNAG_BUTTON_X);

  const snag_joypad pad = padHolding({SNAG_BUTTON_B, SNAG_BUTTON_UP, SNAG_BUTTON_R});
  EXPECT_EQ(snag_joypad_bits(&pad), cppPad(pad).bits());
  EXPECT_EQ(snag_joypad_bits(&pad), 0x8810u);
  EXPECT_EQ(snag_joypad_bits(nullptr), 0u);
}

// ---- the clock -----------------------------------------------------------------------------

TEST(SnagConsole, TheClockIsTheConsoles) {
  for (const auto& [region, cppRegion] :
       {std::pair{SNAG_REGION_NTSC, Region::Ntsc}, std::pair{SNAG_REGION_PAL, Region::Pal}}) {
    snag_console_clock clock{};
    ASSERT_EQ(snag_console_clock_of(region, &clock), SNAG_OK);
    const ConsoleClock expected = consoleClock(cppRegion);
    EXPECT_EQ(clock.master_cycles_per_frame, expected.masterCyclesPerFrame);
    EXPECT_EQ(clock.hertz_numerator, expected.hertzNumerator);
    EXPECT_EQ(clock.hertz_denominator, expected.hertzDenominator);
    EXPECT_EQ(snag_frame_whole_nanos(region), FrameDeadline(cppRegion).wholeNanos());
  }
  snag_console_clock ntsc{};
  ASSERT_EQ(snag_console_clock_of(SNAG_REGION_NTSC, &ntsc), SNAG_OK);
  EXPECT_EQ(ntsc.master_cycles_per_frame, 357366u);
  EXPECT_EQ(ntsc.hertz_numerator, 236250000u);
  EXPECT_EQ(ntsc.hertz_denominator, 11u);
  snag_console_clock pal{};
  ASSERT_EQ(snag_console_clock_of(SNAG_REGION_PAL, &pal), SNAG_OK);
  EXPECT_EQ(pal.master_cycles_per_frame, 425568u);
  EXPECT_EQ(pal.hertz_numerator, 21281370u);
  EXPECT_EQ(pal.hertz_denominator, 1u);

  snag_console_clock untouched{1u, 2u, 3u};
  EXPECT_EQ(snag_console_clock_of(outOfRange<snag_region>(2), &untouched), SNAG_BAD_ARGUMENT);
  EXPECT_EQ(untouched.master_cycles_per_frame, 1u);
  EXPECT_EQ(snag_console_clock_of(SNAG_REGION_NTSC, nullptr), SNAG_NULL_ARGUMENT);

  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_NTSC, 1u), 16639263u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_NTSC, 4693u), 78088063568u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_PAL, 1u), 19997208u);
  EXPECT_EQ(snag_frame_owed_at(SNAG_REGION_PAL, 4693u), 93846901021u);
  EXPECT_EQ(snag_frame_owed_at(outOfRange<snag_region>(2), 1u), 0u);
  EXPECT_EQ(snag_frame_whole_nanos(outOfRange<snag_region>(2)), 0u);
}

// ---- the callbacks -------------------------------------------------------------------------

TEST(SnagConsole, TheFrameCallbackArrivesWithThePicture) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.watch();
  twin.frame();
  ASSERT_EQ(twin.cReports.frames.size(), 1u);
  ASSERT_EQ(twin.cReports.frameUsers.size(), 1u);
  EXPECT_EQ(twin.cReports.frameUsers[0], static_cast<void*>(&twin.cReports));
  const Frame& first = twin.cReports.frames[0];
  EXPECT_EQ(first.width, 256u);
  EXPECT_EQ(first.height, 224u);
  EXPECT_EQ(first.field, 1u);
  ASSERT_EQ(twin.cppReports.frames.size(), 1u);
  EXPECT_EQ(first, twin.cppReports.frames[0]);
  ASSERT_FALSE(first.pixels.empty());
  bool varied = false;
  for (std::size_t i = 4; i < first.pixels.size(); i += 4) {
    if (std::memcmp(&first.pixels[i], &first.pixels[0], 4u) != 0) {
      varied = true;
      break;
    }
  }
  EXPECT_TRUE(varied);

  // Cleared, it is called no more, and the machine is the one whose observer is cleared too.
  ASSERT_EQ(snag_snes_set_frame_callback(twin.c, nullptr, nullptr), SNAG_OK);
  twin.cpp->setFrameObserver(nullptr);
  twin.frame();
  EXPECT_EQ(twin.cReports.frames.size(), 1u);
  EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());

  // A machine with no callback and one with run to the same state.
  snag_snes* watched = nullptr;
  snag_snes* unwatched = nullptr;
  const snag_snes_options options = litOptions(rom);
  ASSERT_EQ(snag_snes_create(&options, &watched), SNAG_OK);
  ASSERT_EQ(snag_snes_create(&options, &unwatched), SNAG_OK);
  CReports reports;
  ASSERT_EQ(snag_snes_set_frame_callback(watched, keepFrame, &reports), SNAG_OK);
  for (int n = 0; n < 10; ++n) {
    EXPECT_EQ(snag_snes_run(watched, kNtscFrame), kNtscFrame);
    EXPECT_EQ(snag_snes_run(unwatched, kNtscFrame), kNtscFrame);
  }
  EXPECT_EQ(reports.frames.size(), 10u);
  EXPECT_EQ(bytesOf(watched), bytesOf(unwatched));
  snag_snes_destroy(watched);
  snag_snes_destroy(unwatched);
}

TEST(SnagConsole, TheSaveCallbackArrivesOncePerChangedFrame) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  twin.watch();
  // R held, so the handler's running sum moves by the controller's low byte each frame.
  const snag_joypad r = padHolding({SNAG_BUTTON_R});
  twin.pads(&r, nullptr);
  for (int n = 0; n < 10; ++n) twin.frame();
  EXPECT_EQ(twin.cReports.saves.size(), 9u);
  for (const std::vector<std::uint8_t>& save : twin.cReports.saves) EXPECT_EQ(save.size(), kLitSaveBytes);
  EXPECT_EQ(twin.cReports.saves, twin.cppReports.saves);
  ASSERT_FALSE(twin.cReports.saves.empty());
  EXPECT_NE(twin.cReports.saves.front()[0], twin.cReports.saves.back()[0]);

  // The headed cartridge never stores to its save, so a report there is the restore's: the
  // restore replaces the window, the callback is not called inside it, and the frame after it
  // reports the restored window once.
  const std::vector<std::uint8_t> headed = headedCartridge();
  snag_snes_options headedOptions = defaultOptions();
  headedOptions.rom = headed.data();
  headedOptions.rom_size = headed.size();
  Twin quiet(headedOptions);
  quiet.watch();
  for (int n = 0; n < 3; ++n) quiet.frame();
  EXPECT_TRUE(quiet.cReports.saves.empty());
  std::vector<std::uint8_t> bytes = bytesOf(quiet.c);
  bytes[bytes.size() - kHeadedSaveBytes] = 0x5Au;
  bytes.back() = 0xA5u;
  ASSERT_EQ(snag_snes_restore_bytes(quiet.c, bytes.data(), bytes.size()), SNAG_OK);
  ASSERT_TRUE(quiet.cpp->restore(*SnesState::fromBytes(bytes)));
  EXPECT_TRUE(quiet.cReports.saves.empty());
  quiet.frame();
  quiet.frame();
  ASSERT_EQ(quiet.cReports.saves.size(), 1u);
  EXPECT_EQ(quiet.cReports.saves[0],
            std::vector<std::uint8_t>(bytes.end() - kHeadedSaveBytes, bytes.end()));
  quiet.same(4);

  // The lit cartridge has no header, so with the header's size it has no save, and the callback
  // is never called.
  snag_snes_options options = litOptions(rom);
  options.save_ram_set = 0u;
  snag_snes* noSave = nullptr;
  ASSERT_EQ(snag_snes_create(&options, &noSave), SNAG_OK);
  CReports reports;
  ASSERT_EQ(snag_snes_set_save_callback(noSave, keepSave, &reports), SNAG_OK);
  for (int n = 0; n < 10; ++n) EXPECT_EQ(snag_snes_run(noSave, kNtscFrame), kNtscFrame);
  EXPECT_TRUE(reports.saves.empty());
  EXPECT_EQ(snag_snes_state_size(noSave), kStateBytesNoSave);
  snag_snes_destroy(noSave);
}

// ---- reset, the region, the copier header --------------------------------------------------

TEST(SnagConsole, ResetIsTheResetLine) {
  const std::vector<std::uint8_t> rom = litCartridge();
  Twin twin(litOptions(rom));
  for (int n = 0; n < 20; ++n) twin.frame();
  const std::vector<std::uint8_t> beforeReset = bytesOf(twin.c);
  ASSERT_EQ(snag_snes_reset(twin.c), SNAG_OK);
  twin.cpp->reset();
  EXPECT_NE(bytesOf(twin.c), beforeReset);
  twin.same(20);
  for (int n = 21; n < 26; ++n) {
    twin.frame();
    twin.same(n);
  }
  EXPECT_EQ(snag_snes_reset(nullptr), SNAG_NULL_ARGUMENT);
}

TEST(SnagConsole, TheRegionIsTheOneBuilt) {
  const std::vector<std::uint8_t> rom = litCartridge();
  snag_snes_options ntscOptions = litOptions(rom);
  Twin ntsc(ntscOptions);
  snag_region region = SNAG_REGION_PAL;
  ASSERT_EQ(snag_snes_region(ntsc.c, &region), SNAG_OK);
  EXPECT_EQ(region, SNAG_REGION_NTSC);

  snag_snes_options palOptions = litOptions(rom);
  palOptions.region = SNAG_REGION_PAL;
  Twin pal(palOptions);
  ASSERT_EQ(snag_snes_region(pal.c, &region), SNAG_OK);
  EXPECT_EQ(region, SNAG_REGION_PAL);
  EXPECT_EQ(pal.cpp->region(), Region::Pal);
  pal.watch();
  pal.frame(kPalFrame);
  EXPECT_EQ(pal.cReports.frames.size(), 1u);
  pal.same(0);
}

TEST(SnagConsole, ACopierHeaderIsMeasured) {
  const std::vector<std::uint8_t> rom = litCartridge();
  EXPECT_EQ(snag_copier_header_bytes(rom.data(), rom.size()), 0u);

  std::vector<std::uint8_t> unnamed(kCopierHeaderBytes, 0x00u);
  unnamed.insert(unnamed.end(), rom.begin(), rom.end());
  ASSERT_EQ(unnamed.size(), 33280u);
  EXPECT_EQ(snag_copier_header_bytes(unnamed.data(), unnamed.size()), 512u);

  std::vector<std::uint8_t> wildCard(1024u, 0x00u);
  wildCard[8] = 0xAAu;  // the Super Wild Card's file ID at bytes 8-9
  wildCard[9] = 0xBBu;
  EXPECT_EQ(snag_copier_header_bytes(wildCard.data(), wildCard.size()), 512u);
  wildCard[9] = 0x00u;
  EXPECT_EQ(snag_copier_header_bytes(wildCard.data(), wildCard.size()), 0u);

  const std::vector<std::uint8_t> tiny(100u, 0x00u);
  EXPECT_EQ(snag_copier_header_bytes(tiny.data(), tiny.size()), 0u);
  EXPECT_EQ(snag_copier_header_bytes(nullptr, 0u), 0u);
}

// ---- refusals and the versions -------------------------------------------------------------

TEST(SnagConsole, NullsAndShortStructsAreRefused) {
  const std::vector<std::uint8_t> rom = litCartridge();
  snag_snes_options options = litOptions(rom);
  snag_snes* out = nullptr;
  EXPECT_EQ(snag_snes_create(nullptr, &out), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_create(&options, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_options_default(nullptr), SNAG_NULL_ARGUMENT);

  for (const auto& [label, change] :
       std::initializer_list<std::pair<const char*, void (*)(snag_snes_options&)>>{
           {"region 7", [](snag_snes_options& o) { o.region = outOfRange<snag_region>(7); }},
           {"map 4", [](snag_snes_options& o) { o.map = outOfRange<snag_map>(4); }},
           {"a NULL rom with a size", [](snag_snes_options& o) { o.rom = nullptr; o.rom_size = 1u; }},
           {"ipl_stub 2", [](snag_snes_options& o) { o.ipl_stub = 2u; }},
           {"save_ram_set 2", [](snag_snes_options& o) { o.save_ram_set = 2u; }},
           {"apu_thread 2", [](snag_snes_options& o) { o.apu_thread = 2u; }},
           {"ppu_thread 2", [](snag_snes_options& o) { o.ppu_thread = 2u; }},
           {"ppu_verify 2", [](snag_snes_options& o) { o.ppu_verify = 2u; }},
       }) {
    snag_snes_options bad = options;
    change(bad);
    out = nullptr;
    EXPECT_EQ(snag_snes_create(&bad, &out), SNAG_BAD_ARGUMENT) << label;
    EXPECT_EQ(out, nullptr) << label;
  }

  snag_region region = SNAG_REGION_NTSC;
  snag_joypad pad{};
  std::uint8_t present = 0u;
  std::uint16_t hpos = 0u;
  const std::uint8_t byte = 0u;
  EXPECT_EQ(snag_snes_region(nullptr, &region), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_reset(nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_beam(nullptr, &hpos, nullptr, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_joypad(nullptr, SNAG_PORT_ONE, &pad), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_joypad(nullptr, SNAG_PORT_ONE, &pad, &present), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_restore_bytes(nullptr, &byte, 1u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_frame_callback(nullptr, keepFrame, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_set_save_callback(nullptr, keepSave, nullptr), SNAG_NULL_ARGUMENT);

  std::array<std::int16_t, 8> audio{};
  std::array<std::uint8_t, 8> bytes{};
  EXPECT_EQ(snag_snes_run(nullptr, kNtscFrame), 0u);
  EXPECT_EQ(snag_snes_step(nullptr), 0u);
  EXPECT_EQ(snag_snes_take_audio(nullptr, audio.data(), 4u), 0u);
  EXPECT_EQ(snag_snes_state_size(nullptr), 0u);
  EXPECT_EQ(snag_snes_state_bytes(nullptr, bytes.data(), bytes.size()), 0u);
  snag_snes_destroy(nullptr);

  // A live handle with a NULL buffer.
  Twin twin(options);
  EXPECT_EQ(snag_snes_region(twin.c, nullptr), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_restore_bytes(twin.c, nullptr, 0u), SNAG_NULL_ARGUMENT);
  EXPECT_EQ(snag_snes_take_audio(twin.c, nullptr, 4u), 0u);
  EXPECT_EQ(snag_snes_state_bytes(twin.c, nullptr, 1u << 20), 0u);

  std::vector<std::string> texts;
  for (int status = 0; status <= 6; ++status) {
    const char* text = snag_status_text(static_cast<snag_status>(status));
    ASSERT_NE(text, nullptr);
    EXPECT_FALSE(std::string(text).empty()) << status;
    EXPECT_NE(std::string(text), "unknown status") << status;
    for (const std::string& earlier : texts) EXPECT_NE(earlier, text) << status;
    texts.emplace_back(text);
  }
  EXPECT_EQ(std::string(snag_status_text(outOfRange<snag_status>(99))), "unknown status");
}

TEST(SnagConsole, TheVersionsAreTheLibrarys) {
  ASSERT_NE(snag_version(), nullptr);
  EXPECT_EQ(std::string(snag_version()), std::string(version()));
  EXPECT_EQ(snag_api_version(), SNAG_API_VERSION);
  EXPECT_EQ(snag_api_version(), 1u);
}

TEST(SnagConsole, AnEmptyImageAndABootRomAreTaken) {
  // No image at all.
  snag_snes_options empty = defaultOptions();
  {
    Twin twin(empty);
    EXPECT_EQ(bytesOf(twin.c), twin.cpp->state().asBytes());
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
  }

  const std::vector<std::uint8_t> rom = litCartridge();

  // The boot sequence skipped.
  snag_snes_options noStub = litOptions(rom);
  noStub.ipl_stub = 0u;
  std::vector<std::uint8_t> withoutStub;
  {
    Twin twin(noStub);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withoutStub = bytesOf(twin.c);
  }

  // A boot ROM of the caller's in place of the stub.
  const std::array<std::uint8_t, kIplWindowBytes> bootRom = [] {
    std::array<std::uint8_t, kIplWindowBytes> image{};
    image.fill(0xFFu);
    return image;
  }();
  snag_snes_options booted = litOptions(rom);
  booted.boot_rom = bootRom.data();
  std::vector<std::uint8_t> withBootRom;
  {
    Twin twin(booted);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withBootRom = bytesOf(twin.c);
  }

  snag_snes_options stub = litOptions(rom);
  std::vector<std::uint8_t> withStub;
  {
    Twin twin(stub);
    for (int n = 0; n < 2; ++n) twin.frame();
    twin.same(1);
    withStub = bytesOf(twin.c);
  }
  EXPECT_NE(withBootRom, withStub);
  EXPECT_NE(withoutStub, withStub);
}

}  // namespace
}  // namespace snaggletooth
