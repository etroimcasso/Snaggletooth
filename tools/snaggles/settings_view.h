#pragma once

// The Settings window's contents, drawn with Dear ImGui's core into the frame
// the caller began: a tab bar across the top — General, Controls, Recording,
// Performance, Disassembly, Diagnostics — each tab holding its settings with a
// line under each saying what it does. The drawing answers what the person
// changed, as the settings after the change, and which chooser they asked for:
//
//   ImGui::NewFrame();  // or PanelHost::begin
//   const snaggles::SettingsActions did = snaggles::drawSettings(shown, edits, view);
//   if (did.changed) apply(*did.changed);
//   if (did.choose) snaggles::askForFile(*did.choose, window);  // `dialogs.h`
//
// Play Sound, Window Size, Pixel Shape, Interface Size and Pause When Snaggles Is
// in the Background apply at once; while a game is open every other tab, and
// General above those five, ends with `Changes take effect the next time you open
// a game.` Window Size shows `Custom` while the window is at a size the person gave
// it, and choosing a size, the one shown included, puts the window at it. While a
// disassembly is open the two thread boxes show checked and dimmed, `On while
// disassembling.` beside them. A size field reads as the
// `--disasm-*` options do (`player::parseGigabytes`) and Stop After as whole
// seconds; a field that does not read is underlined in red with what it takes and
// changes nothing.
//
// The Controls tab holds the controller mapping (`mapping_view.h`) where
// `SettingsView::mapping` is given, with what the devices hold at this drawing in
// `SettingsView::capture`; what the person does there is answered as
// `SettingsActions::mapping`. Where the mapping in use is a file of the person's
// (`SettingsView::mappingFile`), the tab says Snaggles writes it whole:
//
//   const snaggles::SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
//                                     .mapping = &mapping, .capture = &input, .mappingFile = path};
//   const snaggles::SettingsActions did = snaggles::drawSettings(shown, edits, view);
//   if (did.mapping.changed) write(player::writePadConfig(*did.mapping.changed));

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "player/panel.h"
#include "snaggles/mapping_view.h"
#include "snaggles/settings.h"

namespace snaggletooth::snaggles {

enum class SettingsTab : std::uint8_t { General, Controls, Recording, Performance, Disassembly, Diagnostics };

// What the drawing needs besides the settings.
struct SettingsView {
  bool gameOpen = false;
  bool disassembling = false;
  unsigned cores = 1;  // the machine's cores, the most the Threads menu offers
  bool customSize = false;  // the window is at a size the person gave it, not a preset
  const MappingView* mapping = nullptr;   // the controller mapping, shown on the Controls tab; none shows none
  const CaptureInput* capture = nullptr;  // what the keyboard and the gamepads hold at this drawing
  std::string mappingFile;  // the person's file the mapping is read from and written to; empty for the built-in one
};

// The text in the window's typed fields, kept by the caller between drawings, and
// the tab to show at the next drawing.
struct SettingsEdits {
  std::string ram;  // GB
  std::string files;
  std::string snapshots;
  std::string stopAfter;  // seconds
  bool seeded = false;    // false: the fields take the settings' values at the next drawing
  std::optional<SettingsTab> show;  // the tab the next drawing selects, then cleared
  MappingEdits mapping;             // the mapping's device, a capture under way, a refusal and a preset's name
};

struct SettingsActions {
  std::optional<Settings> changed;  // the settings after what the person changed
  std::optional<Ask> choose;        // a file or folder chooser asked for
  std::optional<unsigned> preset;   // a Window Size chosen, which the window takes even where the setting is that size
  MappingActions mapping;           // what the person did to the controller mapping
};

// What one drawing put where, for a caller that reads it back: every sentence and
// label it drew, and what each pop-up menu and each mapping field shows, in order;
// and each control's rectangle by its label, and each choice of an open pop-up menu
// by its label, a space and the choice: `Pixel Shape: TV`. The mapping's controls
// are named as `MappingLayout` names them.
struct SettingsLayout {
  SettingsTab tab = SettingsTab::General;  // the tab drawn
  std::vector<std::string> said;
  std::map<std::string, player::PanelRect> controls;
};

// Draws the window's contents over the whole display and answers what the person
// did; `layout`, where given, is filled.
[[nodiscard]] SettingsActions drawSettings(const Settings& shown, SettingsEdits& edits, const SettingsView& view,
                                           SettingsLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
