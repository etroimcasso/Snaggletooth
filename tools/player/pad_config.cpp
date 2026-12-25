#include "player/pad_config.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace snaggletooth::player {
namespace {

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
    text.remove_suffix(1);
  }
  return text;
}

std::string lowered(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// The comma-separated values of one line, each trimmed. An empty piece is kept, so
// a trailing comma is caught rather than quietly dropped.
std::vector<std::string_view> pieces(std::string_view value) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  while (true) {
    const std::size_t comma = value.find(',', start);
    out.push_back(trimmed(value.substr(
        start, comma == std::string_view::npos ? std::string_view::npos : comma - start)));
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  return out;
}

// What a refusal calls the place a choice pins: `port 1`, or `socket 2b`.
std::string pinnedName(PortChoice choice) {
  const std::optional<Socket> socket = pinnedSocket(choice);
  if (!socket) return "auto";
  return (socket->slot == 0 ? "port " : "socket ") + socketName(*socket);
}

// One chord of a hotkey's line: the modifier words at its front, each closed by a
// `+`, and the key's name after them. A word that is not a modifier begins the
// name, so a key whose own name carries a `+` still reads.
ChordName chordFromText(std::string_view text) {
  ChordName chord;
  while (true) {
    const std::size_t plus = text.find('+');
    if (plus == std::string_view::npos) break;
    const std::string word = lowered(trimmed(text.substr(0, plus)));
    std::uint8_t bit = 0;
    if (word == "cmd") bit = kModifierCmd;
    if (word == "ctrl") bit = kModifierCtrl;
    if (word == "alt") bit = kModifierAlt;
    if (word == "shift") bit = kModifierShift;
    if (word == "cmdorctrl") bit = kModifierCmdOrCtrl;
    if (bit == 0) break;
    chord.modifiers = static_cast<std::uint8_t>(chord.modifiers | bit);
    text = trimmed(text.substr(plus + 1));
  }
  chord.key = std::string(text);
  return chord;
}

// Which section a header names. A header this does not know refuses the file.
enum class SectionKind : std::uint8_t { None, Keyboard, Gamepad, Family, Hotkeys };

// Each hotkey's word in the file and its label in a row, in `Hotkey`'s order.
static_assert(static_cast<std::size_t>(Hotkey::Slot10) + 1u == kHotkeyCount, "a word for every hotkey");
struct HotkeyWords {
  std::string_view name;
  std::string_view title;
};
constexpr std::array<HotkeyWords, kHotkeyCount> kHotkeyWords = {{
    {"reset", "Reset:"},
    {"pause", "Pause:"},
    {"save state", "Save State:"},
    {"load state", "Load State:"},
    {"next slot", "Next Slot:"},
    {"previous slot", "Previous Slot:"},
    {"slot 1", "Slot 1:"},
    {"slot 2", "Slot 2:"},
    {"slot 3", "Slot 3:"},
    {"slot 4", "Slot 4:"},
    {"slot 5", "Slot 5:"},
    {"slot 6", "Slot 6:"},
    {"slot 7", "Slot 7:"},
    {"slot 8", "Slot 8:"},
    {"slot 9", "Slot 9:"},
    {"slot 10", "Slot 10:"},
}};

// The sixteen words as a refusal lists them: `reset`, `pause`, … and `slot 10`.
std::string hotkeyWordList() {
  std::string out;
  for (std::size_t at = 0; at < kHotkeyWords.size(); ++at) {
    if (at != 0u) out += at + 1u == kHotkeyWords.size() ? " and " : ", ";
    out += "`" + std::string(kHotkeyWords[at].name) + "`";
  }
  return out;
}

}  // namespace

const std::vector<Hotkey>& allHotkeys() {
  static const std::vector<Hotkey> all = [] {
    std::vector<Hotkey> out;
    for (std::size_t at = 0; at < kHotkeyCount; ++at) out.push_back(static_cast<Hotkey>(at));
    return out;
  }();
  return all;
}

std::string_view hotkeyName(Hotkey hotkey) noexcept { return kHotkeyWords[static_cast<std::size_t>(hotkey)].name; }

