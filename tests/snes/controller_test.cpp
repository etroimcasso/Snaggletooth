// The controller ports: a pad presented to the machine and read by a program the
// two ways the console offers — the auto-read into $4218-$421F once a frame, and
// the serial ports at $4016/$4017 strobed and clocked by hand. The bit order, the
// identity bits and the padding are the documented ones; where the auto-read
// begins on vertical blank's first line, its 256-cycle grid from one frame to the
// next, the registers shifting as each bit arrives, the strobe held high and the
// auto-read's use of the same clock lines are pinned as the documentation states
// them (fullsnes "AUTO JOYPAD READ", anomie's timing notes and register notes for
// $4016 and $4218). Programs run from the cartridge and store what they read into
// work RAM; the auto-read is observed on the machine state after a run of exact
// length.

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth {
namespace {

constexpr std::uint32_t kLine = 1364u;
constexpr std::uint32_t kVblankLine = 225u;

// The frame's first vertical-blank line begins here, and the machine's first
// auto-read 298 master cycles into it: H = 74.5. A run stops at the first cycle at
// or past its budget, and consecutive cycles are never more than six apart, so a
// point is reached by running to it and not yet reached by running to six short.
constexpr std::uint64_t kFirstVblankLine = kVblankLine * kLine;    // 306,900
constexpr std::uint64_t kFirstStart = kFirstVblankLine + 298u;    // 307,198
constexpr std::uint64_t kSecondVblankLine = kFirstVblankLine + 262u * kLine - 4u;  // the first frame's line 240 is short: 664,264

// A machine whose CPU is halted with the counters at the frame origin, so run()
// advances it in idle cycles the line's pause steps aside, with the auto-read
// enabled or not.
Snes stoppedMachine(bool autoRead) {
  std::vector<std::uint8_t> rom(0x8000u, 0x00u);
  rom[0] = 0xDBu;         // STP
  rom[0x7FFCu] = 0x00u;   // reset -> $8000
  rom[0x7FFDu] = 0x80u;
  Snes m(SnesConfig{.rom = rom});
  m.step();
  SnesState s = m.state();
  s.master = 0; s.consumed = 0; s.apuPhase = 0;
  s.hpos = 0; s.vpos = 0; s.field = 0;
  s.nmitimen = autoRead ? 0x01u : 0x00u;
  m.restore(s);
  return m;
}

// A machine whose cartridge runs `program` from $8000, in emulation mode with an
// eight-bit accumulator, as the console powers on.
Snes machineWith(const std::vector<std::uint8_t>& program) {
  std::vector<std::uint8_t> rom = program;
  rom.resize(0x8000u, 0x00u);
  rom[0x7FFCu] = 0x00u;   // reset -> $8000
  rom[0x7FFDu] = 0x80u;
  return Snes(SnesConfig{.rom = rom});
}

void runToStop(Snes& m, int cap = 400'000) {
  for (int i = 0; i < cap && m.state().cpu.run == CpuRunState::Running; ++i) m.step();
  ASSERT_NE(m.state().cpu.run, CpuRunState::Running) << "the program did not reach its STP";
}

// A program that strobes the pads, then reads port 1's line `reads` times into
// $0010 onward, then stops.
std::vector<std::uint8_t> strobeAndRead(std::uint16_t port, int reads) {
  std::vector<std::uint8_t> p = {0xA9u, 0x01u,          // LDA #$01
                                 0x8Du, 0x16u, 0x40u,   // STA $4016   strobe high
                                 0x9Cu, 0x16u, 0x40u};  // STZ $4016   strobe low: latched
  for (int i = 0; i < reads; ++i) {
    p.push_back(0xADu);                                       // LDA $401x
    p.push_back(static_cast<std::uint8_t>(port & 0xFFu));
    p.push_back(static_cast<std::uint8_t>(port >> 8));
    p.push_back(0x8Du);                                       // STA $00xx
    p.push_back(static_cast<std::uint8_t>(0x10u + i));
    p.push_back(0x00u);
  }
  p.push_back(0xDBu);  // STP
  return p;
}

// ---- the value ------------------------------------------------------------------

TEST(SnesController, TheBitsFollowTheWireOrder) {
  EXPECT_EQ(Joypad{}.bits(), 0x0000u);
  EXPECT_EQ((Joypad{.b = true}).bits(), 0x8000u) << "B is the first bit on the wire";
  EXPECT_EQ((Joypad{.start = true}).bits(), 0x1000u);
  EXPECT_EQ((Joypad{.right = true}).bits(), 0x0100u);
  EXPECT_EQ((Joypad{.a = true}).bits(), 0x0080u);
  EXPECT_EQ((Joypad{.r = true}).bits(), 0x0010u) << "R is the twelfth";
  const Joypad all{.b = true, .y = true, .select = true, .start = true, .up = true, .down = true,
                   .left = true, .right = true, .a = true, .x = true, .l = true, .r = true};
  EXPECT_EQ(all.bits(), 0xFFF0u) << "the identity bits of a standard pad are zero";
}

TEST(SnesController, TheButtonSetIsTheWireOrder) {
  ASSERT_EQ(buttons().size(), kButtonCount);
  EXPECT_EQ(buttons().front(), Button::B) << "B is the first bit on the wire";
  EXPECT_EQ(buttons().back(), Button::R) << "R is the twelfth";
  // The set and the wire layout cannot drift apart: the Nth button of the set is
  // the Nth bit the pad shifts out, which the layout above pins independently.
  for (std::size_t i = 0; i < kButtonCount; ++i) {
    Joypad pad;
    pad.hold(buttons()[i], true);
    EXPECT_EQ(pad.bits(), static_cast<std::uint16_t>(0x8000u >> i)) << buttonName(buttons()[i]);
  }
}

TEST(SnesController, EveryButtonIsNamedAndReadBackInAnyCase) {
  for (const Button button : buttons()) {
    const std::string_view name = buttonName(button);
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(buttonFromName(name), button) << name;
    std::string shouted(name);
    for (char& c : shouted) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    EXPECT_EQ(buttonFromName(shouted), button) << shouted;
  }
  EXPECT_EQ(buttonName(Button::B), "b");
  EXPECT_EQ(buttonName(Button::Select), "select");
  EXPECT_EQ(buttonName(Button::R), "r");
  EXPECT_FALSE(buttonFromName("fire").has_value()) << "a word that names no button";
  EXPECT_FALSE(buttonFromName("").has_value());
  EXPECT_FALSE(buttonFromName("bb").has_value()) << "a longer word beginning with one";
}

TEST(SnesController, AButtonIsHeldAndReleasedByName) {
  for (const Button button : buttons()) {
    Joypad pad;
    EXPECT_FALSE(pad.holds(button)) << buttonName(button);
    pad.hold(button, true);
    for (const Button other : buttons()) {
      EXPECT_EQ(pad.holds(other), other == button)
          << buttonName(other) << " while " << buttonName(button) << " is held";
    }
    pad.hold(button, false);
    EXPECT_EQ(pad, Joypad{}) << "releasing it leaves nothing pressed";
  }
}

// ---- the auto-read ----------------------------------------------------------------

TEST(SnesController, AnEmptyPortReadsZeroThroughTheAutoRead) {
  Snes m = stoppedMachine(true);
  m.run(2u * 262u * kLine);
  EXPECT_NE(m.state().autoJoyStart, 0u) << "a read has run";
  for (std::size_t i = 0; i < 8; ++i) EXPECT_EQ(m.state().joy[i], 0u) << i;
  EXPECT_FALSE(m.joypad(JoypadPort::One).has_value());
  EXPECT_FALSE(m.joypad(JoypadPort::Two).has_value());
}

TEST(SnesController, TheFirstReadBeginsAtDot74AndAHalf) {
  // fullsnes: "it begins at H=74.5 on the first frame" — 298 master cycles into
  // vertical blank's first line, not at the line's start.
  Snes m = stoppedMachine(true);
  m.setJoypad(JoypadPort::One, Joypad{.b = true});
  m.run(kFirstVblankLine + 294u);
  EXPECT_EQ(m.state().autoJoyStart, 0u) << "not yet begun 294 cycles into the line";
  EXPECT_EQ(m.state().joyClocks[0][0], 0u) << "the pads are not strobed before it begins";
  m.run(6u);  // the step that passes cycle 298
  EXPECT_EQ(m.state().autoJoyStart, kFirstStart);
  EXPECT_EQ(m.state().autoJoyClocked, 0u) << "begun, nothing clocked";
}

TEST(SnesController, AReadEnabledOnVblanksFirstLineBeforeItsStartBeginsThatFrame) {
  // $4200's bit 0 set by a write resolving 196 master cycles into vertical blank's
  // first line, short of H = 74.5, begins the frame's read at H = 74.5.
  Snes m = machineWith({0xA9u, 0x01u,          // LDA #$01
                        0x8Du, 0x00u, 0x42u,   // STA $4200
                        0xDBu});               // STP
  SnesState s = m.state();
  s.master = kFirstVblankLine + 150u;
  s.consumed = s.master;
  s.hpos = 150u;
  s.vpos = kVblankLine;
  s.inVblank = true;
  s.vblankBeginLine = kVblankLine;
  m.restore(s);
  runToStop(m);
  EXPECT_EQ(m.state().autoJoyStart, 0u) << "not begun at the write";
  m.run(200u);
  EXPECT_EQ(m.state().autoJoyStart, kFirstStart);
}

TEST(SnesController, TheNextReadBeginsOnThe256CycleGridFromTheLast) {
  // fullsnes: "thereafter some multiple of 256 cycles after the start of the
  // previous read that falls within [H=32.5, H=95.5]". From 307,198 the grid's
  // first point at or past H = 32.5 (130 cycles) of the second frame's first
  // vertical-blank line, which begins at 664,264, is 664,574: H = 77.5.
  Snes m = stoppedMachine(true);
  m.run(kSecondVblankLine + 306u);  // the machine stops at 308 into the line
  EXPECT_EQ(m.state().autoJoyStart, kFirstStart) << "the second frame's read has not begun 308 cycles in";
  m.run(6u);  // passes 664,574
  EXPECT_EQ(m.state().autoJoyStart, kSecondVblankLine + 310u);
}

TEST(SnesController, TheRegistersShiftAsEachBitIsClocked) {
  // The strobe pulse takes 128 cycles and each bit 256 more, every port's register
  // shifting up one and taking the bit at the bottom. Start is the fourth bit on
  // the wire, so it enters at bit 0 after four clocks and reaches its resting
  // place, bit 12, as the sixteenth lands.
  // Each budget names its clock: a run stops at the first cycle at or past what it is
  // given, and consecutive cycles are never more than six apart, so a budget six short
  // of a clock stops before it and the next six reach it — whatever grid the line's
  // pause leaves the machine standing on.
  constexpr std::uint64_t kFourthBit = kFirstStart + 128u + 4u * 256u;
  constexpr std::uint64_t kEighthBit = kFirstStart + 128u + 8u * 256u;
  constexpr std::uint64_t kSixteenthBit = kFirstStart + 4224u;
  Snes m = stoppedMachine(true);
  m.setJoypad(JoypadPort::One, Joypad{.start = true});
  m.run(kFourthBit - 6u);  // the step before the fourth clock lands
  EXPECT_EQ(m.state().autoJoyClocked, 3u);
  EXPECT_EQ(m.state().joy[0], 0x00u) << "B, Y and Select are up";
  m.run(6u);
  EXPECT_EQ(m.state().autoJoyClocked, 4u);
  EXPECT_EQ(m.state().joy[0], 0x01u) << "Start has just entered at bit 0";
  EXPECT_EQ(m.state().joy[1], 0x00u);
  m.run(kEighthBit - kFourthBit);
  EXPECT_EQ(m.state().autoJoyClocked, 8u);
  EXPECT_EQ(m.state().joy[0], 0x10u) << "four clocks later it has moved to bit 4";
  m.run(kSixteenthBit - 6u - kEighthBit);
  EXPECT_EQ(m.state().autoJoyClocked, 15u);
  EXPECT_EQ(m.state().joy[1], 0x08u) << "one clock short, Start sits at bit 11";
  EXPECT_EQ(m.state().joy[0], 0x00u);
  m.run(6u);  // the sixteenth bit lands 4224 cycles after the start
  EXPECT_EQ(m.state().autoJoyClocked, 16u);
  EXPECT_EQ(m.state().joy[1], 0x10u) << "$4219: Start in bit 4";
  EXPECT_EQ(m.state().joy[0], 0x00u);
}

TEST(SnesController, ThePreviousFrameShiftsOutAboveThisOneShiftingIn) {
  // anomie: reading $4218-f while the busy bit is set "will return incorrect
  // values". Start was read on the first frame; on the second nothing is held,
  // and two clocks in the register shows Start's bit moved up to where Y rests.
  Snes m = stoppedMachine(true);
  m.setJoypad(JoypadPort::One, Joypad{.start = true});
  m.run(kSecondVblankLine);
  EXPECT_EQ(m.state().joy[1], 0x10u) << "the first frame's read landed Start";
  m.setJoypad(JoypadPort::One, Joypad{});
  const std::uint64_t secondStart = kSecondVblankLine + 310u;
  const std::uint64_t secondBit = secondStart + 128u + 2u * 256u;
  m.run(secondBit - kSecondVblankLine);
  EXPECT_EQ(m.state().autoJoyClocked, 2u);
  EXPECT_EQ(m.state().joy[1], 0x40u) << "Start's bit stands where Y rests, though nothing is pressed";
  m.run(secondStart + 4224u - secondBit);
  EXPECT_EQ(m.state().joy[1], 0x00u) << "and is gone once all sixteen are in";
  EXPECT_EQ(m.state().joy[0], 0x00u);
}

TEST(SnesController, TheAutoReadLaysAPadOutAsDocumented) {
  Snes m = stoppedMachine(true);
  m.setJoypad(JoypadPort::One, Joypad{.start = true, .a = true});
  m.setJoypad(JoypadPort::Two, Joypad{.b = true, .r = true});
  m.run(230u * kLine);  // past the first frame's window
  EXPECT_EQ(m.state().joy[0], 0x80u) << "$4218: A in bit 7";
  EXPECT_EQ(m.state().joy[1], 0x10u) << "$4219: Start in bit 4";
  EXPECT_EQ(m.state().joy[2], 0x10u) << "$421A: R in bit 4";
  EXPECT_EQ(m.state().joy[3], 0x80u) << "$421B: B in bit 7";
  for (std::size_t i = 4; i < 8; ++i) EXPECT_EQ(m.state().joy[i], 0u) << "nothing on the second lines";
}

TEST(SnesController, NoAutoReadRunsWhenItIsDisabled) {
  Snes m = stoppedMachine(false);
  m.setJoypad(JoypadPort::One, Joypad{.start = true});
  m.run(2u * 262u * kLine);
  EXPECT_EQ(m.state().autoJoyStart, 0u);
  for (std::size_t i = 0; i < 8; ++i) EXPECT_EQ(m.state().joy[i], 0u) << i;
}

TEST(SnesController, APadChangedBetweenFramesIsReadTheNextFrame) {
  Snes m = stoppedMachine(true);
  m.setJoypad(JoypadPort::One, Joypad{.start = true});
  m.run(230u * kLine);
  EXPECT_EQ(m.state().joy[1], 0x10u);
  m.setJoypad(JoypadPort::One, Joypad{.b = true});
  m.run(262u * kLine);  // the same point in the next frame
  EXPECT_EQ(m.state().joy[1], 0x80u);
  EXPECT_EQ(m.state().joy[0], 0x00u);
  m.setJoypad(JoypadPort::One, std::nullopt);
  m.run(262u * kLine);
  EXPECT_EQ(m.state().joy[1], 0x00u) << "the pad unplugged reads as no controller";
}

// ---- the serial ports -------------------------------------------------------------

TEST(SnesController, ASerialReadShiftsTheBitsInTheDocumentedOrder) {
  Snes m = machineWith(strobeAndRead(0x4016u, 16));
  m.setJoypad(JoypadPort::One, Joypad{.y = true, .right = true, .x = true});
  runToStop(m);
  // 1st B, 2nd Y, 3rd Select, 4th Start, 5th Up, 6th Down, 7th Left, 8th Right,
  // 9th A, 10th X, 11th L, 12th R, then four identity bits.
  const int expected[16] = {0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
  for (int i = 0; i < 16; ++i) {
    const std::uint8_t v = m.state().wram[0x10u + static_cast<std::size_t>(i)];
    EXPECT_EQ(v & 1u, expected[i]) << "bit " << (i + 1);
    EXPECT_EQ(v & 2u, 0u) << "nothing is on the port's second line";
  }
}

TEST(SnesController, PastSixteenBitsAPadReturnsItsPadding) {
  Snes m = machineWith(strobeAndRead(0x4016u, 18));
  m.setJoypad(JoypadPort::One, Joypad{});
  runToStop(m);
  for (int i = 0; i < 16; ++i) EXPECT_EQ(m.state().wram[0x10u + static_cast<std::size_t>(i)] & 1u, 0u) << i;
  EXPECT_EQ(m.state().wram[0x20u] & 1u, 1u) << "the seventeenth bit";
  EXPECT_EQ(m.state().wram[0x21u] & 1u, 1u) << "and every one after";
}

TEST(SnesController, AnEmptyPortReadsZeroOnEveryClock) {
  Snes m = machineWith(strobeAndRead(0x4016u, 18));
  runToStop(m);
  for (int i = 0; i < 18; ++i) {
    EXPECT_EQ(m.state().wram[0x10u + static_cast<std::size_t>(i)] & 3u, 0u) << i;
  }
}

TEST(SnesController, PortTwoReadsOnItsOwnRegister) {
  Snes m = machineWith(strobeAndRead(0x4017u, 2));
  m.setJoypad(JoypadPort::Two, Joypad{.b = true});
  runToStop(m);
  EXPECT_EQ(m.state().wram[0x10u] & 1u, 1u) << "B first";
  EXPECT_EQ(m.state().wram[0x11u] & 1u, 0u) << "then Y";
  EXPECT_EQ(m.state().wram[0x10u] & 0x1Cu, 0x1Cu) << "$4017 bits 4-2 are wired low and read as ones";
  EXPECT_EQ(m.state().wram[0x10u] & 0x02u, 0u);
}

TEST(SnesController, PortOneIsNotPortTwo) {
  Snes m = machineWith(strobeAndRead(0x4016u, 1));
  m.setJoypad(JoypadPort::Two, Joypad{.b = true});
  runToStop(m);
  EXPECT_EQ(m.state().wram[0x10u] & 1u, 0u) << "a pad in port 2 is not on port 1's line";
}

TEST(SnesController, TheStrobeHeldHighRepeatsTheFirstBit) {
  // Strobe high and never lowered, then four reads.
  const std::vector<std::uint8_t> program = {
      0xA9u, 0x01u, 0x8Du, 0x16u, 0x40u,  // LDA #$01 / STA $4016
      0xADu, 0x16u, 0x40u, 0x8Du, 0x10u, 0x00u,
      0xADu, 0x16u, 0x40u, 0x8Du, 0x11u, 0x00u,
      0xADu, 0x16u, 0x40u, 0x8Du, 0x12u, 0x00u,
      0xADu, 0x16u, 0x40u, 0x8Du, 0x13u, 0x00u,
      0xDBu};
  {
    Snes m = machineWith(program);
    m.setJoypad(JoypadPort::One, Joypad{.b = true});
    runToStop(m);
    for (std::size_t i = 0x10; i < 0x14; ++i) EXPECT_EQ(m.state().wram[i] & 1u, 1u) << "B, every time";
  }
  {
    Snes m = machineWith(program);
    m.setJoypad(JoypadPort::One, Joypad{.y = true});
    runToStop(m);
    for (std::size_t i = 0x10; i < 0x14; ++i) EXPECT_EQ(m.state().wram[i] & 1u, 0u) << "never Y";
  }
}

// ---- the two paths share the lines --------------------------------------------------

// Enables the auto-read, waits for a read to begin and then to finish, then
// reads the serial port without strobing, then strobes and reads again.
const std::vector<std::uint8_t> kReadAfterAutoRead = {
    0xA9u, 0x01u, 0x8Du, 0x00u, 0x42u,  // $8000 LDA #$01 / STA $4200   auto-read on
    0xADu, 0x12u, 0x42u,                // $8005 LDA $4212
    0x29u, 0x01u,                       // $8008 AND #$01
    0xF0u, 0xF9u,                       // $800A BEQ $8005              until a read has begun
    0xADu, 0x12u, 0x42u,                // $800C LDA $4212
    0x29u, 0x01u,                       // $800F AND #$01
    0xD0u, 0xF9u,                       // $8011 BNE $800C              until it is done
    0xADu, 0x16u, 0x40u,                // $8013 LDA $4016              no strobe first
    0x8Du, 0x10u, 0x00u,                // $8016 STA $0010
    0xA9u, 0x01u, 0x8Du, 0x16u, 0x40u,  // $8019 LDA #$01 / STA $4016
    0x9Cu, 0x16u, 0x40u,                // $801E STZ $4016              strobe
    0xADu, 0x16u, 0x40u,                // $8021 LDA $4016
    0x8Du, 0x11u, 0x00u,                // $8024 STA $0011
    0xDBu};

TEST(SnesController, TheAutoReadClocksTheSameRegisterTheSerialPortReads) {
  // Y is down and B is not, so the padding (1) and a fresh first bit (B, 0) differ.
  Snes m = machineWith(kReadAfterAutoRead);
  m.setJoypad(JoypadPort::One, Joypad{.y = true});
  runToStop(m);
  EXPECT_EQ(m.state().joy[1], 0x40u) << "the auto-read saw Y";
  EXPECT_EQ(m.state().wram[0x10u] & 1u, 1u)
      << "after the auto-read's sixteen clocks the port is at its padding, not back at B";
  EXPECT_EQ(m.state().wram[0x11u] & 1u, 0u) << "a strobe starts it over at B, which is up";
}

// Enables the auto-read, waits for the busy bit, then — with `readInside` — reads
// the serial port once while the read is in progress, waits for the busy bit to
// clear, and stores $4218/$4219.
std::vector<std::uint8_t> readDuringAutoRead(bool readInside) {
  using Three = std::array<std::uint8_t, 3>;
  const Three at800C = readInside ? Three{0xADu, 0x16u, 0x40u}   // LDA $4016  one clock, inside the window
                                  : Three{0xEAu, 0xEAu, 0xEAu};  // NOP NOP NOP
  return {0xA9u, 0x01u, 0x8Du, 0x00u, 0x42u,  // $8000 LDA #$01 / STA $4200   auto-read on
          0xADu, 0x12u, 0x42u,                // $8005 LDA $4212
          0x29u, 0x01u,                       // $8008 AND #$01
          0xF0u, 0xF9u,                       // $800A BEQ $8005              until busy
          at800C[0], at800C[1], at800C[2],    // $800C
          0x8Du, 0x10u, 0x00u,                // $800F STA $0010
          0xADu, 0x12u, 0x42u,                // $8012 LDA $4212
          0x29u, 0x01u,                       // $8015 AND #$01
          0xD0u, 0xF9u,                       // $8017 BNE $8012          until done
          0xADu, 0x18u, 0x42u, 0x8Du, 0x11u, 0x00u,  // LDA $4218 / STA $0011
          0xADu, 0x19u, 0x42u, 0x8Du, 0x12u, 0x00u,  // LDA $4219 / STA $0012
          0xDBu};
}

TEST(SnesController, ASerialReadInsideTheWindowTakesAClockFromTheAutoRead) {
  // The serial port and the auto-read drive one clock line, so a program's read
  // inside the window advances the pad past a bit the auto-read then never sees:
  // every later bit lands one place higher and the padding, 1, enters last. The
  // program's read lands well inside the strobe pulse and the first clock, so the
  // bit it takes is B.
  const Joypad all{.b = true, .y = true, .select = true, .start = true, .up = true, .down = true,
                   .left = true, .right = true, .a = true, .x = true, .l = true, .r = true};
  {
    Snes m = machineWith(readDuringAutoRead(false));
    m.setJoypad(JoypadPort::One, all);
    runToStop(m);
    EXPECT_EQ(m.state().wram[0x11u], 0xF0u) << "$4218 with the window left alone";
    EXPECT_EQ(m.state().wram[0x12u], 0xFFu) << "$4219";
  }
  {
    Snes m = machineWith(readDuringAutoRead(true));
    m.setJoypad(JoypadPort::One, all);
    runToStop(m);
    EXPECT_EQ(m.state().wram[0x10u] & 1u, 1u) << "the program's own read took B";
    EXPECT_EQ(m.state().wram[0x11u], 0xE1u) << "$4218: R has moved up to bit 5 and the padding sits at bit 0";
    EXPECT_EQ(m.state().wram[0x12u], 0xFFu) << "$4219: Y through Right, then A";
  }
}

TEST(SnesController, TheStrobeHeldHighThroughTheAutoReadRepeatsB) {
  // Strobe high, then the auto-read enabled and waited for, its beginning and its
  // end; both result bytes read.
  const std::vector<std::uint8_t> program = {
      0xA9u, 0x01u, 0x8Du, 0x16u, 0x40u,  // LDA #$01 / STA $4016   strobe held high
      0x8Du, 0x00u, 0x42u,                // STA $4200              auto-read on
      0xADu, 0x12u, 0x42u,                // $8008 LDA $4212
      0x29u, 0x01u,                       // AND #$01
      0xF0u, 0xF9u,                       // BEQ $8008              until a read has begun
      0xADu, 0x12u, 0x42u,                // $800F LDA $4212
      0x29u, 0x01u,                       // AND #$01
      0xD0u, 0xF9u,                       // BNE $800F              until it is done
      0xADu, 0x18u, 0x42u, 0x8Du, 0x10u, 0x00u,  // LDA $4218 / STA $0010
      0xADu, 0x19u, 0x42u, 0x8Du, 0x11u, 0x00u,  // LDA $4219 / STA $0011
      0xDBu};
  {
    Snes m = machineWith(program);
    m.setJoypad(JoypadPort::One, Joypad{.b = true});
    runToStop(m);
    EXPECT_EQ(m.state().wram[0x10u], 0xFFu) << "every bit is B";
    EXPECT_EQ(m.state().wram[0x11u], 0xFFu);
  }
  {
    Snes m = machineWith(program);
    m.setJoypad(JoypadPort::One, Joypad{.y = true, .start = true});
    runToStop(m);
    EXPECT_EQ(m.state().wram[0x10u], 0x00u) << "and B is not pressed";
    EXPECT_EQ(m.state().wram[0x11u], 0x00u);
  }
}

// ---- state ----------------------------------------------------------------------

TEST(SnesController, ThePadIsPartOfTheSnapshot) {
  Snes m = stoppedMachine(true);
  const Joypad pad{.select = true, .l = true};
  m.setJoypad(JoypadPort::One, pad);
  const SnesState snapshot = m.state();

  Snes other = stoppedMachine(true);
  EXPECT_FALSE(other.joypad(JoypadPort::One).has_value());
  other.restore(snapshot);
  ASSERT_TRUE(other.joypad(JoypadPort::One).has_value());
  EXPECT_EQ(*other.joypad(JoypadPort::One), pad);
  EXPECT_FALSE(other.joypad(JoypadPort::Two).has_value());
  other.run(230u * kLine);
  EXPECT_EQ(other.state().joy[1], 0x20u) << "Select in bit 5";
  EXPECT_EQ(other.state().joy[0], 0x20u) << "L in bit 5";
}

// ---- the multitap -----------------------------------------------------------------
// Nintendo's Multiplayer 5 as fullsnes ("SNES Controllers Multiplayer 5", the read
// routine and the schematic) and anomie's register notes ("Multitap") describe it:
// the strobe reaches all four sockets; the port's I/O bit, $4201 bit 6 for port 1
// and bit 7 for port 2, puts sockets A and B on the port's two data lines while it
// is 1 and C and D while it is 0; the clock reaches only the pair on the lines; and
// while the strobe is high the second line reads 1.

// Four pads whose sixteen bits differ at every place, for the four sockets.
const Joypad kSocketA{.b = true, .start = true, .a = true};
const Joypad kSocketB{.y = true, .up = true, .x = true};
const Joypad kSocketC{.select = true, .down = true, .l = true};
const Joypad kSocketD{.b = true, .left = true, .r = true};

Multitap fourPads() {
  return Multitap{.pads = {kSocketA, kSocketB, kSocketC, kSocketD}};
}

// The bit a pad puts on its line at the `index`th clock since the latch: its
// sixteen bits from B, then the padding, 1; an empty socket gives 0.
std::uint8_t wireBit(const std::optional<Joypad>& pad, int index) {
  if (!pad) return 0u;
  if (index >= 16) return 1u;
  return static_cast<std::uint8_t>((pad->bits() >> (15 - index)) & 1u);
}

// A program built a piece at a time: each piece appends its instructions.
using Program = std::vector<std::uint8_t>;

void writeIo(Program& p, std::uint8_t value) {  // LDA #value / STA $4201
  p.insert(p.end(), {0xA9u, value, 0x8Du, 0x01u, 0x42u});
}
void strobeHigh(Program& p) { p.insert(p.end(), {0xA9u, 0x01u, 0x8Du, 0x16u, 0x40u}); }
void strobeLow(Program& p) { p.insert(p.end(), {0x9Cu, 0x16u, 0x40u}); }
// `reads` reads of the register at `port`, stored at $00`at` onward.
void readInto(Program& p, std::uint16_t port, int reads, std::uint8_t at) {
  for (int i = 0; i < reads; ++i) {
    p.insert(p.end(), {0xADu, static_cast<std::uint8_t>(port & 0xFFu), static_cast<std::uint8_t>(port >> 8),
                       0x8Du, static_cast<std::uint8_t>(at + i), 0x00u});
  }
}
Snes machineRunning(Program p) {
  p.push_back(0xDBu);  // STP
  return machineWith(p);
}

// The two lines of the read stored at $00`at`.
std::uint8_t lineOne(const Snes& m, std::size_t at) { return m.state().wram[at] & 1u; }
std::uint8_t lineTwo(const Snes& m, std::size_t at) { return (m.state().wram[at] >> 1) & 1u; }

// A machine stopped at the frame origin as stoppedMachine leaves it, its I/O port
// standing at `wrio`.
Snes stoppedMachineWithIo(std::uint8_t wrio) {
  Snes m = stoppedMachine(true);
  SnesState s = m.state();
  s.wrio = wrio;
  m.restore(s);
  return m;
}

std::uint16_t word(const Snes& m, std::size_t low) {
  return static_cast<std::uint16_t>(m.state().joy[low] | (m.state().joy[low + 1u] << 8));
}

TEST(SnesController, AMultitapsFourSocketsAreLatchedTogether) {
  // One strobe, then A and B read, then C and D selected and read with no strobe
  // between: C and D give the bits they latched at that strobe, though every
  // button of all four is pressed by then.
  Program p;
  strobeHigh(p);
  strobeLow(p);
  readInto(p, 0x4017u, 8, 0x10u);
  writeIo(p, 0x7Fu);
  readInto(p, 0x4017u, 8, 0x20u);
  Snes m = machineRunning(p);
  m.setMultitap(JoypadPort::Two, fourPads());
  for (int i = 0; i < 3; ++i) m.step();  // LDA, STA $4016, STZ $4016: latched
  const Joypad every{.b = true, .y = true, .select = true, .start = true, .up = true, .down = true,
                     .left = true, .right = true, .a = true, .x = true, .l = true, .r = true};
  m.setMultitap(JoypadPort::Two, Multitap{.pads = {every, every, every, every}});
  runToStop(m);
  for (int i = 0; i < 8; ++i) {
    const auto at = static_cast<std::size_t>(i);
    EXPECT_EQ(lineOne(m, 0x10u + at), wireBit(kSocketA, i)) << "A, bit " << i;
    EXPECT_EQ(lineTwo(m, 0x10u + at), wireBit(kSocketB, i)) << "B, bit " << i;
    EXPECT_EQ(lineOne(m, 0x20u + at), wireBit(kSocketC, i)) << "C, bit " << i;
    EXPECT_EQ(lineTwo(m, 0x20u + at), wireBit(kSocketD, i)) << "D, bit " << i;
  }
}

TEST(SnesController, TheSelectedPairIsReadOnTheTwoLines) {
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0x7Fu}}) {
    Program p;
    writeIo(p, io);
    strobeHigh(p);
    strobeLow(p);
    readInto(p, 0x4017u, 17, 0x10u);
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::Two, fourPads());
    runToStop(m);
    const Joypad& first = io == 0xFFu ? kSocketA : kSocketC;
    const Joypad& second = io == 0xFFu ? kSocketB : kSocketD;
    for (int i = 0; i < 17; ++i) {
      const auto at = 0x10u + static_cast<std::size_t>(i);
      EXPECT_EQ(lineOne(m, at), wireBit(first, i)) << std::hex << +io << " bit " << std::dec << i;
      EXPECT_EQ(lineTwo(m, at), wireBit(second, i)) << std::hex << +io << " bit " << std::dec << i;
      EXPECT_EQ(m.state().wram[at] & 0x1Cu, 0x1Cu) << "$4017 bits 4-2 read as ones";
    }
  }
  // Port 1 the same through $4016, its pair chosen by bit 6.
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0xBFu}}) {
    Program p;
    writeIo(p, io);
    strobeHigh(p);
    strobeLow(p);
    readInto(p, 0x4016u, 17, 0x10u);
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::One, fourPads());
    runToStop(m);
    const Joypad& first = io == 0xFFu ? kSocketA : kSocketC;
    const Joypad& second = io == 0xFFu ? kSocketB : kSocketD;
    for (int i = 0; i < 17; ++i) {
      const auto at = 0x10u + static_cast<std::size_t>(i);
      EXPECT_EQ(lineOne(m, at), wireBit(first, i)) << "port 1, " << std::hex << +io << " bit " << std::dec << i;
      EXPECT_EQ(lineTwo(m, at), wireBit(second, i)) << "port 1, " << std::hex << +io << " bit " << std::dec << i;
    }
  }
}

