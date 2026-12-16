// The recorded run: the script's grammar and its refusals, what a port and a
// multitap's sockets hold at a frame, and the replay — a cartridge whose two
// indirect jumps are taken only when a button is down, one read through the
// auto-read and one through the serial port, so a scripted run reaches code the
// boot alone never does.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "rom/input_script.h"
#include "rom/rom_disasm.h"
#include "rom/rom_observe.h"

namespace snaggletooth::disasm {
namespace {

using examples::buttonDispatchImage;
using examples::loRomImage;
using examples::put;

constexpr std::uint64_t kFrame = 262u * 1364u;  // one NTSC frame of the master clock

constexpr Address kAutoReadSite = 0x008318u;
constexpr Address kSerialSite = 0x008342u;

InputScript script(const std::string& text) {
  std::string error;
  const std::optional<InputScript> parsed = parseInputScript(text, error);
  EXPECT_TRUE(parsed.has_value()) << error;
  return parsed.value_or(InputScript{});
}

std::string refusal(const std::string& text) {
  std::string error;
  const std::optional<InputScript> parsed = parseInputScript(text, error);
  EXPECT_FALSE(parsed.has_value()) << "accepted: " << text;
  return error;
}

const ReachedTarget* reachedFrom(const std::vector<ReachedTarget>& seen, Address site) {
  for (const ReachedTarget& r : seen) {
    if (r.site == site) return &r;
  }
  return nullptr;
}

std::vector<ReachedTarget> run(std::span<const std::uint8_t> rom, std::uint64_t cycles,
                               const InputScript& input) {
  std::vector<std::string> notes;
  const std::vector<ReachedTarget> seen = observeRun(rom, cycles, input, notes).reached;
  EXPECT_TRUE(notes.empty()) << notes.front();
  return seen;
}

// ---- the grammar ---------------------------------------------------------------------

TEST(InputScript, LinesNameAFrameAPortAndTheButtonsHeld) {
  const InputScript s = script(
      "; a title screen left behind\n"
      "\n"
      "frame 120 1 start\n"
      "frame 130 1 none         ; released\n"
      "frame 200 1 Right B\n"
      "frame 200 2 up\n"
      "\tframe 300 1 l r select\n");
  ASSERT_EQ(s.events.size(), 5u);
  EXPECT_EQ(s.events[0].frame, 120u);
  EXPECT_EQ(s.events[0].port, JoypadPort::One);
  EXPECT_EQ(s.events[0].pad, (Joypad{.start = true}));
  EXPECT_EQ(s.events[1].frame, 130u);
  EXPECT_EQ(s.events[1].pad, Joypad{}) << "`none` is a pad with nothing pressed";
  EXPECT_EQ(s.events[2].pad, (Joypad{.b = true, .right = true})) << "button names in any case";
  EXPECT_EQ(s.events[3].port, JoypadPort::Two);
  EXPECT_EQ(s.events[3].pad, (Joypad{.up = true}));
  EXPECT_EQ(s.events[4].pad, (Joypad{.select = true, .l = true, .r = true}));
}

TEST(InputScript, AnEmptyScriptHasNoEvents) {
  EXPECT_TRUE(script("").events.empty());
  EXPECT_TRUE(script("; nothing\n\n").events.empty());
}

TEST(InputScript, RefusesWhatItCannotRead) {
  EXPECT_NE(refusal("frame 10 1 start\nframe 5 1 none\n").find("frame order"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 start\nframe 10 1 b\n").find("already given"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 start start\n").find("named twice"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 fire\n").find("not a button"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 start none\n").find("stands alone"), std::string::npos);
  EXPECT_NE(refusal("frame 10 3 start\n").find("not a port"), std::string::npos);
  EXPECT_NE(refusal("frame ten 1 start\n").find("not a frame number"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1\n").find("needs a frame"), std::string::npos);
  EXPECT_NE(refusal("at 10 1 start\n").find("begins with `frame`"), std::string::npos);
  EXPECT_EQ(refusal("frame 1 1 a\nframe 2 1 b\nframe 3 1 c\n").find("line 3"), 0u)
      << "the error names the line";
}

TEST(InputScript, TheSameFrameMayNameBothPortsOnce) {
  EXPECT_EQ(script("frame 10 1 start\nframe 10 2 start\n").events.size(), 2u);
  EXPECT_NE(refusal("frame 10 1 start\nframe 10 2 start\nframe 10 1 none\n").find("already given"),
            std::string::npos);
}

// ---- what a port holds ---------------------------------------------------------------

TEST(InputScript, APortHoldsItsLastLineAtOrBeforeTheFrame) {
  const InputScript s = script("frame 10 1 start\nframe 20 1 a b\nframe 30 1 none\n");
  EXPECT_EQ(s.padAt(JoypadPort::One, 9), Joypad{}) << "a pad, nothing pressed, before the first line";
  EXPECT_EQ(s.padAt(JoypadPort::One, 10), (Joypad{.start = true}));
  EXPECT_EQ(s.padAt(JoypadPort::One, 19), (Joypad{.start = true}));
  EXPECT_EQ(s.padAt(JoypadPort::One, 20), (Joypad{.b = true, .a = true}));
  EXPECT_EQ(s.padAt(JoypadPort::One, 30), Joypad{});
  EXPECT_EQ(s.padAt(JoypadPort::One, 100000), Joypad{});
}

TEST(InputScript, APortTheScriptNeverNamesHasNoPad) {
  const InputScript s = script("frame 10 1 start\n");
  EXPECT_TRUE(s.names(JoypadPort::One));
  EXPECT_FALSE(s.names(JoypadPort::Two));
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 0).has_value());
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 10).has_value());
  EXPECT_FALSE(InputScript{}.padAt(JoypadPort::One, 0).has_value());
}

