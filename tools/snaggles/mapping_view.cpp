#include "snaggles/mapping_view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"

namespace snaggletooth::snaggles {
namespace {

using player::PadConfig;
using player::PadSource;
using player::PortChoice;

constexpr ImVec4 kHint{0.62f, 0.62f, 0.66f, 1.0f};
constexpr ImVec4 kRed{0.94f, 0.36f, 0.36f, 1.0f};
constexpr const char* kWaiting = "Press a key or a controller button…";

constexpr std::array<const char*, 8> kDevices{"Keyboard", "Controller", "Nintendo", "Sony",
                                             "Xbox",     "GameCube",   "Standard", "Unknown"};

// The ten places a controller is put, as the Port pop-up offers them.
constexpr std::array<const char*, 10> kPlaces{"1", "2", "1a", "1b", "1c", "1d", "2a", "2b", "2c", "2d"};
constexpr const char* kAutomatic = "Automatic";
constexpr const char* kSameAsController = "Same as Controller";
constexpr const char* kDefault = "Default";
constexpr const char* kSaveAs = "Save as Preset…";
constexpr const char* kImport = "Import File…";

// The order the rows are drawn in: the pad's directions, Start and Select, then the
// face buttons and the shoulders.
constexpr std::array<Button, kButtonCount> kRowOrder{Button::Up, Button::Down, Button::Left, Button::Right,
                                                    Button::Start, Button::Select, Button::A, Button::B,
                                                    Button::X, Button::Y, Button::L, Button::R};

// A button's name as a row's label.
const char* buttonTitle(Button button) {
  switch (button) {
    case Button::B: return "B";
    case Button::Y: return "Y";
    case Button::Select: return "Select";
    case Button::Start: return "Start";
    case Button::Up: return "Up";
    case Button::Down: return "Down";
    case Button::Left: return "Left";
    case Button::Right: return "Right";
    case Button::A: return "A";
    case Button::X: return "X";
    case Button::L: return "L";
    case Button::R: return "R";
  }
  return "";
}

const char* hotkeyTitle(Hotkey hotkey) { return hotkey == Hotkey::Reset ? "Reset:" : "Pause:"; }

std::string rowLabel(const std::variant<Button, Hotkey>& row) {
  return std::holds_alternative<Button>(row) ? buttonTitle(std::get<Button>(row)) : hotkeyTitle(std::get<Hotkey>(row));
}

// Each word's first letter in capitals: `left stick up` reads `Left Stick Up`.
std::string titled(std::string text) {
  bool start = true;
  for (char& c : text) {
    if (start && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    start = c == ' ';
  }
  return text;
}

// A pad source as a field shows it, in title case: a place on the pad, `South`,
// `Left Stick Up`, or a letter it prints, `B`.
std::string sourceText(const PadSource& source) { return titled(player::padSourceName(source)); }

// Every place on a pad a mapping can name, letters aside, in the file's order.
std::vector<PadSource> padPlaces() {
  std::vector<PadSource> places;
  for (std::size_t b = 0; b < player::kPadButtonCount; ++b) {
    places.push_back(PadSource{.kind = PadSource::Kind::Button,
                               .button = static_cast<player::PadButton>(b),
                               .axis = player::PadAxis::LeftX,
                               .label = player::FaceLabel::None});
  }
  for (const PadSource::Kind kind : {PadSource::Kind::AxisLow, PadSource::Kind::AxisHigh}) {
    for (std::size_t a = 0; a < player::kPadAxisCount; ++a) {
      const PadSource source{.kind = kind,
                             .button = player::PadButton::South,
                             .axis = static_cast<player::PadAxis>(a),
                             .label = player::FaceLabel::None};
      if (!player::padSourceName(source).empty()) places.push_back(source);
    }
  }
  return places;
}

// The places a pad holds now, read as `padFromGamepad` reads them; with `letters`,
// a face button the pad prints a letter on is that letter.
std::vector<PadSource> heldOn(const CapturePad& pad, bool letters) {
  static const std::vector<PadSource> kPlacesOnAPad = padPlaces();
  std::vector<PadSource> held;
  for (const PadSource& place : kPlacesOnAPad) {
    player::GamepadMap one;
    one.sources[0] = {place};
    if (!player::padFromGamepad(pad.input, one).holds(Button::B)) continue;
    bool lettered = false;
    if (letters && place.kind == PadSource::Kind::Button) {
      for (const player::FaceLabel label : {player::FaceLabel::A, player::FaceLabel::B, player::FaceLabel::X,
                                            player::FaceLabel::Y}) {
        if (pad.labels.position(label) != place.button) continue;
        held.push_back(PadSource{.kind = PadSource::Kind::Label,
                                 .button = player::PadButton::South,
                                 .axis = player::PadAxis::LeftX,
                                 .label = label});
        lettered = true;
      }
    }
    if (!lettered) held.push_back(place);
  }
  return held;
}

std::vector<PadSource> heldOnAny(const CaptureInput& input, bool letters) {
  std::vector<PadSource> held;
  for (const CapturePad& pad : input.pads) {
    for (const PadSource& source : heldOn(pad, letters)) {
      if (std::find(held.begin(), held.end(), source) == held.end()) held.push_back(source);
    }
  }
  return held;
}

template <typename T>
bool contains(const std::vector<T>& items, const T& item) {
  return std::find(items.begin(), items.end(), item) != items.end();
}

class Screen {
 public:
  Screen(const MappingView& view, MappingEdits& edits, const CaptureInput& input, float labels, MappingLayout* layout)
      : view_(view), edits_(edits), input_(input), labels_(labels), layout_(layout) {}

  MappingActions draw() {
    // A mapping that does not read shows why, and the Preset pop-up, so another can
    // be chosen; there are no rows to change.
    if (!view_.error.empty()) {
      presets();
      gap();
      problem(view_.error);
      return did_;
    }
    take();
    presets();
    gap();
    device();
    for (const Button button : kRowOrder) row(button);
    port();
    gap();
    ImGui::SeparatorText("Hotkeys");
    said("Hotkeys");
    hotkey(Hotkey::Reset);
    hotkey(Hotkey::Pause);
    hint("Hold the modifier keys and press a key.");
    return did_;
  }

 private:
  [[nodiscard]] std::optional<player::PadFamily> family() const { return familyOf(edits_.device); }
  [[nodiscard]] const PadConfig& config() const { return view_.config; }

  // The family's own section, or nothing where it gives none.
  [[nodiscard]] const player::GamepadSection* own() const {
    const std::optional<player::PadFamily> f = family();
    if (!f) return nullptr;
    const auto found = config().families.find(*f);
    return found == config().families.end() ? nullptr : &found->second;
  }

  // Whether the device is a family whose own section names a letter, so a face
  // button pressed for it is bound as the letter the pad prints there.
  [[nodiscard]] bool readsLetters() const {
    const player::GamepadSection* section = own();
    if (section == nullptr) return false;
    for (const std::vector<PadSource>& sources : section->sources) {
      for (const PadSource& source : sources) {
        if (source.kind == PadSource::Kind::Label) return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::string keyText(const std::string& name) const {
    if (view_.idFor && view_.keyName) {
      if (const std::optional<player::KeyId> id = view_.idFor(name)) return view_.keyName(*id);
    }
    return name;
  }

  [[nodiscard]] std::string chordText(const player::ChordName& chord) const {
    std::string text;
    if ((chord.modifiers & player::kModifierCmdOrCtrl) != 0) text += "Cmd or Ctrl+";
    if ((chord.modifiers & player::kModifierCmd) != 0) text += "Cmd+";
    if ((chord.modifiers & player::kModifierCtrl) != 0) text += "Ctrl+";
    if ((chord.modifiers & player::kModifierAlt) != 0) text += "Alt+";
    if ((chord.modifiers & player::kModifierShift) != 0) text += "Shift+";
    return text + keyText(chord.key);
  }

  template <typename T, typename Name>
  static std::string joined(const std::vector<T>& items, const Name& name) {
    std::string out;
    for (const T& item : items) {
      if (!out.empty()) out += ", ";
      out += name(item);
    }
    return out;
  }

  // ---- what one drawing records --------------------------------------------------

  void record(const std::string& key) {
    if (layout_ == nullptr) return;
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    layout_->controls[key] = player::PanelRect{.left = min.x, .top = min.y, .right = max.x, .bottom = max.y};
  }
  void said(const std::string& text) {
    if (layout_ != nullptr) layout_->said.push_back(text);
  }
  void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    said(text);
  }
  void problem(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kRed);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    said(text);
  }
  void label(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    said(text);
    ImGui::SameLine(labels_);
  }
  static void gap() { ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y)); }

  // A pop-up menu of `choices` showing `shown`; answers the choice picked.
  std::optional<std::string> choice(const char* text, const char* id, const std::string& shown,
                                    const std::vector<std::string>& choices) {
    label(text);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    std::optional<std::string> picked;
    const bool open = ImGui::BeginCombo(id, shown.c_str(), ImGuiComboFlags_HeightLargest);
    record(text);
    said(shown);
    if (open) {
      for (const std::string& one : choices) {
        if (ImGui::Selectable(one.c_str(), one == shown)) picked = one;
        record(std::string(text) + " " + one);
      }
      ImGui::EndCombo();
    }
    return picked;
  }

  // ---- the capture -----------------------------------------------------------------

  // A capture ended by this drawing's input: the first key down since it began
  // that is not a modifier key, or for a pad device's button row the first place
  // on a pad newly held. Escape stops it.
  void take() {
    if (!edits_.capture) return;
    Capture& capture = *edits_.capture;
    // A key or a place let go since the capture began counts again when pressed again.
    std::erase_if(capture.keysHeld, [&](player::KeyId k) { return !contains(input_.keysDown, k); });
    const bool letters = readsLetters();
    const std::vector<PadSource> held = heldOnAny(input_, letters);
    std::erase_if(capture.padsHeld, [&](const PadSource& s) { return !contains(held, s); });

    const bool keys = edits_.device == MappingDevice::Keyboard || std::holds_alternative<Hotkey>(capture.row);
    for (const player::KeyId key : input_.keysDown) {
      if (contains(capture.keysHeld, key) || contains(view_.modifierKeys, key)) continue;
      if (key == view_.escape) {
        edits_.capture.reset();
        return;
      }
      if (!keys) continue;
      bindKey(capture, key);
      edits_.capture.reset();
      return;
    }
    if (keys) return;
    for (const PadSource& source : held) {
      if (contains(capture.padsHeld, source)) continue;
      bindPad(capture, source);
      edits_.capture.reset();
      return;
    }
  }

  void bindKey(const Capture& capture, player::KeyId key) {
    PadConfig after = config();
    const std::string name = view_.keyName ? view_.keyName(key) : std::string();
    if (std::holds_alternative<Hotkey>(capture.row)) {
      const bool reset = std::get<Hotkey>(capture.row) == Hotkey::Reset;
      std::vector<player::ChordName>& chords = reset ? after.hotkeys.reset : after.hotkeys.pause;
      const player::ChordName chord{.modifiers = static_cast<std::uint8_t>(input_.modifiers & 0x0F), .key = name};
      if (!capture.add) chords.clear();
      if (!contains(chords, chord)) chords.push_back(chord);
      (reset ? after.hotkeys.resetGiven : after.hotkeys.pauseGiven) = true;
    } else {
      const std::size_t at = static_cast<std::size_t>(std::get<Button>(capture.row));
      std::vector<std::string>& keys = after.keyboard.keys[at];
      if (!capture.add) keys.clear();
      if (!contains(keys, name)) keys.push_back(name);
      after.keyboard.given[at] = true;
    }
    answer(std::move(after), rowLabel(capture.row), name);
  }

  void bindPad(const Capture& capture, const PadSource& source) {
    PadConfig after = config();
    const std::size_t at = static_cast<std::size_t>(std::get<Button>(capture.row));
    player::GamepadSection* section = &after.gamepad;
    if (const std::optional<player::PadFamily> f = family()) {
      section = &after.families[*f];
      if (!section->given[at]) section->sources[at] = after.gamepad.sources[at];
    }
    std::vector<PadSource>& sources = section->sources[at];
    if (!capture.add) sources.clear();
    if (!contains(sources, source)) sources.push_back(source);
    section->given[at] = true;
    answer(std::move(after), rowLabel(capture.row), player::padSourceName(source));
  }

  // `after` answered where it is written and read back the same and its keys and
  // hotkeys resolve; otherwise the reason is kept under `row`.
  void answer(PadConfig after, const std::string& row, const std::string& name) {
    std::string error;
    const std::optional<PadConfig> read = player::parsePadConfig(player::writePadConfig(after), error);
    if (read && *read != after) error = "`" + name + "` can't be written in the mapping file.";
    if (error.empty()) {
      const std::optional<player::KeyboardMap> keys = player::resolveKeyboard(after, view_.idFor, error);
      if (keys) static_cast<void>(player::resolveHotkeys(after, *keys, view_.keyboard, view_.idFor, error));
    }
    if (!error.empty()) {
      edits_.problem = error;
      edits_.problemAt = row;
      return;
    }
    edits_.problem.clear();
    edits_.problemAt.clear();
    did_.changed = std::move(after);
  }

  void start(const std::variant<Button, Hotkey>& row, bool add) {
    edits_.capture = Capture{.row = row, .add = add, .keysHeld = input_.keysDown,
                             .padsHeld = heldOnAny(input_, readsLetters())};
  }

  [[nodiscard]] bool capturing(const std::variant<Button, Hotkey>& row) const {
    return edits_.capture && edits_.capture->row == row;
  }

  // ---- the rows --------------------------------------------------------------------

  void device() {
    std::vector<std::string> choices(kDevices.begin(), kDevices.end());
    if (const std::optional<std::string> picked =
            choice("Device:", "##device", kDevices[static_cast<std::size_t>(edits_.device)], choices)) {
      const auto at = std::find(choices.begin(), choices.end(), *picked) - choices.begin();
      edits_.device = static_cast<MappingDevice>(at);
      edits_.capture.reset();
      edits_.problem.clear();
    }
    hint("Click a button's field, then press the key or controller button you want for it. Add keeps what's "
         "there and adds the press.");
    gap();
  }

  // A row's field and its two buttons: the field starts a capture that replaces
  // what is there, Add one that adds the press, and Reset puts the row back to the
  // shipped mapping's, dimmed where the row already is.
  void field(const std::variant<Button, Hotkey>& row, const std::string& text, bool borrowed, bool atDefault) {
    const std::string name = rowLabel(row);
    label(name.c_str());
    const ImGuiStyle& style = ImGui::GetStyle();
    const float buttons = ImGui::CalcTextSize("Add").x + ImGui::CalcTextSize("Reset").x + style.FramePadding.x * 4.0f +
                          style.ItemSpacing.x * 2.0f;
    const float width = std::max(ImGui::GetContentRegionAvail().x - buttons, 1.0f);
    const bool waiting = capturing(row);
    const std::string shown = waiting ? kWaiting : text;
    if (borrowed && !waiting) ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    const bool clicked = ImGui::Button((shown + "##" + name).c_str(), ImVec2(width, 0.0f));
    if (borrowed && !waiting) ImGui::PopStyleColor();
    said(shown);
    record(name + " Field");
    if (clicked) start(row, false);
    ImGui::SameLine();
    if (ImGui::Button(("Add##" + name).c_str())) start(row, true);
    said("Add");
    record(name + " Add");
    ImGui::SameLine();
    if (resetButton(name, atDefault)) resetRow(row);
    if (!edits_.problem.empty() && edits_.problemAt == name) problem(edits_.problem);
  }

  // A row's Reset, dimmed where the row is the shipped mapping's; true when clicked.
  bool resetButton(const std::string& name, bool atDefault) {
    ImGui::BeginDisabled(atDefault);
    const bool clicked = ImGui::Button(("Reset##" + name).c_str());
    ImGui::EndDisabled();
    said("Reset");
    record(name + " Reset");
    return clicked;
  }

  void row(Button button) {
    const std::size_t at = static_cast<std::size_t>(button);
    if (edits_.device == MappingDevice::Keyboard) {
      field(button, joined(config().keyboard.keys[at], [&](const std::string& key) { return keyText(key); }), false,
            rowAtDefault(button));
      return;
    }
    const player::GamepadSection* section = own();
    const bool overridden = section != nullptr && section->given[at];
    const std::vector<PadSource>& sources = overridden ? section->sources[at] : config().gamepad.sources[at];
    field(button, joined(sources, sourceText), family().has_value() && !overridden, rowAtDefault(button));
  }

  // The shipped mapping's own section for the device's family, or nothing.
  [[nodiscard]] const player::GamepadSection* builtInOwn() const {
    const std::optional<player::PadFamily> f = family();
    if (!f) return nullptr;
    const auto found = view_.builtIn.families.find(*f);
    return found == view_.builtIn.families.end() ? nullptr : &found->second;
  }

  // The keys a list of names stands for, a name the keyboard does not know as itself.
  [[nodiscard]] std::vector<std::string> keysOf(const std::vector<std::string>& names) const {
    std::vector<std::string> out;
    for (const std::string& name : names) out.push_back(keyText(name));
    return out;
  }

  [[nodiscard]] bool sameChords(const std::vector<player::ChordName>& a, const std::vector<player::ChordName>& b) const {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i].modifiers != b[i].modifiers || keyText(a[i].key) != keyText(b[i].key)) return false;
    }
    return true;
  }

  [[nodiscard]] bool rowAtDefault(Button button) const {
    const std::size_t at = static_cast<std::size_t>(button);
    const PadConfig& shipped = view_.builtIn;
    if (edits_.device == MappingDevice::Keyboard) return keysOf(config().keyboard.keys[at]) == keysOf(shipped.keyboard.keys[at]);
    if (!family()) return config().gamepad.sources[at] == shipped.gamepad.sources[at];
    const player::GamepadSection* mine = own();
    const player::GamepadSection* theirs = builtInOwn();
    const bool mineGiven = mine != nullptr && mine->given[at];
    const bool theirsGiven = theirs != nullptr && theirs->given[at];
    if (mineGiven != theirsGiven) return false;
    return !mineGiven || mine->sources[at] == theirs->sources[at];
  }

  // A family's section that maps no button and pins no port is not kept.
  static void dropIfEmpty(PadConfig& after, player::PadFamily f) {
    const auto found = after.families.find(f);
    if (found == after.families.end()) return;
    if (found->second.port) return;
    if (std::any_of(found->second.given.begin(), found->second.given.end(), [](bool given) { return given; })) return;
    after.families.erase(found);
  }

  void resetRow(const std::variant<Button, Hotkey>& row) {
    edits_.capture.reset();
    PadConfig after = config();
    const PadConfig& shipped = view_.builtIn;
    if (std::holds_alternative<Hotkey>(row)) {
      if (std::get<Hotkey>(row) == Hotkey::Reset) {
        after.hotkeys.reset = shipped.hotkeys.reset;
        after.hotkeys.resetGiven = shipped.hotkeys.resetGiven;
      } else {
        after.hotkeys.pause = shipped.hotkeys.pause;
        after.hotkeys.pauseGiven = shipped.hotkeys.pauseGiven;
      }
      answer(std::move(after), rowLabel(row), "");
      return;
    }
    const std::size_t at = static_cast<std::size_t>(std::get<Button>(row));
    if (edits_.device == MappingDevice::Keyboard) {
      after.keyboard.keys[at] = shipped.keyboard.keys[at];
      after.keyboard.given[at] = shipped.keyboard.given[at];
    } else if (const std::optional<player::PadFamily> f = family()) {
      const player::GamepadSection* theirs = builtInOwn();
      if (theirs != nullptr && theirs->given[at]) {
        after.families[*f].given[at] = true;
        after.families[*f].sources[at] = theirs->sources[at];
      } else if (after.families.count(*f) != 0) {
        after.families[*f].given[at] = false;
        after.families[*f].sources[at].clear();
        dropIfEmpty(after, *f);
      }
    } else {
      after.gamepad.sources[at] = shipped.gamepad.sources[at];
      after.gamepad.given[at] = shipped.gamepad.given[at];
    }
    answer(std::move(after), rowLabel(row), "");
  }

  [[nodiscard]] std::optional<PortChoice> portOf(const PadConfig& from) const {
    if (edits_.device == MappingDevice::Keyboard) return from.keyboard.port;
    if (const std::optional<player::PadFamily> f = family()) {
      const auto found = from.families.find(*f);
      return found == from.families.end() ? std::nullopt : found->second.port;
    }
    return from.gamepad.port;
  }

  void setPort(PadConfig& after, const std::optional<PortChoice>& chosen) const {
    if (edits_.device == MappingDevice::Keyboard) {
      after.keyboard.port = chosen;
    } else if (const std::optional<player::PadFamily> f = family()) {
      after.families[*f].port = chosen;
      dropIfEmpty(after, *f);
    } else {
      after.gamepad.port = chosen;
    }
  }

  void port() {
    std::vector<std::string> choices;
    std::string shown;
    if (edits_.device == MappingDevice::Keyboard) {
      shown = player::portChoiceName(config().keyboard.port.value_or(PortChoice::One));
    } else {
      const std::optional<PortChoice> given = portOf(config());
      if (family()) choices.emplace_back(kSameAsController);
      choices.emplace_back(kAutomatic);
      shown = !given                         ? (family() ? kSameAsController : kAutomatic)
              : *given == PortChoice::Auto ? kAutomatic
                                             : std::string(player::portChoiceName(*given));
    }
    choices.insert(choices.end(), kPlaces.begin(), kPlaces.end());
    gap();
    const std::optional<std::string> picked = choice("Port:", "##port", shown, choices);
    ImGui::SameLine();
    // The keyboard is on port 1 and the controller on the lowest port free where the
    // file says nothing, so those read as said.
    const auto settled = [&](const std::optional<PortChoice>& p) -> std::optional<PortChoice> {
      if (edits_.device == MappingDevice::Keyboard) return p.value_or(PortChoice::One);
      if (!family()) return p.value_or(PortChoice::Auto);
      return p;
    };
    const bool reset = resetButton("Port:", settled(portOf(config())) == settled(portOf(view_.builtIn)));
    if (!edits_.problem.empty() && edits_.problemAt == "Port:") problem(edits_.problem);
    if (reset) {
      edits_.capture.reset();
      PadConfig after = config();
      setPort(after, portOf(view_.builtIn));
      answer(std::move(after), "Port:", "");
      return;
    }
    if (!picked) return;
    edits_.capture.reset();
    const std::optional<PortChoice> chosen =
        *picked == kSameAsController ? std::nullopt
                                     : player::portChoiceFromName(*picked == kAutomatic ? "auto" : *picked);
    PadConfig after = config();
    setPort(after, chosen);
    answer(std::move(after), "Port:", *picked);
  }

  void hotkey(Hotkey which) {
    const bool reset = which == Hotkey::Reset;
    const std::vector<player::ChordName>& chords = reset ? config().hotkeys.reset : config().hotkeys.pause;
    const std::vector<player::ChordName>& shipped = reset ? view_.builtIn.hotkeys.reset : view_.builtIn.hotkeys.pause;
    field(which, joined(chords, [&](const player::ChordName& chord) { return chordText(chord); }), false,
          sameChords(chords, shipped));
  }

  // ---- the presets -----------------------------------------------------------------

  // The Preset pop-up, Delete beside it, the name field while Save as Preset… is
  // under way, and Reset All to Default.
  void presets() {
    const std::string shown = view_.presetName.empty() ? std::string(kDefault) : view_.presetName;
    std::vector<std::string> choices{kDefault};
    for (const MappingPreset& preset : view_.presets) choices.push_back(preset.name);
    choices.emplace_back(kSaveAs);
    choices.emplace_back(kImport);
    const std::optional<std::string> picked = choice("Preset:", "##preset", shown, choices);
    ImGui::SameLine();
    const bool saved = std::any_of(view_.presets.begin(), view_.presets.end(),
                                   [&](const MappingPreset& preset) { return preset.name == view_.presetName; });
    ImGui::BeginDisabled(!saved);
    if (ImGui::Button("Delete##preset")) did_.deletePreset = view_.presetName;
    ImGui::EndDisabled();
    said("Delete");
    record("Preset: Delete");
    if (!edits_.problem.empty() && edits_.problemAt == "Preset:") problem(edits_.problem);
    if (picked) {
      edits_.capture.reset();
      if (*picked == kSaveAs) {
        edits_.naming = std::string();
      } else if (*picked == kImport) {
        did_.importFile = true;
      } else {
        edits_.problem.clear();
        did_.choosePreset = *picked == kDefault ? std::string() : *picked;
      }
    }
    if (edits_.naming) naming();
    gap();
    if (ImGui::Button("Reset All to Default")) {
      edits_.capture.reset();
      edits_.problem.clear();
      did_.resetToBuiltIn = true;
    }
    said("Reset All to Default");
    record("Reset All to Default");
  }

  // Save as Preset…'s name: Save keeps the mapping in use under it, as Return does;
  // Cancel puts the field away.
  void naming() {
    label("Name:");
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "%s", edits_.naming->c_str());
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    const bool entered =
        ImGui::InputText("##presetName", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue);
    *edits_.naming = buffer;
    record("Name:");
    const bool reads = presetNameReads(*edits_.naming);
    ImGui::SameLine();
    ImGui::BeginDisabled(!reads);
    const bool save = ImGui::Button("Save##preset");
    ImGui::EndDisabled();
    said("Save");
    record("Name: Save");
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel##preset");
    said("Cancel");
    record("Name: Cancel");
    const bool taken = std::any_of(view_.presets.begin(), view_.presets.end(),
                                   [&](const MappingPreset& preset) { return preset.name == *edits_.naming; });
    if (!edits_.naming->empty() && !reads) {
      problem("A preset's name can't be Default or Custom, start with a dot, or contain / \\ or :.");
    } else if (taken) {
      const std::string replaces = "Saving replaces the preset named " + *edits_.naming + ".";
      hint(replaces.c_str());
    }
    if ((save || entered) && reads) {
      did_.savePreset = *edits_.naming;
      edits_.naming.reset();
    } else if (cancel) {
      edits_.naming.reset();
    }
  }

  const MappingView& view_;
  MappingEdits& edits_;
  const CaptureInput& input_;
  float labels_;
  MappingLayout* layout_;
  MappingActions did_;
};

}  // namespace