TEST(SnesController, TheClockReachesOnlyTheSelectedPair) {
  // Eight bits of A and B, then C and D selected for sixteen, then A and B again:
  // they go on from their ninth bit, the sixteen clocks having passed them by.
  Program p;
  strobeHigh(p);
  strobeLow(p);
  readInto(p, 0x4017u, 8, 0x10u);
  writeIo(p, 0x7Fu);
  readInto(p, 0x4017u, 16, 0x20u);
  writeIo(p, 0xFFu);
  readInto(p, 0x4017u, 8, 0x40u);
  Snes m = machineRunning(p);
  m.setMultitap(JoypadPort::Two, fourPads());
  runToStop(m);
  for (int i = 0; i < 16; ++i) {
    const auto at = 0x20u + static_cast<std::size_t>(i);
    EXPECT_EQ(lineOne(m, at), wireBit(kSocketC, i)) << "C, bit " << i;
    EXPECT_EQ(lineTwo(m, at), wireBit(kSocketD, i)) << "D, bit " << i;
  }
  for (int i = 0; i < 8; ++i) {
    const auto at = 0x40u + static_cast<std::size_t>(i);
    EXPECT_EQ(lineOne(m, at), wireBit(kSocketA, 8 + i)) << "A, bit " << (8 + i);
    EXPECT_EQ(lineTwo(m, at), wireBit(kSocketB, 8 + i)) << "B, bit " << (8 + i);
  }
}

