// Snaggles's menus: each platform's menus item for item, what is enabled and
// checked in each state a game is in, what is in each controller port, full
// screen and the window's size, the chords as each platform shows them, which chords the menu takes from the game's
// window, the full-screen key, and the recent list's titles.

#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "player/pad_config.h"
#include "snaggles/menu.h"

namespace snaggletooth::snaggles {
namespace {

using player::kModifierAlt;
using player::kModifierCmd;
using player::kModifierCtrl;
using player::kModifierShift;

// A menu's items, one line each: the title, a tab and the chord where there is
// one, `▸` and the submenu's titles for a submenu, and `─` for a separator.
std::vector<std::string> lines(const Menu& menu) {
  std::vector<std::string> out;
  for (const MenuItem& item : menu.items) {
    if (item.separator) {
      out.push_back("─");
      continue;
    }
    std::string line = item.title;
    if (!item.chord.empty()) line += "\t" + item.chord;
    if (!item.submenu.empty()) {
      line += " ▸";
      for (const MenuItem& sub : item.submenu) line += " " + (sub.separator ? std::string("─") : sub.title);
    }
    out.push_back(line);
  }
  return out;
}

const MenuItem& find(const std::vector<Menu>& bar, Command command, int value = 0) {
  for (const Menu& menu : bar) {
    for (const MenuItem& item : menu.items) {
      if (item.command == command && item.value == value && !item.separator) return item;
      for (const MenuItem& sub : item.submenu) {
        if (sub.command == command && sub.value == value && !sub.separator) return sub;
      }
    }
  }
  ADD_FAILURE() << "no item for command " << static_cast<int>(command) << " value " << value;
  static const MenuItem none;
  return none;
}

const MenuItem& submenuOf(const std::vector<Menu>& bar, std::string_view title) {
  for (const Menu& menu : bar) {
    for (const MenuItem& item : menu.items) {
      if (item.title == title) return item;
    }
  }
  ADD_FAILURE() << "no submenu " << title;
  static const MenuItem none;
  return none;
}

// The shipped mapping's first chord of each hotkey, as the menus carry them.
MenuState withChords(Platform platform) {
  const std::uint8_t command = platform == Platform::Mac ? kModifierCmd : kModifierCtrl;
  MenuState state;
  const auto give = [&](player::Hotkey hotkey, const std::string& key) {
    state.chords[static_cast<std::size_t>(hotkey)] = MenuChord{.modifiers = command, .key = key};
  };
  give(player::Hotkey::Reset, "R");
  give(player::Hotkey::Pause, "P");
  give(player::Hotkey::SaveState, "S");
  give(player::Hotkey::LoadState, "L");
  give(player::Hotkey::NextSlot, "=");
  give(player::Hotkey::PreviousSlot, "-");
  for (unsigned slot = 1; slot <= 10u; ++slot) {
    give(static_cast<player::Hotkey>(static_cast<unsigned>(player::Hotkey::Slot1) + slot - 1u),
         slot == 10u ? std::string("0") : std::to_string(slot));
  }
  return state;
}

TEST(SnagglesMenu, TheMacsMenusItemForItem) {
  MenuState state = withChords(Platform::Mac);
  state.recent = {RecentEntry{.title = "one.sfc", .disassembly = false},
                  RecentEntry{.title = "Two Disasm — Disassembly", .disassembly = true}};
  const std::vector<Menu> bar = menuBar(state, Platform::Mac);
  ASSERT_EQ(bar.size(), 6u);
  EXPECT_EQ(bar[0].title, "Snaggles");
  EXPECT_EQ(lines(bar[0]), (std::vector<std::string>{"About Snaggles", "─", "Settings…\t⌘,", "─", "Services", "─",
                                                      "Hide Snaggles\t⌘H", "Hide Others\t⌥⌘H", "Show All", "─",
                                                      "Quit Snaggles\t⌘Q"}));
  EXPECT_EQ(bar[1].title, "File");
  EXPECT_EQ(lines(bar[1]),
            (std::vector<std::string>{"Open Game…\t⌘O", "─", "New Disassembly…", "Open Disassembly…", "─",
                                      "Open Recent ▸ one.sfc ─ Two Disasm — Disassembly ─ Clear Menu", "─",
                                      "Close Window\t⌘W"}));
  EXPECT_EQ(bar[2].title, "Emulation");
  EXPECT_EQ(lines(bar[2]), (std::vector<std::string>{"Resume\t⌘P", "Pause\t⌘P", "Stop", "─", "Reset\t⌘R", "─",
                                                      "Save State\t⌘S", "Load State\t⌘L",
                                                      "Slot ▸ 1 — Empty 2 — Empty 3 — Empty 4 — Empty 5 — Empty 6 — Empty 7 — Empty 8 — Empty 9 — Empty 10 — Empty", "─", "Next Slot\t⌘=",
                                                      "Previous Slot\t⌘-", "─",
                                                      "Speed ▸ 50% 75% 100% 150% 200% 300% ─ Unlimited"}));
  EXPECT_EQ(bar[3].title, "Input");
  EXPECT_EQ(lines(bar[3]), (std::vector<std::string>{"Port 1 ▸ Automatic Controller Multitap None",
                                                      "Port 2 ▸ Automatic Controller Multitap None"}));
  EXPECT_EQ(bar[4].title, "View");
  EXPECT_EQ(lines(bar[4]),
            (std::vector<std::string>{"Window Size ▸ 1× 2× 3× 4× 5× 6×", "─", "Enter Full Screen\t⌘↩"}));
  EXPECT_EQ(bar[5].title, "Window");
  EXPECT_EQ(lines(bar[5]), (std::vector<std::string>{"Minimize\t⌘M", "Zoom", "─", "Show Disassembly Stats\t⌘D",
                                                      "Attach Stats to Game Window", "─", "Bring All to Front"}));
}

TEST(SnagglesMenu, WindowsAndLinuxMenusItemForItem) {
  const std::vector<Menu> windows = menuBar(withChords(Platform::Windows), Platform::Windows);
  ASSERT_EQ(windows.size(), 5u);
  EXPECT_EQ(windows[0].title, "&File");
  EXPECT_EQ(lines(windows[0]),
            (std::vector<std::string>{"&Open Game…\tCtrl+O", "─", "&New Disassembly…", "Open &Disassembly…", "─",
                                      "Open &Recent ▸ &Clear Menu", "&Close Game\tCtrl+W", "─",
                                      "&Settings…\tCtrl+,", "─", "E&xit"}));
  EXPECT_EQ(windows[1].title, "&Emulation");
  EXPECT_EQ(lines(windows[1]),
            (std::vector<std::string>{"&Resume\tCtrl+P", "&Pause\tCtrl+P", "&Stop", "─", "R&eset\tCtrl+R", "─",
                                      "Sa&ve State\tCtrl+S", "&Load State\tCtrl+L",
                                      "Sl&ot ▸ &1 — Empty &2 — Empty &3 — Empty &4 — Empty &5 — Empty &6 — Empty &7 — Empty &8 — Empty &9 — Empty 1&0 — Empty", "─", "&Next Slot\tCtrl+=",
                                      "Previo&us Slot\tCtrl+-", "─",
                                      "Spee&d ▸ 50% 75% 100% 150% 200% 300% ─ Unlimited"}));
  EXPECT_EQ(windows[2].title, "&Input");
  EXPECT_EQ(lines(windows[2]), (std::vector<std::string>{"Port &1 ▸ &Automatic &Controller &Multitap &None",
                                                          "Port &2 ▸ &Automatic &Controller &Multitap &None"}));
  EXPECT_EQ(windows[3].title, "&View");
  EXPECT_EQ(lines(windows[3]),
            (std::vector<std::string>{"&Window Size ▸ 1× 2× 3× 4× 5× 6×", "─", "&Full Screen\tF11"}));
  EXPECT_EQ(windows[4].title, "&Window");
  EXPECT_EQ(lines(windows[4]), (std::vector<std::string>{"Show Disassembly &Stats\tCtrl+D", "&Attach Stats to Game Window"}));

  const std::vector<Menu> drawn = menuBar(withChords(Platform::Linux), Platform::Linux);
  ASSERT_EQ(drawn.size(), 5u);
  EXPECT_EQ(drawn[0].title, "File");
  EXPECT_EQ(lines(drawn[0]), (std::vector<std::string>{"Open Game…\tCtrl+O", "─", "New Disassembly…",
                                                        "Open Disassembly…", "─", "Open Recent ▸ Clear Menu",
                                                        "Close Game\tCtrl+W", "─", "Settings…\tCtrl+,", "─",
                                                        "Quit\tCtrl+Q"}));
  EXPECT_EQ(drawn[1].title, "Emulation");
  EXPECT_EQ(lines(drawn[1]),
            (std::vector<std::string>{"Resume\tCtrl+P", "Pause\tCtrl+P", "Stop", "─", "Reset\tCtrl+R", "─",
                                      "Save State\tCtrl+S", "Load State\tCtrl+L", "Slot ▸ 1 — Empty 2 — Empty 3 — Empty 4 — Empty 5 — Empty 6 — Empty 7 — Empty 8 — Empty 9 — Empty 10 — Empty", "─",
                                      "Next Slot\tCtrl+=", "Previous Slot\tCtrl+-", "─",
                                      "Speed ▸ 50% 75% 100% 150% 200% 300% ─ Unlimited"}));
  EXPECT_EQ(drawn[2].title, "Input");
  EXPECT_EQ(lines(drawn[2]), (std::vector<std::string>{"Port 1 ▸ Automatic Controller Multitap None",
                                                        "Port 2 ▸ Automatic Controller Multitap None"}));
  EXPECT_EQ(drawn[3].title, "View");
  EXPECT_EQ(lines(drawn[3]), (std::vector<std::string>{"Window Size ▸ 1× 2× 3× 4× 5× 6×", "─", "Full Screen\tF11"}));
  EXPECT_EQ(drawn[4].title, "Window");
  EXPECT_EQ(lines(drawn[4]), (std::vector<std::string>{"Show Disassembly Stats\tCtrl+D", "Attach Stats to Game Window"}));
}

TEST(SnagglesMenu, EnabledAndCheckedInEachState) {
  struct Expect {
    bool resume, pause, stop, reset, close, speed;
  };
  const auto check = [](const MenuState& state, Expect expect, const char* what) {
    for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
      const std::vector<Menu> bar = menuBar(state, platform);
      EXPECT_EQ(find(bar, Command::Resume).enabled, expect.resume) << what;
      EXPECT_EQ(find(bar, Command::Pause).enabled, expect.pause) << what;
      EXPECT_EQ(find(bar, Command::Stop).enabled, expect.stop) << what;
      EXPECT_EQ(find(bar, Command::Reset).enabled, expect.reset) << what;
      EXPECT_EQ(find(bar, platform == Platform::Mac ? Command::CloseWindow : Command::CloseGame).enabled,
                expect.close)
          << what;
      EXPECT_EQ(find(bar, Command::Speed, 100).enabled, expect.speed) << what;
      EXPECT_EQ(find(bar, Command::Speed, 0).enabled, expect.speed) << what;
      // Always answered, whatever the game does.
      EXPECT_TRUE(find(bar, Command::OpenGame).enabled) << what;
      EXPECT_TRUE(find(bar, Command::NewDisassembly).enabled) << what;
      EXPECT_TRUE(find(bar, Command::OpenDisassembly).enabled) << what;
      EXPECT_TRUE(find(bar, Command::Settings).enabled) << what;
      EXPECT_TRUE(find(bar, Command::Quit).enabled) << what;
      EXPECT_TRUE(find(bar, Command::WindowSize, 1).enabled) << what;
    }
  };
  MenuState state;
  check(state, {false, false, false, false, false, false}, "no game");
  state.hasGame = true;
  state.running = true;
  check(state, {false, true, true, true, true, true}, "running");
  state.running = false;
  state.resumable = true;
  check(state, {true, false, true, true, true, true}, "paused, or stopped with a resume granted, or opening");
  state.resumable = false;
  check(state, {false, false, true, true, true, true}, "stopped at the ceilings with no resume granted");
  state.closing = true;
  check(state, {false, false, false, false, true, true}, "closing");
  // With no game, the Mac's Close Window answers while the Settings window has the
  // keyboard; Close Game on the others does not.
  MenuState settings;
  settings.ownWindowFocused = true;
  EXPECT_TRUE(find(menuBar(settings, Platform::Mac), Command::CloseWindow).enabled);
  EXPECT_FALSE(find(menuBar(settings, Platform::Windows), Command::CloseGame).enabled);
  EXPECT_FALSE(find(menuBar(settings, Platform::Mac), Command::Stop).enabled);
}

// Save State, Load State and the slots: dimmed with no game, the two states while
// the game closes, Load State where the run takes no load; the slot standing
// checked; each item carrying its hotkey's chord.
TEST(SnagglesMenu, TheStateItemsAreEnabledInEachStateAndTheSlotStandingChecked) {
  struct Expect {
    bool save, load, slots;
  };
  const auto check = [](const MenuState& state, Expect expect, const char* what) {
    for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
      const std::vector<Menu> bar = menuBar(state, platform);
      EXPECT_EQ(find(bar, Command::SaveState).enabled, expect.save) << what;
      EXPECT_EQ(find(bar, Command::LoadState).enabled, expect.load) << what;
      EXPECT_EQ(find(bar, Command::NextSlot).enabled, expect.slots) << what;
      EXPECT_EQ(find(bar, Command::PreviousSlot).enabled, expect.slots) << what;
      for (int slot = 1; slot <= 10; ++slot) {
        EXPECT_EQ(find(bar, Command::StateSlot, slot).enabled, expect.slots) << what << " " << slot;
        EXPECT_EQ(find(bar, Command::StateSlot, slot).checked, static_cast<unsigned>(slot) == state.stateSlot)
            << what << " " << slot;
      }
    }
  };
  MenuState state = withChords(Platform::Mac);
  state.loadsStates = true;
  check(state, {false, false, false}, "no game");
  state.hasGame = true;
  state.running = true;
  state.stateSlot = 7;
  check(state, {true, true, true}, "running");
  state.loadsStates = false;
  check(state, {true, false, true}, "disassembling, or reading or writing a script");
  state.loadsStates = true;
  state.closing = true;
  state.stateSlot = 10;
  check(state, {false, false, true}, "closing");

