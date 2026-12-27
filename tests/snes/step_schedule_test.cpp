// The step driver's schedule: the master cycle at which every event on the beam's
// side acts — the H/V timer, the auto-read's start and its clocks, the HDMA
// initialization and deliveries, the counter latch, the line's end, the refresh, the
// NMI flag — when a program moves it mid-line to a point earlier than the line held
// before the write. Each case runs the machine one machine cycle at a time and checks
// that the event acts in the cycle whose span (from, to] reaches its documented
// point, and that the interrupt lines and the reports follow every input that moves
// them. Two more hold the machine equal across its threads and across run() and
// step().

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <vector>

#include "gtest/gtest.h"
#include "snaggletooth/snes/ppu_timeline.h"
#include "snaggletooth/snes/snes.h"
#include "snaggletooth/snes/video_frame.h"

namespace snaggletooth {
namespace {

using Bytes = std::vector<std::uint8_t>;

// The documented points, in master cycles: into the line for the timer's H point
// (14 + 4 x HTIME), the HDMA initialization (dot 6 of line 0) and delivery (dot
// 278), and the first auto-read's start (H = 74.5); from the read's start for its
// clocks (a 128-cycle strobe, then a bit every 256).
constexpr std::uint64_t kTimerHOrigin = 14u;
constexpr std::uint64_t kTimerLineSpan = 1374u;
constexpr std::uint64_t kHdmaInitialize = 24u;
constexpr std::uint64_t kHdmaDeliver = 1112u;
constexpr std::uint64_t kAutoJoyFirstStart = 298u;
constexpr std::uint64_t kAutoJoyStrobe = 128u;
constexpr std::uint64_t kAutoJoyBit = 256u;
constexpr std::uint64_t kShortLine = 1360u;
constexpr std::uint64_t kFrame = 357366u;

constexpr std::uint16_t kIrqHandler = 0x8100u;
constexpr std::uint16_t kNmiHandler = 0x8180u;
constexpr std::uint16_t kTable = 0x8200u;  // HDMA tables
constexpr std::uint8_t kCount = 0x30u;     // the work-RAM byte a handler counts in

Bytes joined(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const Bytes& part : parts) out.insert(out.end(), part.begin(), part.end());
  return out;
}

// LDA #v ; STA $abs
Bytes store(std::uint16_t address, std::uint8_t value) {
  return {0xA9u, value, 0x8Du, static_cast<std::uint8_t>(address & 0xFFu),
          static_cast<std::uint8_t>(address >> 8)};
}

// STZ $abs
Bytes clear(std::uint16_t address) {
  return {0x9Cu, static_cast<std::uint8_t>(address & 0xFFu), static_cast<std::uint8_t>(address >> 8)};
}

// LDA $abs
Bytes load(std::uint16_t address) {
  return {0xADu, static_cast<std::uint8_t>(address & 0xFFu), static_cast<std::uint8_t>(address >> 8)};
}

// HTIME or VTIME as one 9-bit value, low byte first.
Bytes htime(std::uint16_t value) {
  return joined({store(0x4207u, static_cast<std::uint8_t>(value & 0xFFu)),
                 store(0x4208u, static_cast<std::uint8_t>(value >> 8))});
}
Bytes vtime(std::uint16_t value) {
  return joined({store(0x4209u, static_cast<std::uint8_t>(value & 0xFFu)),
                 store(0x420Au, static_cast<std::uint8_t>(value >> 8))});
}

// Waits for a line to begin: for the blank flag to rise, then to fall at H = 1 of
// the next line (BIT $4212 ; BVC back ; BIT $4212 ; BVS back).
Bytes awaitLineStart() { return {0x2Cu, 0x12u, 0x42u, 0x50u, 0xFBu, 0x2Cu, 0x12u, 0x42u, 0x70u, 0xFBu}; }
// Waits for vertical blank to begin, or to end: LDA $4212 ; BPL / BMI back.
Bytes awaitVblank() { return {0xADu, 0x12u, 0x42u, 0x10u, 0xFBu}; }
Bytes awaitPicture() { return {0xADu, 0x12u, 0x42u, 0x30u, 0xFBu}; }
// LDX #n ; DEX ; BNE back: about 40 master cycles an iteration.
Bytes delay(std::uint8_t n) { return {0xA2u, n, 0xCAu, 0xD0u, 0xFDu}; }
// The latched V counter's low byte into A: LDA $2137 ; LDA $213D.
Bytes latchedLine() { return joined({load(0x2137u), load(0x213Du)}); }
Bytes spin() { return {0x80u, 0xFEu}; }  // BRA to itself
// `count` NOPs, 14 master cycles each.
Bytes nops(unsigned count) { return Bytes(count, std::uint8_t{0xEAu}); }

// HDMA channel `channel` in mode 0 to $21xx `port`, its table at `table`, set for a
// frame's initialization and for joining mid-frame (A2A at the table, the line
// counter at 127).
Bytes hdmaChannel(std::uint8_t channel, std::uint8_t port, std::uint16_t table) {
  const auto reg = [channel](std::uint8_t index) {
    return static_cast<std::uint16_t>(0x4300u | (channel << 4) | index);
  };
  const auto lo = static_cast<std::uint8_t>(table & 0xFFu);
  const auto hi = static_cast<std::uint8_t>(table >> 8);
  return joined({clear(reg(0u)), store(reg(1u), port), store(reg(2u), lo), store(reg(3u), hi),
                 clear(reg(4u)), store(reg(8u), lo), store(reg(9u), hi), store(reg(0xAu), 0x7Fu)});
}

// A one-bank LoROM image: `program` at $8000 after SEI, the IRQ handler (count,
// acknowledge TIMEUP, return) and the NMI handler (count, return, the flag left as
// it stands) at their places, `tables` at kTable.
Bytes image(const Bytes& program, const Bytes& tables = {}) {
  Bytes rom(0x8000u, 0x00u);
  const auto place = [&rom](std::uint16_t address, const Bytes& bytes) {
    std::copy(bytes.begin(), bytes.end(), rom.begin() + (address - 0x8000u));
  };
  place(0x8000u, joined({{0x78u}, program}));
  place(kIrqHandler, joined({{0xE6u, kCount}, load(0x4211u), {0x40u}}));  // INC ; LDA $4211 ; RTI
  place(kNmiHandler, {0xE6u, kCount, 0x40u});                             // INC ; RTI
  place(kTable, tables);
  rom[0x7FFAu] = static_cast<std::uint8_t>(kNmiHandler & 0xFFu);
  rom[0x7FFBu] = static_cast<std::uint8_t>(kNmiHandler >> 8);
  rom[0x7FFCu] = 0x00u;
  rom[0x7FFDu] = 0x80u;
  rom[0x7FFEu] = static_cast<std::uint8_t>(kIrqHandler & 0xFFu);
  rom[0x7FFFu] = static_cast<std::uint8_t>(kIrqHandler >> 8);
  return rom;
}

// The master cycles one machine cycle covered.
struct Span {
  std::uint64_t from = 0;
  std::uint64_t to = 0;
  [[nodiscard]] bool reaches(std::uint64_t point) const noexcept { return from < point && point <= to; }
};

// Runs one machine cycle: the budget ends one master cycle past where the machine
// stands, and the first cycle reaches it.
Span cycle(Snes& m) {
  const std::uint64_t from = m.state().master;
  m.run(from + 1u - m.state().consumed);
  return Span{.from = from, .to = m.state().master};
}

std::uint64_t lineStart(const Snes& m) { return m.state().master - m.state().hpos; }

// Runs cycles until `done` holds after one, or `limit` of them, and answers the span
// of the cycle after which it held.
template <typename Done>
std::optional<Span> cycleUntil(Snes& m, Done done, std::uint64_t limit = 2'000'000u) {
  for (std::uint64_t n = 0; n < limit; ++n) {
    const Span span = cycle(m);
    if (done()) return span;
  }
  return std::nullopt;
}

// ---- the H/V timer ----------------------------------------------------------------

TEST(SnesStepSchedule, AnHTimeMovedAheadOfTheBeamRaisesTimeupAtItsDot) {
  // HTIME 300 under the H mode; at a line's start TIMEUP is acknowledged and HTIME
  // moved to 50, a dot the beam has not reached.
  Snes m(SnesConfig{.rom = image(joined({htime(300u), store(0x4200u, 0x10u), awaitLineStart(),
                                         load(0x4211u), htime(50u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().htime == 50u; }));
  const std::uint16_t line = m.state().vpos;
  const std::uint64_t point = lineStart(m) + kTimerHOrigin + 4u * 50u;
  ASSERT_LT(m.state().master, point);
  ASSERT_FALSE(m.state().timeup);
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().timeup; });
  ASSERT_TRUE(rose);
  EXPECT_EQ(m.state().vpos, line);
  EXPECT_TRUE(rose->reaches(point)) << rose->from << " to " << rose->to << ", the point " << point;
}

TEST(SnesStepSchedule, AnHTimeMovedBehindTheBeamRaisesTimeupOnTheNextLine) {
  Snes m(SnesConfig{.rom = image(joined({htime(300u), store(0x4200u, 0x10u), awaitLineStart(),
                                         load(0x4211u), htime(2u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().htime == 2u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_GT(m.state().hpos, kTimerHOrigin + 8u);
  ASSERT_FALSE(m.state().timeup);
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().timeup; });
  ASSERT_TRUE(rose);
  EXPECT_EQ(m.state().vpos, line + 1u);
  EXPECT_TRUE(rose->reaches(lineStart(m) + kTimerHOrigin + 8u));
}

TEST(SnesStepSchedule, AVTimeWrittenToTheNextLineRaisesTimeupAtThatLinesZeroPoint) {
  // The V mode, VTIME first out of reach; at a line's start VTIME is set to the line
  // after the one the counters latch.
  Snes m(SnesConfig{.rom = image(joined({vtime(0x1FFu), store(0x4200u, 0x20u), awaitLineStart(),
                                         load(0x4211u), latchedLine(), {0x1Au},  // INC A
                                         {0x8Du, 0x09u, 0x42u}, clear(0x420Au), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vtime < 0x100u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_EQ(m.state().vtime, line + 1u);
  ASSERT_FALSE(m.state().timeup);
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().timeup; });
  ASSERT_TRUE(rose);
  EXPECT_EQ(m.state().vpos, line + 1u);
  EXPECT_TRUE(rose->reaches(lineStart(m) + kTimerLineSpan - m.state().previousLineMaster));
}

TEST(SnesStepSchedule, AVTimeWrittenToThisLineUnderTheHvModeRaisesTimeupAtTheHPoint) {
  Snes m(SnesConfig{.rom = image(joined({htime(300u), vtime(0x1FFu), store(0x4200u, 0x30u),
                                         awaitLineStart(), load(0x4211u), latchedLine(),
                                         {0x8Du, 0x09u, 0x42u}, clear(0x420Au), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vtime < 0x100u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_EQ(m.state().vtime, line);
  const std::uint64_t point = lineStart(m) + kTimerHOrigin + 4u * 300u;
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().timeup; });
  ASSERT_TRUE(rose);
  EXPECT_EQ(m.state().vpos, line);
  EXPECT_TRUE(rose->reaches(point));
}

TEST(SnesStepSchedule, NmitimenEnablingTheTimerAheadOfItsPointRaisesTheIrqLineThere) {
  Snes m(SnesConfig{.rom = image(joined({htime(300u), awaitLineStart(), load(0x4211u),
                                         store(0x4200u, 0x10u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().nmitimen == 0x10u; }));
  const std::uint16_t line = m.state().vpos;
  const std::uint64_t point = lineStart(m) + kTimerHOrigin + 4u * 300u;
  ASSERT_LT(m.state().master, point);
  ASSERT_FALSE(m.state().cpu.irqLine);
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().cpu.irqLine; });
  ASSERT_TRUE(rose);
  EXPECT_EQ(m.state().vpos, line);
  EXPECT_TRUE(rose->reaches(point));
  EXPECT_TRUE(m.state().timeup);
}

TEST(SnesStepSchedule, NmitimenDisablingTheTimerAheadOfItsPointLeavesTimeupClear) {
  Snes m(SnesConfig{.rom = image(joined({htime(300u), store(0x4200u, 0x10u), awaitLineStart(),
                                         load(0x4211u), delay(20u), clear(0x4200u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().nmitimen == 0u && m.state().vpos > 0u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_LT(m.state().master, lineStart(m) + kTimerHOrigin + 4u * 300u);
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos != line || m.state().timeup; }));
  EXPECT_FALSE(m.state().timeup);
  EXPECT_FALSE(m.state().cpu.irqLine);
}

// ---- the auto-read ----------------------------------------------------------------

TEST(SnesStepSchedule, TheAutoReadEnabledOnVblanksLineBeginsAtItsPointAndClocksOnTheGrid) {
  Snes m(SnesConfig{.rom = image(joined({awaitVblank(), store(0x4200u, 0x01u), spin()}))});
  Joypad pad;
  pad.b = true;
  pad.start = true;
  pad.left = true;
  pad.a = true;
  pad.r = true;
  m.setJoypad(JoypadPort::One, pad);
  ASSERT_TRUE(cycleUntil(m, [&] { return (m.state().nmitimen & 1u) != 0u; }));
  ASSERT_TRUE(m.state().inVblank);
  ASSERT_LT(m.state().hpos, kAutoJoyFirstStart);
  const std::uint64_t point = lineStart(m) + kAutoJoyFirstStart;
  const std::optional<Span> began = cycleUntil(m, [&] { return m.state().autoJoyStart != 0u; });
  ASSERT_TRUE(began);
  EXPECT_TRUE(began->reaches(point));
  ASSERT_EQ(m.state().autoJoyStart, point);
  const std::uint16_t word = pad.bits();
  for (unsigned bit = 1u; bit <= 16u; ++bit) {
    const std::optional<Span> landed =
        cycleUntil(m, [&] { return m.state().autoJoyClocked == bit; });
    ASSERT_TRUE(landed) << "bit " << bit;
    EXPECT_TRUE(landed->reaches(point + kAutoJoyStrobe + bit * kAutoJoyBit)) << "bit " << bit;
    // A read between two clocks sees the bits so far shifted in from the bottom.
    const auto expected = static_cast<std::uint16_t>(word >> (16u - bit));
    EXPECT_EQ(*m.peekRegister(0x4218u), expected & 0xFFu) << "bit " << bit;
    EXPECT_EQ(*m.peekRegister(0x4219u), expected >> 8) << "bit " << bit;
  }
}

// ---- HDMA -------------------------------------------------------------------------

TEST(SnesStepSchedule, HdmaEnabledMidLineBeforeDot278DeliversThatLineAtTheDot) {
  // A channel joining a line past its refresh, before its delivery point.
  Snes m(SnesConfig{.rom = image(joined({hdmaChannel(0u, 0x21u, kTable), awaitLineStart(), delay(18u),
                                         store(0x420Cu, 0x01u), spin()}),
                                 {0x7Fu, 0x00u, 0x00u})});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().hdmaen != 0u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_GT(m.state().master, m.state().refreshAt);
  ASSERT_LT(m.state().hpos, kHdmaDeliver);
  ASSERT_FALSE(m.state().hdmaLineFired);
  const std::uint64_t point = lineStart(m) + kHdmaDeliver;
  const std::optional<Span> fired = cycleUntil(m, [&] { return m.state().hdmaLineFired; });
  ASSERT_TRUE(fired);
  EXPECT_EQ(m.state().vpos, line);
  EXPECT_TRUE(fired->reaches(point));
}

TEST(SnesStepSchedule, HdmaEnabledMidLinePastDot278TriggersTheLinesDeliveryAtTheNextCycle) {
  Snes m(SnesConfig{.rom = image(joined({hdmaChannel(0u, 0x21u, kTable), awaitLineStart(), delay(28u),
                                         store(0x420Cu, 0x01u), spin()}),
                                 {0x7Fu, 0x00u, 0x00u})});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().hdmaen != 0u; }));
  const std::uint16_t line = m.state().vpos;
  ASSERT_GE(m.state().hpos, kHdmaDeliver);
  ASSERT_FALSE(m.state().hdmaLineFired);
  cycle(m);
  EXPECT_EQ(m.state().vpos, line);
  EXPECT_TRUE(m.state().hdmaLineFired);
}

TEST(SnesStepSchedule, HdmaEnabledOnTheFramesLastLineInitializesAtDot6OfLine0) {
  // VTIME 261 under the V mode wakes a WAI on the frame's last line.
  Snes m(SnesConfig{.rom = image(joined({hdmaChannel(0u, 0x21u, kTable), vtime(261u),
                                         store(0x4200u, 0x20u), {0xCBu},  // WAI
                                         store(0x420Cu, 0x01u), spin()}),
                                 {0x01u, 0x00u, 0x00u})});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().hdmaen != 0u; }));
  ASSERT_EQ(m.state().vpos, 261u);
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == 0u; }));
  ASSERT_FALSE(m.state().hdmaInited);
  const std::uint64_t point = lineStart(m) + kHdmaInitialize;
  const std::optional<Span> inited = cycleUntil(m, [&] { return m.state().hdmaInited; });
  ASSERT_TRUE(inited);
  EXPECT_EQ(m.state().vpos, 0u);
  EXPECT_TRUE(inited->reaches(point));
}

TEST(SnesStepSchedule, HdmaEnabledOnLine0PastDot6InitializesAtTheNextCycle) {
  Snes m(SnesConfig{.rom = image(joined({hdmaChannel(0u, 0x21u, kTable), awaitVblank(), awaitPicture(),
                                         store(0x420Cu, 0x01u), spin()}),
                                 {0x01u, 0x00u, 0x00u})});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().hdmaen != 0u; }));
  ASSERT_EQ(m.state().vpos, 0u);
  ASSERT_GE(m.state().hpos, kHdmaInitialize);
  ASSERT_FALSE(m.state().hdmaInited);
  cycle(m);
  EXPECT_EQ(m.state().vpos, 0u);
  EXPECT_TRUE(m.state().hdmaInited);
}

TEST(SnesStepSchedule, AChannelWhoseTableEndsStopsDeliveringAndAnotherDeliversOn) {
  // Channel 0 runs two lines and ends; channel 1 runs the frame.
  Snes m(SnesConfig{.rom = image(joined({hdmaChannel(0u, 0x21u, kTable),
                                         hdmaChannel(1u, 0x21u, static_cast<std::uint16_t>(kTable + 0x10u)),
                                         awaitVblank(), store(0x420Cu, 0x03u), spin()}),
                                 {0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
                                  0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
                                  0x7Fu, 0x00u, 0x7Fu, 0x00u, 0x00u})});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().hdmaen == 3u; }));
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == 0u; }));
  for (std::uint16_t line = 0u; line < 20u; ++line) {
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == line; }));
    const std::uint64_t point = lineStart(m) + kHdmaDeliver;
    const std::optional<Span> fired = cycleUntil(m, [&] { return m.state().hdmaLineFired; });
    ASSERT_TRUE(fired) << "line " << line;
    EXPECT_EQ(m.state().vpos, line);
    EXPECT_TRUE(fired->reaches(point)) << "line " << line;
  }
  EXPECT_EQ(m.state().hdmaActive, 0x02u);
}