TEST(SnesController, TheStrobeHeldHighReadsOneOnTheSecondLine) {
  // How a program finds the multitap: eight reads with the strobe high give 1 on
  // the second line every time, and eight after its fall give socket B's first
  // byte. A pad gives 0 on the second line either way.
  Program p;
  strobeHigh(p);
  readInto(p, 0x4017u, 8, 0x10u);
  strobeLow(p);
  readInto(p, 0x4017u, 8, 0x20u);
  {
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::Two, fourPads());
    runToStop(m);
    for (int i = 0; i < 8; ++i) {
      const auto at = static_cast<std::size_t>(i);
      EXPECT_EQ(lineTwo(m, 0x10u + at), 1u) << "strobe high, read " << i;
      EXPECT_EQ(lineTwo(m, 0x20u + at), wireBit(kSocketB, i)) << "B, bit " << i;
    }
  }
  {
    Snes m = machineRunning(p);
    m.setJoypad(JoypadPort::Two, kSocketB);
    runToStop(m);
    for (int i = 0; i < 8; ++i) {
      const auto at = static_cast<std::size_t>(i);
      EXPECT_EQ(lineTwo(m, 0x10u + at), 0u) << "a pad, strobe high, read " << i;
      EXPECT_EQ(lineTwo(m, 0x20u + at), 0u) << "a pad, read " << i;
    }
  }
}

