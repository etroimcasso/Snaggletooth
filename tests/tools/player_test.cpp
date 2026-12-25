// The player's input: the pad vocabulary, the mapping a configuration resolves to,
// its sixteen hotkeys, which port a controller takes, and the run recorded as a script; the rates a run
// is held to, the ratio the sound follows its queue at, and how the game's thread
// is scheduled. None of it opens a device — a pad's state is a value handed in, and
// the letters a pad prints are reported by whoever owns it — so every case here runs
// on every platform; the time-constraint policy is macOS's, and its case skips
// elsewhere.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "player/default_snagpad.h"
#include "player/display.h"
#include "player/pad_config.h"
#include "player/pads.h"
#include "player/sound_follow.h"
#include "player/thread_schedule.h"
#include "rom/input_script.h"

namespace snaggletooth::player {
namespace {

using disasm::InputScript;
using disasm::parseInputScript;
using disasm::writeInputScript;

PadConfig parsed(std::string_view text) {
  std::string error;
  const std::optional<PadConfig> config = parsePadConfig(text, error);
  EXPECT_TRUE(config.has_value()) << error;
  return config.value_or(PadConfig{});
}

std::string refusal(std::string_view text) {
  std::string error;
  const std::optional<PadConfig> config = parsePadConfig(text, error);
  EXPECT_FALSE(config.has_value()) << "accepted: " << text;
  return error;
}

PadConfig theDefault() { return parsed(kDefaultPadConfig); }

// The twelve key names the shipped configuration gives to buttons and the four
// the hotkey cases use, numbered as an application that owns a keyboard would
// number them. The names themselves are whoever owns the keyboard's business; what
// this pins is that each of the twelve reaches exactly one button.
const std::map<std::string, KeyId>& keyNumbers() {
  static const std::map<std::string, KeyId> kKeys{
      {"z", 0},   {"x", 1},    {"a", 2},          {"s", 3},   {"q", 4},    {"w", 5},
      {"return", 6}, {"backspace", 7}, {"up", 8}, {"down", 9}, {"left", 10}, {"right", 11},
      {"r", 12}, {"f9", 13}, {"f10", 14}, {"p", 15},
      {"l", 16}, {"=", 17}, {"-", 18}, {"keypad +", 19}, {"keypad -", 20},
      {"0", 30}, {"1", 31}, {"2", 32}, {"3", 33}, {"4", 34}, {"5", 35}, {"6", 36}, {"7", 37}, {"8", 38}, {"9", 39},
  };
  return kKeys;
}

std::optional<KeyId> numberFor(std::string_view name) {
  const auto found = keyNumbers().find(std::string(name));
  if (found == keyNumbers().end()) return std::nullopt;
  return found->second;
}

KeyboardMap defaultKeyboard() {
  std::string error;
  const std::optional<KeyboardMap> map = resolveKeyboard(theDefault(), numberFor, error);
  EXPECT_TRUE(map.has_value()) << error;
  return map.value_or(KeyboardMap{});
}

// A pad holding exactly one position.
PadInput holding(PadButton button) {
  PadInput input;
  input.press(button, true);
  return input;
}

// Which buttons a pad holds, as a sorted list of names, so a failure reads.
std::string held(const Joypad& pad) {
  std::string out;
  for (const Button button : buttons()) {
    if (!pad.holds(button)) continue;
    if (!out.empty()) out.push_back(' ');
    out.append(buttonName(button));
  }
  return out.empty() ? "nothing" : out;
}

// A port holding `pad`, or an empty port where it is nothing.
disasm::PortState portHolding(const std::optional<Joypad>& pad) {
  if (!pad) return disasm::PortState{};
  return disasm::PortState{.kind = PortKind::Pad, .pads = {pad, std::nullopt, std::nullopt, std::nullopt}};
}

// The two ports holding a pad each, or nothing.
PortsHeld padsIn(const std::optional<Joypad>& one, const std::optional<Joypad>& two) {
  return PortsHeld{.one = portHolding(one), .two = portHolding(two)};
}

// A socket: slot 0 is the port itself, 1 to 3 sockets B to D.
Socket at(JoypadPort port, std::uint8_t slot = 0) { return Socket{.port = port, .slot = slot}; }

}  // namespace

// ---- the families ------------------------------------------------------------------

TEST(PlayerPads, EveryFamilyHasAConfigSectionName) {
  ASSERT_EQ(padFamilies().size(), 6u);
  for (const PadFamily family : padFamilies()) {
    const std::string_view name = padFamilyName(family);
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(padFamilyFromName(name), family) << name;
    EXPECT_EQ(padFamilyFromName(std::string(name) + "  "), family) << "spaces around it";
  }
  // Each family by name, spelled out. The round trip above cannot see two families
  // swapping names — it reads the same table both ways, so a swap stays consistent
  // with itself — and the name is what a person writes in a section header.
  EXPECT_EQ(padFamilyName(PadFamily::Nintendo), "nintendo");
  EXPECT_EQ(padFamilyName(PadFamily::Sony), "sony");
  EXPECT_EQ(padFamilyName(PadFamily::Xbox), "xbox");
  EXPECT_EQ(padFamilyName(PadFamily::GameCube), "gamecube");
  EXPECT_EQ(padFamilyName(PadFamily::Standard), "standard");
  EXPECT_EQ(padFamilyName(PadFamily::Unknown), "unknown");
  EXPECT_FALSE(padFamilyFromName("dreamcast").has_value());
  EXPECT_FALSE(padFamilyFromName("").has_value());
}

// ---- the mapping -------------------------------------------------------------------

TEST(PlayerPads, AGamepadMapsByPositionOnEveryFamilyButOne) {
  const PadConfig config = theDefault();
  for (const PadFamily family :
       {PadFamily::Nintendo, PadFamily::Sony, PadFamily::Xbox, PadFamily::Standard,
        PadFamily::Unknown}) {
    const GamepadMap map = resolve(config, family, kAbxy);
    EXPECT_FALSE(map.unprintedLabel) << padFamilyName(family);
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::South), map)), "b") << padFamilyName(family);
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::East), map)), "a") << padFamilyName(family);
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::West), map)), "y") << padFamilyName(family);
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::North), map)), "x") << padFamilyName(family);
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::LeftShoulder), map)), "l");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::RightShoulder), map)), "r");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::Start), map)), "start");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::Back), map)), "select");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::DpadUp), map)), "up");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::DpadDown), map)), "down");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::DpadLeft), map)), "left");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::DpadRight), map)), "right");
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::Guide), map)), "nothing")
        << "nothing is bound to it";
    EXPECT_EQ(held(padFromGamepad(holding(PadButton::LeftStickClick), map)), "nothing");
  }
}

TEST(PlayerPads, TheGameCubeMapsByItsLabels) {
  // The pad prints A at south, X at east, B at west and Y at north, so reading it by
  // its letters is not the same as reading it by its positions — which is the whole
  // reason it has a section of its own.
  const GamepadMap map = resolve(theDefault(), PadFamily::GameCube, kAxby);
  EXPECT_FALSE(map.unprintedLabel);
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::South), map)), "a") << "the button printed A";
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::West), map)), "b") << "the button printed B";
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::East), map)), "x") << "the button printed X";
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::North), map)), "y") << "the button printed Y";

  PadInput triggers;
  triggers.move(PadAxis::LeftTrigger, 1.0f);
  EXPECT_EQ(held(padFromGamepad(triggers, map)), "l");
  triggers.move(PadAxis::LeftTrigger, 0.0f);
  triggers.move(PadAxis::RightTrigger, 1.0f);
  EXPECT_EQ(held(padFromGamepad(triggers, map)), "r");
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::LeftShoulder), map)), "nothing")
      << "its shoulders are not its L and R";

  // What the section does not name it takes from the one above it.
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::Start), map)), "start");
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::Back), map)), "select");
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::DpadLeft), map)), "left");
}

TEST(PlayerPads, ALabelWordOnAPadWithoutLabelsIsNothing) {
  const GamepadMap map = resolve(theDefault(), PadFamily::GameCube, kNoLabels);
  EXPECT_TRUE(map.unprintedLabel) << "the tool says so once rather than leaving them dead";
  for (const PadButton face :
       {PadButton::South, PadButton::East, PadButton::West, PadButton::North}) {
    EXPECT_EQ(held(padFromGamepad(holding(face), map)), "nothing");
  }
}

TEST(PlayerPads, TheLeftStickPastTheThresholdIsADirection) {
  const GamepadMap map = resolve(theDefault(), PadFamily::Standard, kAbxy);
  PadInput input;
  input.move(PadAxis::LeftX, 0.51f);
  EXPECT_EQ(held(padFromGamepad(input, map)), "right");
  input.move(PadAxis::LeftX, 0.49f);
  EXPECT_EQ(held(padFromGamepad(input, map)), "nothing") << "short of the threshold";
  input.move(PadAxis::LeftX, -0.51f);
  EXPECT_EQ(held(padFromGamepad(input, map)), "left");

  // The two axes answer independently, and a stick adds to the d-pad rather than
  // replacing it.
  input.move(PadAxis::LeftY, -0.51f);
  EXPECT_EQ(held(padFromGamepad(input, map)), "up left") << "Y runs positive downward";
  input.move(PadAxis::LeftX, 0.0f);
  input.move(PadAxis::LeftY, 0.51f);
  PadInput both = input;
  both.press(PadButton::DpadRight, true);
  EXPECT_EQ(held(padFromGamepad(both, map)), "down right");
}

// ---- the keyboard ------------------------------------------------------------------

TEST(PlayerPads, TheKeyboardDefaultMapsTheSnesLayoutByPosition) {
  const KeyboardMap map = defaultKeyboard();
  EXPECT_EQ(map.port, at(JoypadPort::One));
  const std::map<std::string, std::string> expected{
      {"z", "b"},   {"x", "a"},           {"a", "y"},    {"s", "x"},
      {"q", "l"},   {"w", "r"},           {"return", "start"}, {"backspace", "select"},
      {"up", "up"}, {"down", "down"},     {"left", "left"},    {"right", "right"},
  };
  for (const auto& [name, button] : expected) {
    const KeyId key = keyNumbers().at(name);
    const KeyId one[1] = {key};
    EXPECT_EQ(held(padFromKeyboard(one, map)), button) << name;
  }
}

TEST(PlayerPads, KeysHeldTogetherAreAllPressed) {
  const KeyboardMap map = defaultKeyboard();
  const KeyId down[3] = {keyNumbers().at("right"), keyNumbers().at("z"),
                         keyNumbers().at("return")};
  EXPECT_EQ(held(padFromKeyboard(down, map)), "b start right");
}