  // Each slot says whether a state is kept in it.
  MenuState kept = withChords(Platform::Mac);
  kept.hasGame = true;
  kept.slotsKept[2] = true;
  kept.slotsKept[9] = true;
  const std::vector<Menu> saved = menuBar(kept, Platform::Mac);
  EXPECT_EQ(find(saved, Command::StateSlot, 3).title, "3 — Saved");
  EXPECT_EQ(find(saved, Command::StateSlot, 10).title, "10 — Saved");
  EXPECT_EQ(find(saved, Command::StateSlot, 4).title, "4 — Empty");
  EXPECT_EQ(find(menuBar(kept, Platform::Windows), Command::StateSlot, 3).title, "&3 — Saved");
  EXPECT_EQ(find(menuBar(kept, Platform::Windows), Command::StateSlot, 10).title, "1&0 — Saved");

  const std::vector<Menu> mac = menuBar(withChords(Platform::Mac), Platform::Mac);
  EXPECT_EQ(find(mac, Command::StateSlot, 1).chord, "⌘1");
  EXPECT_EQ(find(mac, Command::StateSlot, 10).chord, "⌘0");
  EXPECT_EQ(find(mac, Command::NextSlot).chord, "⌘=");
  EXPECT_EQ(find(mac, Command::PreviousSlot).chord, "⌘-");
  EXPECT_EQ(find(mac, Command::SaveState).chord, "⌘S");
  const std::vector<Menu> windows = menuBar(withChords(Platform::Windows), Platform::Windows);
  EXPECT_EQ(find(windows, Command::StateSlot, 10).chord, "Ctrl+0");
  EXPECT_EQ(find(windows, Command::NextSlot).chord, "Ctrl+=");
  EXPECT_EQ(find(windows, Command::LoadState).chord, "Ctrl+L");
  // The Mac's menu carries each of them as a key equivalent: a digit, a letter, `=` and `-`.
  for (const char* key : {"0", "9", "S", "L", "=", "-"}) {
    EXPECT_TRUE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = key}, Platform::Mac)) << key;
  }
}

