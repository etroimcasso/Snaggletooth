// The controller mapping, drawn and clicked in a Dear ImGui context with no backend:
// each device's rows in their order, a family's rows read as the controller's until
// it maps a button itself, a capture begun by a field or Add and
// ended by a key, a controller press, a hotkey's chord or Escape, a change that
// would refuse shown and not answered, each row's Reset, the Port pop-up's choices,
// the presets chosen, saved and deleted, Reset All to Default, and a mapping that
// does not read.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "imgui.h"
#include "player/default_snagpad.h"
#include "player/pad_config.h"
#include "player/pads.h"
#include "player/panel.h"
#include "snaggles/mapping_view.h"

namespace snaggletooth::snaggles {
namespace {

using player::PadConfig;
using player::PadSource;

// The keys these cases press, numbered as an application numbers its keys and named
// as a keyboard names them; a name is read in any case, as SDL reads one.
const std::map<std::string, player::KeyId>& keys() {
  static const std::map<std::string, player::KeyId> kKeys{
      {"Z", 1},     {"X", 2},     {"A", 3},          {"S", 4},     {"Q", 5},         {"W", 6},
      {"Return", 7}, {"Backspace", 8}, {"Up", 9},     {"Down", 10}, {"Left", 11},     {"Right", 12},
      {"R", 13},    {"P", 14},    {"Space", 15},     {"Escape", 16}, {"Left Shift", 17}, {"Left GUI", 18},
      {"L", 19},    {"=", 20},    {"-", 21},         {"Keypad +", 22}, {"Keypad -", 23},
      {"0", 30},    {"1", 31},    {"2", 32},         {"3", 33},    {"4", 34},        {"5", 35},
      {"6", 36},    {"7", 37},    {"8", 38},         {"9", 39},
  };
  return kKeys;
}

player::KeyId key(const std::string& name) { return keys().at(name); }

std::string lowered(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

PadConfig builtIn() {
  std::string error;
  const std::optional<PadConfig> config = player::parsePadConfig(player::kDefaultPadConfig, error);
  EXPECT_TRUE(config.has_value()) << error;
  return config.value_or(PadConfig{});
}

PadSource source(const char* name) { return *player::padSourceFromName(name); }

// A pad, its letters as a pad printing A B X Y south to north prints them.
CaptureInput padHolding(player::PadButton button) {
  CaptureInput input;
  CapturePad pad{.input = {}, .family = player::PadFamily::GameCube, .labels = player::kAbxy, .name = "a pad"};
  pad.input.press(button, true);
  input.pads.push_back(pad);
  return input;
}

// A Dear ImGui context with no backend, the controller mapping drawn over the whole
// display from the built-in mapping, and what the keyboard and the pads hold.
class Screen {
 public:
  Screen() : context_(ImGui::CreateContext()) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(640.0f, 1400.0f);
    io.DeltaTime = 1.0f / 60.0f;
    player::stylePanel();
    io.Fonts->Build();
    mapping.config = builtIn();
    mapping.builtIn = builtIn();
    mapping.keyName = [](player::KeyId id) {
      for (const auto& [name, number] : keys()) {
        if (number == id) return name;
      }
      return std::string();
    };
    mapping.idFor = [](std::string_view name) -> std::optional<player::KeyId> {
      for (const auto& [known, number] : keys()) {
        if (lowered(known) == lowered(name)) return number;
      }
      return std::nullopt;
    };
    mapping.keyboard = player::KeyboardKind::Mac;
    mapping.escape = key("Escape");
    mapping.modifierKeys = {key("Left Shift"), key("Left GUI")};
    settle();
  }
  ~Screen() { ImGui::DestroyContext(context_); }
  Screen(const Screen&) = delete;
  Screen& operator=(const Screen&) = delete;

  // One drawing, its answer added to what the drawings since the last `take` answered.
  void frame() {
    layout = MappingLayout{};
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("##mapping", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    MappingActions did = drawMapping(mapping, edits, input, ImGui::GetFontSize() * 8.0f, &layout);
    ImGui::End();
    ImGui::Render();
    if (did.changed) answered.changed = did.changed;
    if (did.resetToBuiltIn) answered.resetToBuiltIn = true;
    if (did.savePreset) answered.savePreset = did.savePreset;
    if (did.deletePreset) answered.deletePreset = did.deletePreset;
    if (did.importFile) answered.importFile = true;
    if (did.choosePreset) answered.choosePreset = did.choosePreset;
  }

  // The window drawn over three frames, so every control has taken its place.
  void settle() {
    for (int i = 0; i < 3; ++i) frame();
  }

  // The mouse placed on the middle of the control named `name`, pressed and let go
  // over three frames.
  void click(const std::string& name) {
    const player::PanelRect rect = layout.controls[name];
    ASSERT_TRUE(rect.drawn()) << name;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.left + rect.right) / 2.0f, (rect.top + rect.bottom) / 2.0f);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    frame();
  }