bool presetNameReads(std::string_view name) noexcept {
  if (name.empty() || name.front() == '.') return false;
  if (name.find_first_of("/\\:") != std::string_view::npos) return false;
  const auto is = [name](std::string_view word) {
    if (name.size() != word.size()) return false;
    for (std::size_t i = 0; i < name.size(); ++i) {
      const char c = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] - 'A' + 'a') : name[i];
      if (c != word[i]) return false;
    }
    return true;
  };
  return !is("default") && !is("custom");
}

std::optional<player::PadFamily> familyOf(MappingDevice device) noexcept {
  switch (device) {
    case MappingDevice::Keyboard:
    case MappingDevice::Controller: return std::nullopt;
    case MappingDevice::Nintendo: return player::PadFamily::Nintendo;
    case MappingDevice::Sony: return player::PadFamily::Sony;
    case MappingDevice::Xbox: return player::PadFamily::Xbox;
    case MappingDevice::GameCube: return player::PadFamily::GameCube;
    case MappingDevice::Standard: return player::PadFamily::Standard;
    case MappingDevice::Unknown: return player::PadFamily::Unknown;
  }
  return std::nullopt;
}

MappingActions drawMapping(const MappingView& view, MappingEdits& edits, const CaptureInput& input, float labels,
                           MappingLayout* layout) {
  return Screen(view, edits, input, labels, layout).draw();
}

}  // namespace snaggletooth::snaggles
