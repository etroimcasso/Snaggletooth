#pragma once

// The input configuration: one plain-text file that IS the mapping.
//
// It is a Unix configuration file — `#` comments, `[section]` headers, `key = value`
// lines — and it says which keys and which places on a pad hold each of the
// machine's twelve buttons, and which port or multitap socket a controller goes to. The tool ships one
// as its default and a person hands it another with a flag; the form is
// `docs/pad-config.md`.
//
// Parsing is device-free, like everything else beside it. A key is kept as the name
// the file gave, because what a key is called belongs to whoever owns the keyboard;
// the application turns those names into its own ids when it loads the file. A pad
// source is resolved here, into this tool's own vocabulary.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "player/pads.h"

namespace snaggletooth::player {

// A `[gamepad]` section, or a `[gamepad <family>]` one. A family's section carries
// only the keys it names and takes the rest from the plain section, so giving one
// family a different port is one line rather than a second whole mapping.
struct GamepadSection {
  std::optional<PortChoice> port;
  std::array<std::vector<PadSource>, kButtonCount> sources{};
  std::array<bool, kButtonCount> given{};

  [[nodiscard]] bool operator==(const GamepadSection&) const = default;
};

// The `[keyboard]` section. Its keys stay as names until the application resolves
// them.
struct KeyboardSection {
  std::optional<PortChoice> port;
  std::array<std::vector<std::string>, kButtonCount> keys{};
  std::array<bool, kButtonCount> given{};

  [[nodiscard]] bool operator==(const KeyboardSection&) const = default;
};

// The keys held beside a hotkey's own: `cmd` is the Command key on a Mac and the
// Windows or Super key elsewhere, `alt` is Option on a Mac. Left and right are one.
//
// `cmdorctrl` is the modifier a platform's own shortcuts use — Command on a Mac,
// Control everywhere else — and is exactly one of the two on any machine, never
// both. It is a word of the file's only: resolving a chord turns it into the one
// the keyboard in front of the person has.
enum KeyModifier : std::uint8_t {
  kModifierCmd = 1u << 0,
  kModifierCtrl = 1u << 1,
  kModifierAlt = 1u << 2,
  kModifierShift = 1u << 3,
  kModifierCmdOrCtrl = 1u << 4,
};

// Whose keyboard a chord is resolved for, which is what `cmdorctrl` asks.
enum class KeyboardKind : std::uint8_t { Mac, Other };

// The keyboard of the platform this was compiled for.
[[nodiscard]] constexpr KeyboardKind thisKeyboard() noexcept {
#if defined(__APPLE__)
  return KeyboardKind::Mac;
#else
  return KeyboardKind::Other;
#endif
}

// One way to press a hotkey, as the file wrote it: `cmd+r` is the modifier and the
// key's name, which stays a name until the application resolves it.
struct ChordName {
  std::uint8_t modifiers = 0;
  std::string key;

  [[nodiscard]] bool operator==(const ChordName&) const = default;
};

// The chords that work the console and the run, each a line of `[hotkeys]`: the
// console's reset button; the pause, which stops the game and resumes it; the
// machine's state saved to the slot standing and loaded from it; the next slot and
// the previous one; and each of the ten slots chosen.
enum class Hotkey : std::uint8_t {
  Reset,
  Pause,
  SaveState,
  LoadState,
  NextSlot,
  PreviousSlot,
  Slot1,
  Slot2,
  Slot3,
  Slot4,
  Slot5,
  Slot6,
  Slot7,
  Slot8,
  Slot9,
  Slot10,
};
inline constexpr std::size_t kHotkeyCount = 16;

// Every hotkey, in the order above, which is the order the file writes them in.
[[nodiscard]] const std::vector<Hotkey>& allHotkeys();
// The hotkey's word in the file: `reset`, `pause`, `save state`, `load state`,
// `next slot`, `previous slot`, `slot 1` to `slot 10`.
[[nodiscard]] std::string_view hotkeyName(Hotkey hotkey) noexcept;
// The hotkey's label in a row of the mapping: `Reset:`, `Save State:`, `Next Slot:`, `Slot 10:`.
[[nodiscard]] std::string_view hotkeyTitle(Hotkey hotkey) noexcept;
// The hotkey a word of the file names, in any case; nothing for a word that is none.
[[nodiscard]] std::optional<Hotkey> hotkeyOfName(std::string_view word);
// The slot Slot1 to Slot10 choose, 1 to 10; nothing for any other hotkey.
[[nodiscard]] std::optional<unsigned> slotOf(Hotkey hotkey) noexcept;

// The `[hotkeys]` section: the chords that work the console and the run, where the
// other sections work a pad in one of the ports. Each hotkey's chords and whether
// the file gave its line, by `Hotkey`.
struct HotkeySection {
  std::array<std::vector<ChordName>, kHotkeyCount> chords{};
  std::array<bool, kHotkeyCount> given{};

  [[nodiscard]] std::vector<ChordName>& of(Hotkey hotkey) { return chords[static_cast<std::size_t>(hotkey)]; }
  [[nodiscard]] const std::vector<ChordName>& of(Hotkey hotkey) const {
    return chords[static_cast<std::size_t>(hotkey)];
  }
  [[nodiscard]] bool isGiven(Hotkey hotkey) const { return given[static_cast<std::size_t>(hotkey)]; }
  void setGiven(Hotkey hotkey, bool line) { given[static_cast<std::size_t>(hotkey)] = line; }