  // The pop-up menu named `label` opened and its `choice` clicked.
  void pick(const std::string& label, const std::string& choice) {
    click(label);
    frame();
    frame();
    click(label + " " + choice);
  }

  // The devices holding `held` for one drawing, then nothing for one.
  void press(const CaptureInput& held) {
    input = held;
    frame();
    input = CaptureInput{};
    frame();
  }

  // What the drawings answered since the last call, cleared.
  MappingActions take() { return std::exchange(answered, MappingActions{}); }

  [[nodiscard]] bool says(const std::string& text) const {
    return std::find(layout.said.begin(), layout.said.end(), text) != layout.said.end();
  }
  // What follows `label` in what was said: the field a row's label is followed by.
  [[nodiscard]] std::string after(const std::string& label) const {
    const auto at = std::find(layout.said.begin(), layout.said.end(), label);
    return at == layout.said.end() || at + 1 == layout.said.end() ? std::string("(nothing)") : *(at + 1);
  }
  // What a row's field shows: the text said between the row's label and its Add or
  // Reset.
  [[nodiscard]] std::string field(const std::string& row) const {
    const std::vector<std::string>& s = layout.said;
    for (std::size_t i = 0; i + 2 < s.size(); ++i) {
      if (s[i] == row && s[i + 2] == "Add") return s[i + 1];
    }
    return "(no row)";
  }
  // Where a row's label stands among what was said, by the same reading as `field`.
  [[nodiscard]] std::size_t rowAt(const std::string& row) const {
    const std::vector<std::string>& s = layout.said;
    for (std::size_t i = 0; i + 2 < s.size(); ++i) {
      if (s[i] == row && s[i + 2] == "Add") return i;
    }
    return s.size();
  }
  [[nodiscard]] bool drawn(const std::string& name) {
    return layout.controls.count(name) != 0 && layout.controls[name].drawn();
  }

  MappingView mapping;
  CaptureInput input;
  MappingEdits edits;
  MappingLayout layout;