TEST(SnesController, TheStrobeHeldHighReadsTheSelectedSocketsB) {
  // With the strobe high the first line is the selected socket's B button, as a
  // pad's is: A's is up and C's is down.
  const Multitap tap{.pads = {Joypad{.y = true}, kSocketB, Joypad{.b = true}, kSocketD}};
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0x7Fu}}) {
    Program p;
    writeIo(p, io);
    strobeHigh(p);
    readInto(p, 0x4017u, 4, 0x10u);
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::Two, tap);
    runToStop(m);
    for (std::size_t i = 0; i < 4; ++i) {
      EXPECT_EQ(lineOne(m, 0x10u + i), io == 0xFFu ? 0u : 1u) << std::hex << +io << " read " << i;
      EXPECT_EQ(lineTwo(m, 0x10u + i), 1u);
    }
  }
}

TEST(SnesController, TheAutoReadFillsJoy2AndJoy4FromAMultitapInPortTwo) {
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0x7Fu}}) {
    Snes m = stoppedMachineWithIo(io);
    m.setMultitap(JoypadPort::Two, fourPads());
    m.run(230u * kLine);  // past the first frame's read
    const Joypad& first = io == 0xFFu ? kSocketA : kSocketC;
    const Joypad& second = io == 0xFFu ? kSocketB : kSocketD;
    EXPECT_EQ(word(m, 2u), first.bits()) << "$421A/$421B, " << std::hex << +io;
    EXPECT_EQ(word(m, 6u), second.bits()) << "$421E/$421F, " << std::hex << +io;
    EXPECT_EQ(word(m, 0u), 0u) << "port 1 is empty";
    EXPECT_EQ(word(m, 4u), 0u);
  }
}