// ---- a port with nothing in it ---------------------------------------------------------

TEST(InputScript, UnpluggedIsAPortWithNoControllerFromThatFrame) {
  const InputScript s = script("frame 0 2 unplugged\nframe 500 2 none\n");
  EXPECT_TRUE(s.names(JoypadPort::Two)) << "the script named it; what it said was that it is empty";
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 0).has_value());
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 499).has_value());
  EXPECT_EQ(s.padAt(JoypadPort::Two, 500), Joypad{}) << "a controller, nothing pressed";
  EXPECT_EQ(s.padAt(JoypadPort::Two, 100000), Joypad{});
}

TEST(InputScript, APortNamedFirstWithAButtonIsPluggedFromPowerOn) {
  // Every script written before the word existed keeps its meaning: a port whose
  // first line presses something has a controller from frame zero.
  const InputScript s = script("frame 120 1 start\n");
  EXPECT_EQ(s.padAt(JoypadPort::One, 0), Joypad{});
  EXPECT_EQ(s.padAt(JoypadPort::One, 119), Joypad{});
  EXPECT_EQ(s.padAt(JoypadPort::One, 120), (Joypad{.start = true}));

  // And a port whose first line is the word does not, from frame zero either.
  const InputScript late = script("frame 400 2 unplugged\nframe 800 2 a\n");
  EXPECT_FALSE(late.padAt(JoypadPort::Two, 0).has_value());
  EXPECT_FALSE(late.padAt(JoypadPort::Two, 399).has_value());
  EXPECT_EQ(late.padAt(JoypadPort::Two, 800), (Joypad{.a = true}));
}

TEST(InputScript, UnpluggedStandsAlone) {
  EXPECT_NE(refusal("frame 10 1 unplugged a\n").find("stands alone"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 unplugged none\n").find("stands alone"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 none unplugged\n").find("stands alone"), std::string::npos);
  EXPECT_NE(refusal("frame 10 1 a unplugged\n").find("stands alone"), std::string::npos);
}

// ---- a multitap ------------------------------------------------------------------------