 private:
  ImGuiContext* context_;
  MappingActions answered;
};

constexpr const char* kWaiting = "Press a key or a controller button…";
// The rows in the order the screen draws them.
constexpr const char* kRows[] = {"Up", "Down", "Left", "Right", "Start", "Select", "A", "B", "X", "Y", "L", "R"};

TEST(SnagglesMappingView, TheScreenDrawsEveryRowOfTheDeviceShown) {
  Screen screen;
  EXPECT_TRUE(screen.says("Device:"));
  EXPECT_EQ(screen.after("Device:"), "Keyboard");
  EXPECT_TRUE(screen.says("Click a button's field, then press the key or controller button you want for it. Add "
                          "keeps what's there and adds the press."));
  for (std::size_t r = 1; r < std::size(kRows); ++r) {
    EXPECT_LT(screen.rowAt(kRows[r - 1]), screen.rowAt(kRows[r])) << kRows[r - 1] << " before " << kRows[r];
  }
  for (const char* row : kRows) {
    EXPECT_TRUE(screen.says(row)) << row;
    EXPECT_TRUE(screen.drawn(std::string(row) + " Field")) << row;
    EXPECT_TRUE(screen.drawn(std::string(row) + " Add")) << row;
  }
  EXPECT_EQ(screen.field("B"), "Z") << "a key as the keyboard names it";
  EXPECT_EQ(screen.field("Start"), "Return");
  EXPECT_EQ(screen.field("A"), "X");
  EXPECT_EQ(screen.after("Port:"), "1");
  EXPECT_TRUE(screen.says("Hotkeys"));
  EXPECT_EQ(screen.field("Reset:"), "Cmd or Ctrl+R");
  EXPECT_EQ(screen.field("Pause:"), "Cmd or Ctrl+P");
  EXPECT_TRUE(screen.says("Hold the modifier keys and press a key."));
  EXPECT_TRUE(screen.drawn("Reset All to Default"));
  EXPECT_EQ(screen.after("Preset:"), "Default");
  for (const char* row : kRows) EXPECT_TRUE(screen.drawn(std::string(row) + " Reset")) << row;
  EXPECT_TRUE(screen.drawn("Port: Reset"));
  EXPECT_TRUE(screen.drawn("Reset: Reset"));
  EXPECT_TRUE(screen.drawn("Pause: Reset"));
  // The sixteen hotkeys' rows, in the mapping's order, with the shipped chords.
  const std::vector<std::pair<std::string, std::string>> hotkeys{
      {"Reset:", "Cmd or Ctrl+R"},     {"Pause:", "Cmd or Ctrl+P"},
      {"Save State:", "Cmd or Ctrl+S"}, {"Load State:", "Cmd or Ctrl+L"},
      {"Next Slot:", "Cmd or Ctrl+=, Cmd or Ctrl+Keypad +"},
      {"Previous Slot:", "Cmd or Ctrl+-, Cmd or Ctrl+Keypad -"},
      {"Slot 1:", "Cmd or Ctrl+1"},    {"Slot 2:", "Cmd or Ctrl+2"},
      {"Slot 3:", "Cmd or Ctrl+3"},    {"Slot 4:", "Cmd or Ctrl+4"},
      {"Slot 5:", "Cmd or Ctrl+5"},    {"Slot 6:", "Cmd or Ctrl+6"},
      {"Slot 7:", "Cmd or Ctrl+7"},    {"Slot 8:", "Cmd or Ctrl+8"},
      {"Slot 9:", "Cmd or Ctrl+9"},    {"Slot 10:", "Cmd or Ctrl+0"}};
  for (std::size_t h = 0; h < hotkeys.size(); ++h) {
    EXPECT_EQ(screen.field(hotkeys[h].first), hotkeys[h].second) << hotkeys[h].first;
    EXPECT_TRUE(screen.drawn(hotkeys[h].first + " Reset")) << hotkeys[h].first;
    EXPECT_TRUE(screen.drawn(hotkeys[h].first + " Add")) << hotkeys[h].first;
    if (h != 0u) {
      EXPECT_LT(screen.rowAt(hotkeys[h - 1].first), screen.rowAt(hotkeys[h].first)) << hotkeys[h].first;
    }
  }

  screen.pick("Device:", "Controller");
  screen.settle();
  EXPECT_EQ(screen.edits.device, MappingDevice::Controller);
  EXPECT_EQ(screen.after("Device:"), "Controller");
  EXPECT_EQ(screen.field("B"), "South");
  EXPECT_EQ(screen.field("Up"), "Dpad Up, Left Stick Up");
  EXPECT_EQ(screen.field("L"), "Left Shoulder");
  EXPECT_EQ(screen.field("Select"), "Back");
  EXPECT_EQ(screen.after("Port:"), "Automatic");
  for (const char* row : kRows) EXPECT_TRUE(screen.drawn(std::string(row) + " Add")) << row;
  EXPECT_FALSE(screen.take().changed.has_value()) << "choosing a device changes nothing";

}

TEST(SnagglesMappingView, AFamilyRowReadsAsTheControllersUntilItIsOverridden) {
  Screen screen;
  screen.edits.device = MappingDevice::GameCube;
  screen.settle();
  EXPECT_EQ(screen.field("B"), "B") << "the letter the pad prints";
  EXPECT_EQ(screen.field("Up"), "Dpad Up, Left Stick Up") << "the controller's, which GameCube does not override";
  EXPECT_EQ(screen.after("Port:"), "Same as Controller");

  screen.edits.device = MappingDevice::Sony;
  screen.settle();
  EXPECT_EQ(screen.field("B"), "South");
  EXPECT_TRUE(screen.drawn("B Add"));
  screen.click("Up Add");
  screen.press(padHolding(player::PadButton::East));
  const MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  const player::GamepadSection& sony = did.changed->families.at(player::PadFamily::Sony);
  EXPECT_TRUE(sony.given[static_cast<std::size_t>(Button::Up)]);
  EXPECT_EQ(sony.sources[static_cast<std::size_t>(Button::Up)],
            (std::vector<PadSource>{source("dpad up"), source("left stick up"), source("east")}))
      << "Add on a row the family does not map keeps the controller's and adds the press";
  EXPECT_FALSE(sony.given[static_cast<std::size_t>(Button::B)]) << "only the row bound";
  EXPECT_EQ(did.changed->gamepad, screen.mapping.config.gamepad) << "the controller's own rows stand";
}

TEST(SnagglesMappingView, ClickingAFieldStartsACaptureAndAKeyPressedReplacesIt) {
  Screen screen;
  screen.click("B Field");
  EXPECT_EQ(screen.field("B"), kWaiting);
  EXPECT_FALSE(screen.take().changed.has_value()) << "nothing until a key is pressed";
  screen.press(CaptureInput{.keysDown = {key("Space")}, .modifiers = 0, .pads = {}});
  const MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->keyboard.keys[static_cast<std::size_t>(Button::B)], std::vector<std::string>{"Space"});
  PadConfig expected = screen.mapping.config;
  expected.keyboard.keys[static_cast<std::size_t>(Button::B)] = {"Space"};
  EXPECT_EQ(*did.changed, expected) << "the row alone changes";
  EXPECT_NE(screen.field("B"), kWaiting) << "the capture ended";