TEST(PlayerPads, TheKeyboardAndAPadShareAPort) {
  const KeyboardMap keys = defaultKeyboard();
  const GamepadMap pad = resolve(theDefault(), PadFamily::Standard, kAbxy);
  const KeyId down[1] = {keyNumbers().at("z")};
  const Joypad together =
      either(padFromKeyboard(down, keys), padFromGamepad(holding(PadButton::East), pad));
  EXPECT_EQ(held(together), "b a") << "a hand on each is one player";
}

TEST(PlayerPads, AKeyHeldWithAModifierIsNotThatKey) {
  const KeyboardMap map = defaultKeyboard();
  // The keyboard's eight modifier keys, numbered past every key the mapping names.
  const KeyId modifiers[8] = {100, 101, 102, 103, 104, 105, 106, 107};
  const KeyId enter = keyNumbers().at("return");
  const KeyId alone[1] = {enter};
  EXPECT_EQ(held(padFromKeyboard(alone, map, modifiers)), "start");
  for (const KeyId modifier : modifiers) {
    const KeyId chord[2] = {modifier, enter};
    EXPECT_EQ(held(padFromKeyboard(chord, map, modifiers)), "nothing") << "modifier " << modifier;
    const KeyId beside[3] = {enter, keyNumbers().at("right"), modifier};
    EXPECT_EQ(held(padFromKeyboard(beside, map, modifiers)), "nothing") << "modifier " << modifier;
    // The form with no modifiers to name reads every key as itself.
    EXPECT_EQ(held(padFromKeyboard(chord, map)), "start") << "modifier " << modifier;
    EXPECT_EQ(held(padFromKeyboard(chord, map, {})), "start") << "modifier " << modifier;
  }

  // A modifier key the mapping gives to a button is that button and makes no chord.
  KeyboardMap shifted = map;
  shifted.keys[static_cast<std::size_t>(Button::Select)].assign(1u, modifiers[2]);
  const KeyId select[1] = {modifiers[2]};
  EXPECT_EQ(held(padFromKeyboard(select, shifted, modifiers)), "select");
  const KeyId both[2] = {modifiers[2], enter};
  EXPECT_EQ(held(padFromKeyboard(both, shifted, modifiers)), "select start");
  // Another modifier held beside them, one that is no button, is a chord again.
  const KeyId three[3] = {modifiers[2], enter, modifiers[5]};
  EXPECT_EQ(held(padFromKeyboard(three, shifted, modifiers)), "nothing");
}

// ---- the ports ---------------------------------------------------------------------

TEST(PlayerPads, ThePortsFillAsPadsArePluggedIn) {
  PortAssignment ports;
  EXPECT_EQ(ports.plug(10, PortChoice::Auto), at(JoypadPort::One));
  EXPECT_EQ(ports.plug(20, PortChoice::Auto), at(JoypadPort::Two));
  EXPECT_FALSE(ports.plug(30, PortChoice::Auto).has_value()) << "a third is left idle";
  EXPECT_EQ(ports.on(at(JoypadPort::One)), 10);
  EXPECT_EQ(ports.on(at(JoypadPort::Two)), 20);

  ports.unplug(20);
  EXPECT_FALSE(ports.on(at(JoypadPort::Two)).has_value());
  EXPECT_EQ(ports.plug(30, PortChoice::Auto), at(JoypadPort::Two))
      << "the next takes the port that came free, not the one still held";
  EXPECT_EQ(ports.on(at(JoypadPort::One)), 10);
}

TEST(PlayerPads, APinnedPortIsTakenBeforeAnAutoOne) {
  PortAssignment ports;
  EXPECT_EQ(ports.plug(10, PortChoice::Two), at(JoypadPort::Two)) << "even as the first in";
  EXPECT_EQ(ports.plug(20, PortChoice::Auto), at(JoypadPort::One));
  EXPECT_FALSE(ports.plug(30, PortChoice::Two).has_value()) << "its port is taken";
  EXPECT_EQ(ports.plug(10, PortChoice::Two), at(JoypadPort::Two)) << "one already in keeps its port";
}

TEST(PlayerPads, EveryPortChoiceReadsAndWritesItsName) {
  const std::pair<PortChoice, std::string> named[] = {
      {PortChoice::Auto, "auto"}, {PortChoice::One, "1"},  {PortChoice::Two, "2"},
      {PortChoice::OneB, "1b"},   {PortChoice::OneC, "1c"}, {PortChoice::OneD, "1d"},
      {PortChoice::TwoB, "2b"},   {PortChoice::TwoC, "2c"}, {PortChoice::TwoD, "2d"},
  };
  for (const auto& [choice, name] : named) {
    EXPECT_EQ(portChoiceName(choice), name);
    EXPECT_EQ(portChoiceFromName(name), choice) << name;
  }
  EXPECT_EQ(portChoiceFromName("1a"), PortChoice::One) << "socket A is the port itself";
  EXPECT_EQ(portChoiceFromName("2A"), PortChoice::Two);
  EXPECT_EQ(portChoiceFromName(" 2D "), PortChoice::TwoD) << "any case, spaces trimmed";
  EXPECT_EQ(portChoiceFromName("AUTO"), PortChoice::Auto);
  for (const char* word : {"", "0", "3", "1e", "2ab", "a", "both"}) {
    EXPECT_FALSE(portChoiceFromName(word).has_value()) << word;
  }

  EXPECT_EQ(pinnedSocket(PortChoice::Auto), std::nullopt);
  EXPECT_EQ(pinnedSocket(PortChoice::One), at(JoypadPort::One));
  EXPECT_EQ(pinnedSocket(PortChoice::OneD), at(JoypadPort::One, 3));
  EXPECT_EQ(pinnedSocket(PortChoice::TwoB), at(JoypadPort::Two, 1));
  EXPECT_EQ(socketName(at(JoypadPort::One)), "1");
  EXPECT_EQ(socketName(at(JoypadPort::Two)), "2");
  EXPECT_EQ(socketName(at(JoypadPort::Two, 2)), "2c");
  EXPECT_EQ(socketName(at(JoypadPort::One, 1)), "1b");

  const std::pair<PortSetting, std::string> kinds[] = {
      {PortSetting::Automatic, "automatic"},
      {PortSetting::Controller, "controller"},
      {PortSetting::Multitap, "multitap"},
      {PortSetting::None, "none"},
  };
  for (const auto& [kind, name] : kinds) {
    EXPECT_EQ(portSettingName(kind), name);
    EXPECT_EQ(portSettingFromName(name), kind) << name;
  }
  EXPECT_EQ(portSettingFromName("Multitap"), PortSetting::Multitap);
  EXPECT_FALSE(portSettingFromName("auto").has_value());
}

TEST(PlayerPads, AMultitapsSocketsFillInOrderAfterPortOne) {
  PortAssignment ports;
  ports.setKinds({PortSetting::Automatic, PortSetting::Multitap});
  EXPECT_EQ(ports.plug(10, PortChoice::Auto), at(JoypadPort::One));
  EXPECT_EQ(ports.plug(20, PortChoice::Auto), at(JoypadPort::Two, 0));
  EXPECT_EQ(ports.plug(30, PortChoice::Auto), at(JoypadPort::Two, 1));
  EXPECT_EQ(ports.plug(40, PortChoice::Auto), at(JoypadPort::Two, 2));
  EXPECT_EQ(ports.plug(50, PortChoice::Auto), at(JoypadPort::Two, 3));
  EXPECT_FALSE(ports.plug(60, PortChoice::Auto).has_value()) << "a sixth is left idle";
  EXPECT_EQ(ports.on(at(JoypadPort::Two, 2)), 40);
  EXPECT_EQ(ports.socketOf(50), at(JoypadPort::Two, 3));
  EXPECT_FALSE(ports.socketOf(60).has_value());
  EXPECT_FALSE(ports.on(at(JoypadPort::One, 1)).has_value()) << "port 1 holds no multitap";

  ports.unplug(30);
  EXPECT_FALSE(ports.on(at(JoypadPort::Two, 1)).has_value());
  EXPECT_EQ(ports.plug(70, PortChoice::Auto), at(JoypadPort::Two, 1)) << "the next takes the socket that came free";

  PortAssignment both;
  both.setKinds({PortSetting::Multitap, PortSetting::Multitap});
  for (int pad = 0; pad < 8; ++pad) {
    const Socket expected = at(pad < 4 ? JoypadPort::One : JoypadPort::Two, static_cast<std::uint8_t>(pad % 4));
    EXPECT_EQ(both.plug(pad, PortChoice::Auto), expected) << pad;
  }
  EXPECT_FALSE(both.plug(8, PortChoice::Auto).has_value()) << "eight with two multitaps";

  PortAssignment none;
  none.setKinds({PortSetting::None, PortSetting::Controller});
  EXPECT_EQ(none.plug(1, PortChoice::Auto), at(JoypadPort::Two)) << "an empty port offers no socket";
  EXPECT_FALSE(none.plug(2, PortChoice::One).has_value());
}

TEST(PlayerPads, APinnedSocketWaitsForItsMultitap) {
  PortAssignment ports;
  EXPECT_FALSE(ports.plug(10, PortChoice::TwoC).has_value()) << "socket C is not there: no multitap";
  EXPECT_EQ(ports.plug(20, PortChoice::Auto), at(JoypadPort::One)) << "the idle one holds nothing";
  EXPECT_EQ(ports.plug(30, PortChoice::Two), at(JoypadPort::Two)) << "a plain 2 is the port";
  EXPECT_FALSE(ports.socketOf(10).has_value());
  ports.setKinds({PortSetting::Automatic, PortSetting::Multitap});
  EXPECT_EQ(ports.socketOf(10), at(JoypadPort::Two, 2)) << "seated once the multitap is in";
  EXPECT_EQ(ports.socketOf(30), at(JoypadPort::Two, 0)) << "a plain 2 is the multitap's socket A";
  EXPECT_FALSE(ports.plug(40, PortChoice::TwoC).has_value()) << "its socket is taken";
  EXPECT_EQ(ports.plug(10, PortChoice::TwoC), at(JoypadPort::Two, 2)) << "one already in keeps its socket";
}