TEST(SnagglesMenu, TheSpeedAndTheSizeInUseAreChecked) {
  MenuState state;
  state.hasGame = true;
  state.speed = player::Speed{.percent = 150u, .unlimited = false};
  state.scale = 4;
  std::vector<Menu> bar = menuBar(state, Platform::Mac);
  for (const unsigned percent : kSpeedPercents) {
    EXPECT_EQ(find(bar, Command::Speed, static_cast<int>(percent)).checked, percent == 150u) << percent;
  }
  EXPECT_FALSE(find(bar, Command::Speed, 0).checked);
  for (int scale = 1; scale <= 6; ++scale) EXPECT_EQ(find(bar, Command::WindowSize, scale).checked, scale == 4);
  state.speed = player::Speed{.percent = 100u, .unlimited = true};
  bar = menuBar(state, Platform::Windows);
  EXPECT_TRUE(find(bar, Command::Speed, 0).checked);
  EXPECT_FALSE(find(bar, Command::Speed, 100).checked);
  EXPECT_EQ(find(bar, Command::Speed, 0).title, "Unlimited");
  EXPECT_EQ(find(bar, Command::Speed, 75).title, "75%");
  EXPECT_EQ(find(bar, Command::WindowSize, 2).title, "2×");
}

TEST(SnagglesMenu, InputChecksTheKindStandingOnEachPort) {
  using player::PortSetting;
  const std::vector<std::pair<PortSetting, std::string>> kinds{{PortSetting::Automatic, "Automatic"},
                                                               {PortSetting::Controller, "Controller"},
                                                               {PortSetting::Multitap, "Multitap"},
                                                               {PortSetting::None, "None"}};
  // Each item's value names its port and its kind.
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    for (const auto& [kind, title] : kinds) {
      const int value = portKindValue(port, kind);
      EXPECT_EQ(portOfValue(value), port) << title;
      EXPECT_EQ(kindOfValue(value), kind) << title;
    }
  }
  EXPECT_EQ(portKindValue(JoypadPort::One, PortSetting::Automatic), 0);
  EXPECT_EQ(portKindValue(JoypadPort::Two, PortSetting::None), 7);

  MenuState state;
  state.ports = {PortSetting::Controller, PortSetting::Multitap};
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    for (const bool hasGame : {false, true}) {
      state.hasGame = hasGame;
      state.running = hasGame;
      const std::vector<Menu> bar = menuBar(state, platform);
      for (const auto& [kind, title] : kinds) {
        const MenuItem& one = find(bar, Command::PortKind, portKindValue(JoypadPort::One, kind));
        const MenuItem& two = find(bar, Command::PortKind, portKindValue(JoypadPort::Two, kind));
        EXPECT_EQ(one.checked, kind == PortSetting::Controller) << title;
        EXPECT_EQ(two.checked, kind == PortSetting::Multitap) << title;
        EXPECT_TRUE(one.enabled) << title << (hasGame ? " with a game" : " without one");
        EXPECT_TRUE(two.enabled) << title << (hasGame ? " with a game" : " without one");
        EXPECT_EQ(one.title, platform == Platform::Windows ? "&" + title : title);
      }
    }
  }
  // Under each port's own submenu, in order.
  const std::vector<Menu> bar = menuBar(state, Platform::Mac);
  const MenuItem& portTwo = submenuOf(bar, "Port 2");
  ASSERT_EQ(portTwo.submenu.size(), 4u);
  for (std::size_t i = 0; i < kinds.size(); ++i) {
    EXPECT_EQ(portTwo.submenu[i].value, portKindValue(JoypadPort::Two, kinds[i].first));
  }
  EXPECT_TRUE(portTwo.submenu[2].checked);
  // Automatic is what a state starts with.
  const std::vector<Menu> plain = menuBar(MenuState{}, Platform::Linux);
  EXPECT_TRUE(find(plain, Command::PortKind, portKindValue(JoypadPort::One, PortSetting::Automatic)).checked);
  EXPECT_TRUE(find(plain, Command::PortKind, portKindValue(JoypadPort::Two, PortSetting::Automatic)).checked);
}