// ---- the counter latch, the line's length, vertical blank ----------------------------

TEST(SnesStepSchedule, WrioFallingMidLineLatchesTheCountersFourCyclesAfterTheWrite) {
  Snes m(SnesConfig{.rom = image(joined({awaitLineStart(), delay(18u), clear(0x4201u), load(0x213Cu),
                                         {0x85u, 0x20u}, load(0x213Cu), {0x85u, 0x21u}, spin()}))});
  const std::optional<Span> wrote = cycleUntil(m, [&] { return m.state().wrio == 0u; });
  ASSERT_TRUE(wrote);
  ASSERT_GT(m.state().master, m.state().refreshAt);
  const std::uint64_t point = wrote->to + 4u;
  ASSERT_EQ(m.state().counterLatchAt, point);
  const std::uint64_t start = lineStart(m);
  const std::optional<Span> latched = cycleUntil(m, [&] { return m.state().counterLatchAt == 0u; });
  ASSERT_TRUE(latched);
  EXPECT_TRUE(latched->reaches(point));
  m.run(2000u);
  const unsigned dot = static_cast<unsigned>((point - start) / 4u);
  EXPECT_EQ(m.state().wram[0x20], dot & 0xFFu);
  EXPECT_EQ(m.state().wram[0x21] & 1u, dot >> 8);
}