TEST(PlayerPads, AKindChangeReseatsEveryControllerInArrivalOrder) {
  PortAssignment ports;
  EXPECT_EQ(ports.plug(10, PortChoice::Auto), at(JoypadPort::One));
  EXPECT_EQ(ports.plug(20, PortChoice::Auto), at(JoypadPort::Two));
  EXPECT_FALSE(ports.plug(30, PortChoice::Auto).has_value());
  EXPECT_FALSE(ports.plug(40, PortChoice::Auto).has_value());

  // A multitap appears in port 2: the two idle ones take sockets, in the order they arrived.
  ports.setKinds({PortSetting::Automatic, PortSetting::Multitap});
  EXPECT_EQ(ports.socketOf(10), at(JoypadPort::One));
  EXPECT_EQ(ports.socketOf(20), at(JoypadPort::Two, 0));
  EXPECT_EQ(ports.socketOf(30), at(JoypadPort::Two, 1));
  EXPECT_EQ(ports.socketOf(40), at(JoypadPort::Two, 2));

  // Port 1 is set to hold nothing: its controller moves to the first socket free.
  ports.setKinds({PortSetting::None, PortSetting::Multitap});
  EXPECT_EQ(ports.socketOf(10), at(JoypadPort::Two, 0));
  EXPECT_EQ(ports.socketOf(20), at(JoypadPort::Two, 1));
  EXPECT_EQ(ports.socketOf(30), at(JoypadPort::Two, 2));
  EXPECT_EQ(ports.socketOf(40), at(JoypadPort::Two, 3));

  // The multitap goes: one socket is left, and the rest wait, idle.
  ports.setKinds({PortSetting::Automatic, PortSetting::Controller});
  EXPECT_EQ(ports.socketOf(10), at(JoypadPort::One));
  EXPECT_EQ(ports.socketOf(20), at(JoypadPort::Two));
  EXPECT_FALSE(ports.socketOf(30).has_value());
  EXPECT_FALSE(ports.socketOf(40).has_value());
  EXPECT_EQ(ports.kinds(), (std::array<PortSetting, 2>{PortSetting::Automatic, PortSetting::Controller}));
}

TEST(PlayerPads, WhatAPortHoldsUnderEachKind) {
  const Joypad b{.b = true};
  const Joypad start{.start = true};
  const std::array<std::optional<Joypad>, 4> nothing{};
  const std::array<std::optional<Joypad>, 4> first{b, std::nullopt, std::nullopt, std::nullopt};
  const std::array<std::optional<Joypad>, 4> twoOf{std::nullopt, start, std::nullopt, b};

  EXPECT_EQ(portState(PortSetting::Automatic, nothing), disasm::PortState{}) << "nothing drives it: empty";
  EXPECT_EQ(portState(PortSetting::Automatic, first), portHolding(b));
  EXPECT_EQ(portState(PortSetting::Automatic, twoOf), disasm::PortState{}) << "only slot 0 counts";

  EXPECT_EQ(portState(PortSetting::Controller, nothing), portHolding(Joypad{})) << "a pad, nothing pressed";
  EXPECT_EQ(portState(PortSetting::Controller, first), portHolding(b));

  EXPECT_EQ(portState(PortSetting::None, nothing), disasm::PortState{});
  EXPECT_EQ(portState(PortSetting::None, first), disasm::PortState{}) << "whatever is plugged in";

  EXPECT_EQ(portState(PortSetting::Multitap, nothing), (disasm::PortState{.kind = PortKind::Multitap, .pads = {}}));
  EXPECT_EQ(portState(PortSetting::Multitap, twoOf), (disasm::PortState{.kind = PortKind::Multitap, .pads = twoOf}));
  EXPECT_EQ(portState(PortSetting::Multitap, first), (disasm::PortState{.kind = PortKind::Multitap, .pads = first}));
}

// ---- the configuration -------------------------------------------------------------

// What the file on disk says and what was built into the binary from it, compared —
// which is what says the build read the file it claims to have read, and would catch
// a stale copy, a truncated read or the wrong file entirely.
//
// The comparison is of CONTENT, with line endings set aside, because the endings
// belong to whoever checked the file out rather than to the file: a checkout that
// converts them leaves the build and the repository disagreeing about nothing, on
// one platform, over a difference no reader of the configuration can observe.
// `.gitattributes` asks for the file verbatim so a fresh clone is consistent, but
// this case does not lean on that having been honored.
TEST(PlayerConfig, TheDefaultConfigParsesAndIsTheEmbeddedText) {
  const auto lines = [](std::string text) {
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
  };
  const std::string onDisk = [] {
    std::string text;
    std::ifstream in(std::string(SNAGGLETOOTH_SOURCE_DIR) + "/tools/player/default.snagpad",
                     std::ios::binary);
    EXPECT_TRUE(in.good()) << "the shipped configuration is missing";
    text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return text;
  }();
  EXPECT_FALSE(onDisk.empty());
  EXPECT_EQ(lines(onDisk), lines(std::string(kDefaultPadConfig)))
      << "the file and the built-in default say the same thing";
  std::string error;
  EXPECT_TRUE(parsePadConfig(onDisk, error).has_value()) << error;
  EXPECT_TRUE(parsePadConfig(kDefaultPadConfig, error).has_value()) << error;
}

TEST(PlayerConfig, AConfigReadsSectionsCommentsAndLists) {
  const PadConfig config = parsed(
      "# a comment\n"
      "\n"
      "[GamePad]          # read in any case\n"
      "port = AUTO\n"
      "b = South\n"
      "a = east\n"
      "y = west\n"
      "x = north\n"
      "l = left shoulder\n"
      "r = right shoulder\n"
      "start = start\n"
      "select = back\n"
      "up = dpad up,  left  stick  up\n"
      "down = dpad down\n"
      "left = dpad left\n"
      "right = dpad right\n");
  EXPECT_TRUE(config.hasGamepad);
  EXPECT_FALSE(config.hasKeyboard);
  const GamepadMap map = resolve(config, PadFamily::Standard, kAbxy);
  EXPECT_EQ(map.port, PortChoice::Auto);
  EXPECT_EQ(map.sourcesFor(Button::Up).size(), 2u) << "a comma-separated list, spaces collapsed";
  PadInput stick;
  stick.move(PadAxis::LeftY, -1.0f);
  EXPECT_EQ(held(padFromGamepad(stick, map)), "up");
}

TEST(PlayerConfig, AFamilySectionOverridesKeyByKey) {
  PadConfig config = parsed(
      "[gamepad sony]\n"
      "port = 2\n"
      "b = east\n");
  fillFrom(config, theDefault());

  const GamepadMap sony = resolve(config, PadFamily::Sony, kAbxy);
  EXPECT_EQ(sony.port, PortChoice::Two);
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::East), sony)), "b a")
      << "east now holds B as well, and still holds A from the section above";
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::South), sony)), "nothing")
      << "b was replaced, not added to";
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::North), sony)), "x") << "every other key stands";

  const GamepadMap xbox = resolve(config, PadFamily::Xbox, kAbxy);
  EXPECT_EQ(xbox.port, PortChoice::Auto);
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::South), xbox)), "b") << "untouched by it";
}