TEST(SnagglesMenu, ViewCarriesFullScreenWithEachPlatformsKey) {
  MenuState state;
  // No window to put in full screen: the Mac with no game.
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    EXPECT_FALSE(find(menuBar(state, platform), Command::FullScreen).enabled) << static_cast<int>(platform);
  }
  state.hasWindow = true;
  const std::vector<Menu> mac = menuBar(state, Platform::Mac);
  const MenuItem& enter = find(mac, Command::FullScreen);
  EXPECT_TRUE(enter.enabled);
  EXPECT_EQ(enter.title, "Enter Full Screen");
  EXPECT_EQ(enter.chord, "⌘↩");
  ASSERT_TRUE(enter.keys.has_value());
  EXPECT_EQ(*enter.keys, (MenuChord{.modifiers = kModifierCmd, .key = "Return"}));
  EXPECT_TRUE(menuCarries(*enter.keys, Platform::Mac)) << "AppKit carries it as the item's key equivalent";
  EXPECT_FALSE(enter.checked);
  for (const Platform platform : {Platform::Windows, Platform::Linux}) {
    const std::vector<Menu> bar = menuBar(state, platform);
    const MenuItem& full = find(bar, Command::FullScreen);
    EXPECT_TRUE(full.enabled);
    EXPECT_EQ(full.title, platform == Platform::Windows ? "&Full Screen" : "Full Screen");
    EXPECT_EQ(full.chord, "F11");
    EXPECT_FALSE(full.checked);
    ASSERT_TRUE(full.keys.has_value());
    EXPECT_FALSE(menuCarries(*full.keys, platform)) << "the key stays the game window's";
  }
  state.fullScreen = true;
  const std::vector<Menu> inFullScreen = menuBar(state, Platform::Mac);
  const MenuItem& exit = find(inFullScreen, Command::FullScreen);
  EXPECT_EQ(exit.title, "Exit Full Screen");
  EXPECT_EQ(exit.chord, "⌘↩");
  EXPECT_FALSE(exit.checked);
  EXPECT_TRUE(find(menuBar(state, Platform::Windows), Command::FullScreen).checked);
  EXPECT_TRUE(find(menuBar(state, Platform::Linux), Command::FullScreen).checked);
}