TEST(InputScript, AMultitapLineHoldsFourSockets) {
  const InputScript s = script(
      "frame 0 2 Multitap\n"
      "frame 0 2a none\n"
      "frame 0 2B b\n"
      "frame 0 2c unplugged\n"
      "frame 0 2d start\n");
  ASSERT_EQ(s.events.size(), 5u);
  EXPECT_TRUE(s.events[0].multitap);
  EXPECT_FALSE(s.events[0].socket.has_value()) << "the port's own word";
  EXPECT_EQ(s.events[1].socket, std::optional<std::uint8_t>(0u));
  EXPECT_EQ(s.events[2].socket, std::optional<std::uint8_t>(1u)) << "socket words in any case";
  EXPECT_FALSE(s.events[2].multitap);
  EXPECT_EQ(s.events[3].socket, std::optional<std::uint8_t>(2u));
  EXPECT_FALSE(s.events[3].plugged);
  EXPECT_EQ(s.events[4].socket, std::optional<std::uint8_t>(3u));
  const PortState expected{.kind = PortKind::Multitap,
                           .pads = {Joypad{}, Joypad{.b = true}, std::nullopt, Joypad{.start = true}}};
  EXPECT_EQ(s.portAt(JoypadPort::Two, 0), expected);
  EXPECT_EQ(s.portAt(JoypadPort::Two, 9999), expected);
  EXPECT_EQ(s.portAt(JoypadPort::One, 0), PortState{}) << "a port the script never names is empty";
  EXPECT_TRUE(s.names(JoypadPort::Two));
  EXPECT_FALSE(s.names(JoypadPort::One));
}

TEST(InputScript, ASocketIsPluggedFromTheMultitapsLineWithNothingPressedUntilItsOwn) {
  const InputScript s = script(
      "frame 10 2 multitap\n"
      "frame 50 2b y\n"
      "frame 60 2c unplugged\n"
      "frame 80 2c a\n");
  const auto at = [&s](std::uint32_t frame) { return s.portAt(JoypadPort::Two, frame); };
  for (const std::uint32_t frame : {0u, 9u, 10u, 49u}) {
    EXPECT_EQ(at(frame).kind, PortKind::Multitap) << frame << ": the multitap is in from power-on";
    EXPECT_EQ(at(frame).pads[1], std::optional<Joypad>(Joypad{})) << frame << ": socket B, nothing pressed yet";
    EXPECT_FALSE(at(frame).pads[2].has_value()) << frame << ": socket C's first line is unplugged";
  }
  EXPECT_EQ(at(50).pads[1], std::optional<Joypad>(Joypad{.y = true}));
  EXPECT_FALSE(at(79).pads[2].has_value());
  EXPECT_EQ(at(80).pads[2], std::optional<Joypad>(Joypad{.a = true}));
  EXPECT_FALSE(at(80).pads[0].has_value()) << "socket A is never named";
  EXPECT_FALSE(at(80).pads[3].has_value()) << "socket D is never named";
}

TEST(InputScript, ASocketNeverNamedIsEmpty) {
  const InputScript s = script("frame 0 1 multitap\nframe 0 1c none\n");
  const PortState held = s.portAt(JoypadPort::One, 5);
  EXPECT_EQ(held.kind, PortKind::Multitap);
  EXPECT_FALSE(held.pads[0].has_value());
  EXPECT_FALSE(held.pads[1].has_value());
  EXPECT_EQ(held.pads[2], std::optional<Joypad>(Joypad{}));
  EXPECT_FALSE(held.pads[3].has_value());
  EXPECT_EQ(script("frame 0 2 multitap\n").portAt(JoypadPort::Two, 0),
            (PortState{.kind = PortKind::Multitap, .pads = {}}))
      << "a multitap with nothing in it";
}

TEST(InputScript, ABarePortLineReplacesTheMultitap) {
  const InputScript s = script(
      "frame 0 2 multitap\n"
      "frame 0 2a x\n"
      "frame 100 2 none\n"
      "frame 200 2 unplugged\n"
      "frame 300 2 multitap\n"
      "frame 300 2d r\n");
  EXPECT_EQ(s.portAt(JoypadPort::Two, 99),
            (PortState{.kind = PortKind::Multitap, .pads = {Joypad{.x = true}, std::nullopt, std::nullopt, std::nullopt}}));
  EXPECT_EQ(s.portAt(JoypadPort::Two, 100),
            (PortState{.kind = PortKind::Pad, .pads = {Joypad{}, std::nullopt, std::nullopt, std::nullopt}}));
  EXPECT_EQ(s.portAt(JoypadPort::Two, 200), PortState{});
  EXPECT_EQ(s.portAt(JoypadPort::Two, 300),
            (PortState{.kind = PortKind::Multitap, .pads = {std::nullopt, std::nullopt, std::nullopt, Joypad{.r = true}}}))
      << "socket A's line belongs to the first multitap, not the second";
}