  // A key held as the capture begins does not end it; pressed again, it does.
  screen.input = CaptureInput{.keysDown = {key("Q")}, .modifiers = 0, .pads = {}};
  screen.click("Y Field");
  screen.frame();
  EXPECT_FALSE(screen.take().changed.has_value());
  screen.input = CaptureInput{};
  screen.frame();
  screen.press(CaptureInput{.keysDown = {key("Q")}, .modifiers = 0, .pads = {}});
  const MappingActions again = screen.take();
  ASSERT_TRUE(again.changed.has_value());
  EXPECT_EQ(again.changed->keyboard.keys[static_cast<std::size_t>(Button::Y)], std::vector<std::string>{"Q"});
}

TEST(SnagglesMappingView, AddKeepsWhatIsThereAndAddsThePress) {
  Screen screen;
  screen.click("B Add");
  EXPECT_EQ(screen.field("B"), kWaiting);
  screen.press(CaptureInput{.keysDown = {key("Space")}, .modifiers = 0, .pads = {}});
  const MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->keyboard.keys[static_cast<std::size_t>(Button::B)],
            (std::vector<std::string>{"z", "Space"}));
}

TEST(SnagglesMappingView, AControllerPressBindsItsPositionAndALetterWhereTheFamilyReadsLetters) {
  Screen screen;
  screen.edits.device = MappingDevice::Controller;
  screen.settle();
  screen.click("A Field");
  screen.press(CaptureInput{.keysDown = {key("Space")}, .modifiers = 0, .pads = {}});
  EXPECT_FALSE(screen.take().changed.has_value()) << "a key does not end a controller's capture";
  EXPECT_EQ(screen.field("A"), kWaiting);
  screen.press(padHolding(player::PadButton::West));
  MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->gamepad.sources[static_cast<std::size_t>(Button::A)], std::vector<PadSource>{source("west")})
      << "the position, whatever the pad prints there";

  screen.click("Up Field");
  CaptureInput stick;
  stick.pads.push_back(CapturePad{.input = {}, .family = player::PadFamily::Xbox, .labels = player::kAbxy, .name = ""});
  stick.pads[0].input.move(player::PadAxis::LeftY, -0.4f);
  screen.press(stick);
  EXPECT_FALSE(screen.take().changed.has_value()) << "a stick short of the threshold";
  stick.pads[0].input.move(player::PadAxis::LeftY, -0.9f);
  screen.press(stick);
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->gamepad.sources[static_cast<std::size_t>(Button::Up)],
            std::vector<PadSource>{source("left stick up")});

  screen.edits.device = MappingDevice::GameCube;
  screen.settle();
  screen.click("X Field");
  screen.press(padHolding(player::PadButton::West));  // a pad printing X at its west position
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->families.at(player::PadFamily::GameCube).sources[static_cast<std::size_t>(Button::X)],
            std::vector<PadSource>{source("x")})
      << "GameCube's section names letters, so the letter the pad prints there";

  screen.click("L Field");
  screen.press(padHolding(player::PadButton::LeftShoulder));
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->families.at(player::PadFamily::GameCube).sources[static_cast<std::size_t>(Button::L)],
            std::vector<PadSource>{source("left shoulder")})
      << "a place with no letter is the place";
}