TEST(PlayerConfig, AConfigOmittingASectionTakesTheDefaults) {
  PadConfig config = parsed("[gamepad sony]\nport = 2\n");
  EXPECT_FALSE(config.hasKeyboard);
  EXPECT_FALSE(config.hasGamepad);
  fillFrom(config, theDefault());
  EXPECT_TRUE(config.hasKeyboard);
  EXPECT_TRUE(config.hasGamepad);

  const GamepadMap map = resolve(config, PadFamily::Sony, kAbxy);
  EXPECT_EQ(map.port, PortChoice::Two);
  EXPECT_EQ(held(padFromGamepad(holding(PadButton::South), map)), "b");
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(config, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  const KeyId one[1] = {keyNumbers().at("z")};
  EXPECT_EQ(held(padFromKeyboard(one, *keys)), "b");
}

TEST(PlayerConfig, AConfigRefusesWhatItCannotRead) {
  const std::string whole =
      "[gamepad]\nport = auto\nb = south\na = east\ny = west\nx = north\n"
      "l = left shoulder\nr = right shoulder\nstart = start\nselect = back\n"
      "up = dpad up\ndown = dpad down\nleft = dpad left\nright = dpad right\n";

  EXPECT_NE(refusal("[mouse]\n").find("not a section"), std::string::npos);
  EXPECT_NE(refusal("[gamepad dreamcast]\n").find("not a pad family"), std::string::npos);
  EXPECT_NE(refusal(whole + "trigger = south\n").find("not a button of the machine"),
            std::string::npos);
  EXPECT_NE(refusal(whole + "b = east\n").find("given twice"), std::string::npos);
  EXPECT_NE(refusal("[gamepad]\nb =\n").find("given nothing"), std::string::npos);
  EXPECT_NE(refusal("[gamepad]\nb = elbow\n").find("not a place on a pad"), std::string::npos);
  EXPECT_NE(refusal("[gamepad]\nport = 3\n").find("not a port"), std::string::npos);
  EXPECT_NE(refusal("[keyboard]\nport = auto\n").find("never auto"), std::string::npos);
  EXPECT_NE(refusal("[hotkeys]\nquit = escape\n").find("not a hotkey; they are `reset`, `pause`, `save state`"),
            std::string::npos);
  EXPECT_NE(refusal("[hotkeys]\nreset =\n").find("given nothing"), std::string::npos);
  EXPECT_NE(refusal("[hotkeys]\nreset = f5\nreset = f6\n").find("given twice"), std::string::npos);
  EXPECT_NE(refusal("[hotkeys]\nreset = f5,\n").find("empty key"), std::string::npos);
  EXPECT_NE(refusal("[gamepad]\nb = south\n").find("does not say what holds"), std::string::npos)
      << "a plain section is the whole mapping, not a patch";
  EXPECT_NE(refusal(whole + whole).find("given twice"), std::string::npos);
  EXPECT_NE(refusal("b = south\n").find("before any section"), std::string::npos);
  EXPECT_NE(refusal("[gamepad]\nnonsense\n").find("`[section]` header or `key = value`"),
            std::string::npos);
  EXPECT_EQ(refusal("[mouse]\n").find("line 1"), 0u) << "the error names the line";

  const std::string pinned =
      "[keyboard]\nport = 2\nb = z\na = x\ny = a\nx = s\nl = q\nr = w\n"
      "start = return\nselect = backspace\nup = up\ndown = down\nleft = left\nright = right\n"
      "[gamepad sony]\nport = 2\n";
  EXPECT_NE(refusal(pinned).find("both pinned to port 2"), std::string::npos);
}

TEST(PlayerConfig, AKeyTheKeyboardDoesNotHaveIsRefusedWhenItIsResolved) {
  PadConfig config = parsed(
      "[keyboard]\nport = 1\nb = nonesuch\na = x\ny = a\nx = s\nl = q\nr = w\n"
      "start = return\nselect = backspace\nup = up\ndown = down\nleft = left\nright = right\n");
  fillFrom(config, theDefault());
  std::string error;
  EXPECT_FALSE(resolveKeyboard(config, numberFor, error).has_value());
  EXPECT_NE(error.find("nonesuch"), std::string::npos) << error;
}

// ---- the hotkeys -------------------------------------------------------------------

TEST(PlayerConfig, TheShippedResetChordIsCommandOnAMacAndControlElsewhereAndNeverBoth) {
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(theDefault(), numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  const KeyId r = keyNumbers().at("r");

  const std::optional<HotkeyMap> mac =
      resolveHotkeys(theDefault(), *keys, KeyboardKind::Mac, numberFor, error);
  ASSERT_TRUE(mac.has_value()) << error;
  const std::vector<Chord> command = {Chord{.modifiers = kModifierCmd, .key = r}};
  EXPECT_EQ(mac->of(Hotkey::Reset), command);
  EXPECT_TRUE(pressed(mac->of(Hotkey::Reset), r, kModifierCmd));
  EXPECT_FALSE(pressed(mac->of(Hotkey::Reset), r, kModifierCtrl)) << "Control and R is not a Mac's reset";

  const std::optional<HotkeyMap> other =
      resolveHotkeys(theDefault(), *keys, KeyboardKind::Other, numberFor, error);
  ASSERT_TRUE(other.has_value()) << error;
  const std::vector<Chord> control = {Chord{.modifiers = kModifierCtrl, .key = r}};
  EXPECT_EQ(other->of(Hotkey::Reset), control);
  EXPECT_TRUE(pressed(other->of(Hotkey::Reset), r, kModifierCtrl));
  EXPECT_FALSE(pressed(other->of(Hotkey::Reset), r, kModifierCmd)) << "nor the Windows key and R anyone else's";
}

TEST(PlayerConfig, CmdOrCtrlKeepsTheModifiersWrittenBesideIt) {
  PadConfig config = parsed("[hotkeys]\nreset = shift+CmdOrCtrl+r, cmd+f9\n");
  fillFrom(config, theDefault());
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(config, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  const std::optional<HotkeyMap> other =
      resolveHotkeys(config, *keys, KeyboardKind::Other, numberFor, error);
  ASSERT_TRUE(other.has_value()) << error;
  const std::vector<Chord> resolved = {
      Chord{.modifiers = static_cast<std::uint8_t>(kModifierShift | kModifierCtrl),
            .key = keyNumbers().at("r")},
      Chord{.modifiers = kModifierCmd, .key = keyNumbers().at("f9")}};  // a plain `cmd` stays Command
  EXPECT_EQ(other->of(Hotkey::Reset), resolved);
}

TEST(PlayerConfig, AChordIsPressedByExactlyItsModifiers) {
  const KeyId r = keyNumbers().at("r");
  const std::vector<Chord> chords = {Chord{.modifiers = kModifierCmd, .key = r},
                                     Chord{.modifiers = kModifierCtrl, .key = r}};
  EXPECT_TRUE(pressed(chords, r, kModifierCmd));
  EXPECT_TRUE(pressed(chords, r, kModifierCtrl));
  EXPECT_FALSE(pressed(chords, r, 0u)) << "the key alone is not the chord";
  EXPECT_FALSE(pressed(chords, r, static_cast<std::uint8_t>(kModifierCmd | kModifierShift)))
      << "nor is the chord with another modifier held";
  EXPECT_FALSE(pressed(chords, keyNumbers().at("z"), kModifierCmd)) << "nor another key";
}

TEST(PlayerConfig, AChordReadsItsModifiersInAnyCaseAndOrder) {
  const PadConfig config = parsed("[hotkeys]\nreset = Shift + CTRL+f9, f10, alt+cmd+r\n");
  const std::vector<ChordName> read = {
      ChordName{.modifiers = static_cast<std::uint8_t>(kModifierShift | kModifierCtrl), .key = "f9"},
      ChordName{.modifiers = 0u, .key = "f10"},
      ChordName{.modifiers = static_cast<std::uint8_t>(kModifierAlt | kModifierCmd), .key = "r"}};
  EXPECT_EQ(config.hotkeys.of(Hotkey::Reset), read);

  // A word that is not a modifier begins the key's name, so a key named with a `+`
  // of its own still reads, and a modifier nobody has is a key nobody has.
  const PadConfig keypad = parsed("[hotkeys]\nreset = ctrl+keypad +\n");
  const std::vector<ChordName> plus = {ChordName{.modifiers = kModifierCtrl, .key = "keypad +"}};
  EXPECT_EQ(keypad.hotkeys.of(Hotkey::Reset), plus);
  EXPECT_EQ(parsed("[hotkeys]\nreset = hyper+r\n").hotkeys.of(Hotkey::Reset)[0].key, "hyper+r");
}

TEST(PlayerConfig, AHotkeyAFileDoesNotNameComesFromTheDefault) {
  // A file written before the section had a key carries it empty, and still has a
  // reset button; one that names the key has its own, and as many as it lists.
  PadConfig silent = parsed("[hotkeys]\n");
  EXPECT_TRUE(silent.hotkeys.of(Hotkey::Reset).empty());
  fillFrom(silent, theDefault());
  EXPECT_EQ(silent.hotkeys.of(Hotkey::Reset), theDefault().hotkeys.of(Hotkey::Reset));
  EXPECT_EQ(silent.hotkeys.of(Hotkey::Reset).size(), 1u);

  PadConfig named = parsed("[HotKeys]\nReset = f9\n");
  fillFrom(named, theDefault());
  const std::vector<ChordName> own = {ChordName{.modifiers = 0u, .key = "f9"}};
  EXPECT_EQ(named.hotkeys.of(Hotkey::Reset), own);
}

TEST(PlayerConfig, AHotkeyIsRefusedWhenTheKeyboardDoesNotHaveItOrAButtonAlreadyDoes) {
  PadConfig unknown = parsed("[hotkeys]\nreset = cmd+nonesuch\n");
  fillFrom(unknown, theDefault());
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(unknown, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  EXPECT_FALSE(resolveHotkeys(unknown, *keys, KeyboardKind::Mac, numberFor, error).has_value());
  EXPECT_NE(error.find("nonesuch"), std::string::npos) << error;

  // `z` holds B in the shipped keyboard section; alone, one press would do both.
  // Inside a chord it is a different press, and stands.
  PadConfig shared = parsed("[hotkeys]\nreset = z\n");
  fillFrom(shared, theDefault());
  error.clear();
  EXPECT_FALSE(resolveHotkeys(shared, *keys, KeyboardKind::Mac, numberFor, error).has_value());
  EXPECT_NE(error.find("`z` is the reset hotkey and holds b"), std::string::npos) << error;

  PadConfig chorded = parsed("[hotkeys]\nreset = ctrl+z\n");
  fillFrom(chorded, theDefault());
  EXPECT_TRUE(resolveHotkeys(chorded, *keys, KeyboardKind::Mac, numberFor, error).has_value()) << error;
}

TEST(PlayerConfig, TheShippedPauseChordIsCommandOnAMacAndControlElsewhereAndNeverBoth) {
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(theDefault(), numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  const KeyId p = keyNumbers().at("p");
  const std::optional<HotkeyMap> mac = resolveHotkeys(theDefault(), *keys, KeyboardKind::Mac, numberFor, error);
  ASSERT_TRUE(mac.has_value()) << error;
  EXPECT_EQ(mac->of(Hotkey::Pause), (std::vector<Chord>{Chord{.modifiers = kModifierCmd, .key = p}}));
  EXPECT_FALSE(pressed(mac->of(Hotkey::Pause), p, kModifierCtrl)) << "Control and P is not a Mac's pause";
  const std::optional<HotkeyMap> other =
      resolveHotkeys(theDefault(), *keys, KeyboardKind::Other, numberFor, error);
  ASSERT_TRUE(other.has_value()) << error;
  EXPECT_EQ(other->of(Hotkey::Pause), (std::vector<Chord>{Chord{.modifiers = kModifierCtrl, .key = p}}));
  EXPECT_FALSE(pressed(other->of(Hotkey::Pause), p, kModifierCmd)) << "nor the Windows key and P anyone else's";
}

TEST(PlayerConfig, APauseChordAFileDoesNotNameComesFromTheDefault) {
  PadConfig silent = parsed("[hotkeys]\n");
  EXPECT_TRUE(silent.hotkeys.of(Hotkey::Pause).empty());
  fillFrom(silent, theDefault());
  EXPECT_EQ(silent.hotkeys.of(Hotkey::Pause), theDefault().hotkeys.of(Hotkey::Pause));
  EXPECT_EQ(silent.hotkeys.of(Hotkey::Pause).size(), 1u);
  // A file that names only `reset` keeps its own reset and takes the shipped pause.
  PadConfig resetOnly = parsed("[hotkeys]\nreset = f9\n");
  fillFrom(resetOnly, theDefault());
  EXPECT_EQ(resetOnly.hotkeys.of(Hotkey::Reset), (std::vector<ChordName>{ChordName{.modifiers = 0u, .key = "f9"}}));
  EXPECT_EQ(resetOnly.hotkeys.of(Hotkey::Pause), theDefault().hotkeys.of(Hotkey::Pause));
  // And one that names only `pause` keeps the shipped reset.
  PadConfig pauseOnly = parsed("[hotkeys]\npause = f10\n");
  fillFrom(pauseOnly, theDefault());
  EXPECT_EQ(pauseOnly.hotkeys.of(Hotkey::Pause), (std::vector<ChordName>{ChordName{.modifiers = 0u, .key = "f10"}}));
  EXPECT_EQ(pauseOnly.hotkeys.of(Hotkey::Reset), theDefault().hotkeys.of(Hotkey::Reset));
}

TEST(PlayerConfig, APauseChordGivenTwiceIsRefused) {
  EXPECT_NE(refusal("[hotkeys]\npause = f9\npause = f10\n").find("`pause` is given twice"), std::string::npos);
}

TEST(PlayerConfig, OneChordGivenToBothHotkeysIsRefusedNamingBoth) {
  PadConfig both = parsed("[hotkeys]\nreset = cmdorctrl+r\npause = shift+f9, cmdorctrl+r\n");
  fillFrom(both, theDefault());
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(both, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  EXPECT_FALSE(resolveHotkeys(both, *keys, KeyboardKind::Mac, numberFor, error).has_value());
  EXPECT_EQ(error, "`cmdorctrl+r` is both reset and pause");
  // `cmd+r` and `ctrl+r` are two chords on any one keyboard.
  PadConfig apart = parsed("[hotkeys]\nreset = cmd+r\npause = ctrl+r\n");
  fillFrom(apart, theDefault());
  EXPECT_TRUE(resolveHotkeys(apart, *keys, KeyboardKind::Mac, numberFor, error).has_value()) << error;
  // An unchorded pause key a button holds is refused as reset's is.
  PadConfig shared = parsed("[hotkeys]\npause = z\n");
  fillFrom(shared, theDefault());
  EXPECT_FALSE(resolveHotkeys(shared, *keys, KeyboardKind::Mac, numberFor, error).has_value());
  EXPECT_NE(error.find("`z` is the pause hotkey and holds b"), std::string::npos) << error;
}

// The sixteen hotkeys, their words in the file and their rows' labels, and the
// slot each slot hotkey chooses.
TEST(PlayerConfig, TheSixteenHotkeysHaveTheirWordsTitlesAndSlots) {
  ASSERT_EQ(allHotkeys().size(), kHotkeyCount);
  EXPECT_EQ(kHotkeyCount, 16u);
  EXPECT_EQ(allHotkeys().front(), Hotkey::Reset);
  EXPECT_EQ(allHotkeys().back(), Hotkey::Slot10);
  EXPECT_EQ(hotkeyName(Hotkey::SaveState), "save state");
  EXPECT_EQ(hotkeyName(Hotkey::PreviousSlot), "previous slot");
  EXPECT_EQ(hotkeyName(Hotkey::Slot10), "slot 10");
  EXPECT_EQ(hotkeyTitle(Hotkey::LoadState), "Load State:");
  EXPECT_EQ(hotkeyTitle(Hotkey::NextSlot), "Next Slot:");
  EXPECT_EQ(hotkeyTitle(Hotkey::Slot1), "Slot 1:");
  for (const Hotkey hotkey : allHotkeys()) EXPECT_EQ(hotkeyOfName(hotkeyName(hotkey)), hotkey);
  EXPECT_EQ(hotkeyOfName("Save State"), Hotkey::SaveState) << "in any case";
  EXPECT_FALSE(hotkeyOfName("slot 11").has_value());
  EXPECT_FALSE(hotkeyOfName("savestate").has_value());
  EXPECT_EQ(slotOf(Hotkey::Slot1), 1u);
  EXPECT_EQ(slotOf(Hotkey::Slot7), 7u);
  EXPECT_EQ(slotOf(Hotkey::Slot10), 10u);
  EXPECT_FALSE(slotOf(Hotkey::SaveState).has_value());
  EXPECT_FALSE(slotOf(Hotkey::NextSlot).has_value());
}

// Every shipped chord, on both keyboards: the state's two, the slot steps on the
// main row's `=` and `-` keys and the keypad's `+` and `-`, and a digit a slot,
// `0` the tenth.
TEST(PlayerConfig, TheShippedStateChordsAreCommandOnAMacAndControlElsewhere) {
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(theDefault(), numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  for (const KeyboardKind kind : {KeyboardKind::Mac, KeyboardKind::Other}) {
    const std::uint8_t held = kind == KeyboardKind::Mac ? kModifierCmd : kModifierCtrl;
    const std::optional<HotkeyMap> map = resolveHotkeys(theDefault(), *keys, kind, numberFor, error);
    ASSERT_TRUE(map.has_value()) << error;
    const auto chords = [&](std::initializer_list<const char*> named) {
      std::vector<Chord> out;
      for (const char* name : named) out.push_back(Chord{.modifiers = held, .key = keyNumbers().at(name)});
      return out;
    };
    EXPECT_EQ(map->of(Hotkey::SaveState), chords({"s"}));
    EXPECT_EQ(map->of(Hotkey::LoadState), chords({"l"}));
    EXPECT_EQ(map->of(Hotkey::NextSlot), chords({"=", "keypad +"}));
    EXPECT_EQ(map->of(Hotkey::PreviousSlot), chords({"-", "keypad -"}));
    for (unsigned slot = 1; slot <= 9u; ++slot) {
      const Hotkey hotkey = static_cast<Hotkey>(static_cast<unsigned>(Hotkey::Slot1) + slot - 1u);
      EXPECT_EQ(map->of(hotkey), chords({std::to_string(slot).c_str()})) << slot;
    }
    EXPECT_EQ(map->of(Hotkey::Slot10), chords({"0"}));
  }
  // The keypad's key is named with a `+` of its own, and still reads as one key.
  EXPECT_EQ(theDefault().hotkeys.of(Hotkey::NextSlot)[1],
            (ChordName{.modifiers = kModifierCmdOrCtrl, .key = "keypad +"}));
}

// A file that names one hotkey keeps its own chord for it and takes the other
// fifteen from the shipped mapping.
TEST(PlayerConfig, EveryHotkeyAFileDoesNotNameComesFromTheDefault) {
  PadConfig own = parsed("[hotkeys]\nslot 10 = f9\n");
  for (const Hotkey hotkey : allHotkeys()) EXPECT_EQ(own.hotkeys.isGiven(hotkey), hotkey == Hotkey::Slot10);
  fillFrom(own, theDefault());
  for (const Hotkey hotkey : allHotkeys()) {
    EXPECT_TRUE(own.hotkeys.isGiven(hotkey)) << hotkeyName(hotkey);
    if (hotkey == Hotkey::Slot10) continue;
    EXPECT_EQ(own.hotkeys.of(hotkey), theDefault().hotkeys.of(hotkey)) << hotkeyName(hotkey);
  }
  EXPECT_EQ(own.hotkeys.of(Hotkey::Slot10), (std::vector<ChordName>{ChordName{.modifiers = 0u, .key = "f9"}}));
}

// One chord given to two hotkeys is refused, naming the two in the file's order.
TEST(PlayerConfig, OneChordGivenToTwoOfTheSixteenIsRefusedNamingBoth) {
  PadConfig both = parsed("[hotkeys]\nsave state = cmdorctrl+p\n");
  fillFrom(both, theDefault());
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(both, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  EXPECT_FALSE(resolveHotkeys(both, *keys, KeyboardKind::Other, numberFor, error).has_value());
  EXPECT_EQ(error, "`cmdorctrl+p` is both pause and save state");
  PadConfig slots = parsed("[hotkeys]\nslot 10 = cmdorctrl+=\n");
  fillFrom(slots, theDefault());
  EXPECT_FALSE(resolveHotkeys(slots, *keys, KeyboardKind::Mac, numberFor, error).has_value());
  EXPECT_EQ(error, "`cmdorctrl+=` is both next slot and slot 10");
  EXPECT_NE(refusal("[hotkeys]\nslot 3 = f5\nslot 3 = f6\n").find("`slot 3` is given twice"), std::string::npos);
}

TEST(PlayerConfig, AKeyUnderHotkeysThatIsNoneOfThemIsRefusedNamingTheSixteen) {
  const std::string error = refusal("[hotkeys]\nreset = f9\nstop = f10\n");
  EXPECT_EQ(error,
            "line 3: `stop` is not a hotkey; they are `reset`, `pause`, `save state`, `load state`, `next slot`, "
            "`previous slot`, `slot 1`, `slot 2`, `slot 3`, `slot 4`, `slot 5`, `slot 6`, `slot 7`, `slot 8`, "
            "`slot 9` and `slot 10`");
}

TEST(PlayerConfig, ThePortWordsAreTheEleven) {
  const std::string error = refusal("[gamepad sony]\nport = 3\n");
  EXPECT_EQ(error, "line 2: `3` is not a port; they are auto, 1, 2, and a multitap's sockets 1a to 1d and 2a to 2d");
  for (const char* word : {"auto", "1", "2", "1a", "1b", "1c", "1d", "2a", "2b", "2c", "2D"}) {
    const PadConfig config = parsed(std::string("[gamepad sony]\nport = ") + word + "\n");
    EXPECT_EQ(config.families.at(PadFamily::Sony).port, portChoiceFromName(word)) << word;
  }
  EXPECT_EQ(refusal("[gamepad sony]\nport = 2b\n[gamepad xbox]\nport = 2B\n"),
            "`[gamepad sony]` and `[gamepad xbox]` are both pinned to socket 2b");
  EXPECT_EQ(refusal("[gamepad sony]\nport = 2a\n[gamepad xbox]\nport = 2\n"),
            "`[gamepad sony]` and `[gamepad xbox]` are both pinned to port 2")
      << "2a is port 2";
  EXPECT_EQ(parsed("[gamepad sony]\nport = 2b\n[gamepad xbox]\nport = 2c\n").families.size(), 2u);
}

TEST(PlayerConfig, TheKeyboardTakesASocket) {
  const std::string keys12 =
      "b = z\ny = a\nselect = backspace\nstart = return\nup = up\ndown = down\n"
      "left = left\nright = right\na = x\nx = s\nl = q\nr = w\n";
  PadConfig whole = parsed("[keyboard]\nport = 2C\n" + keys12);
  EXPECT_EQ(whole.keyboard.port, PortChoice::TwoC);
  fillFrom(whole, theDefault());
  std::string error;
  const std::optional<KeyboardMap> keys = resolveKeyboard(whole, numberFor, error);
  ASSERT_TRUE(keys.has_value()) << error;
  EXPECT_EQ(keys->port, at(JoypadPort::Two, 2));
  whole.keyboard.port = PortChoice::Two;
  EXPECT_EQ(resolveKeyboard(whole, numberFor, error)->port, at(JoypadPort::Two));

  EXPECT_NE(refusal("[keyboard]\nport = auto\n").find(
                "the keyboard is on a port or a socket of its own; it is 1, 2 or 1a to 2d, never auto"),
            std::string::npos);
  const std::string pinned = refusal("[keyboard]\nport = 1b\n" + keys12 + "[gamepad sony]\nport = 1b\n");
  EXPECT_EQ(pinned, "`[gamepad sony]` and `[keyboard]` are both pinned to socket 1b");
}

namespace {

// A configuration with every field the default leaves alone given something.
PadConfig everyFieldChanged() {
  PadConfig config = theDefault();
  config.keyboard.port = PortChoice::TwoC;
  config.keyboard.keys[static_cast<std::size_t>(Button::B)] = {"z", "space"};
  config.keyboard.keys[static_cast<std::size_t>(Button::Start)] = {"Keypad Enter"};
  config.gamepad.port = PortChoice::OneB;
  config.gamepad.sources[static_cast<std::size_t>(Button::L)] = {
      *padSourceFromName("left trigger"), *padSourceFromName("left stick click")};
  GamepadSection sony;
  sony.port = PortChoice::TwoD;
  sony.given[static_cast<std::size_t>(Button::A)] = true;
  sony.sources[static_cast<std::size_t>(Button::A)] = {*padSourceFromName("a"), *padSourceFromName("right stick up")};
  config.families[PadFamily::Sony] = sony;
  GamepadSection unknown;
  unknown.port = PortChoice::Auto;
  config.families[PadFamily::Unknown] = unknown;
  config.hotkeys.of(Hotkey::Reset) = {ChordName{.modifiers = static_cast<std::uint8_t>(kModifierCmd | kModifierShift), .key = "r"},
                          ChordName{.modifiers = 0, .key = "f9"}};
  config.hotkeys.of(Hotkey::Pause) = {ChordName{.modifiers = static_cast<std::uint8_t>(kModifierCtrl | kModifierAlt), .key = "p"}};
  return config;
}

}  // namespace

TEST(PlayerConfig, TheWriterRoundTripsTheDefaultAndEveryChangedField) {
  const std::string written = writePadConfig(theDefault());
  EXPECT_EQ(written,
            "# Your controller mapping. Snaggles writes this file; Settings > Controls changes it.\n"
            "\n[keyboard]\nport = 1\n"
            "b = z\ny = a\nselect = backspace\nstart = return\nup = up\ndown = down\n"
            "left = left\nright = right\na = x\nx = s\nl = q\nr = w\n"
            "\n[gamepad]\nport = auto\n"
            "b = south\ny = west\nselect = back\nstart = start\nup = dpad up, left stick up\n"
            "down = dpad down, left stick down\nleft = dpad left, left stick left\n"
            "right = dpad right, left stick right\na = east\nx = north\nl = left shoulder\n"
            "r = right shoulder\n"
            "\n[gamepad gamecube]\nb = b\ny = y\na = a\nx = x\nl = left trigger\nr = right trigger\n"
            "\n[hotkeys]\nreset = cmdorctrl+r\npause = cmdorctrl+p\nsave state = cmdorctrl+s\n"
            "load state = cmdorctrl+l\nnext slot = cmdorctrl+=, cmdorctrl+keypad +\n"
            "previous slot = cmdorctrl+-, cmdorctrl+keypad -\nslot 1 = cmdorctrl+1\nslot 2 = cmdorctrl+2\n"
            "slot 3 = cmdorctrl+3\nslot 4 = cmdorctrl+4\nslot 5 = cmdorctrl+5\nslot 6 = cmdorctrl+6\n"
            "slot 7 = cmdorctrl+7\nslot 8 = cmdorctrl+8\nslot 9 = cmdorctrl+9\nslot 10 = cmdorctrl+0\n");
  EXPECT_EQ(parsed(written), theDefault());

  const PadConfig changed = everyFieldChanged();
  const std::string changedText = writePadConfig(changed);
  EXPECT_NE(changedText.find("\n[keyboard]\nport = 2c\nb = z, space\n"), std::string::npos) << changedText;
  EXPECT_NE(changedText.find("\nstart = Keypad Enter\n"), std::string::npos) << changedText;
  EXPECT_NE(changedText.find("\n[gamepad]\nport = 1b\n"), std::string::npos) << changedText;
  EXPECT_NE(changedText.find("\nl = left trigger, left stick click\n"), std::string::npos) << changedText;
  EXPECT_NE(changedText.find("\n[gamepad sony]\nport = 2d\na = a, right stick up\n\n[gamepad gamecube]\n"),
            std::string::npos)
      << "the families in their own order: " << changedText;
  EXPECT_NE(changedText.find("\n[gamepad unknown]\nport = auto\n\n[hotkeys]\n"), std::string::npos) << changedText;
  EXPECT_NE(changedText.find("\nreset = cmd+shift+r, f9\npause = ctrl+alt+p\n"), std::string::npos)
      << changedText;
  EXPECT_EQ(parsed(changedText), changed);

  PadConfig sparse;
  sparse.hotkeys.of(Hotkey::Pause) = {ChordName{.modifiers = kModifierCmdOrCtrl, .key = "p"}};
  sparse.hotkeys.setGiven(Hotkey::Pause, true);
  EXPECT_EQ(writePadConfig(sparse),
            "# Your controller mapping. Snaggles writes this file; Settings > Controls changes it.\n"
            "\n[hotkeys]\npause = cmdorctrl+p\n")
      << "a section the configuration does not have is not written";
  EXPECT_EQ(parsed(writePadConfig(sparse)), sparse);
  EXPECT_EQ(parsed(writePadConfig(PadConfig{})), PadConfig{});
}

TEST(PlayerConfig, TheWriterAndTheParserAgreeOnEverySourceAndChordName) {
  std::size_t sources = 0;
  const auto roundTrips = [](const PadSource& source) {
    PadConfig config = theDefault();
    config.gamepad.sources[static_cast<std::size_t>(Button::X)] = {source};
    return parsed(writePadConfig(config)) == config;
  };
  for (std::size_t b = 0; b < kPadButtonCount; ++b) {
    const PadSource source{.kind = PadSource::Kind::Button,
                           .button = static_cast<PadButton>(b),
                           .axis = PadAxis::LeftX,
                           .label = FaceLabel::None};
    EXPECT_TRUE(roundTrips(source)) << padSourceName(source);
    ++sources;
  }
  for (std::size_t a = 0; a < kPadAxisCount; ++a) {
    for (const PadSource::Kind kind : {PadSource::Kind::AxisHigh, PadSource::Kind::AxisLow}) {
      const PadSource source{
          .kind = kind, .button = PadButton::South, .axis = static_cast<PadAxis>(a), .label = FaceLabel::None};
      if (padSourceName(source).empty()) continue;  // a trigger has no negative direction
      EXPECT_TRUE(roundTrips(source)) << padSourceName(source);
      ++sources;
    }
  }
  for (const FaceLabel label : {FaceLabel::A, FaceLabel::B, FaceLabel::X, FaceLabel::Y}) {
    const PadSource source{
        .kind = PadSource::Kind::Label, .button = PadButton::South, .axis = PadAxis::LeftX, .label = label};
    EXPECT_TRUE(roundTrips(source)) << padSourceName(source);
    ++sources;
  }
  EXPECT_EQ(sources, 29u) << "every phrase the file reads";

  for (unsigned modifiers = 0; modifiers < 32; ++modifiers) {
    PadConfig config = theDefault();
    config.hotkeys.of(Hotkey::Reset) = {ChordName{.modifiers = static_cast<std::uint8_t>(modifiers), .key = "r"}};
    EXPECT_EQ(parsed(writePadConfig(config)), config) << "modifiers " << modifiers;
  }

  for (const char* word : {"auto", "1", "2", "1b", "1c", "1d", "2b", "2c", "2d"}) {
    PadConfig config = theDefault();
    config.gamepad.port = portChoiceFromName(word);
    EXPECT_EQ(parsed(writePadConfig(config)), config) << word;
  }
}

TEST(PlayerConfig, WritingTheParseBackIsTheSameText) {
  for (const PadConfig& config : {theDefault(), everyFieldChanged()}) {
    const std::string once = writePadConfig(config);
    EXPECT_EQ(writePadConfig(parsed(once)), once);
  }
  // A file a person wrote: comments, spacing, case and order are not kept.
  const std::string theirs =
      "# mine\n[HOTKEYS]\nPAUSE = Shift + F10   # stop\n[gamepad Sony]\nA = Left  Stick   Up\nport = 2B\n";
  const std::string once = writePadConfig(parsed(theirs));
  EXPECT_EQ(once,
            "# Your controller mapping. Snaggles writes this file; Settings > Controls changes it.\n"
            "\n[gamepad sony]\nport = 2b\na = left stick up\n"
            "\n[hotkeys]\npause = shift+F10\n");
  EXPECT_EQ(writePadConfig(parsed(once)), once);
}

// ---- the recording -----------------------------------------------------------------

TEST(PlayerRecorder, ARecorderPlugsEveryPortAtFrameZero) {
  PadRecorder recorder;
  recorder.frame(0u, padsIn(Joypad{}, std::nullopt));
  EXPECT_EQ(writeInputScript(recorder.script()), "frame 0 1 none\nframe 0 2 unplugged\n");
}

TEST(PlayerRecorder, ARecorderWritesOnlyChanges) {
  PadRecorder recorder;
  const Joypad right{.right = true};
  recorder.frame(0u, padsIn(Joypad{}, std::nullopt));
  recorder.frame(1u, padsIn(Joypad{}, std::nullopt));
  recorder.frame(2u, padsIn(Joypad{}, std::nullopt));
  EXPECT_EQ(recorder.script().events.size(), 2u) << "nothing changed";
  recorder.frame(3u, padsIn(right, std::nullopt));
  recorder.frame(4u, padsIn(right, std::nullopt));
  EXPECT_EQ(recorder.script().events.size(), 3u);
  recorder.frame(5u, padsIn(right, Joypad{}));          // a pad arrives on port two
  recorder.frame(6u, padsIn(std::nullopt, Joypad{}));   // and the first is pulled out
  EXPECT_EQ(writeInputScript(recorder.script()),
            "frame 0 1 none\n"
            "frame 0 2 unplugged\n"
            "frame 3 1 right\n"
            "frame 5 2 none\n"
            "frame 6 1 unplugged\n");
}

TEST(PlayerRecorder, AFrameToldAgainKeepsWhatItWasToldLast) {
  // The player tells frame 0 what the ports hold before the first step and again as
  // frame 0's vertical blank begins; a pad pressed or plugged in between replaces
  // frame 0's line, and the script still reads back.
  PadRecorder recorder;
  recorder.frame(0u, padsIn(Joypad{}, std::nullopt));
  recorder.frame(0u, padsIn(Joypad{.a = true}, Joypad{}));
  recorder.frame(1u, padsIn(Joypad{.a = true}, Joypad{}));
  recorder.frame(2u, padsIn(Joypad{}, Joypad{}));
  recorder.frame(2u, padsIn(Joypad{.b = true}, Joypad{}));
  const std::string text = writeInputScript(recorder.script());
  EXPECT_EQ(text,
            "frame 0 1 a\n"
            "frame 0 2 none\n"
            "frame 2 1 b\n");
  std::string error;
  const std::optional<InputScript> replay = parseInputScript(text, error);
  ASSERT_TRUE(replay.has_value()) << error << "\n" << text;
  EXPECT_EQ(replay->padAt(JoypadPort::One, 0u), std::optional<Joypad>(Joypad{.a = true}));
  EXPECT_EQ(replay->padAt(JoypadPort::Two, 0u), std::optional<Joypad>(Joypad{}));
}

TEST(PlayerRecorder, ARecordedRunReplaysItself) {
  const std::vector<std::pair<std::optional<Joypad>, std::optional<Joypad>>> run{
      {Joypad{}, std::nullopt},
      {Joypad{.b = true}, std::nullopt},
      {Joypad{.b = true, .right = true}, std::nullopt},
      {Joypad{.right = true}, Joypad{}},
      {Joypad{.right = true}, Joypad{.start = true}},
      {std::nullopt, Joypad{.start = true}},
      {std::nullopt, std::nullopt},
  };
  PadRecorder recorder;
  for (std::uint32_t at = 0; at < run.size(); ++at) {
    recorder.frame(at, padsIn(run[at].first, run[at].second));
  }
  const std::string text = writeInputScript(recorder.script());
  std::string error;
  const std::optional<InputScript> replay = parseInputScript(text, error);
  ASSERT_TRUE(replay.has_value()) << error << "\n" << text;
  for (std::uint32_t at = 0; at < run.size(); ++at) {
    EXPECT_EQ(replay->padAt(JoypadPort::One, at), run[at].first) << "port 1 at frame " << at;
    EXPECT_EQ(replay->padAt(JoypadPort::Two, at), run[at].second) << "port 2 at frame " << at;
  }
  EXPECT_EQ(writeInputScript(*replay), text) << "writing the parse back is the same text";
}

TEST(PlayerRecorder, ARecorderWritesTheKindAndEverySocketAtFrameZero) {
  PadRecorder recorder;
  const disasm::PortState tap{.kind = PortKind::Multitap, .pads = {Joypad{}, std::nullopt, Joypad{.b = true}, std::nullopt}};
  recorder.frame(0u, PortsHeld{.one = disasm::PortState{}, .two = tap});
  EXPECT_EQ(writeInputScript(recorder.script()),
            "frame 0 1 unplugged\n"
            "frame 0 2 multitap\n"
            "frame 0 2a none\n"
            "frame 0 2b unplugged\n"
            "frame 0 2c b\n"
            "frame 0 2d unplugged\n");

  // Frame 0 told again, as the player tells it: the port's lines are replaced in their place.
  recorder.frame(0u, PortsHeld{.one = tap, .two = portHolding(Joypad{})});
  EXPECT_EQ(writeInputScript(recorder.script()),
            "frame 0 1 multitap\n"
            "frame 0 1a none\n"
            "frame 0 1b unplugged\n"
            "frame 0 1c b\n"
            "frame 0 1d unplugged\n"
            "frame 0 2 none\n");
  recorder.frame(1u, PortsHeld{.one = tap, .two = portHolding(Joypad{})});
  EXPECT_EQ(recorder.script().events.size(), 6u) << "nothing changed";
}

TEST(PlayerRecorder, AMultitapThatAppearsMidRunWritesItsLineAndItsSockets) {
  PadRecorder recorder;
  disasm::PortState tap{.kind = PortKind::Multitap, .pads = {Joypad{}, Joypad{}, std::nullopt, std::nullopt}};
  recorder.frame(0u, padsIn(Joypad{}, std::nullopt));
  recorder.frame(1u, padsIn(Joypad{}, std::nullopt));
  recorder.frame(2u, PortsHeld{.one = portHolding(Joypad{}), .two = tap});
  tap.pads[1] = Joypad{.y = true};
  recorder.frame(3u, PortsHeld{.one = portHolding(Joypad{}), .two = tap});
  tap.pads[2] = Joypad{};
  recorder.frame(4u, PortsHeld{.one = portHolding(Joypad{}), .two = tap});
  recorder.frame(5u, padsIn(Joypad{}, Joypad{.a = true}));
  EXPECT_EQ(writeInputScript(recorder.script()),
            "frame 0 1 none\n"
            "frame 0 2 unplugged\n"
            "frame 2 2 multitap\n"
            "frame 2 2a none\n"
            "frame 2 2b none\n"
            "frame 2 2c unplugged\n"
            "frame 2 2d unplugged\n"
            "frame 3 2b y\n"
            "frame 4 2c none\n"
            "frame 5 2 a\n");
}

TEST(PlayerRecorder, ARecordedRunWithAMultitapReplaysItself) {
  const auto tap = [](std::optional<Joypad> a, std::optional<Joypad> b, std::optional<Joypad> c,
                      std::optional<Joypad> d) {
    return disasm::PortState{.kind = PortKind::Multitap, .pads = {a, b, c, d}};
  };
  const std::vector<PortsHeld> run{
      {portHolding(Joypad{}), disasm::PortState{}},
      {portHolding(Joypad{}), tap(Joypad{}, std::nullopt, std::nullopt, std::nullopt)},
      {portHolding(Joypad{.b = true}), tap(Joypad{.a = true}, Joypad{}, std::nullopt, std::nullopt)},
      {tap(Joypad{}, std::nullopt, std::nullopt, Joypad{.l = true}), tap(Joypad{.a = true}, Joypad{}, std::nullopt, std::nullopt)},
      {tap(std::nullopt, std::nullopt, std::nullopt, Joypad{.l = true}), portHolding(Joypad{.start = true})},
      {disasm::PortState{}, tap(std::nullopt, std::nullopt, std::nullopt, std::nullopt)},
      {portHolding(Joypad{}), tap(Joypad{.x = true}, Joypad{.y = true}, Joypad{.r = true}, Joypad{.select = true})},
  };
  PadRecorder recorder;
  recorder.frame(0u, run[0]);
  for (std::uint32_t at = 0; at < run.size(); ++at) recorder.frame(at, run[at]);
  const std::string text = writeInputScript(recorder.script());
  std::string error;
  const std::optional<InputScript> replay = parseInputScript(text, error);
  ASSERT_TRUE(replay.has_value()) << error << "\n" << text;
  for (std::uint32_t at = 0; at < run.size(); ++at) {
    EXPECT_EQ(replay->portAt(JoypadPort::One, at), run[at].one) << "port 1 at frame " << at << "\n" << text;
    EXPECT_EQ(replay->portAt(JoypadPort::Two, at), run[at].two) << "port 2 at frame " << at << "\n" << text;
  }
  EXPECT_EQ(writeInputScript(*replay), text) << "writing the parse back is the same text";
}

// ---- the display -------------------------------------------------------------------

// The rates the four cases below are written against: the console's own, and the
// panels a run meets. 60.000 is the panel every fixed-refresh display of that family
// reports; 59.94 is the one a television-rate mode reports, as the ratio it is.
constexpr FrameRate kNtsc = consoleFrameRate(consoleClock(Region::Ntsc));
constexpr FrameRate kPal = consoleFrameRate(consoleClock(Region::Pal));
constexpr FrameRate kPanel60 = {.numerator = 60u, .denominator = 1u};
constexpr FrameRate kPanel5994 = {.numerator = 60000u, .denominator = 1001u};
constexpr FrameRate kPanel50 = {.numerator = 50u, .denominator = 1u};
constexpr FrameRate kPanel75 = {.numerator = 75u, .denominator = 1u};
constexpr FrameRate kPanel144 = {.numerator = 144u, .denominator = 1u};

TEST(PlayerDisplay, ADisplayCloseToTheConsoleIsLockedTo) {
  EXPECT_TRUE(locksTo(kNtsc, kPanel60)) << "60.000 against the console's 60.0988";
  EXPECT_TRUE(locksTo(kNtsc, kPanel5994)) << "59.94 against the console's 60.0988";
  EXPECT_TRUE(locksTo(kNtsc, kNtsc)) << "a panel at the console's own rate";
  EXPECT_FALSE(locksTo(kNtsc, kPanel50));
  EXPECT_FALSE(locksTo(kNtsc, kPanel75));
  EXPECT_FALSE(locksTo(kNtsc, kPanel144));
  // A 50 Hz machine takes the other half of the same line: the panel it lines up with
  // is the one a 60 Hz machine does not.
  EXPECT_TRUE(locksTo(kPal, kPanel50));
  EXPECT_FALSE(locksTo(kPal, kPanel60));
  // A panel nobody could read a rate from is never locked to, whichever way round.
  EXPECT_FALSE(locksTo(kNtsc, FrameRate{}));
}

TEST(PlayerDisplay, TheLockedRateIsTheDisplaysOwn) {
  const Pacing pacing = paceRun(kNtsc, kPanel60, Vsync::Auto);
  EXPECT_TRUE(pacing.locked);
  EXPECT_EQ(pacing.rate.numerator, kPanel60.numerator);
  EXPECT_EQ(pacing.rate.denominator, kPanel60.denominator);
  // A second of a 60.000 Hz panel is sixty refreshes, so the first frame of a run held
  // to it is owed a sixtieth of a second in and not the console's own interval.
  EXPECT_EQ(FramePace(pacing.rate).owedAt(1u), 16666666ull);
  EXPECT_EQ(FrameDeadline(Region::Ntsc).owedAt(1u), 16639263ull) << "the console's own";
  // And it stays the panel's rate over a run: an hour of it is 216,000 refreshes.
  EXPECT_EQ(FramePace(pacing.rate).owedAt(216000u), 3600000000000ull) << "an hour, exactly";
}

TEST(PlayerDisplay, TheSampleRateFollowsTheLockedRate) {
  // 32000 x 60.000 / 60.0988: the machine makes 32,000 samples a second of its own
  // time, and a second of its own time now takes 60.0988/60.000 seconds of the
  // panel's, so the device is told the stream arrives this much slower.
  const Pacing pacing = paceRun(kNtsc, kPanel60, Vsync::Auto);
  EXPECT_EQ(pacedSampleRate(32000, kNtsc, pacing.rate), 31947);
  // The other direction is the same arithmetic: a panel faster than the console.
  EXPECT_EQ(pacedSampleRate(32000, kNtsc, FrameRate{.numerator = 61u, .denominator = 1u}), 32480);
  // A run held to the console's own rate is handed the rate the machine makes.
  EXPECT_EQ(pacedSampleRate(32000, kNtsc, kNtsc), 32000)
      << "a run held to the console's own rate takes the rate the machine makes";
  EXPECT_EQ(pacedSampleRate(32000, kPal, kPal), 32000);
}

TEST(PlayerDisplay, AnUnlockableDisplayKeepsTheConsolesRate) {
  const Pacing pacing = paceRun(kPal, kPanel60, Vsync::Auto);
  EXPECT_FALSE(pacing.locked);
  EXPECT_EQ(pacing.rate.numerator, kPal.numerator);
  EXPECT_EQ(pacing.rate.denominator, kPal.denominator);
  EXPECT_EQ(FramePace(pacing.rate).owedAt(1u), FrameDeadline(Region::Pal).owedAt(1u));
  EXPECT_EQ(pacedSampleRate(32000, kPal, pacing.rate), 32000) << "and the sound is unchanged";
  // A panel that could not be read leaves the run on the console's rate as well.
  EXPECT_FALSE(paceRun(kNtsc, FrameRate{}, Vsync::Auto).locked);
  EXPECT_FALSE(paceRun(kNtsc, FrameRate{}, Vsync::On).locked);
  // The flag names the arrangement rather than asking for one: a panel the band would
  // refuse is held to when a run asks for it, and one the band would take is not when
  // a run asks it not to be.
  EXPECT_TRUE(paceRun(kNtsc, kPanel144, Vsync::On).locked);
  EXPECT_EQ(paceRun(kNtsc, kPanel144, Vsync::On).rate.numerator, kPanel144.numerator);
  EXPECT_FALSE(paceRun(kNtsc, kPanel60, Vsync::Off).locked);
  EXPECT_EQ(paceRun(kNtsc, kPanel60, Vsync::Off).rate.numerator, kNtsc.numerator);
}

TEST(PlayerDisplay, AnUnthrottledWindowIsPresentedAtThePanelsRate) {
  // The window of an unthrottled run is presented no faster than its panel refreshes,
  // whatever the panel's rate and however far it is from the console's: a 144 Hz panel
  // takes 144 presents a second, a 60.000 Hz one a present every 16,666,666 ns.
  EXPECT_EQ(unthrottledShowRate(kNtsc, kPanel144).numerator, kPanel144.numerator);
  EXPECT_EQ(unthrottledShowRate(kNtsc, kPanel144).denominator, kPanel144.denominator);
  EXPECT_EQ(FramePace(unthrottledShowRate(kNtsc, kPanel60)).wholeNanos(), 16666666ull);
  EXPECT_EQ(FramePace(unthrottledShowRate(kPal, kPanel60)).wholeNanos(), 16666666ull)
      << "a 50 Hz machine on a 60 Hz panel presents at the panel's rate too";
  // A panel that reports no rate leaves the window at the console's own.
  EXPECT_EQ(unthrottledShowRate(kNtsc, FrameRate{}).numerator, kNtsc.numerator);
  EXPECT_EQ(unthrottledShowRate(kNtsc, FrameRate{}).denominator, kNtsc.denominator);
  EXPECT_EQ(FramePace(unthrottledShowRate(kPal, FrameRate{})).owedAt(1u),
            FrameDeadline(Region::Pal).owedAt(1u));
}

TEST(PlayerDisplay, AScaledRateIsTheConsolesTimesItsShare) {
  // The ratio is carried exactly: the console's numerator times the percent, its
  // denominator times a hundred.
  for (const unsigned percent : {50u, 75u, 100u, 150u, 200u, 300u}) {
    for (const FrameRate console : {kNtsc, kPal}) {
      const FrameRate scaled = scaledRate(console, percent);
      EXPECT_EQ(scaled.numerator, console.numerator * percent) << percent;
      EXPECT_EQ(scaled.denominator, console.denominator * 100u) << percent;
    }
  }
  // So its deadlines are the console's own, stretched or squeezed exactly: at 200
  // percent two frames take the console's one, at 50 percent one takes its two, at
  // 150 three take its two, at 75 three take its four, at 300 three take its one.
  const FramePace console(kNtsc);
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 100u)).owedAt(4693u), console.owedAt(4693u));
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 200u)).owedAt(2u), console.owedAt(1u));
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 50u)).owedAt(1u), console.owedAt(2u));
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 150u)).owedAt(3u), console.owedAt(2u));
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 75u)).owedAt(3u), console.owedAt(4u));
  EXPECT_EQ(FramePace(scaledRate(kNtsc, 300u)).owedAt(3u), console.owedAt(1u));
  EXPECT_EQ(FramePace(scaledRate(kPal, 200u)).owedAt(2000u), FrameDeadline(Region::Pal).owedAt(1000u));
}