  [[nodiscard]] bool operator==(const HotkeySection&) const = default;
};

// A parsed configuration.
struct PadConfig {
  KeyboardSection keyboard;
  GamepadSection gamepad;
  std::map<PadFamily, GamepadSection> families;
  HotkeySection hotkeys;
  bool hasKeyboard = false;
  bool hasGamepad = false;

  [[nodiscard]] bool operator==(const PadConfig&) const = default;
};

// Reads a configuration. Nothing, with `error` naming the line and what is wrong
// with it, when a line does not read: an unknown section or key, a key given twice,
// a button with no source, a phrase that names no place on a pad, a port that is
// not `auto`, `1`, `2` or a socket `1a` to `2d` (`auto` under `[keyboard]`), two
// sections pinning one port or socket, or a key under `[hotkeys]` that is not one
// of the sixteen `hotkeyName` words, which the refusal lists. A file that does not
// read refuses the run before the window opens, the way a script that does not
// read does.
[[nodiscard]] std::optional<PadConfig> parsePadConfig(std::string_view text, std::string& error);

// The file for a configuration, in the form the shipped default has: a header
// comment saying Snaggles writes it, then `[keyboard]`, `[gamepad]`, each
// `[gamepad <family>]` in `padFamilies()` order and `[hotkeys]`, each where the
// configuration has it. A section's `port` comes first where it gives one, then
// the buttons it gives in the machine's order, B, Y, Select, Start, Up, Down,
// Left, Right, A, X, L, R; a button's sources and a hotkey's chords are
// comma-separated. Nothing of a file the configuration was read from is kept: its
// comments, its order and its spelling are the writer's own.
//
// Two laws hold. Reading what it writes gives a configuration equal to the one
// written, for any configuration `parsePadConfig` answers and whose key names
// carry no `#` and no `,`; and writing that again is the same text.
//
//   std::string error;
//   std::optional<PadConfig> config = parsePadConfig(text, error);
//   config->keyboard.keys[static_cast<std::size_t>(Button::B)] = {"z", "space"};
//   const std::string written = writePadConfig(*config);  // `b = z, space` under [keyboard]
[[nodiscard]] std::string writePadConfig(const PadConfig& config);

// Fills in whichever of the two plain sections `config` does not have from
// `defaults`, and any hotkey it does not name. These are the places the shipped
// default reaches into a person's own file, so a one-section file is worth writing:
// a file that says only what its author wanted changed still has a keyboard, still
// has a pad, and still has a chord for every hotkey it does not name.
void fillFrom(PadConfig& config, const PadConfig& defaults);

// The mapping a pad gets: the plain `[gamepad]` section with this family's own
// section laid over it key by key, and every label word answered by the letters
// this pad prints — a letter it does not print binds nothing and raises the map's
// own flag, so the tool can say so once rather than leave a button quietly dead.
[[nodiscard]] GamepadMap resolve(const PadConfig& config, PadFamily family,
                                 const FaceLabels& labels);

// The keyboard's mapping, with each key name turned into the application's own id
// by `idFor` — the one thing about a keyboard this library cannot know. Nothing,
// with `error` naming the key, for a name the application does not know.
[[nodiscard]] std::optional<KeyboardMap> resolveKeyboard(
    const PadConfig& config,
    const std::function<std::optional<KeyId>(std::string_view)>& idFor,
    std::string& error);

// One way to press a hotkey, with its key as the application's own id.
struct Chord {
  std::uint8_t modifiers = 0;
  KeyId key = 0;

  [[nodiscard]] bool operator==(const Chord&) const = default;
};

// The hotkeys as the application's own key ids, each hotkey's chords by `Hotkey`.
struct HotkeyMap {
  std::array<std::vector<Chord>, kHotkeyCount> chords{};

  [[nodiscard]] std::vector<Chord>& of(Hotkey hotkey) { return chords[static_cast<std::size_t>(hotkey)]; }
  [[nodiscard]] const std::vector<Chord>& of(Hotkey hotkey) const { return chords[static_cast<std::size_t>(hotkey)]; }
};

// Whether pressing `key` with exactly `modifiers` held is one of `chords`. The
// modifiers match whole: `cmd+r` is not pressed by `r`, nor by `cmd+shift+r`.
[[nodiscard]] bool pressed(std::span<const Chord> chords, KeyId key, std::uint8_t modifiers) noexcept;

// The hotkeys resolved the way the keyboard's keys are, with `cmdorctrl` turned
// into Command for a Mac's keyboard and Control for any other. Nothing, with
// `error` naming the key, for a name the application does not know, for a key
// with no modifier that `keyboard` already gives to a button — one press would do
// both — or for one chord given to two hotkeys, which the refusal names:
// `` `cmdorctrl+s` is both pause and save state ``.
[[nodiscard]] std::optional<HotkeyMap> resolveHotkeys(
    const PadConfig& config, const KeyboardMap& keyboard, KeyboardKind kind,
    const std::function<std::optional<KeyId>(std::string_view)>& idFor, std::string& error);

}  // namespace snaggletooth::player