TEST(SnagglesMappingView, EscapeStopsACapture) {
  Screen screen;
  screen.click("B Field");
  EXPECT_EQ(screen.field("B"), kWaiting);
  screen.press(CaptureInput{.keysDown = {key("Escape")}, .modifiers = 0, .pads = {}});
  EXPECT_FALSE(screen.take().changed.has_value());
  EXPECT_EQ(screen.field("B"), "Z");
  screen.press(CaptureInput{.keysDown = {key("Space")}, .modifiers = 0, .pads = {}});
  EXPECT_FALSE(screen.take().changed.has_value()) << "no capture stands";

  screen.edits.device = MappingDevice::Controller;
  screen.settle();
  screen.click("B Field");
  screen.press(CaptureInput{.keysDown = {key("Escape")}, .modifiers = 0, .pads = {}});
  EXPECT_EQ(screen.field("B"), "South") << "Escape stops a controller's capture too";
}

// A slot's row captures as Reset's does: the key with its modifiers replaces the
// row's chord, the other fifteen stand, and the row's Reset puts the shipped one back.
TEST(SnagglesMappingView, ASlotsRowTakesItsChordAndResetsToTheShippedOne) {
  const std::uint8_t commandShift = static_cast<std::uint8_t>(player::kModifierCmd | player::kModifierShift);
  Screen screen;
  screen.click("Slot 10: Field");
  EXPECT_EQ(screen.field("Slot 10:"), kWaiting);
  screen.press(CaptureInput{.keysDown = {key("Left GUI"), key("Left Shift"), key("9")},
                            .modifiers = commandShift,
                            .pads = {}});
  MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Slot10),
            (std::vector<player::ChordName>{{.modifiers = commandShift, .key = "9"}}));
  EXPECT_TRUE(did.changed->hotkeys.isGiven(player::Hotkey::Slot10));
  for (const player::Hotkey hotkey : player::allHotkeys()) {
    if (hotkey == player::Hotkey::Slot10) continue;
    EXPECT_EQ(did.changed->hotkeys.of(hotkey), builtIn().hotkeys.of(hotkey)) << player::hotkeyName(hotkey);
  }
  screen.mapping.config = *did.changed;

  screen.click("Slot 10: Reset");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Slot10), builtIn().hotkeys.of(player::Hotkey::Slot10));
  screen.mapping.config = *did.changed;

  // `Cmd+9` on a Mac is slot 9's own chord: the change is refused under the row and
  // nothing is answered.
  screen.click("Slot 10: Field");
  screen.press(CaptureInput{.keysDown = {key("Left GUI"), key("9")}, .modifiers = player::kModifierCmd, .pads = {}});
  EXPECT_FALSE(screen.take().changed.has_value());
  EXPECT_TRUE(screen.says("`cmd+9` is both slot 9 and slot 10")) << "the reason, under the row";
}