TEST(SnesStepSchedule, InterlaceClearedMidwayThroughAnOddFramesLine240EndsItAt1360) {
  // Interlace on from the start, and the first frame's parity odd; VTIME 240 wakes a
  // WAI on the line, and the bit is cleared past the line's refresh. A run of NOPs
  // after the wait steps the cycles' phase against the line, so that some run puts
  // one cycle's span across the short line's end, 1360, and short of 1364.
  for (unsigned count = 0; count < 12u; ++count) {
    const Bytes program = joined({store(0x2133u, 0x01u), vtime(240u), store(0x4200u, 0x20u), {0xCBu}, nops(count),
                                  delay(18u), clear(0x2133u), spin()});
    Snes m(SnesConfig{.rom = image(program)});
    ASSERT_TRUE(cycleUntil(m, [&] { return (m.state().ppu.setini & 1u) == 0u && m.state().vpos != 0u; }));
    ASSERT_EQ(m.state().vpos, 240u) << count;
    ASSERT_EQ(m.state().field, 1u) << count;
    ASSERT_GT(m.state().master, m.state().refreshAt) << count;
    const std::uint64_t point = lineStart(m) + kShortLine;
    const std::optional<Span> ended = cycleUntil(m, [&] { return m.state().vpos == 241u; });
    ASSERT_TRUE(ended) << count;
    EXPECT_TRUE(ended->reaches(point)) << count << ": " << ended->from << " to " << ended->to << ", the end " << point;
    EXPECT_EQ(lineStart(m), point) << count;
  }
}

