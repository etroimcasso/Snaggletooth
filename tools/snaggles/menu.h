#pragma once

// Snaggles's menus as data: what each menu holds, in order, with each item's
// title, chord, command, and whether it is enabled and checked, for the state the
// application is in. Each platform's menu bar is drawn from this — AppKit's on the
// Mac, a Win32 menu on Windows, a menu bar drawn with Dear ImGui on Linux — and is
// asked for it again whenever the state changes:
//
//   snaggles::MenuState state;
//   state.hasGame = true;
//   state.running = true;
//   state.chords[static_cast<std::size_t>(player::Hotkey::Pause)] =
//       snaggles::MenuChord{.modifiers = player::kModifierCmd, .key = "P"};
//   const std::vector<snaggles::Menu> bar = snaggles::menuBar(state, snaggles::Platform::Mac);
//
// The Mac's bar is the application menu (About Snaggles, Settings…, Services, Hide
// Snaggles, Hide Others, Show All, Quit Snaggles), File, Emulation, Input, View
// and Window. Windows and Linux have File, Emulation, Input, View and Window,
// Settings… and Exit (Quit on Linux) at the end of File, and on Windows `&` marks
// each item's mnemonic. Open Recent lists the recent games, then the recent disassemblies,
// each newest first, a separator between the two, and Clear Menu last.
//
// Emulation holds Resume, Pause and Stop; Reset; Save State, Load State and Slot,
// a submenu of the slots 1 to 10, each saying whether a state is kept in it —
// `3 — Saved`, `4 — Empty` — and the one standing checked; Next Slot and Previous
// Slot; then Speed. Each item a hotkey works carries that hotkey's first chord
// (`MenuState::chords`). Save State, Load State and Slot are dimmed with no game,
// Save State and Load State while the game closes too, and Load State in a run
// that disassembles as it plays or reads or writes a script (`loadsStates`).
//
// View holds Window Size, 1× to 6×, the preset standing checked, none checked
// while the window is at a size of the person's, and every one dimmed in full
// screen; then the full-screen item: on the Mac Enter Full Screen, Exit Full
// Screen while in it, ⌘Return; on Windows and Linux Full Screen, checked while in
// it, F11, and Alt+Return beside it (`isFullScreenKey`).
//
// Input holds Port 1 and Port 2, each a submenu of Automatic, Controller, Multitap
// and None, what the settings' `port 1` and `port 2` hold checked
// (`player::PortSetting`); every item is enabled, with a game or without one.
// Choosing one is `Command::PortKind`, its value `portKindValue(port, kind)`:
//
//   const snaggles::MenuCommand chosen{.command = snaggles::Command::PortKind,
//                                      .value = snaggles::portKindValue(JoypadPort::Two,
//                                                                       player::PortSetting::Multitap)};
//   const JoypadPort port = snaggles::portOfValue(chosen.value);         // JoypadPort::Two
//   const player::PortSetting kind = snaggles::kindOfValue(chosen.value);  // PortSetting::Multitap
//
// Nothing here opens a window or reads a key.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <array>

#include "player/display.h"
#include "player/pad_config.h"
#include "player/pads.h"
#include "player/user_files.h"
#include "snaggles/settings.h"