TEST(SnagglesMenu, CommandReturnOnTheMacAltReturnAndF11Elsewhere) {
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    const int which = static_cast<int>(platform);
    const bool mac = platform == Platform::Mac;
    const std::uint8_t held = mac ? kModifierCmd : kModifierAlt;
    const std::uint8_t other = mac ? kModifierAlt : kModifierCmd;
    EXPECT_TRUE(isFullScreenKey(MenuChord{.modifiers = held, .key = "Return"}, platform)) << which;
    EXPECT_TRUE(isFullScreenKey(MenuChord{.modifiers = held, .key = "Keypad Enter"}, platform)) << which;
    // The other platforms' modifier is another chord, Return alone is the game's,
    // and the modifier beside another is another chord.
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = other, .key = "Return"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = 0, .key = "Return"}, platform)) << which;
    const std::uint8_t shifted = static_cast<std::uint8_t>(held | kModifierShift);
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = shifted, .key = "Return"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = kModifierCtrl, .key = "Return"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = held, .key = "F"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = held, .key = "F11"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = kModifierCtrl, .key = "F11"}, platform)) << which;
    EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = 0, .key = "F10"}, platform)) << which;
  }
  EXPECT_TRUE(isFullScreenKey(MenuChord{.modifiers = 0, .key = "F11"}, Platform::Windows));
  EXPECT_TRUE(isFullScreenKey(MenuChord{.modifiers = 0, .key = "F11"}, Platform::Linux));
  EXPECT_FALSE(isFullScreenKey(MenuChord{.modifiers = 0, .key = "F11"}, Platform::Mac));
}