TEST(SnesStepSchedule, OverscanSetInThePictureBeginsVblankAtLine240WithItsNmiFlag) {
  Snes m(SnesConfig{.rom = image(joined({awaitLineStart(), store(0x2133u, 0x04u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().inVblank; }));
  EXPECT_EQ(m.state().vpos, 240u);
  const std::uint64_t point = lineStart(m) + 2u;
  const std::optional<Span> rose = cycleUntil(m, [&] { return m.state().vblankNmi; });
  ASSERT_TRUE(rose);
  EXPECT_TRUE(rose->reaches(point));
}

// ---- the arithmetic unit --------------------------------------------------------------

TEST(SnesStepSchedule, AMultiplyAndADivideLandAfterEightAndSixteenCycles) {
  Snes m(SnesConfig{.rom = image(joined({awaitLineStart(), store(0x4202u, 5u), store(0x4203u, 7u), delay(4u),
                                         store(0x4204u, 100u), clear(0x4205u), store(0x4206u, 7u), spin()}))});
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().mathOp == MathOp::Multiply; }));
  ASSERT_EQ(m.state().mathClocks, 8u);
  for (int n = 1; n < 8; ++n) {
    cycle(m);
    EXPECT_NE(m.state().rdmpy, 35u) << "after " << n << " cycles";
  }
  cycle(m);
  EXPECT_EQ(m.state().rdmpy, 35u);
  ASSERT_TRUE(cycleUntil(m, [&] { return m.state().mathOp == MathOp::Divide; }));
  ASSERT_EQ(m.state().mathClocks, 16u);
  for (int n = 1; n < 16; ++n) {
    cycle(m);
    EXPECT_NE(m.state().rddiv, 14u) << "after " << n << " cycles";
  }
  cycle(m);
  EXPECT_EQ(m.state().rddiv, 14u);
  EXPECT_EQ(m.state().rdmpy, 2u);
}