namespace snaggletooth::snaggles {

enum class Platform : std::uint8_t { Mac, Windows, Linux };

// The platform this was compiled for.
[[nodiscard]] Platform thisPlatform() noexcept;

// What choosing an item does. The Mac's standard items, from Services to Bring
// All to Front, are performed by AppKit itself.
enum class Command : std::uint8_t {
  None,
  About,
  Settings,
  OpenGame,
  NewDisassembly,
  OpenDisassembly,
  ToggleStats,
  AttachStats,  // the stats attached to the game's window, or in a window of their own
  OpenRecent,  // `MenuItem::value` is the entry's place in the recent list
  ClearRecent,
  CloseWindow,  // the Mac
  CloseGame,    // Windows and Linux
  Quit,
  Resume,
  Pause,
  Stop,
  Reset,
  SaveState,
  LoadState,
  StateSlot,   // `MenuItem::value` is the slot, 1 to 10
  NextSlot,
  PreviousSlot,
  Speed,       // `MenuItem::value` is the percent, or 0 for Unlimited
  WindowSize,  // `MenuItem::value` is the multiple, 1 to 6
  FullScreen,  // the game's window into or out of full screen
  PortKind,    // `MenuItem::value` is `portKindValue(port, kind)`
  Services,
  Hide,
  HideOthers,
  ShowAll,
  Minimize,
  Zoom,
  BringAllToFront,
};

// A `Command::PortKind` item's value: the port's index times 4, plus the kind.
[[nodiscard]] constexpr int portKindValue(JoypadPort port, player::PortSetting kind) noexcept {
  return static_cast<int>(port) * 4 + static_cast<int>(kind);
}
// The port and the kind a `Command::PortKind` item's value names.
[[nodiscard]] constexpr JoypadPort portOfValue(int value) noexcept {
  return value / 4 == 0 ? JoypadPort::One : JoypadPort::Two;
}
[[nodiscard]] constexpr player::PortSetting kindOfValue(int value) noexcept {
  return static_cast<player::PortSetting>(value % 4);
}

// A chord as a menu carries it: the modifiers as `player::KeyModifier` bits, and
// the key as SDL names it — `P`, `,`, `F5`.
struct MenuChord {
  std::uint8_t modifiers = 0;
  std::string key;
  friend bool operator==(const MenuChord&, const MenuChord&) = default;
};

// A chord as the platform's menus show it: `⌘P`, `⌥⌘H` and `⌘↩` on the Mac, the
// modifiers in the order Control, Option, Shift, Command, and Return as `↩`; `Ctrl+P` elsewhere, in
// the order Ctrl, Alt, Shift, then Win on Windows and Super on Linux.
[[nodiscard]] std::string chordLabel(const MenuChord& chord, Platform platform);

// Whether the platform's menu carries `chord` as a key equivalent and acts on it
// itself: on the Mac, where its key is a single printable character or Return;
// never on Windows or Linux, where the keys stay with the game's window.
[[nodiscard]] bool menuCarries(const MenuChord& chord, Platform platform);

// Whether a key pressed in the game's window is the full-screen key: Return or
// Keypad Enter with Command alone held on the Mac, and on Windows and Linux with
// Alt alone held, and F11 with no modifier held. `pressed.key` is the key as SDL
// names it: `Return`, `Keypad Enter`, `F11`.
[[nodiscard]] bool isFullScreenKey(const MenuChord& pressed, Platform platform);

struct MenuItem {
  std::string title;   // empty for a separator
  std::string chord;   // the chord as the platform shows it beside the title; empty for none
  std::optional<MenuChord> keys;  // the chord itself, where the item has one
  Command command = Command::None;
  int value = 0;
  bool enabled = true;
  bool checked = false;
  bool separator = false;
  std::vector<MenuItem> submenu;  // a submenu's items; an item with one opens it
};

struct Menu {
  std::string title;
  std::vector<MenuItem> items;
};

// An item chosen: its command, and its value.
struct MenuCommand {
  Command command = Command::None;
  int value = 0;
  friend bool operator==(const MenuCommand&, const MenuCommand&) = default;
};

// An entry of the recent list as Open Recent shows it: its title (`recentTitles`)
// and whether it is a disassembly.
struct RecentEntry {
  std::string title;
  bool disassembly = false;
  friend bool operator==(const RecentEntry&, const RecentEntry&) = default;
};

// What the menus are drawn from.
struct MenuState {
  bool hasGame = false;
  bool hasWindow = false;   // the game's window is there: with a game on the Mac, always elsewhere
  bool fullScreen = false;  // that window is in full screen
  bool running = false;    // the game runs: Pause answers
  bool resumable = false;  // the game is stopped and Resume answers (`player::SessionStatus`)
  bool closing = false;    // the game is ending: Stop and Reset are dimmed
  bool disassembling = false;
  bool statsShown = false;  // the disassembly's stats window shows
  bool statsAttached = false;  // the stats are drawn in the game's window
  // A window of Snaggles's own, the Settings window, has the keyboard: on the Mac,
  // Close Window closes it, game or no game.
  bool ownWindowFocused = false;
  player::Speed speed;
  std::optional<unsigned> scale = 3u;  // the preset standing; nothing at a size of the person's
  // What each controller port holds, port 1 first, as the settings give it.
  std::array<player::PortSetting, 2> ports{player::PortSetting::Automatic, player::PortSetting::Automatic};
  std::vector<RecentEntry> recent;  // the recent list, newest first (`recentEntries`)
  // The mapping's first chord of each hotkey, by `player::Hotkey`, which its item
  // carries: Resume and Pause the pause chord, Reset the reset chord, and each
  // state item its own.
  std::array<std::optional<MenuChord>, player::kHotkeyCount> chords{};
  unsigned stateSlot = 1;    // the slot standing, which the Slot submenu checks
  // Whether a state is kept in each slot, slot 1 first (`player::GameSession::stateKept`).
  std::array<bool, player::kStateSlots> slotsKept{};
  bool loadsStates = false;  // Load State answers (`player::SessionStatus::loadsStates`)
  friend bool operator==(const MenuState&, const MenuState&) = default;
};

// The percents the Speed menu offers, before Unlimited.
inline constexpr unsigned kSpeedPercents[] = {50u, 75u, 100u, 150u, 200u, 300u};
// The most the window is, in multiples of the picture.
inline constexpr unsigned kMostScale = 6u;

[[nodiscard]] std::vector<Menu> menuBar(const MenuState& state, Platform platform);

// The recent list's titles: a game's image file name; a disassembly's folder name
// followed by ` — Disassembly`; and where two entries would read the same, each
// followed by ` — ` and the name of the folder it is in.
[[nodiscard]] std::vector<std::string> recentTitles(const std::vector<Recent>& recent);
// The recent list's entries for Open Recent: each title and whether it is a
// disassembly, in the list's order.
[[nodiscard]] std::vector<RecentEntry> recentEntries(const std::vector<Recent>& recent);

}  // namespace snaggletooth::snaggles