std::string_view hotkeyTitle(Hotkey hotkey) noexcept { return kHotkeyWords[static_cast<std::size_t>(hotkey)].title; }

std::optional<Hotkey> hotkeyOfName(std::string_view word) {
  const std::string low = lowered(trimmed(word));
  for (std::size_t at = 0; at < kHotkeyWords.size(); ++at) {
    if (kHotkeyWords[at].name == low) return static_cast<Hotkey>(at);
  }
  return std::nullopt;
}

std::optional<unsigned> slotOf(Hotkey hotkey) noexcept {
  const unsigned at = static_cast<unsigned>(hotkey);
  const unsigned first = static_cast<unsigned>(Hotkey::Slot1);
  if (at < first || at > static_cast<unsigned>(Hotkey::Slot10)) return std::nullopt;
  return at - first + 1u;
}

std::optional<PadConfig> parsePadConfig(std::string_view text, std::string& error) {
  PadConfig config;
  SectionKind kind = SectionKind::None;
  PadFamily family = PadFamily::Unknown;
  bool seenHotkeys = false;
  std::size_t lineNumber = 0;
  std::size_t start = 0;

  while (start <= text.size()) {
    const std::size_t end = text.find('\n', start);
    std::string_view line =
        text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    start = end == std::string_view::npos ? text.size() + 1 : end + 1;
    ++lineNumber;

    const std::size_t comment = line.find('#');
    if (comment != std::string_view::npos) line = line.substr(0, comment);
    line = trimmed(line);
    if (line.empty()) continue;

    const auto fail = [&](const std::string& why) {
      error = "line " + std::to_string(lineNumber) + ": " + why;
      return std::optional<PadConfig>{};
    };

    if (line.front() == '[') {
      if (line.back() != ']') return fail("a section header ends with `]`");
      const std::string header = lowered(trimmed(line.substr(1, line.size() - 2)));
      if (header == "keyboard") {
        if (config.hasKeyboard) return fail("`[keyboard]` is given twice");
        config.hasKeyboard = true;
        kind = SectionKind::Keyboard;
      } else if (header == "gamepad") {
        if (config.hasGamepad) return fail("`[gamepad]` is given twice");
        config.hasGamepad = true;
        kind = SectionKind::Gamepad;
      } else if (header == "hotkeys") {
        if (seenHotkeys) return fail("`[hotkeys]` is given twice");
        seenHotkeys = true;
        kind = SectionKind::Hotkeys;
      } else if (header.rfind("gamepad ", 0) == 0) {
        const std::optional<PadFamily> named = padFamilyFromName(header.substr(8));
        if (!named) return fail("`" + header.substr(8) + "` is not a pad family");
        if (config.families.count(*named) != 0) {
          return fail("`[gamepad " + std::string(padFamilyName(*named)) + "]` is given twice");
        }
        family = *named;
        config.families[family] = GamepadSection{};
        kind = SectionKind::Family;
      } else {
        return fail("`" + header + "` is not a section of this file");
      }
      continue;
    }

    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
      return fail("a line is either a `[section]` header or `key = value`");
    }
    const std::string key = lowered(trimmed(line.substr(0, equals)));
    const std::string_view value = trimmed(line.substr(equals + 1));

    if (kind == SectionKind::None) return fail("`" + key + "` is before any section");
    if (value.empty()) return fail("`" + key + "` is given nothing to be held by");

    if (kind == SectionKind::Hotkeys) {
      const std::optional<Hotkey> hotkey = hotkeyOfName(key);
      if (!hotkey) return fail("`" + key + "` is not a hotkey; they are " + hotkeyWordList());
      if (config.hotkeys.isGiven(*hotkey)) return fail("`" + key + "` is given twice");
      config.hotkeys.setGiven(*hotkey, true);
      for (const std::string_view piece : pieces(value)) {
        const ChordName chord = chordFromText(piece);
        if (chord.key.empty()) return fail("`" + key + "` names an empty key");
        config.hotkeys.of(*hotkey).push_back(chord);
      }
      continue;
    }

    GamepadSection* pad = kind == SectionKind::Gamepad    ? &config.gamepad
                          : kind == SectionKind::Family   ? &config.families[family]
                                                          : nullptr;

    if (key == "port") {
      const std::optional<PortChoice> choice = portChoiceFromName(value);
      if (!choice) {
        return fail("`" + std::string(value) +
                    "` is not a port; they are auto, 1, 2, and a multitap's sockets 1a to 1d and 2a to 2d");
      }
      if (kind == SectionKind::Keyboard) {
        if (*choice == PortChoice::Auto) {
          return fail("the keyboard is on a port or a socket of its own; it is 1, 2 or 1a to 2d, never auto");
        }
        if (config.keyboard.port.has_value()) return fail("`port` is given twice");
        config.keyboard.port = *choice;
      } else {
        if (pad->port.has_value()) return fail("`port` is given twice");
        pad->port = *choice;
      }
      continue;
    }

    const std::optional<Button> button = buttonFromName(key);
    if (!button) {
      return fail("`" + key + "` is not a button of the machine, and not `port`");
    }
    const std::size_t at = static_cast<std::size_t>(*button);

    if (kind == SectionKind::Keyboard) {
      if (config.keyboard.given[at]) return fail("`" + key + "` is given twice");
      config.keyboard.given[at] = true;
      for (const std::string_view piece : pieces(value)) {
        if (piece.empty()) return fail("`" + key + "` names an empty key");
        config.keyboard.keys[at].emplace_back(piece);
      }
      continue;
    }

    if (pad->given[at]) return fail("`" + key + "` is given twice");
    pad->given[at] = true;
    for (const std::string_view piece : pieces(value)) {
      const std::optional<PadSource> source = padSourceFromName(piece);
      if (!source) {
        return fail("`" + std::string(piece) + "` is not a place on a pad");
      }
      pad->sources[at].push_back(*source);
    }
  }

  // A plain section is the whole mapping rather than a patch, so it says what holds
  // every one of the twelve. A family's section is the patch, and says what it likes.
  const auto complete = [&](const std::array<bool, kButtonCount>& given,
                            std::string_view section) {
    for (const Button button : buttons()) {
      if (given[static_cast<std::size_t>(button)]) continue;
      error = std::string(section) + " does not say what holds " + std::string(buttonName(button));
      return false;
    }
    return true;
  };
  if (config.hasKeyboard && !complete(config.keyboard.given, "`[keyboard]`")) return std::nullopt;
  if (config.hasGamepad && !complete(config.gamepad.given, "`[gamepad]`")) return std::nullopt;

  // Two controllers pinned to one port or socket would fight over it, so the file
  // says so rather than whichever arrives second being silently left idle.
  std::optional<PortChoice> pinnedByKeyboard = config.keyboard.port;
  for (const auto& [named, section] : config.families) {
    if (!section.port.has_value() || *section.port == PortChoice::Auto) continue;
    if (pinnedByKeyboard.has_value() && *section.port == *pinnedByKeyboard) {
      error = "`[gamepad " + std::string(padFamilyName(named)) +
              "]` and `[keyboard]` are both pinned to " + pinnedName(*section.port);
      return std::nullopt;
    }
    for (const auto& [other, otherSection] : config.families) {
      if (other == named || !otherSection.port.has_value()) continue;
      if (*otherSection.port == *section.port) {
        error = "`[gamepad " + std::string(padFamilyName(named)) + "]` and `[gamepad " +
                std::string(padFamilyName(other)) + "]` are both pinned to " + pinnedName(*section.port);
        return std::nullopt;
      }
    }
  }

  return config;
}