TEST(SnagglesMenu, WindowSizeIsUncheckedAtASizeOfThePersonsAndDimmedInFullScreen) {
  MenuState state;
  state.hasGame = true;
  state.hasWindow = true;
  state.scale = std::nullopt;
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    const std::vector<Menu> bar = menuBar(state, platform);
    for (int scale = 1; scale <= 6; ++scale) {
      EXPECT_FALSE(find(bar, Command::WindowSize, scale).checked) << scale;
      EXPECT_TRUE(find(bar, Command::WindowSize, scale).enabled) << scale;
    }
  }
  state.scale = 2u;
  state.fullScreen = true;
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    const std::vector<Menu> bar = menuBar(state, platform);
    for (int scale = 1; scale <= 6; ++scale) {
      EXPECT_FALSE(find(bar, Command::WindowSize, scale).enabled) << scale;
      EXPECT_EQ(find(bar, Command::WindowSize, scale).checked, scale == 2) << scale;
    }
    EXPECT_TRUE(find(bar, Command::FullScreen).enabled) << "full screen is left the way it was entered";
  }
}

TEST(SnagglesMenu, TheStatsItemFollowsTheDisassembly) {
  MenuState state;
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    state.disassembling = false;
    state.statsShown = false;
    EXPECT_FALSE(find(menuBar(state, platform), Command::ToggleStats).enabled);
    state.disassembling = true;
    EXPECT_TRUE(find(menuBar(state, platform), Command::ToggleStats).enabled);
    state.statsShown = true;
    EXPECT_EQ(find(menuBar(state, platform), Command::ToggleStats).title,
              platform == Platform::Windows ? "Hide Disassembly &Stats" : "Hide Disassembly Stats");
  }
}