TEST(InputScript, ASocketLineBeforeAMultitapLineIsRefused) {
  EXPECT_EQ(refusal("frame 0 2a b\n"),
            "line 1: `2a` is a socket of a multitap, and port 2 holds none; say `frame <n> 2 multitap` first");
  EXPECT_EQ(refusal("frame 0 1b none\nframe 0 1 multitap\n"),
            "line 1: `1b` is a socket of a multitap, and port 1 holds none; say `frame <n> 1 multitap` first")
      << "on its frame the multitap's line comes first";
  EXPECT_EQ(refusal("frame 0 2 multitap\nframe 5 2 none\nframe 6 2b a\n").find("line 3: `2b` is a socket"), 0u)
      << "a bare port's line takes the multitap out";
  EXPECT_EQ(refusal("frame 0 1 multitap\nframe 6 2b a\n").find("line 2: `2b` is a socket"), 0u)
      << "the other port's multitap is no help";
  EXPECT_EQ(script("frame 0 2 multitap\nframe 0 2b a\nframe 5 1 none\nframe 6 2c b\n").events.size(), 4u)
      << "the other port's lines leave it standing";
}

TEST(InputScript, MultitapOnASocketWordIsRefused) {
  EXPECT_EQ(refusal("frame 0 2 multitap\nframe 0 2b multitap\n"),
            "line 2: `multitap` names what is in a port; `2b` is a socket");
  EXPECT_EQ(refusal("frame 0 1 multitap a\n"), "line 1: `multitap` stands alone; it is not a button");
  EXPECT_EQ(refusal("frame 0 1 a multitap\n"), "line 1: `multitap` stands alone; it is not a button");
}

TEST(InputScript, PortAndSocketAreDistinctWordsOnOneFrame) {
  EXPECT_EQ(script("frame 0 2 multitap\nframe 0 2a b\nframe 0 2b b\n").events.size(), 3u);
  EXPECT_EQ(refusal("frame 0 2 multitap\nframe 0 2a b\nframe 0 2A none\n"),
            "line 3: port 2a is already given for frame 0");
  EXPECT_EQ(refusal("frame 0 2 multitap\nframe 0 2 none\n"), "line 2: port 2 is already given for frame 0");
  for (const char* word : {"2e", "3a", "12", "a", "2ab"}) {
    EXPECT_EQ(refusal(std::string("frame 0 ") + word + " none\n"),
              std::string("line 1: `") + word +
                  "` is not a port; the ports are 1 and 2, and a multitap's sockets 1a to 1d and 2a to 2d")
        << word;
  }
}

TEST(InputScript, TheWriterWritesMultitapAndSocketLinesAndRoundTrips) {
  const InputScript s = script(
      "frame 0 1 none\n"
      "frame 0 2 MULTITAP\n"
      "frame 0 2A b Start\n"
      "frame 0 2b none\n"
      "frame 0 2c unplugged\n"
      "frame 0 2d unplugged\n"
      "frame 30 2c x\n"
      "frame 40 1 multitap\n"
      "frame 40 1d l\n"
      "frame 60 2 unplugged\n"
      "frame 90 1 a\n");
  const std::string text = writeInputScript(s);
  EXPECT_EQ(text,
            "frame 0 1 none\n"
            "frame 0 2 multitap\n"
            "frame 0 2a b start\n"
            "frame 0 2b none\n"
            "frame 0 2c unplugged\n"
            "frame 0 2d unplugged\n"
            "frame 30 2c x\n"
            "frame 40 1 multitap\n"
            "frame 40 1d l\n"
            "frame 60 2 unplugged\n"
            "frame 90 1 a\n");
  const InputScript back = script(text);
  for (std::uint32_t frame = 0; frame <= 100u; ++frame) {
    EXPECT_EQ(back.portAt(JoypadPort::One, frame), s.portAt(JoypadPort::One, frame)) << "port 1 at frame " << frame;
    EXPECT_EQ(back.portAt(JoypadPort::Two, frame), s.portAt(JoypadPort::Two, frame)) << "port 2 at frame " << frame;
  }
  EXPECT_EQ(writeInputScript(back), text) << "writing the parse back is the same text";
}