// ---- the interrupt lines ------------------------------------------------------------

TEST(SnesStepSchedule, AnRdnmiReadInTheCycleTheFlagRisesStillTakesTheNmi) {
  // A run of NOPs before the poll steps its phase against the line; some prefix lands
  // the read on the flag's own cycle, where no cycle ends with the flag seen set.
  unsigned sameCycle = 0u;
  for (unsigned count = 0; count < 30u; ++count) {
    const Bytes program = joined({store(0x4200u, 0x80u), nops(count), load(0x4210u), {0x10u, 0xFBu}, spin()});  // LDA $4210 ; BPL back
    Snes m(SnesConfig{.rom = image(program)});
    bool seen = false;
    ASSERT_TRUE(cycleUntil(m, [&] {
      seen = seen || m.state().vblankNmi;
      return m.state().wram[kCount] != 0u;
    })) << count;
    if (!seen) ++sameCycle;
  }
  EXPECT_GT(sameCycle, 0u);
}

TEST(SnesStepSchedule, AnAcknowledgedTimeupLowersTheIrqLineAtTheCyclesEnd) {
  // TIMEUP raised under SEI wakes the WAI; it is acknowledged by a read, then by a
  // write, before CLI: the line falls with each, and no IRQ is taken.
  for (const Bytes& acknowledge : {load(0x4211u), clear(0x4211u)}) {
    Snes m(SnesConfig{.rom = image(joined({htime(300u), store(0x4200u, 0x10u), {0xCBu}, acknowledge,
                                           {0x58u, 0xEAu, 0xEAu, 0xEAu, 0xEAu}, clear(0x4200u), spin()}))});
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().timeup; }));
    ASSERT_TRUE(cycleUntil(m, [&] { return !m.state().timeup; }, 200u));
    EXPECT_FALSE(m.state().cpu.irqLine);
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().nmitimen == 0u; }, 400u));
    EXPECT_EQ(m.state().wram[kCount], 0u);
  }
}