TEST(SnesController, TheAutoReadFillsJoy1AndJoy3FromAMultitapInPortOne) {
  // Port 1's pair is chosen by bit 6; bit 7 is port 2's and leaves it alone.
  struct Case { std::uint8_t io; const Joypad& first; const Joypad& second; };
  for (const Case c : {Case{0xFFu, kSocketA, kSocketB}, Case{0x7Fu, kSocketA, kSocketB},
                       Case{0xBFu, kSocketC, kSocketD}}) {
    Snes m = stoppedMachineWithIo(c.io);
    m.setMultitap(JoypadPort::One, fourPads());
    m.run(230u * kLine);
    EXPECT_EQ(word(m, 0u), c.first.bits()) << "$4218/$4219, " << std::hex << +c.io;
    EXPECT_EQ(word(m, 4u), c.second.bits()) << "$421C/$421D, " << std::hex << +c.io;
    EXPECT_EQ(word(m, 2u), 0u) << "port 2 is empty";
    EXPECT_EQ(word(m, 6u), 0u);
  }
}

TEST(SnesController, APlainPadLeavesTheSecondLineAndJoy3Joy4AtZero) {
  const Joypad every{.b = true, .y = true, .select = true, .start = true, .up = true, .down = true,
                     .left = true, .right = true, .a = true, .x = true, .l = true, .r = true};
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0x3Fu}}) {
    Snes m = stoppedMachineWithIo(io);
    m.setJoypad(JoypadPort::One, every);
    m.setJoypad(JoypadPort::Two, every);
    m.run(230u * kLine);
    EXPECT_EQ(word(m, 0u), every.bits()) << std::hex << +io;
    EXPECT_EQ(word(m, 2u), every.bits()) << std::hex << +io;
    EXPECT_EQ(word(m, 4u), 0u) << "$421C/$421D, " << std::hex << +io;
    EXPECT_EQ(word(m, 6u), 0u) << "$421E/$421F, " << std::hex << +io;

    Program p;
    writeIo(p, io);
    strobeHigh(p);
    readInto(p, 0x4016u, 2, 0x10u);
    readInto(p, 0x4017u, 2, 0x12u);
    strobeLow(p);
    readInto(p, 0x4016u, 17, 0x20u);
    readInto(p, 0x4017u, 17, 0x40u);
    Snes serial = machineRunning(p);
    serial.setJoypad(JoypadPort::One, every);
    serial.setJoypad(JoypadPort::Two, every);
    runToStop(serial);
    for (std::size_t i = 0; i < 4; ++i) EXPECT_EQ(lineTwo(serial, 0x10u + i), 0u) << "strobe high, " << i;
    for (std::size_t i = 0; i < 17; ++i) {
      EXPECT_EQ(lineTwo(serial, 0x20u + i), 0u) << "$4016, read " << i;
      EXPECT_EQ(lineTwo(serial, 0x40u + i), 0u) << "$4017, read " << i;
    }
  }
}