TEST(InputScript, PadAtAnswersNothingForAMultitapPort) {
  const InputScript s = script("frame 0 2 multitap\nframe 0 2a start\nframe 10 2 a\n");
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 0).has_value()) << "a multitap is no pad";
  EXPECT_FALSE(s.padAt(JoypadPort::Two, 9).has_value());
  EXPECT_EQ(s.padAt(JoypadPort::Two, 10), std::optional<Joypad>(Joypad{.a = true}));
}

// ---- writing one -----------------------------------------------------------------------

TEST(InputScript, WritesOneLinePerEventInWireOrder) {
  const InputScript s = script("frame 120 1 Start\nframe 200 1 r x left b\nframe 200 2 up\n");
  EXPECT_EQ(writeInputScript(s),
            "frame 120 1 start\n"
            "frame 200 1 b left x r\n"
            "frame 200 2 up\n")
      << "buttons in the order the pad shifts them out, whatever order they were written in";
}

TEST(InputScript, AnEmptyPadWritesNoneAndNoPadWritesUnplugged) {
  const InputScript s = script("frame 1 1 none\nframe 2 2 unplugged\n");
  EXPECT_EQ(writeInputScript(s), "frame 1 1 none\nframe 2 2 unplugged\n");
  EXPECT_EQ(writeInputScript(InputScript{}), "") << "a script with no lines writes no text";
}

TEST(InputScript, TheWriterAndTheParserAgreeOnEveryButtonName) {
  // One event per button, each written and read back as the one button it names.
  for (const Button button : buttons()) {
    InputScript one;
    Joypad pad;
    pad.hold(button, true);
    one.events.push_back(InputEvent{
        .frame = 7, .port = JoypadPort::One, .socket = std::nullopt, .multitap = false, .plugged = true, .pad = pad});
    const std::string text = writeInputScript(one);
    EXPECT_EQ(text, "frame 7 1 " + std::string(buttonName(button)) + "\n");
    const InputScript back = script(text);
    ASSERT_EQ(back.events.size(), 1u);
    EXPECT_EQ(back.events[0].pad, pad) << buttonName(button);
  }
}

TEST(InputScript, ARoundTripPresentsTheSamePadAtEveryFrame) {
  const InputScript s = script(
      "frame 0 1 none\nframe 0 2 unplugged\nframe 5 1 right\nframe 9 1 right b\n"
      "frame 12 2 none\nframe 14 1 unplugged\nframe 18 2 start\n");
  const InputScript back = script(writeInputScript(s));
  for (std::uint32_t frame = 0; frame <= 25u; ++frame) {
    EXPECT_EQ(back.padAt(JoypadPort::One, frame), s.padAt(JoypadPort::One, frame))
        << "port 1 at frame " << frame;
    EXPECT_EQ(back.padAt(JoypadPort::Two, frame), s.padAt(JoypadPort::Two, frame))
        << "port 2 at frame " << frame;
  }
}

TEST(InputScript, ASecondRoundTripIsByteIdentical) {
  const std::string once = writeInputScript(script(
      "; a comment the writer does not keep\n"
      "frame 0 1 NONE\nframe 5 1 Right B\nframe 9 2 unplugged\nframe 20 1 none\n"));
  EXPECT_EQ(writeInputScript(script(once)), once);
}