TEST(SnesStepSchedule, NmiEnabledWhileTheFlagStandsTakesTheNmiAndDisabledTakesNone) {
  for (const std::uint8_t value : {std::uint8_t{0x80u}, std::uint8_t{0x00u}}) {
    Snes m(SnesConfig{.rom = image(joined({awaitVblank(), delay(2u), store(0x4200u, value), spin()}))});
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == 226u; }));
    ASSERT_TRUE(m.state().vblankNmi || m.state().wram[kCount] != 0u);
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == 261u; }));
    EXPECT_EQ(m.state().wram[kCount], value != 0u ? 1u : 0u) << int{value};
  }
}

TEST(SnesStepSchedule, AnNmiIsTakenEveryFrameWhenTheHandlerLeavesTheFlagStanding) {
  Snes m(SnesConfig{.rom = image(joined({store(0x4200u, 0x80u), spin()}))});
  m.run(3u * kFrame + 1000u);
  EXPECT_EQ(m.state().wram[kCount], 3u);
}

// ---- the refresh ---------------------------------------------------------------------

TEST(SnesStepSchedule, TheRefreshPausesAtItsPointOnEveryLine) {
  Snes m(SnesConfig{.rom = image(spin())});
  for (std::uint16_t line = 1u; line < 12u; ++line) {
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().vpos == line; }));
    const std::uint64_t point = m.state().refreshAt;
    const std::optional<Span> owed = cycleUntil(m, [&] { return m.state().refreshLeft != 0u; });
    ASSERT_TRUE(owed);
    EXPECT_TRUE(owed->reaches(point)) << "line " << line;
    const std::uint64_t from = m.state().master;
    ASSERT_TRUE(cycleUntil(m, [&] { return m.state().refreshLeft == 0u; }, 20u));
    EXPECT_EQ(m.state().master - from, 40u) << "line " << line;
  }
}

