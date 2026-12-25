#include "snaggles/menu.h"

#include <filesystem>
#include <map>
#include <utility>

#include "player/pad_config.h"
#include "player/user_files.h"

namespace snaggletooth::snaggles {
namespace {

using player::kModifierAlt;
using player::kModifierCmd;
using player::kModifierCtrl;
using player::kModifierShift;

// A title as the platform shows it: `&` marks the mnemonic on Windows and is
// dropped elsewhere.
[[nodiscard]] std::string titled(std::string_view title, Platform platform) {
  std::string text;
  for (const char c : title) {
    if (c != '&' || platform == Platform::Windows) text += c;
  }
  return text;
}

[[nodiscard]] MenuItem separator() {
  MenuItem item;
  item.separator = true;
  return item;
}

[[nodiscard]] MenuItem item(std::string title, Command command, bool enabled = true,
                            std::optional<MenuChord> keys = std::nullopt, Platform platform = Platform::Mac) {
  MenuItem made;
  made.title = std::move(title);
  made.command = command;
  made.enabled = enabled;
  if (keys) made.chord = chordLabel(*keys, platform);
  made.keys = std::move(keys);
  return made;
}

[[nodiscard]] MenuChord chord(std::uint8_t modifiers, std::string key) {
  return MenuChord{.modifiers = modifiers, .key = std::move(key)};
}

[[nodiscard]] std::filesystem::path named(const std::filesystem::path& path) {
  return path.has_filename() ? path : path.parent_path();
}

}  // namespace

Platform thisPlatform() noexcept {
#if defined(__APPLE__)
  return Platform::Mac;
#elif defined(_WIN32)
  return Platform::Windows;
#else
  return Platform::Linux;
#endif
}

std::string chordLabel(const MenuChord& keys, Platform platform) {
  std::string text;
  if (platform == Platform::Mac) {
    if ((keys.modifiers & kModifierCtrl) != 0u) text += "⌃";
    if ((keys.modifiers & kModifierAlt) != 0u) text += "⌥";
    if ((keys.modifiers & kModifierShift) != 0u) text += "⇧";
    if ((keys.modifiers & kModifierCmd) != 0u) text += "⌘";
    return text + (keys.key == "Return" ? std::string("↩") : keys.key);
  }
  if ((keys.modifiers & kModifierCtrl) != 0u) text += "Ctrl+";
  if ((keys.modifiers & kModifierAlt) != 0u) text += "Alt+";
  if ((keys.modifiers & kModifierShift) != 0u) text += "Shift+";
  if ((keys.modifiers & kModifierCmd) != 0u) text += platform == Platform::Windows ? "Win+" : "Super+";
  return text + keys.key;
}

bool menuCarries(const MenuChord& keys, Platform platform) {
  if (platform != Platform::Mac) return false;
  if (keys.key == "Return") return true;
  if (keys.key.size() != 1u) return false;
  const char c = keys.key.front();
  return c > ' ' && c <= '~';
}

bool isFullScreenKey(const MenuChord& pressed, Platform platform) {
  const bool mac = platform == Platform::Mac;
  if (pressed.key == "Return" || pressed.key == "Keypad Enter") {
    return pressed.modifiers == (mac ? kModifierCmd : kModifierAlt);
  }
  return !mac && pressed.key == "F11" && pressed.modifiers == 0u;
}

std::vector<Menu> menuBar(const MenuState& state, Platform platform) {
  const bool mac = platform == Platform::Mac;
  const std::uint8_t command = mac ? kModifierCmd : kModifierCtrl;
  const auto made = [platform](std::string_view title, Command what, bool enabled = true,
                               std::optional<MenuChord> keys = std::nullopt) {
    return item(titled(title, platform), what, enabled, std::move(keys), platform);
  };

  std::vector<Menu> bar;

  if (mac) {
    Menu app{.title = "Snaggles", .items = {}};
    app.items.push_back(made("About Snaggles", Command::About));
    app.items.push_back(separator());
    app.items.push_back(made("Settings…", Command::Settings, true, chord(kModifierCmd, ",")));
    app.items.push_back(separator());
    app.items.push_back(made("Services", Command::Services));
    app.items.push_back(separator());
    app.items.push_back(made("Hide Snaggles", Command::Hide, true, chord(kModifierCmd, "H")));
    app.items.push_back(made("Hide Others", Command::HideOthers, true, chord(kModifierAlt | kModifierCmd, "H")));
    app.items.push_back(made("Show All", Command::ShowAll));
    app.items.push_back(separator());
    app.items.push_back(made("Quit Snaggles", Command::Quit, true, chord(kModifierCmd, "Q")));
    bar.push_back(std::move(app));
  }

  // File.
  Menu file{.title = titled("&File", platform), .items = {}};
  file.items.push_back(made("&Open Game…", Command::OpenGame, true, chord(command, "O")));
  file.items.push_back(separator());
  file.items.push_back(made("&New Disassembly…", Command::NewDisassembly));
  file.items.push_back(made("Open &Disassembly…", Command::OpenDisassembly));
  file.items.push_back(separator());
  // The games, then the disassemblies, each item's value its place in the whole list.
  MenuItem recent = made("Open &Recent", Command::None);
  for (const bool disassemblies : {false, true}) {
    const bool earlier = !recent.submenu.empty();
    bool separated = false;
    for (std::size_t i = 0; i < state.recent.size(); ++i) {
      if (state.recent[i].disassembly != disassemblies) continue;
      if (earlier && !std::exchange(separated, true)) recent.submenu.push_back(separator());
      MenuItem entry = item(state.recent[i].title, Command::OpenRecent);
      entry.value = static_cast<int>(i);
      recent.submenu.push_back(std::move(entry));
    }
  }
  if (!state.recent.empty()) recent.submenu.push_back(separator());
  recent.submenu.push_back(made("&Clear Menu", Command::ClearRecent, !state.recent.empty()));
  file.items.push_back(std::move(recent));
  if (mac) {
    file.items.push_back(separator());
    file.items.push_back(
        made("Close Window", Command::CloseWindow, state.hasGame || state.ownWindowFocused, chord(kModifierCmd, "W")));
  } else {
    file.items.push_back(made("&Close Game", Command::CloseGame, state.hasGame, chord(kModifierCtrl, "W")));
    file.items.push_back(separator());
    file.items.push_back(made("&Settings…", Command::Settings, true, chord(kModifierCtrl, ",")));
    file.items.push_back(separator());
    if (platform == Platform::Windows) {
      file.items.push_back(made("E&xit", Command::Quit));
    } else {
      file.items.push_back(made("&Quit", Command::Quit, true, chord(kModifierCtrl, "Q")));
    }
  }
  bar.push_back(std::move(file));

  // Emulation.
  Menu emulation{.title = titled("&Emulation", platform), .items = {}};
  const auto chordOf = [&state](player::Hotkey hotkey) { return state.chords[static_cast<std::size_t>(hotkey)]; };
  emulation.items.push_back(
      made("&Resume", Command::Resume, state.hasGame && state.resumable, chordOf(player::Hotkey::Pause)));
  emulation.items.push_back(
      made("&Pause", Command::Pause, state.hasGame && state.running, chordOf(player::Hotkey::Pause)));
  emulation.items.push_back(made("&Stop", Command::Stop, state.hasGame && !state.closing));
  emulation.items.push_back(separator());
  emulation.items.push_back(
      made("R&eset", Command::Reset, state.hasGame && !state.closing, chordOf(player::Hotkey::Reset)));
  emulation.items.push_back(separator());
  emulation.items.push_back(
      made("Sa&ve State", Command::SaveState, state.hasGame && !state.closing, chordOf(player::Hotkey::SaveState)));
  emulation.items.push_back(made("&Load State", Command::LoadState,
                                 state.hasGame && !state.closing && state.loadsStates,
                                 chordOf(player::Hotkey::LoadState)));
  MenuItem slots = made("Sl&ot", Command::None, state.hasGame);
  for (unsigned slot = 1; slot <= player::kStateSlots; ++slot) {
    const std::string number = slot < 10u ? "&" + std::to_string(slot) : "1&0";
    const std::string title = number + (state.slotsKept[slot - 1u] ? " — Saved" : " — Empty");
    MenuItem choice = made(title, Command::StateSlot, state.hasGame,
                           chordOf(static_cast<player::Hotkey>(static_cast<unsigned>(player::Hotkey::Slot1) + slot - 1u)));
    choice.value = static_cast<int>(slot);
    choice.checked = state.stateSlot == slot;
    slots.submenu.push_back(std::move(choice));
  }
  emulation.items.push_back(std::move(slots));
  emulation.items.push_back(separator());
  emulation.items.push_back(made("&Next Slot", Command::NextSlot, state.hasGame, chordOf(player::Hotkey::NextSlot)));
  emulation.items.push_back(
      made("Previo&us Slot", Command::PreviousSlot, state.hasGame, chordOf(player::Hotkey::PreviousSlot)));
  emulation.items.push_back(separator());
  MenuItem speed = made("Spee&d", Command::None, state.hasGame);
  for (const unsigned percent : kSpeedPercents) {
    MenuItem choice = item(std::to_string(percent) + "%", Command::Speed, state.hasGame);
    choice.value = static_cast<int>(percent);
    choice.checked = !state.speed.unlimited && state.speed.percent == percent;
    speed.submenu.push_back(std::move(choice));
  }
  speed.submenu.push_back(separator());
  MenuItem unlimited = item("Unlimited", Command::Speed, state.hasGame);
  unlimited.checked = state.speed.unlimited;
  speed.submenu.push_back(std::move(unlimited));
  emulation.items.push_back(std::move(speed));
  bar.push_back(std::move(emulation));

  // Input.
  Menu input{.title = titled("&Input", platform), .items = {}};
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    MenuItem kinds = made(port == JoypadPort::One ? "Port &1" : "Port &2", Command::None);
    for (const auto& [kind, title] : {std::pair{player::PortSetting::Automatic, "&Automatic"},
                                      std::pair{player::PortSetting::Controller, "&Controller"},
                                      std::pair{player::PortSetting::Multitap, "&Multitap"},
                                      std::pair{player::PortSetting::None, "&None"}}) {
      MenuItem choice = made(title, Command::PortKind);
      choice.value = portKindValue(port, kind);
      choice.checked = state.ports[static_cast<std::size_t>(port)] == kind;
      kinds.submenu.push_back(std::move(choice));
    }
    input.items.push_back(std::move(kinds));
  }
  bar.push_back(std::move(input));