TEST(PlayerDisplay, AScaledRunIsShownAtThePanelsRate) {
  // A run at any speed but the console's is shown no faster than its panel refreshes,
  // as an unthrottled one is; with no panel rate, at the scaled rate itself.
  EXPECT_EQ(FramePace(unthrottledShowRate(scaledRate(kNtsc, 300u), kPanel60)).wholeNanos(), 16666666ull);
  EXPECT_EQ(FramePace(unthrottledShowRate(scaledRate(kNtsc, 50u), kPanel144)).owedAt(144u), 1000000000ull);
  EXPECT_EQ(FramePace(unthrottledShowRate(scaledRate(kNtsc, 300u), FrameRate{})).owedAt(3u),
            FramePace(kNtsc).owedAt(1u));
  EXPECT_EQ(FramePace(unthrottledShowRate(scaledRate(kPal, 50u), FrameRate{})).owedAt(1u),
            FrameDeadline(Region::Pal).owedAt(2u));
}

TEST(PlayerDisplay, TheWindowIsTheFramesOwnPixelsTimesTheScale) {
  // A progressive frame, 256x224, at scale 5 is a 1280x1120 window.
  EXPECT_EQ(windowSize(256u, 224u, 5u), (WindowSize{.width = 1280u, .height = 1120u}));

  // A woven interlaced frame is 448 lines, so at the same scale its window is twice as tall
  // as the progressive one and no wider — the height the console's signal carried.
  EXPECT_EQ(windowSize(256u, 448u, 5u), (WindowSize{.width = 1280u, .height = 2240u}));

  // A hi-res frame is 512 pixels across, so its window is twice as wide.
  EXPECT_EQ(windowSize(512u, 224u, 5u), (WindowSize{.width = 2560u, .height = 1120u}));

  // The factor is the scale in both axes for every shape, whether the scale is odd or even,
  // so a nearest-neighbor present lands each source pixel on a whole block of output pixels.
  for (const unsigned scale : {2u, 3u, 4u, 5u, 6u}) {
    for (const auto& [w, h] : {std::pair{256u, 224u}, std::pair{256u, 448u}, std::pair{512u, 448u}}) {
      const WindowSize window = windowSize(w, h, scale);
      EXPECT_EQ(window.width, w * scale) << "scale " << scale;
      EXPECT_EQ(window.height, h * scale) << "scale " << scale;
      EXPECT_EQ(window.width % w, 0u) << "a whole factor across, scale " << scale;
      EXPECT_EQ(window.height % h, 0u) << "a whole factor down, scale " << scale;
    }
  }
}