// ---- a restore and a reset -------------------------------------------------------------

TEST(SnesStepSchedule, ARestoreAndAResetStartTheScheduleAfresh) {
  const Bytes rom = image(joined({htime(300u), store(0x4200u, 0x10u), spin()}));
  // A snapshot one dot short of line 3's H point, from a machine early in its frame.
  Snes source(SnesConfig{.rom = rom});
  ASSERT_TRUE(cycleUntil(source, [&] {
    return source.state().vpos == 3u && source.state().hpos + 12u >= kTimerHOrigin + 4u * 300u;
  }));
  ASSERT_LT(source.state().hpos, kTimerHOrigin + 4u * 300u);
  SnesState snapshot = source.state();
  snapshot.timeup = false;
  const std::uint64_t point = snapshot.master - snapshot.hpos + kTimerHOrigin + 4u * 300u;

  // Restored into a machine two frames further on, which has worked out its own line.
  Snes later(SnesConfig{.rom = rom});
  later.run(2u * kFrame + 100u);
  ASSERT_TRUE(later.restore(snapshot));
  const std::optional<Span> rose = cycleUntil(later, [&] { return later.state().timeup; });
  ASSERT_TRUE(rose);
  EXPECT_TRUE(rose->reaches(point));

  // And reset: the beam starts again at master 0, and the first line's refresh is at
  // its point.
  later.run(2u * kFrame);
  later.reset();
  const std::uint64_t refresh = later.state().refreshAt;
  const std::optional<Span> paused = cycleUntil(later, [&] { return later.state().refreshLeft != 0u; });
  ASSERT_TRUE(paused);
  EXPECT_TRUE(paused->reaches(refresh));
}

// ---- the whole machine -------------------------------------------------------------------

// A scene that keeps every point of the schedule moving: HDMA on every picture line,
// the auto-read, an H-timer IRQ every line that runs a multiply and acknowledges, an
// NMI every frame that toggles the counter latch, the overscan bit and the channels,
// and a screen drawn.
Bytes busyScene() {
  const Bytes irq = joined({{0x48u, 0xE6u, kCount, 0xD0u, 0x02u, 0xE6u, static_cast<std::uint8_t>(kCount + 1u)},  // PHA ; a 16-bit count
                            load(0x4211u), store(0x4202u, 13u), store(0x4203u, 9u),
                            {0x68u, 0x40u}});
  const Bytes nmi = joined({{0x48u}, load(0x4210u), clear(0x4201u), store(0x4201u, 0xFFu), load(0x213Cu),
                            {0xA5u, kCount, 0x29u, 0x04u, 0x8Du, 0x33u, 0x21u},  // LDA ; AND #4 ; STA $2133
                            store(0x420Cu, 0x01u), store(0x4204u, 0x34u), store(0x4205u, 0x12u),
                            store(0x4206u, 0x07u), {0x68u, 0x40u}});
  Bytes table;
  for (unsigned n = 0; n < 3u; ++n) {
    table.push_back(0x7Fu);
    table.push_back(static_cast<std::uint8_t>(n * 17u));
  }
  table.push_back(0x00u);
  Bytes rom = image(joined({hdmaChannel(0u, 0x21u, kTable), htime(120u), store(0x2100u, 0x0Fu),
                            store(0x420Cu, 0x01u), store(0x4200u, 0x91u), {0x58u}, spin()}),
                    table);
  std::copy(irq.begin(), irq.end(), rom.begin() + (kIrqHandler - 0x8000u));
  std::copy(nmi.begin(), nmi.end(), rom.begin() + (kNmiHandler - 0x8000u));
  return rom;
}