namespace {

std::string chordText(const ChordName& chord);

// A section's `port` line and its button lines, the buttons in the machine's order.
template <typename Name>
void writeSection(std::string& out, const std::optional<PortChoice>& port,
                  const std::array<bool, kButtonCount>& given, const Name& sourcesOf) {
  if (port) out += "port = " + std::string(portChoiceName(*port)) + "\n";
  for (const Button button : buttons()) {
    const std::size_t at = static_cast<std::size_t>(button);
    if (!given[at]) continue;
    out += std::string(buttonName(button)) + " = " + sourcesOf(at) + "\n";
  }
}

template <typename T, typename Name>
std::string joined(const std::vector<T>& items, const Name& name) {
  std::string out;
  for (const T& item : items) {
    if (!out.empty()) out += ", ";
    out += name(item);
  }
  return out;
}

}  // namespace

std::string writePadConfig(const PadConfig& config) {
  std::string out = "# Your controller mapping. Snaggles writes this file; Settings > Controls changes it.\n";
  const auto padSources = [](const GamepadSection& section) {
    return [&section](std::size_t at) { return joined(section.sources[at], padSourceName); };
  };
  if (config.hasKeyboard) {
    out += "\n[keyboard]\n";
    writeSection(out, config.keyboard.port, config.keyboard.given, [&](std::size_t at) {
      return joined(config.keyboard.keys[at], [](const std::string& key) { return key; });
    });
  }
  if (config.hasGamepad) {
    out += "\n[gamepad]\n";
    writeSection(out, config.gamepad.port, config.gamepad.given, padSources(config.gamepad));
  }
  for (const PadFamily family : padFamilies()) {
    const auto found = config.families.find(family);
    if (found == config.families.end()) continue;
    out += "\n[gamepad " + std::string(padFamilyName(family)) + "]\n";
    writeSection(out, found->second.port, found->second.given, padSources(found->second));
  }
  const std::vector<Hotkey>& hotkeys = allHotkeys();
  if (std::any_of(hotkeys.begin(), hotkeys.end(), [&](Hotkey hotkey) { return config.hotkeys.isGiven(hotkey); })) {
    out += "\n[hotkeys]\n";
    for (const Hotkey hotkey : hotkeys) {
      if (!config.hotkeys.isGiven(hotkey)) continue;
      out += std::string(hotkeyName(hotkey)) + " = " + joined(config.hotkeys.of(hotkey), chordText) + "\n";
    }
  }
  return out;
}