TEST(SnesController, AnEmptySocketReadsZeroOnItsLine) {
  const Multitap tap{.pads = {kSocketA, std::nullopt, std::nullopt, kSocketD}};
  for (const std::uint8_t io : {std::uint8_t{0xFFu}, std::uint8_t{0x7Fu}}) {
    Program p;
    writeIo(p, io);
    strobeHigh(p);
    readInto(p, 0x4017u, 2, 0x10u);
    strobeLow(p);
    readInto(p, 0x4017u, 17, 0x20u);
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::Two, tap);
    runToStop(m);
    for (std::size_t i = 0; i < 2; ++i) {
      EXPECT_EQ(lineTwo(m, 0x10u + i), 1u) << "the strobe high still finds the multitap";
      EXPECT_EQ(lineOne(m, 0x10u + i), io == 0xFFu ? 1u : 0u) << "A's B is down; C is empty";
    }
    for (int i = 0; i < 17; ++i) {
      const auto at = 0x20u + static_cast<std::size_t>(i);
      if (io == 0xFFu) {
        EXPECT_EQ(lineOne(m, at), wireBit(kSocketA, i)) << "A, bit " << i;
        EXPECT_EQ(lineTwo(m, at), 0u) << "B is empty, bit " << i;
      } else {
        EXPECT_EQ(lineOne(m, at), 0u) << "C is empty, bit " << i;
        EXPECT_EQ(lineTwo(m, at), wireBit(kSocketD, i)) << "D, bit " << i;
      }
    }
    Snes autoRead = stoppedMachineWithIo(io);
    autoRead.setMultitap(JoypadPort::Two, tap);
    autoRead.run(230u * kLine);
    EXPECT_EQ(word(autoRead, io == 0xFFu ? 6u : 2u), 0u) << "the empty socket's register";
  }
}