TEST(SnagglesMappingView, AHotkeyTakesItsModifiers) {
  Screen screen;
  screen.click("Reset: Field");
  EXPECT_EQ(screen.field("Reset:"), kWaiting);
  screen.input = CaptureInput{.keysDown = {key("Left GUI"), key("Left Shift")},
                              .modifiers = static_cast<std::uint8_t>(player::kModifierCmd | player::kModifierShift),
                              .pads = {}};
  screen.frame();
  EXPECT_FALSE(screen.take().changed.has_value()) << "the modifier keys alone";
  EXPECT_EQ(screen.field("Reset:"), kWaiting);
  screen.press(CaptureInput{.keysDown = {key("Left GUI"), key("Left Shift"), key("R")},
                            .modifiers = static_cast<std::uint8_t>(player::kModifierCmd | player::kModifierShift),
                            .pads = {}});
  MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Reset),
            (std::vector<player::ChordName>{{.modifiers = static_cast<std::uint8_t>(player::kModifierCmd |
                                                                                    player::kModifierShift),
                                             .key = "R"}}));
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Pause), screen.mapping.config.hotkeys.of(player::Hotkey::Pause)) << "the other hotkey stands";

  screen.click("Pause: Add");
  screen.press(CaptureInput{.keysDown = {key("P")}, .modifiers = player::kModifierAlt, .pads = {}});
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Pause),
            (std::vector<player::ChordName>{{.modifiers = player::kModifierCmdOrCtrl, .key = "p"},
                                            {.modifiers = player::kModifierAlt, .key = "P"}}))
      << "Add keeps `cmdorctrl+p` as the file wrote it";
}

TEST(SnagglesMappingView, AChangeThatWouldRefuseIsShownInRedAndNotAnswered) {
  Screen screen;
  screen.click("Pause: Field");
  screen.press(CaptureInput{.keysDown = {key("Z")}, .modifiers = 0, .pads = {}});
  EXPECT_FALSE(screen.take().changed.has_value());
  const std::string refusal =
      "`Z` is the pause hotkey and holds b as well; give `pause` a chord or another key under `[hotkeys]`";
  EXPECT_TRUE(screen.says(refusal));
  const auto at = [&](const std::string& text) {
    return std::find(screen.layout.said.begin(), screen.layout.said.end(), text) - screen.layout.said.begin();
  };
  EXPECT_LT(at("Pause:"), at(refusal));
  EXPECT_LT(at(refusal), at("Hold the modifier keys and press a key.")) << "under its row";
  EXPECT_EQ(screen.field("Pause:"), "Cmd or Ctrl+P") << "the row keeps what it had";

  screen.click("Y Field");
  screen.press(CaptureInput{.keysDown = {key("Space")}, .modifiers = 0, .pads = {}});
  EXPECT_TRUE(screen.take().changed.has_value());
  EXPECT_FALSE(screen.says(refusal)) << "the next change clears it";

  screen.edits.device = MappingDevice::Sony;
  screen.settle();
  screen.pick("Port:", "1");
  EXPECT_FALSE(screen.take().changed.has_value());
  EXPECT_TRUE(screen.says("`[gamepad sony]` and `[keyboard]` are both pinned to port 1"));
}