TEST(SnagglesMenu, OpenRecentListsTheEntriesAndClears) {
  MenuState state;
  std::vector<Menu> bar = menuBar(state, Platform::Mac);
  const MenuItem& empty = submenuOf(bar, "Open Recent");
  ASSERT_EQ(empty.submenu.size(), 1u);
  EXPECT_EQ(empty.submenu[0].command, Command::ClearRecent);
  EXPECT_FALSE(empty.submenu[0].enabled);
  state.recent = {RecentEntry{.title = "a.sfc", .disassembly = false}, RecentEntry{.title = "b.sfc", .disassembly = false}, RecentEntry{.title = "c.sfc", .disassembly = false}};
  bar = menuBar(state, Platform::Mac);
  const MenuItem& full = submenuOf(bar, "Open Recent");
  ASSERT_EQ(full.submenu.size(), 5u) << "games alone: no separator between sections";
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(full.submenu[static_cast<std::size_t>(i)].command, Command::OpenRecent);
    EXPECT_EQ(full.submenu[static_cast<std::size_t>(i)].value, i);
  }
  EXPECT_EQ(full.submenu[1].title, "b.sfc");
  EXPECT_TRUE(full.submenu[3].separator);
  EXPECT_TRUE(full.submenu[4].enabled);
}

TEST(SnagglesMenu, OpenRecentListsTheGamesThenTheDisassemblies) {
  // Newest first, the two kinds mixed: the games come first, then a separator and
  // the disassemblies, each in the list's order and each answering its own place.
  MenuState state;
  state.recent = {RecentEntry{.title = "A — Disassembly", .disassembly = true}, RecentEntry{.title = "one.sfc", .disassembly = false},
                  RecentEntry{.title = "B — Disassembly", .disassembly = true}, RecentEntry{.title = "two.smc", .disassembly = false}};
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    const std::vector<Menu> bar = menuBar(state, platform);
    const MenuItem& recent = submenuOf(bar, platform == Platform::Windows ? "Open &Recent" : "Open Recent");
    ASSERT_EQ(recent.submenu.size(), 7u);
    const std::vector<std::pair<std::string, int>> entries{
        {"one.sfc", 1}, {"two.smc", 3}, {"", -1}, {"A — Disassembly", 0}, {"B — Disassembly", 2}};
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const MenuItem& item = recent.submenu[i];
      if (entries[i].second < 0) {
        EXPECT_TRUE(item.separator) << i;
        continue;
      }
      EXPECT_EQ(item.title, entries[i].first);
      EXPECT_EQ(item.command, Command::OpenRecent);
      EXPECT_EQ(item.value, entries[i].second);
    }
    EXPECT_TRUE(recent.submenu[5].separator);
    EXPECT_EQ(recent.submenu[6].command, Command::ClearRecent);
  }
  // Disassemblies alone: no separator ahead of them.
  state.recent = {RecentEntry{.title = "A — Disassembly", .disassembly = true}};
  const std::vector<Menu> alone = menuBar(state, Platform::Mac);
  const MenuItem& only = submenuOf(alone, "Open Recent");
  ASSERT_EQ(only.submenu.size(), 3u);
  EXPECT_EQ(only.submenu[0].title, "A — Disassembly");
  EXPECT_TRUE(only.submenu[1].separator);
}

TEST(SnagglesMenu, AttachStatsIsCheckedWhileTheStatsAreAttached) {
  for (const Platform platform : {Platform::Mac, Platform::Windows, Platform::Linux}) {
    MenuState state;
    EXPECT_FALSE(find(menuBar(state, platform), Command::AttachStats).checked);
    EXPECT_TRUE(find(menuBar(state, platform), Command::AttachStats).enabled) << "a choice kept with or without a game";
    state.statsAttached = true;
    EXPECT_TRUE(find(menuBar(state, platform), Command::AttachStats).checked);
  }
}