TEST(SnesController, SelectingTheOtherPairDropsBitSevenAndLatchesTheCountersAsBefore) {
  // Port 2's C and D are selected by taking $4201 bit 7 low, which is also the
  // PPU's counter-latch line: its fall latches the counters, so $213F reports the
  // latch. With the bit left high nothing is latched.
  for (const std::uint8_t io : {std::uint8_t{0x7Fu}, std::uint8_t{0xFFu}}) {
    Program p;
    writeIo(p, io);
    p.insert(p.end(), {0xADu, 0x3Fu, 0x21u, 0x8Du, 0x30u, 0x00u});  // LDA $213F / STA $0030
    strobeHigh(p);
    strobeLow(p);
    readInto(p, 0x4017u, 1, 0x10u);
    Snes m = machineRunning(p);
    m.setMultitap(JoypadPort::Two, fourPads());
    runToStop(m);
    if (io == 0x7Fu) {
      EXPECT_NE(m.state().wram[0x30u] & 0x40u, 0u) << "the counters were latched";
      EXPECT_EQ(lineOne(m, 0x10u), wireBit(kSocketC, 0));
      EXPECT_EQ(lineTwo(m, 0x10u), wireBit(kSocketD, 0));
    } else {
      EXPECT_EQ(m.state().wram[0x30u] & 0x40u, 0u) << "nothing latched";
      EXPECT_EQ(lineOne(m, 0x10u), wireBit(kSocketA, 0));
      EXPECT_EQ(lineTwo(m, 0x10u), wireBit(kSocketB, 0));
    }
  }
}