TEST(SnagglesMappingView, EachRowsResetPutsTheShippedRowBack) {
  Screen screen;
  const std::size_t b = static_cast<std::size_t>(Button::B);
  screen.click("B Reset");
  EXPECT_FALSE(screen.take().changed.has_value()) << "a row already the shipped one: Reset is dimmed";

  // The keyboard's B on Space, then Reset.
  screen.mapping.config.keyboard.keys[b] = {"Space"};
  screen.settle();
  screen.click("B Reset");
  MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(*did.changed, builtIn()) << "the row alone, back to `z`";

  // A row the keyboard names in another case is the shipped one.
  screen.mapping.config = builtIn();
  screen.mapping.config.keyboard.keys[b] = {"Z"};
  screen.settle();
  screen.click("B Reset");
  EXPECT_FALSE(screen.take().changed.has_value());

  // GameCube's B, which the shipped mapping gives the letter B, bound to a position.
  screen.mapping.config = builtIn();
  screen.mapping.config.families.at(player::PadFamily::GameCube).sources[b] = {source("south")};
  screen.edits.device = MappingDevice::GameCube;
  screen.settle();
  EXPECT_EQ(screen.field("B"), "South");
  screen.click("B Reset");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(*did.changed, builtIn()) << "back to the letter B";

  // A Sony row the shipped mapping leaves to the controller: Reset drops the override
  // and the section with it.
  screen.mapping.config = builtIn();
  screen.mapping.config.families[player::PadFamily::Sony].given[b] = true;
  screen.mapping.config.families[player::PadFamily::Sony].sources[b] = {source("east")};
  screen.edits.device = MappingDevice::Sony;
  screen.settle();
  screen.click("B Reset");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->families.count(player::PadFamily::Sony), 0u);
  EXPECT_EQ(*did.changed, builtIn());

  // The controller's port and a hotkey.
  screen.mapping.config = builtIn();
  screen.mapping.config.gamepad.port = player::PortChoice::TwoB;
  screen.mapping.config.hotkeys.of(player::Hotkey::Pause) = {player::ChordName{.modifiers = player::kModifierAlt, .key = "p"}};
  screen.edits.device = MappingDevice::Controller;
  screen.settle();
  screen.click("Port: Reset");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->gamepad.port, player::PortChoice::Auto);
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Pause), screen.mapping.config.hotkeys.of(player::Hotkey::Pause)) << "only the port";
  screen.click("Pause: Reset");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->hotkeys.of(player::Hotkey::Pause), builtIn().hotkeys.of(player::Hotkey::Pause));
  EXPECT_EQ(did.changed->gamepad.port, player::PortChoice::TwoB) << "only the hotkey";
}

TEST(SnagglesMappingView, PresetsAreChosenSavedAndDeleted) {
  Screen screen;
  PadConfig arcade = builtIn();
  arcade.keyboard.keys[static_cast<std::size_t>(Button::B)] = {"Space"};
  screen.mapping.presets = {MappingPreset{.name = "Arcade", .config = arcade},
                            MappingPreset{.name = "Same", .config = builtIn()}};
  screen.settle();
  EXPECT_EQ(screen.after("Preset:"), "Default");
  screen.click("Preset: Delete");
  EXPECT_FALSE(screen.take().deletePreset.has_value()) << "Delete is dimmed on Default";

  screen.pick("Preset:", "Arcade");
  MappingActions did = screen.take();
  ASSERT_TRUE(did.choosePreset.has_value());
  EXPECT_EQ(*did.choosePreset, "Arcade");
  EXPECT_FALSE(did.changed.has_value()) << "choosing selects; the caller makes the selection the mapping in use";

  // The selection is shown whatever the preset holds, the shipped mapping included.
  screen.mapping.presetName = "Same";
  screen.settle();
  EXPECT_EQ(screen.after("Preset:"), "Same");
  screen.click("Preset: Delete");
  did = screen.take();
  ASSERT_TRUE(did.deletePreset.has_value());
  EXPECT_EQ(*did.deletePreset, "Same");

  screen.pick("Preset:", "Default");
  did = screen.take();
  ASSERT_TRUE(did.choosePreset.has_value());
  EXPECT_EQ(*did.choosePreset, "") << "Default, the shipped mapping";
  EXPECT_FALSE(did.resetToBuiltIn) << "choosing Default resets nothing";

  screen.pick("Preset:", "Save as Preset…");
  ASSERT_TRUE(screen.drawn("Name:"));
  screen.click("Name:");
  ImGui::GetIO().AddInputCharactersUTF8("Default");
  screen.frame();
  screen.frame();
  EXPECT_TRUE(screen.says("A preset's name can't be Default or Custom, start with a dot, or contain / \\ or :."));
  screen.click("Name: Save");
  EXPECT_FALSE(screen.take().savePreset.has_value()) << "Save is dimmed for a name that does not read";

  screen.edits.naming = "Arcade";
  screen.settle();
  EXPECT_TRUE(screen.says("Saving replaces the preset named Arcade."));
  screen.click("Name: Save");
  did = screen.take();
  ASSERT_TRUE(did.savePreset.has_value());
  EXPECT_EQ(*did.savePreset, "Arcade");
  EXPECT_FALSE(screen.drawn("Name:")) << "the field is put away";

  screen.pick("Preset:", "Save as Preset…");
  screen.click("Name: Cancel");
  EXPECT_FALSE(screen.take().savePreset.has_value());
  EXPECT_FALSE(screen.drawn("Name:"));

  screen.pick("Preset:", "Import File…");
  did = screen.take();
  EXPECT_TRUE(did.importFile);
  EXPECT_FALSE(did.changed.has_value()) << "the file is asked for; nothing changes yet";
  EXPECT_FALSE(did.choosePreset.has_value());

  EXPECT_TRUE(presetNameReads("Arcade 2"));
  for (const char* bad : {"", ".hidden", "a/b", "a\\b", "a:b", "default", "DEFAULT", "Custom"}) {
    EXPECT_FALSE(presetNameReads(bad)) << bad;
  }
}