TEST(InputScript, APortWithNoEventsStaysUnnamed) {
  const InputScript s = script("frame 3 1 a\n");
  const InputScript back = script(writeInputScript(s));
  EXPECT_TRUE(back.names(JoypadPort::One));
  EXPECT_FALSE(back.names(JoypadPort::Two)) << "nothing is written for a port never named";
  EXPECT_FALSE(back.padAt(JoypadPort::Two, 3).has_value());
}

// ---- the replay ----------------------------------------------------------------------

TEST(InputScriptReplay, TheBootAloneReachesNeitherTarget) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const std::vector<ReachedTarget> seen = run(rom, 12u * kFrame, InputScript{});
  EXPECT_TRUE(seen.empty());
}

TEST(InputScriptReplay, StartReachesTheTargetReadThroughTheAutoRead) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const std::vector<ReachedTarget> seen = run(rom, 12u * kFrame, script("frame 5 1 start\n"));
  const ReachedTarget* reached = reachedFrom(seen, kAutoReadSite);
  ASSERT_NE(reached, nullptr);
  EXPECT_EQ(reached->target, 0x008200u);
  EXPECT_FALSE(reached->call);
  EXPECT_TRUE(reached->mode.emulation);
  EXPECT_EQ(reachedFrom(seen, kSerialSite), nullptr) << "A was never down";
}

TEST(InputScriptReplay, AReachesTheTargetReadThroughTheSerialPort) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const std::vector<ReachedTarget> seen = run(rom, 12u * kFrame, script("frame 5 1 a\n"));
  const ReachedTarget* reached = reachedFrom(seen, kSerialSite);
  ASSERT_NE(reached, nullptr);
  EXPECT_EQ(reached->target, 0x008210u);
  EXPECT_EQ(reachedFrom(seen, kAutoReadSite), nullptr) << "Start was never down";
}

TEST(InputScriptReplay, AButtonIsNotSeenBeforeItsFrame) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const InputScript late = script("frame 20 1 start\n");
  EXPECT_TRUE(run(rom, 10u * kFrame, late).empty()) << "the run ended before frame 20";
  const std::vector<ReachedTarget> seen = run(rom, 30u * kFrame, late);
  ASSERT_NE(reachedFrom(seen, kAutoReadSite), nullptr);
}

TEST(InputScriptReplay, AReleasedButtonStaysReleased) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  // Start down for frames 5-6, then a pad with nothing pressed; A down from 8.
  const std::vector<ReachedTarget> seen =
      run(rom, 20u * kFrame, script("frame 5 1 start\nframe 7 1 none\nframe 8 1 a\n"));
  ASSERT_NE(reachedFrom(seen, kAutoReadSite), nullptr);
  ASSERT_NE(reachedFrom(seen, kSerialSite), nullptr);
  EXPECT_EQ(seen.size(), 2u) << "one sighting per site, however many frames the button was down";
}

TEST(InputScriptReplay, ThePortsAreNotInterchangeable) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const std::vector<ReachedTarget> seen = run(rom, 12u * kFrame, script("frame 5 2 start a\n"));
  EXPECT_TRUE(seen.empty()) << "the handler reads port 1";
}

TEST(InputScriptReplay, TwoScriptedRunsAgree) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  const InputScript s = script("frame 5 1 start\nframe 9 1 a\n");
  const std::vector<ReachedTarget> first = run(rom, 16u * kFrame, s);
  const std::vector<ReachedTarget> second = run(rom, 16u * kFrame, s);
  ASSERT_EQ(first.size(), 2u);
  ASSERT_EQ(first.size(), second.size());
  for (std::size_t i = 0; i < first.size(); ++i) EXPECT_TRUE(sameSighting(first[i], second[i])) << i;
}