void fillFrom(PadConfig& config, const PadConfig& defaults) {
  if (!config.hasKeyboard) {
    config.keyboard = defaults.keyboard;
    config.hasKeyboard = defaults.hasKeyboard;
  }
  if (!config.hasGamepad) {
    config.gamepad = defaults.gamepad;
    config.hasGamepad = defaults.hasGamepad;
  }
  for (const Hotkey hotkey : allHotkeys()) {
    if (config.hotkeys.isGiven(hotkey)) continue;
    config.hotkeys.of(hotkey) = defaults.hotkeys.of(hotkey);
    config.hotkeys.setGiven(hotkey, defaults.hotkeys.isGiven(hotkey));
  }
}

GamepadMap resolve(const PadConfig& config, PadFamily family, const FaceLabels& labels) {
  GamepadMap map;
  const auto found = config.families.find(family);
  const GamepadSection* own = found != config.families.end() ? &found->second : nullptr;

  map.port = config.gamepad.port.value_or(PortChoice::Auto);
  if (own != nullptr && own->port.has_value()) map.port = *own->port;

  for (const Button button : buttons()) {
    const std::size_t at = static_cast<std::size_t>(button);
    const std::vector<PadSource>& from =
        (own != nullptr && own->given[at]) ? own->sources[at] : config.gamepad.sources[at];
    for (const PadSource& source : from) {
      if (source.kind != PadSource::Kind::Label) {
        map.sources[at].push_back(source);
        continue;
      }
      const std::optional<PadButton> where = labels.position(source.label);
      if (!where) {
        map.unprintedLabel = true;  // this pad prints no such letter; nothing is bound
        continue;
      }
      map.sources[at].push_back(
          PadSource{.kind = PadSource::Kind::Button,
                    .button = *where,
                    .axis = PadAxis::LeftX,
                    .label = FaceLabel::None});
    }
  }
  return map;
}

std::optional<KeyboardMap> resolveKeyboard(
    const PadConfig& config,
    const std::function<std::optional<KeyId>(std::string_view)>& idFor,
    std::string& error) {
  KeyboardMap map;
  map.port = pinnedSocket(config.keyboard.port.value_or(PortChoice::One)).value_or(Socket{});
  for (const Button button : buttons()) {
    const std::size_t at = static_cast<std::size_t>(button);
    for (const std::string& name : config.keyboard.keys[at]) {
      const std::optional<KeyId> id = idFor(name);
      if (!id) {
        error = "`" + name + "` is not a key this keyboard has";
        return std::nullopt;
      }
      map.keys[at].push_back(*id);
    }
  }
  return map;
}