  // View.
  Menu view{.title = titled("&View", platform), .items = {}};
  MenuItem size = made("&Window Size", Command::None);
  for (unsigned scale = 1u; scale <= kMostScale; ++scale) {
    MenuItem choice = item(std::to_string(scale) + "×", Command::WindowSize, !state.fullScreen);
    choice.value = static_cast<int>(scale);
    choice.checked = state.scale == scale;
    size.submenu.push_back(std::move(choice));
  }
  view.items.push_back(std::move(size));
  view.items.push_back(separator());
  if (mac) {
    view.items.push_back(made(state.fullScreen ? "Exit Full Screen" : "Enter Full Screen", Command::FullScreen,
                              state.hasWindow, chord(kModifierCmd, "Return")));
  } else {
    MenuItem full = made("&Full Screen", Command::FullScreen, state.hasWindow, chord(0u, "F11"));
    full.checked = state.fullScreen;
    view.items.push_back(std::move(full));
  }
  bar.push_back(std::move(view));

  // Window.
  Menu window{.title = titled("&Window", platform), .items = {}};
  const std::string_view stats = state.statsShown ? "Hide Disassembly &Stats" : "Show Disassembly &Stats";
  MenuItem attach = made("&Attach Stats to Game Window", Command::AttachStats);
  attach.checked = state.statsAttached;
  if (mac) {
    window.items.push_back(made("Minimize", Command::Minimize, true, chord(kModifierCmd, "M")));
    window.items.push_back(made("Zoom", Command::Zoom));
    window.items.push_back(separator());
    window.items.push_back(made(stats, Command::ToggleStats, state.disassembling, chord(kModifierCmd, "D")));
    window.items.push_back(attach);
    window.items.push_back(separator());
    window.items.push_back(made("Bring All to Front", Command::BringAllToFront));
  } else {
    window.items.push_back(made(stats, Command::ToggleStats, state.disassembling, chord(kModifierCtrl, "D")));
    window.items.push_back(attach);
  }
  bar.push_back(std::move(window));
  return bar;
}

std::vector<std::string> recentTitles(const std::vector<Recent>& recent) {
  std::vector<std::string> titles;
  titles.reserve(recent.size());
  std::map<std::string, unsigned> uses;
  for (const Recent& entry : recent) {
    std::string title = named(entry.path).filename().string();
    if (entry.kind == Recent::Kind::Disassembly) title += " — Disassembly";
    ++uses[title];
    titles.push_back(std::move(title));
  }
  for (std::size_t i = 0; i < titles.size(); ++i) {
    if (uses[titles[i]] < 2u) continue;
    const std::string folder = named(recent[i].path).parent_path().filename().string();
    if (!folder.empty()) titles[i] += " — " + folder;
  }
  return titles;
}

std::vector<RecentEntry> recentEntries(const std::vector<Recent>& recent) {
  const std::vector<std::string> titles = recentTitles(recent);
  std::vector<RecentEntry> entries;
  entries.reserve(recent.size());
  for (std::size_t i = 0; i < recent.size(); ++i) {
    entries.push_back(RecentEntry{.title = titles[i], .disassembly = recent[i].kind == Recent::Kind::Disassembly});
  }
  return entries;
}

}  // namespace snaggletooth::snaggles