TEST(InputScriptReplay, AMultitapsSocketReachesTheProgramThroughPortTwosSecondLine) {
  // The cartridge above with its auto-read test moved to $421E, port 2's second
  // line: with $4201 bit 7 at its power-on 1, a multitap in port 2 puts socket B
  // there. A down jumps through the pointer at $8100 to $8200.
  std::vector<std::uint8_t> rom = buttonDispatchImage();
  put(rom, 0x0311u, {0xADu, 0x1Eu, 0x42u,   // $8311 LDA !$421E
                     0x29u, 0x80u});        // $8314 AND #$80     A
  const auto reached = [&rom](const std::string& text) {
    return reachedFrom(run(rom, 12u * kFrame, script(text)), kAutoReadSite) != nullptr;
  };
  EXPECT_TRUE(reached("frame 0 2 multitap\nframe 5 2b a\n"));
  EXPECT_FALSE(reached("frame 0 2 multitap\n")) << "nothing pressed";
  EXPECT_FALSE(reached("frame 0 2 multitap\nframe 5 2a a\nframe 5 2c a\nframe 5 2d a\n"))
      << "socket A is on the first line, and C and D are not selected";
  EXPECT_FALSE(reached("frame 5 2 a\n")) << "a plain pad leaves the second line at 0";
  EXPECT_FALSE(reached("frame 0 1 multitap\nframe 5 1b a\n")) << "port 1's second line is $421C";
}

TEST(InputScriptReplay, TheRequestCarriesTheScriptIntoTheTree) {
  const std::vector<std::uint8_t> rom = buttonDispatchImage();
  CartridgeRequest request;
  request.rom = rom;
  request.captureSound = false;
  request.observeRun = true;
  request.runMasterCycles = 12u * kFrame;
  const CartridgeDisassembly unplayed = disassembleCartridge(request);
  // Start first, then A alone: the handler takes Start's jump before it reads
  // the serial port, so A is seen only on a frame Start is up.
  request.input = script("frame 5 1 start\nframe 9 1 a\n");
  const CartridgeDisassembly played = disassembleCartridge(request);

  const auto instructions = [](const CartridgeDisassembly& d) {
    std::size_t n = 0;
    for (const RegionListing& region : d.regions) {
      for (const Line& line : region.listing.lines) n += line.isCode ? 1u : 0u;
    }
    return n;
  };
  EXPECT_TRUE(unplayed.reached.empty());
  EXPECT_EQ(played.reached.size(), 2u);
  EXPECT_GT(instructions(played), instructions(unplayed)) << "both targets are code now";
  const std::string manifest = renderManifest(played);
  EXPECT_NE(manifest.find("reached  $00:8200 loc_008200 e=1 m=8 x=8 from $00:8318\n"), std::string::npos)
      << manifest;
  EXPECT_NE(manifest.find("reached  $00:8210 loc_008210 e=1 m=8 x=8 from $00:8342\n"), std::string::npos)
      << manifest;
}

TEST(InputScript, ADirectoryKeepsAnImagesRunUnderTheImagesOwnName) {
  EXPECT_EQ(scriptPathFor("runs", "Some Game (U) [!].sfc").generic_string(), "runs/Some Game (U) [!].snaginput");
  EXPECT_EQ(scriptPathFor("runs", "/images/plain.smc").generic_string(), "runs/plain.snaginput");
  EXPECT_EQ(scriptPathFor("a/b", "two  spaces.smc").generic_string(), "a/b/two  spaces.snaginput");
}

TEST(InputScript, ADirectoryPlaysItsDefaultForAnImageWithoutARunOfItsOwn) {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "snaggletooth_input_script_default";
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);

  // Neither file exists: the image's own path comes back, and it is not a file.
  EXPECT_EQ(scriptFor(dir, "Some Game (U).sfc"), dir / "Some Game (U).snaginput");
  EXPECT_FALSE(std::filesystem::is_regular_file(scriptFor(dir, "Some Game (U).sfc")));

  {
    std::ofstream(dir / "default.snaginput") << "frame 10 1 start\n";
  }
  EXPECT_EQ(scriptFor(dir, "Some Game (U).sfc"), dir / "default.snaginput");

  {
    std::ofstream(dir / "Some Game (U).snaginput") << "frame 20 1 a\n";
  }
  EXPECT_EQ(scriptFor(dir, "Some Game (U).sfc"), dir / "Some Game (U).snaginput");
  EXPECT_EQ(scriptFor(dir, "Other Game.smc"), dir / "default.snaginput");

  std::filesystem::remove_all(dir, ec);
}

}  // namespace
}  // namespace snaggletooth::disasm