TEST(SnagglesMenu, RecentEntriesCarryTheTitleAndTheKind) {
  const std::vector<Recent> recent{
      Recent{.kind = Recent::Kind::Disassembly, .path = "/work/Chrono Disasm"},
      Recent{.kind = Recent::Kind::Game, .path = "/home/me/Games/game.sfc"},
  };
  EXPECT_EQ(recentEntries(recent),
            (std::vector<RecentEntry>{RecentEntry{.title = "Chrono Disasm — Disassembly", .disassembly = true},
                                      RecentEntry{.title = "game.sfc", .disassembly = false}}));
}

TEST(SnagglesMenu, TheChordsAsEachPlatformShowsThem) {
  const MenuChord all{.modifiers = kModifierCmd | kModifierCtrl | kModifierAlt | kModifierShift, .key = "F5"};
  EXPECT_EQ(chordLabel(all, Platform::Mac), "⌃⌥⇧⌘F5");
  EXPECT_EQ(chordLabel(all, Platform::Windows), "Ctrl+Alt+Shift+Win+F5");
  EXPECT_EQ(chordLabel(all, Platform::Linux), "Ctrl+Alt+Shift+Super+F5");
  EXPECT_EQ(chordLabel(MenuChord{.modifiers = kModifierCmd, .key = "P"}, Platform::Mac), "⌘P");
  EXPECT_EQ(chordLabel(MenuChord{.modifiers = kModifierCtrl, .key = "P"}, Platform::Windows), "Ctrl+P");
  EXPECT_EQ(chordLabel(MenuChord{.modifiers = 0, .key = "F1"}, Platform::Linux), "F1");
  // A mapping with no chord gives the item none.
  MenuState state;
  state.hasGame = true;
  const std::vector<Menu> bar = menuBar(state, Platform::Mac);
  EXPECT_EQ(find(bar, Command::Pause).chord, "");
  EXPECT_FALSE(find(bar, Command::Reset).keys.has_value());
  const std::vector<Menu> mapped = menuBar(withChords(Platform::Mac), Platform::Mac);
  ASSERT_TRUE(find(mapped, Command::Resume).keys.has_value());
  EXPECT_EQ(*find(mapped, Command::Resume).keys, (MenuChord{.modifiers = kModifierCmd, .key = "P"}));
}

TEST(SnagglesMenu, TheChordsTheMenuTakesFromTheGame) {
  EXPECT_TRUE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = "P"}, Platform::Mac));
  EXPECT_TRUE(menuCarries(MenuChord{.modifiers = kModifierCmd | kModifierShift, .key = "]"}, Platform::Mac));
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = "F5"}, Platform::Mac));
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = "Space"}, Platform::Mac));
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = ""}, Platform::Mac));
  EXPECT_TRUE(menuCarries(MenuChord{.modifiers = kModifierCmd, .key = "Return"}, Platform::Mac));
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierAlt, .key = "Return"}, Platform::Windows));
  EXPECT_EQ(chordLabel(MenuChord{.modifiers = kModifierCmd, .key = "Return"}, Platform::Mac), "⌘↩");
  EXPECT_EQ(chordLabel(MenuChord{.modifiers = kModifierAlt, .key = "Return"}, Platform::Windows), "Alt+Return");
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierCtrl, .key = "P"}, Platform::Windows));
  EXPECT_FALSE(menuCarries(MenuChord{.modifiers = kModifierCtrl, .key = "P"}, Platform::Linux));
}

TEST(SnagglesMenu, RecentTitlesNameTheFolderWhereTwoReadTheSame) {
  const std::vector<Recent> recent{
      Recent{.kind = Recent::Kind::Game, .path = "/home/me/Games/game.sfc"},
      Recent{.kind = Recent::Kind::Game, .path = "/home/me/Backups/game.sfc"},
      Recent{.kind = Recent::Kind::Disassembly, .path = "/work/Chrono Disasm"},
      Recent{.kind = Recent::Kind::Disassembly, .path = "/work/Other Disasm/"},
      Recent{.kind = Recent::Kind::Game, .path = "/home/me/Games/other.smc"},
  };
  EXPECT_EQ(recentTitles(recent),
            (std::vector<std::string>{"game.sfc — Games", "game.sfc — Backups", "Chrono Disasm — Disassembly",
                                      "Other Disasm — Disassembly", "other.smc"}));
}

}  // namespace
}  // namespace snaggletooth::snaggles