namespace {

// A chord as a file writes it: its modifier words, then its key.
std::string chordText(const ChordName& chord) {
  std::string text;
  if ((chord.modifiers & kModifierCmdOrCtrl) != 0) text += "cmdorctrl+";
  if ((chord.modifiers & kModifierCmd) != 0) text += "cmd+";
  if ((chord.modifiers & kModifierCtrl) != 0) text += "ctrl+";
  if ((chord.modifiers & kModifierAlt) != 0) text += "alt+";
  if ((chord.modifiers & kModifierShift) != 0) text += "shift+";
  return text + chord.key;
}

// One hotkey's chords, as `resolveHotkeys` resolves them.
bool resolveChords(const std::vector<ChordName>& names, const std::string& hotkey, const KeyboardMap& keyboard,
                   KeyboardKind kind, const std::function<std::optional<KeyId>(std::string_view)>& idFor,
                   std::vector<Chord>& out, std::string& error) {
  for (const ChordName& chord : names) {
    const std::optional<KeyId> id = idFor(chord.key);
    if (!id) {
      error = "`" + chord.key + "` is not a key this keyboard has";
      return false;
    }
    for (const Button button : buttons()) {
      if (chord.modifiers != 0) break;
      for (const KeyId held : keyboard.keysFor(button)) {
        if (held != *id) continue;
        error = "`" + chord.key + "` is the " + hotkey + " hotkey and holds " + std::string(buttonName(button)) +
                " as well; give `" + hotkey + "` a chord or another key under `[hotkeys]`";
        return false;
      }
    }
    // `cmdorctrl` becomes the one modifier this keyboard uses for its shortcuts.
    std::uint8_t modifiers = static_cast<std::uint8_t>(chord.modifiers & ~kModifierCmdOrCtrl);
    if ((chord.modifiers & kModifierCmdOrCtrl) != 0) {
      modifiers = static_cast<std::uint8_t>(
          modifiers | (kind == KeyboardKind::Mac ? kModifierCmd : kModifierCtrl));
    }
    out.push_back(Chord{.modifiers = modifiers, .key = *id});
  }
  return true;
}

}  // namespace

std::optional<HotkeyMap> resolveHotkeys(
    const PadConfig& config, const KeyboardMap& keyboard, KeyboardKind kind,
    const std::function<std::optional<KeyId>(std::string_view)>& idFor, std::string& error) {
  HotkeyMap map;
  const std::vector<Hotkey>& hotkeys = allHotkeys();
  for (const Hotkey hotkey : hotkeys) {
    if (!resolveChords(config.hotkeys.of(hotkey), std::string(hotkeyName(hotkey)), keyboard, kind, idFor,
                       map.of(hotkey), error)) {
      return std::nullopt;
    }
  }
  // One press would work two hotkeys. The refusal names the chord as the later
  // hotkey's line writes it, and the two hotkeys in the file's order.
  for (std::size_t later = 0; later < hotkeys.size(); ++later) {
    const std::vector<Chord>& chords = map.of(hotkeys[later]);
    for (std::size_t c = 0; c < chords.size(); ++c) {
      for (std::size_t earlier = 0; earlier < later; ++earlier) {
        const std::vector<Chord>& others = map.of(hotkeys[earlier]);
        if (std::find(others.begin(), others.end(), chords[c]) == others.end()) continue;
        error = "`" + chordText(config.hotkeys.of(hotkeys[later])[c]) + "` is both " +
                std::string(hotkeyName(hotkeys[earlier])) + " and " + std::string(hotkeyName(hotkeys[later]));
        return std::nullopt;
      }
    }
  }
  return map;
}

bool pressed(std::span<const Chord> chords, KeyId key, std::uint8_t modifiers) noexcept {
  for (const Chord& chord : chords) {
    if (chord.key == key && chord.modifiers == modifiers) return true;
  }
  return false;
}

}  // namespace snaggletooth::player