// Every report a frame owes, counted.
struct Reports final : FrameObserver, PpuTimelineObserver, SaveObserver {
  int frames = 0;
  int timelines = 0;
  int saves = 0;
  void frame(const VideoFrame&) override { ++frames; }
  void frame(const PpuTimeline&) override { ++timelines; }
  void changed(std::span<const std::uint8_t>) override { ++saves; }
};

TEST(SnesStepSchedule, BothThreadsOnAreEqualToTheLockstepMachineAtEveryReturn) {
  const Bytes rom = busyScene();
  Snes lockstep(SnesConfig{.rom = rom});
  Snes threaded(SnesConfig{.rom = rom, .apuThread = true, .ppuThread = true});
  Reports a;
  Reports b;
  lockstep.setFrameObserver(&a);
  threaded.setFrameObserver(&b);
  for (int call = 0; call < 40; ++call) {
    lockstep.run(kFrame / 4u + 7u);
    threaded.run(kFrame / 4u + 7u);
    ASSERT_TRUE(lockstep.state() == threaded.state()) << "after call " << call;
    ASSERT_EQ(lockstep.takeFrames(), threaded.takeFrames()) << "after call " << call;
  }
  EXPECT_EQ(a.frames, b.frames);
  EXPECT_GE(a.frames, 9);
  EXPECT_GT(lockstep.state().wram[kCount] | (lockstep.state().wram[kCount + 1u] << 8), 2000);
}

TEST(SnesStepSchedule, RunAndStepAreEqualWhereverTheyMeet) {
  const Bytes rom = busyScene();
  Snes byRun(SnesConfig{.rom = rom});
  Snes byStep(SnesConfig{.rom = rom});
  int met = 0;
  for (int line = 0; line < 4 * 262; ++line) {
    byRun.run(1364u);
    while (byStep.state().master < byRun.state().master) byStep.step();
    if (byStep.state().master != byRun.state().master) continue;
    SnesState left = byRun.state();
    SnesState right = byStep.state();
    left.consumed = right.consumed;
    ASSERT_TRUE(left == right) << "at line " << line;
    ++met;
  }
  EXPECT_GT(met, 50);
}

// A save written every frame from the main loop.
Bytes savingProgram() {
  return image(joined({{0xE6u, 0x40u, 0xA5u, 0x40u},  // loop: INC $40 ; LDA $40
                       {0x8Fu, 0x00u, 0x00u, 0x70u},  // STA $700000
                       awaitVblank(), awaitPicture(), {0x80u, 0xECu}}));
}

// Each report alone, and the three together, made at the end of the cycle that
// begins vertical blank, once a frame.
TEST(SnesStepSchedule, EveryReportIsMadeAtTheEndOfTheCycleThatOwesIt) {
  enum Watched { kFrames = 1, kTimelines = 2, kSaves = 4 };
  for (const int watched : {int{kFrames}, int{kTimelines}, int{kSaves}, kFrames | kTimelines | kSaves}) {
    Snes m(SnesConfig{.rom = savingProgram(), .saveRamBytes = 2048u});
    Reports reports;
    if ((watched & kFrames) != 0) m.setFrameObserver(&reports);
    if ((watched & kTimelines) != 0) m.setPpuTimelineObserver(&reports);
    if ((watched & kSaves) != 0) m.setSaveObserver(&reports);
    for (int frame = 1; frame <= 4; ++frame) {
      ASSERT_TRUE(cycleUntil(m, [&] {
        return reports.frames + reports.timelines + reports.saves >= frame * std::popcount(static_cast<unsigned>(watched));
      })) << watched << " frame " << frame;
      EXPECT_EQ(m.state().vpos, 225u) << watched << " frame " << frame;
      EXPECT_LT(m.state().hpos, 40u) << watched << " frame " << frame;
      EXPECT_EQ(reports.frames, (watched & kFrames) != 0 ? frame : 0) << watched << " frame " << frame;
      EXPECT_EQ(reports.timelines, (watched & kTimelines) != 0 ? frame : 0) << watched << " frame " << frame;
      EXPECT_EQ(reports.saves, (watched & kSaves) != 0 ? frame : 0) << watched << " frame " << frame;
    }
  }
}

}  // namespace
}  // namespace snaggletooth