TEST(SnesController, SetJoypadReplacesAMultitapAndTheKindFollows) {
  Snes m = stoppedMachine(false);
  EXPECT_EQ(m.portKind(JoypadPort::One), PortKind::Empty) << "the machine starts with nothing";
  EXPECT_EQ(m.portKind(JoypadPort::Two), PortKind::Empty);
  m.setMultitap(JoypadPort::Two, fourPads());
  EXPECT_EQ(m.portKind(JoypadPort::Two), PortKind::Multitap);
  EXPECT_EQ(m.portKind(JoypadPort::One), PortKind::Empty) << "the other port is left alone";
  m.setJoypad(JoypadPort::Two, kSocketC);
  EXPECT_EQ(m.portKind(JoypadPort::Two), PortKind::Pad);
  EXPECT_EQ(m.joypad(JoypadPort::Two), std::optional<Joypad>(kSocketC));
  for (std::size_t s = 1; s < 4; ++s) {
    EXPECT_FALSE(m.state().pads[1][s].has_value()) << "socket " << s << " is emptied";
  }
  m.setMultitap(JoypadPort::Two, fourPads());
  m.setJoypad(JoypadPort::Two, std::nullopt);
  EXPECT_EQ(m.portKind(JoypadPort::Two), PortKind::Empty);
  for (std::size_t s = 0; s < 4; ++s) EXPECT_FALSE(m.state().pads[1][s].has_value()) << s;
  m.setJoypad(JoypadPort::One, kSocketA);
  m.setMultitap(JoypadPort::One, Multitap{});
  EXPECT_EQ(m.portKind(JoypadPort::One), PortKind::Multitap) << "a multitap replaces a pad, even an empty one";
  EXPECT_FALSE(m.joypad(JoypadPort::One).has_value());
}

TEST(SnesController, JoypadAnswersNothingAndMultitapAnswersEmptiesWhereTheOtherKindStands) {
  Snes m = stoppedMachine(false);
  m.setJoypad(JoypadPort::One, kSocketA);
  m.setMultitap(JoypadPort::Two, fourPads());
  EXPECT_EQ(m.joypad(JoypadPort::One), std::optional<Joypad>(kSocketA));
  EXPECT_EQ(m.multitap(JoypadPort::One), Multitap{}) << "a pad's port answers four empty sockets";
  EXPECT_FALSE(m.joypad(JoypadPort::Two).has_value()) << "a multitap's port answers no pad";
  EXPECT_EQ(m.multitap(JoypadPort::Two), fourPads());
  m.setJoypad(JoypadPort::One, std::nullopt);
  EXPECT_FALSE(m.joypad(JoypadPort::One).has_value());
  EXPECT_EQ(m.multitap(JoypadPort::One), Multitap{});
}

TEST(SnesController, TheMultitapIsPartOfTheSnapshot) {
  Snes m = stoppedMachine(true);
  m.setMultitap(JoypadPort::Two, fourPads());
  const SnesState snapshot = m.state();

  Snes other = stoppedMachine(true);
  EXPECT_EQ(other.portKind(JoypadPort::Two), PortKind::Empty);
  other.restore(snapshot);
  EXPECT_EQ(other.portKind(JoypadPort::Two), PortKind::Multitap);
  EXPECT_EQ(other.multitap(JoypadPort::Two), fourPads());
  other.run(230u * kLine);
  EXPECT_EQ(word(other, 2u), kSocketA.bits());
  EXPECT_EQ(word(other, 6u), kSocketB.bits());
}

TEST(SnesController, ResetKeepsTheMultitapAndItsPads) {
  Program p;
  writeIo(p, 0x7Fu);
  strobeHigh(p);
  strobeLow(p);
  readInto(p, 0x4017u, 4, 0x10u);
  Snes m = machineRunning(p);
  m.setMultitap(JoypadPort::Two, fourPads());
  m.step();
  m.reset();
  EXPECT_EQ(m.portKind(JoypadPort::Two), PortKind::Multitap);
  EXPECT_EQ(m.multitap(JoypadPort::Two), fourPads());
  runToStop(m);
  for (int i = 0; i < 4; ++i) {
    const auto at = 0x10u + static_cast<std::size_t>(i);
    EXPECT_EQ(lineOne(m, at), wireBit(kSocketC, i)) << "C, bit " << i;
    EXPECT_EQ(lineTwo(m, at), wireBit(kSocketD, i)) << "D, bit " << i;
  }
}

}  // namespace
}  // namespace snaggletooth