TEST(PlayerSound, TheRatioFollowsTheQueueTowardItsTarget) {
  constexpr int kTarget = 1000;
  SoundFollow follow(kTarget);
  EXPECT_FLOAT_EQ(follow.current(), 1.0f) << "before any chunk";
  EXPECT_FLOAT_EQ(follow.ratio(kTarget), 1.0f) << "at the target the device plays at the rate it is told";

  // A queue standing above the target plays faster, climbing toward half a percent
  // and never past it.
  float before = follow.current();
  for (int chunk = 0; chunk < 1000; ++chunk) {
    const float now = follow.ratio(2 * kTarget);
    EXPECT_GE(now, before) << chunk;
    EXPECT_LE(now, 1.005f) << chunk;
    before = now;
  }
  EXPECT_GT(before, 1.0049f);

  // Back at the target, the ratio returns to 1 within five times the chunks it averages over.
  for (int chunk = 0; chunk < 5 * SoundFollow::kAveragedOver; ++chunk) static_cast<void>(follow.ratio(kTarget));
  EXPECT_NEAR(follow.current(), 1.0f, 0.00005f);

  // A queue standing below plays slower, toward half a percent and never under it.
  before = follow.current();
  for (int chunk = 0; chunk < 1000; ++chunk) {
    const float now = follow.ratio(0);
    EXPECT_LE(now, before) << chunk;
    EXPECT_GE(now, 0.995f) << chunk;
    before = now;
  }
  EXPECT_LT(before, 0.9951f);

  // A reset puts the ratio at 1 at once.
  follow.reset();
  EXPECT_FLOAT_EQ(follow.current(), 1.0f);
  EXPECT_FLOAT_EQ(follow.ratio(kTarget), 1.0f);

  // A new target keeps the average: what stood at the old target now stands below
  // the new one, and after a reset the new target is where the ratio is 1.
  follow.setTarget(2 * kTarget);
  EXPECT_EQ(follow.target(), 2 * kTarget);
  EXPECT_LT(follow.ratio(kTarget), 1.0f);
  follow.reset();
  EXPECT_FLOAT_EQ(follow.ratio(2 * kTarget), 1.0f);

  // With no target the ratio is 1, whatever is queued.
  SoundFollow none(0);
  EXPECT_FLOAT_EQ(none.ratio(5000), 1.0f);
}