TEST(SnagglesMappingView, ThePortPopUpOffersEachDevicesChoices) {
  const std::vector<std::string> places{"1", "2", "1a", "1b", "1c", "1d", "2a", "2b", "2c", "2d"};
  Screen screen;
  screen.click("Port:");
  screen.frame();
  screen.frame();
  for (const std::string& place : places) EXPECT_TRUE(screen.drawn("Port: " + place)) << place;
  EXPECT_FALSE(screen.drawn("Port: Automatic")) << "the keyboard is on a port of its own";
  screen.click("Port: 2c");
  MappingActions did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->keyboard.port, player::PortChoice::TwoC);

  screen.edits.device = MappingDevice::Controller;
  screen.settle();
  screen.click("Port:");
  screen.frame();
  screen.frame();
  EXPECT_TRUE(screen.drawn("Port: Automatic"));
  EXPECT_FALSE(screen.drawn("Port: Same as Controller"));
  for (const std::string& place : places) EXPECT_TRUE(screen.drawn("Port: " + place)) << place;
  screen.click("Port: 2");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->gamepad.port, player::PortChoice::Two);

  screen.edits.device = MappingDevice::Sony;
  screen.settle();
  screen.click("Port:");
  screen.frame();
  screen.frame();
  EXPECT_TRUE(screen.drawn("Port: Same as Controller"));
  EXPECT_TRUE(screen.drawn("Port: Automatic"));
  for (const std::string& place : places) EXPECT_TRUE(screen.drawn("Port: " + place)) << place;
  screen.click("Port: 2b");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->families.at(player::PadFamily::Sony).port, player::PortChoice::TwoB);

  screen.mapping.config = *did.changed;
  screen.settle();
  EXPECT_EQ(screen.after("Port:"), "2b");
  screen.pick("Port:", "Same as Controller");
  did = screen.take();
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->families.count(player::PadFamily::Sony), 0u);
}

TEST(SnagglesMappingView, ResetToBuiltInAnswers) {
  Screen screen;
  screen.click("B Field");
  screen.click("Reset All to Default");
  const MappingActions did = screen.take();
  EXPECT_TRUE(did.resetToBuiltIn);
  EXPECT_FALSE(did.changed.has_value());
  EXPECT_EQ(screen.field("B"), "Z") << "a capture under way is stopped";
}

TEST(SnagglesMappingView, AMappingThatDoesNotReadShowsItsErrorAndNoRows) {
  Screen screen;
  screen.mapping.error = "/somewhere/mine.snagpad: line 3: `jump` is not a button of the machine, and not `port`";
  screen.settle();
  EXPECT_TRUE(screen.says(screen.mapping.error));
  EXPECT_FALSE(screen.says("Device:"));
  for (const char* row : kRows) EXPECT_FALSE(screen.drawn(std::string(row) + " Field")) << row;
  EXPECT_TRUE(screen.drawn("Preset:")) << "another mapping can be chosen";
  EXPECT_TRUE(screen.drawn("Reset All to Default")) << "and this one written over with the shipped one";
}

}  // namespace
}  // namespace snaggletooth::snaggles
