#pragma once

// The controller mapping as Settings ▸ Controls shows it: the mapping in use, drawn
// with Dear ImGui's core into the window the caller began. It opens no device of
// its own: the caller reads the keyboard and the gamepads and hands what they hold
// to each drawing.
//
// At the top a Preset pop-up shows the preset selected and offers Default, each
// preset the person saved, Save as Preset…, which keeps the mapping in use under a
// name and selects it, and Import File…, which asks for a mapping file, keeps it as
// a preset named after it and selects it. The preset selected is the mapping in
// use, and every change on the screen is made to it. Default is the shipped
// mapping: choosing it puts the shipped mapping in use, and a change made while it
// is selected is the person's own mapping, which the pop-up shows as Custom until
// Default is chosen again or the change is saved as a preset. Delete beside the
// pop-up removes the preset selected. Reset All to Default selects Default, as
// choosing it does.
//
// A Device pop-up chooses what the rows show: the keyboard, the plain controller
// (every pad, by where its buttons sit), or one of the six pad families, whose rows
// read as the controller's until the family gives a button a mapping of its own.
// Under it each of the machine's twelve buttons, in the order Up, Down, Left,
// Right, Start, Select, A, B, X, Y, L, R, has a field saying what holds it,
// then the device's port, then a row for each of the sixteen hotkeys in the
// mapping's order: Reset, Pause, Save State, Load State, Next Slot, Previous Slot
// and Slot 1 to Slot 10 (`player::allHotkeys`). Clicking a field starts
// a capture: the next key, or the next controller button, stick or trigger pressed,
// replaces what holds the row; Add keeps what is there and adds the press; Escape
// stops the capture. A hotkey takes the key with the modifier keys held as it is
// pressed. Each row's Reset puts the row back to the shipped mapping's, and is dimmed
// where the row already is; on a family's row that the shipped mapping leaves to the
// controller, that is the controller's.
//
// Every change is checked before it is answered: written as `writePadConfig`
// writes it, read back to the same mapping, and its keys and hotkeys resolved. A
// change that does not pass is not answered; the reason is shown in red under its
// row and the row keeps what it had.
//
//   snaggles::MappingEdits edits;  // kept between drawings
//   const snaggles::MappingActions did = snaggles::drawMapping(view, edits, input, labelColumn);
//   if (did.changed) write(player::writePadConfig(*did.changed));
//   if (did.resetToBuiltIn) write(player::kDefaultPadConfig);
//   if (did.choosePreset) select(*did.choosePreset);  // empty for Default
//   if (did.savePreset) keepAndSelect(*did.savePreset, player::writePadConfig(view.config));
//   if (did.deletePreset) removeAfterAsking(*did.deletePreset);
//
// Every call is made on the thread that draws the window.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "player/pad_config.h"
#include "player/pads.h"
#include "player/panel.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::snaggles {

// One pad as the caller reads it at this drawing: where its buttons and axes stand,
// its family, the letters it prints, and its name.
struct CapturePad {
  player::PadInput input;
  player::PadFamily family = player::PadFamily::Unknown;
  player::FaceLabels labels;
  std::string name;
};

// What the devices hold at this drawing. The keyboard is read only while the
// window drawing the screen has the keyboard's focus; with none, `keysDown` is
// empty.
struct CaptureInput {
  std::vector<player::KeyId> keysDown;
  std::uint8_t modifiers = 0;  // the `player::KeyModifier` bits held
  std::vector<CapturePad> pads;
};

// A mapping the person saved under a name.
struct MappingPreset {
  std::string name;
  player::PadConfig config;  // filled from the built-in one, as a run fills it
};

// The mapping in use and what the screen needs to name keys. `config` is the
// mapping as a run uses it, filled from the built-in one, and `builtIn` the shipped
// one, which each Reset restores; `presets` are the person's, by name, and
// `presetName` what the pop-up shows: the preset selected, `Custom` for the
// person's own mapping changed from the shipped one, or empty for Default.
// `error` is why the file did not read, and while it is not empty the screen shows
// it, the Preset pop-up and Reset All to Default, and no rows.
// `keyName` names a key as the keyboard does and `idFor` reads a name back;
// `escape` is the key that stops a capture, and `modifierKeys` the keys a
// capture passes over.
struct MappingView {
  player::PadConfig config;
  player::PadConfig builtIn;
  std::vector<MappingPreset> presets;
  std::string presetName;
  std::string error;
  std::function<std::string(player::KeyId)> keyName;
  std::function<std::optional<player::KeyId>(std::string_view)> idFor;
  player::KeyboardKind keyboard = player::thisKeyboard();
  player::KeyId escape = 0;
  std::vector<player::KeyId> modifierKeys;
};

// What the rows show, in the Device pop-up's order.
enum class MappingDevice : std::uint8_t { Keyboard, Controller, Nintendo, Sony, Xbox, GameCube, Standard, Unknown };

// The pad family a device is, or nothing for the keyboard and the plain controller.
[[nodiscard]] std::optional<player::PadFamily> familyOf(MappingDevice device) noexcept;

// A hotkey's row: one for each of `player::allHotkeys`.
using Hotkey = player::Hotkey;

// A field waiting for a press: which row, whether the press is added to what is
// there, and the keys and pad sources already held when the capture began, which
// do not end it.
struct Capture {
  std::variant<Button, Hotkey> row = Button::B;
  bool add = false;
  std::vector<player::KeyId> keysHeld;
  std::vector<player::PadSource> padsHeld;
};

// What the caller keeps between drawings.
struct MappingEdits {
  MappingDevice device = MappingDevice::Keyboard;
  std::optional<Capture> capture;
  std::string problem;    // why the last change was refused, shown in red until the next change
  std::string problemAt;  // the label of the row it is shown under: `B`, `Port:`, `Reset:`
  std::optional<std::string> naming;  // the name typed for Save as Preset…, while its field shows
};

struct MappingActions {
  std::optional<player::PadConfig> changed;  // the mapping after the person's change
  bool resetToBuiltIn = false;               // Reset All to Default was clicked
  std::optional<std::string> choosePreset;   // a preset chosen in the pop-up; empty for Default
  std::optional<std::string> savePreset;     // Save as Preset…'s name: keep the mapping in use under it
  std::optional<std::string> deletePreset;   // Delete beside a saved preset
  bool importFile = false;                   // Import File… was chosen: ask for a mapping file
};

// What one drawing put where: every sentence and label in order, and each
// control's rectangle by its name: a row's field is `<label> Field` (`B Field`,
// `Reset: Field`), its buttons `<label> Add` and `<label> Reset`, and each
// choice of an open pop-up menu its label, a space and the choice: `Port: 2b`.
struct MappingLayout {
  std::vector<std::string> said;
  std::map<std::string, player::PanelRect> controls;
};

// Whether `name` can name a preset: not empty, not beginning with a dot, holding no
// `/`, backslash or `:`, so it is a file name on every platform, and not `Default`
// or `Custom` in any case, which the Preset pop-up shows for the shipped mapping and
// for the person's own.
[[nodiscard]] bool presetNameReads(std::string_view name) noexcept;

// The screen, drawn at the cursor in the current window; `labels` is where a
// labelled control begins, past its label.
[[nodiscard]] MappingActions drawMapping(const MappingView& view, MappingEdits& edits, const CaptureInput& input,
                                         float labels, MappingLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