TEST(PlayerSound, TheTargetFollowsTheRateAndTheSpeed) {
  // Two and a half frames of what plays, in a stream's bytes, four bytes a sample:
  // 31,947 Hz over a 16,666,666 ns frame is 5,324 bytes, about 42 ms.
  EXPECT_EQ(followTargetBytes(31947, 16'666'666u, 1.0f), 5324);
  EXPECT_EQ(followTargetBytes(32000, 20'000'000u, 1.0f), 6400);
  // A stream played at half speed drains at half the rate: half the bytes.
  EXPECT_EQ(followTargetBytes(31947, 16'666'666u, 0.5f), 2662);
  EXPECT_EQ(followTargetBytes(32000, 20'000'000u, 2.0f), 12800);
}

TEST(PlayerThread, TheGamesThreadTakesTheTimeConstraintPolicy) {
#if defined(__APPLE__)
  bool took = false;
  std::optional<GameSchedule> fresh;
  std::optional<GameSchedule> set;
  std::thread ntsc([&] {
    fresh = gameSchedule();
    took = scheduleAsGame(16'666'666u);
    set = gameSchedule();
  });
  ntsc.join();
  EXPECT_FALSE(fresh.has_value()) << "a thread as created runs under no such policy";
  EXPECT_TRUE(took);
  ASSERT_TRUE(set.has_value());
  const auto within = [](std::uint64_t got, std::uint64_t want) { return got + 1'000u >= want && got <= want + 1'000u; };
  EXPECT_TRUE(within(set->periodNanos, 16'666'666u)) << set->periodNanos;
  EXPECT_TRUE(within(set->constraintNanos, 16'666'666u * 3u / 4u)) << set->constraintNanos;
  // Three tenths is asked for; macOS holds a computation at no less than half the
  // constraint, three eighths of the frame.
  EXPECT_TRUE(within(set->computationNanos, 16'666'666u * 3u / 8u)) << set->computationNanos;

  std::optional<GameSchedule> pal;
  std::thread other([&pal] {
    static_cast<void>(scheduleAsGame(20'000'000u));
    pal = gameSchedule();
  });
  other.join();
  ASSERT_TRUE(pal.has_value());
  EXPECT_TRUE(within(pal->periodNanos, 20'000'000u)) << pal->periodNanos;
#else
  EXPECT_FALSE(scheduleAsGame(16'666'666u));
  EXPECT_FALSE(gameSchedule().has_value());
  GTEST_SKIP() << "the time-constraint policy is macOS's";
#endif
}

}  // namespace snaggletooth::player
