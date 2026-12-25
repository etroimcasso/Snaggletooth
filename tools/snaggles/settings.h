#pragma once

// Snaggles's settings: every option a game is run with, kept between launches in
// `config/snaggles.snagsettings` in the user files, with the games and
// disassemblies opened most recently.
//
// The file is read at launch and written whole whenever the person changes a
// setting, the window's size or the recent list. Options given on Snaggles's
// command line override the settings for the first game of that launch and are
// never written; once the person changes one of those settings, the change is
// theirs and is written.
//
//   snaggles::Settings saved = snaggles::parseSettings(text);
//   const snaggles::Launch launch = snaggles::launchOf(commandLine);
//   snaggles::Settings shown = snaggles::overlay(saved, launch);       // what the Settings window shows
//   const player::RunOptions first = snaggles::applyCommandLine(shown, commandLine);
//   const player::RunOptions later = snaggles::runOptionsFor(shown, image, std::nullopt);
//   ...
//   snaggles::takeChanges(saved, launch, shown, edited);                // the person changed `shown` into `edited`
//   files.write(snaggles::kSettingsName, bytesOf(snaggles::writeSettings(saved)));
//
// The form is the controller mapping's: `#` begins a comment, `[section]` opens a
// section, and each setting is `name = value`. A line that does not read is
// skipped and its setting keeps its default, so a settings file never keeps
// Snaggles from opening:
//
//   # Snaggles's settings. Snaggles writes this file; the Settings window changes it.
//   [general]
//   region = automatic
//   sync to display = automatic
//   interlaced games = weave
//   sound = on
//   window size = 3
//   window width = automatic
//   window height = automatic
//   full screen = off
//   pixel shape = square
//   interface size = medium
//   pause in background = off
//   state slot = 1
//   [controls]
//   mapping = automatic
//   replay = off
//   replay path =
//   [input]
//   port 1 = automatic
//   port 2 = automatic
//   [recording]
//   record = off
//   folder =
//   [performance]
//   picture thread = off
//   sound thread = off
//   gpu = off
//   [disassembly]
//   git repository = on
//   commit each session = on
//   ram = 1
//   files = 10
//   snapshots = 10
//   buffer folder = automatic
//   threads = automatic
//   resume at = 50
//   [stats window]
//   attached = off
//   x = automatic
//   y = automatic
//   in game x = automatic
//   in game y = automatic
//   collapsed = off
//   [diagnostics]
//   check lines = off
//   compare gpu = off
//   stop after = 0
//   status lines = on
//   [recent]
//   game = /path/one.sfc
//   disassembly = /path/to/a disassembly
//
// `window size` is the preset a game's window opens at, the picture times a whole
// multiple. `window width` and `window height` are a size the person gave the
// window by hand, in points, which the window opens at in the preset's place; the
// two stand together or not at all, and choosing a preset sets both back to
// `automatic`. `full screen` is whether the last game was left in full screen.
// `pixel shape` is `square` or `tv`, and `interface size` one of `small`,
// `medium`, `large` and `extra large`. `state slot` is the slot Save State and
// Load State work, 1 to 10, as the Slot menu and the slot hotkeys last chose it;
// it is never given on the command line.
//
// `port 1` and `port 2` are what is in each controller port: `automatic`, a
// controller while the keyboard or a controller drives the port and nothing
// otherwise; `controller`, a controller always; `multitap`, a multitap whose four
// sockets fill as controllers are plugged in; or `none`, nothing
// (`player::PortSetting`).
//
// Sizes are in GB of a billion bytes, as the `--disasm-*` options take them; a
// path is the rest of its line, its spaces at either end dropped. Nothing here
// opens a file or a window.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "player/display.h"
#include "player/fit.h"
#include "player/interlace.h"
#include "player/pads.h"
#include "player/run_options.h"

namespace snaggletooth::snaggles {

// Where the settings are kept in the user files (`player::UserFiles`).
inline constexpr const char* kSettingsName = "config/snaggles.snagsettings";

// The most games and disassemblies the recent list keeps.
inline constexpr std::size_t kRecentMost = 10;

// What a file or folder chooser is opened for: the game to open, or the path a
// setting takes. The file choosers list their kind of file first, then All Files.
enum class Ask : std::uint8_t {
  OpenGame,      // a game's image: SNES Games (sfc, smc, swc, fig)
  Mapping,       // a controller mapping: Controller Mappings (snagpad)
  ReplayScript,  // a recorded run: Recorded Runs (snaginput)
  ReplayFolder,  // a folder of recorded runs
  RecordFolder,  // the folder recordings go in
  BufferFolder,  // the folder the disassembly's buffer goes in
  DisassemblyGame,    // New Disassembly's game: SNES Games
  DisassemblyFolder,  // New Disassembly's folder
  OpenDisassembly,    // a disassembly's folder to open
  FirstGame,          // the game a disassembly with no .snagdism file was made from: SNES Games
};

// How a game's buttons are given: by the keyboard and the controllers, or from a
// recorded script, named outright or found in a folder of them by the game's name.
enum class Replay : std::uint8_t { Off, Script, Folder };

// The size of what Snaggles draws over the game in its window.
enum class InterfaceSize : std::uint8_t { Small, Medium, Large, ExtraLarge };

// `size` as a factor of Dear ImGui's own size: 0.8, 1, 1.25 and 1.5.
[[nodiscard]] constexpr float interfaceFactor(InterfaceSize size) noexcept {
  switch (size) {
    case InterfaceSize::Small: return 0.8f;
    case InterfaceSize::Medium: return 1.0f;
    case InterfaceSize::Large: return 1.25f;
    case InterfaceSize::ExtraLarge: return 1.5f;
  }
  return 1.0f;
}

// A game or a disassembly opened recently.
struct Recent {
  enum class Kind : std::uint8_t { Game, Disassembly };
  Kind kind = Kind::Game;
  std::filesystem::path path;  // the image, or the disassembly's folder
  friend bool operator==(const Recent&, const Recent&) = default;
};

// Where the disassembly's stats window sits, its top-left corner in points: on the
// desktop for the window of its own, in the game's window for the attached one;
// nothing where Snaggles places it — beside the game's window, or at its top right.
struct StatsPlace {
  std::optional<float> x;
  std::optional<float> y;
  friend bool operator==(const StatsPlace&, const StatsPlace&) = default;
};

// Every setting, with the value a game runs with when the file does not give it,
// which is the value `player::RunOptions` and `player::LiveOptions` start from.
struct Settings {
  // [general]
  std::string region;  // "ntsc" or "pal"; empty takes the region the game declares
  player::Vsync vsync = player::Vsync::Auto;
  player::Interlace interlace = player::Interlace::Weave;
  bool sound = true;
  unsigned windowSize = 3;  // the window's preset, in multiples of the picture, 1 to 6
  std::optional<float> windowWidth;   // a size the person gave the window, in points; nothing for the preset
  std::optional<float> windowHeight;
  bool fullScreen = false;  // the last game was left in full screen
  player::PixelShape pixelShape = player::PixelShape::Square;
  InterfaceSize interfaceSize = InterfaceSize::Medium;
  bool pauseInBackground = false;  // the game pauses while Snaggles is not the active application
  unsigned stateSlot = 1;          // the slot Save State and Load State work, 1 to 10
  // [controls]
  std::string mapping;  // the controller mapping's file; empty takes the user files' or the built-in one
  Replay replay = Replay::Off;
  std::string replayPath;  // the script, or the folder of scripts
  // [input]
  std::array<player::PortSetting, 2> ports{player::PortSetting::Automatic, player::PortSetting::Automatic};
  // [recording]
  bool record = false;
  std::string recordFolder;  // where each game's recording goes; nothing is recorded without one
  // [performance]
  bool pictureThread = false;  // `--ppu-thread`
  bool soundThread = false;    // `--apu-thread`
  bool gpu = false;            // `--gpu-ppu`
  // [disassembly]
  bool gitRepository = true;      // a new disassembly's folder is made a Git repository
  bool commitEachSession = true;  // each session's end is committed there
  std::uint64_t ram = 1'000'000'000;           // the buffer's RAM ceiling
  std::uint64_t files = 10'000'000'000;        // the buffer's files' ceiling
  std::uint64_t snapshots = 10'000'000'000;    // the snapshot files' ceiling
  std::string bufferFolder;  // empty: `buffer` in the open disassembly's folder
  unsigned threads = 0;      // 0: two fewer than the machine's cores
  unsigned resumeAt = 50;    // percent, 0 to 100
  // [stats window]
  bool statsAttached = false;  // the stats drawn in the game's window rather than a window of their own
  StatsPlace stats;            // the window of their own, on the desktop
  StatsPlace statsInGame;      // the attached window, in the game's window
  bool statsCollapsed = false;  // the attached window is collapsed to its title bar
  // [diagnostics]
  bool checkLines = false;   // `--ppu-verify`
  bool compareGpu = false;   // `--gpu-verify`
  std::uint64_t stopAfter = 0;  // seconds of game time; 0 never stops
  bool statusLines = true;   // the status lines on standard error; off is `--quiet`
  // [recent], newest first
  std::vector<Recent> recent;

  friend bool operator==(const Settings&, const Settings&) = default;
};

// Each setting as one thing the person changes, which the command line may give.
enum class Setting : std::uint8_t {
  Region,
  Vsync,
  Interlace,
  Sound,
  WindowSize,  // the preset and the person's size together
  FullScreen,
  PixelShape,
  InterfaceSize,
  PauseInBackground,
  StateSlot,
  Mapping,
  Replay,  // the mode and its path together
  Port1,
  Port2,
  Record,
  RecordFolder,
  PictureThread,
  SoundThread,
  Gpu,
  GitRepository,
  CommitEachSession,
  Ram,
  Files,
  Snapshots,
  BufferFolder,
  Threads,
  ResumeAt,
  StatsPlace,
  CheckLines,
  CompareGpu,
  StopAfter,
  StatusLines,
};

// Every setting, in the order above.
[[nodiscard]] const std::vector<Setting>& allSettings();

// The settings `text` gives over the defaults.
[[nodiscard]] Settings parseSettings(std::string_view text);
// The whole file for `settings`, in the form above, every setting written.
[[nodiscard]] std::string writeSettings(const Settings& settings);

// A size as the file writes it: GB with as many decimals as it needs, which
// `player::parseGigabytes` reads back to the same bytes: `1`, `0.5`, `1.25`.
[[nodiscard]] std::string gigabytes(std::uint64_t bytes);

// What a launch's command line gave: the settings its options make, and which
// settings it gave. An option that is not a setting — `--unthrottled`, which is
// the Speed menu's, `--disasm`, and `--emulation-thread`, which every game runs
// with — is not in `given`.
struct Launch {
  Settings settings;
  std::vector<Setting> given;
};
[[nodiscard]] Launch launchOf(const player::CommandLine& commandLine);

// `saved` with every setting the launch gave taken from it.
[[nodiscard]] Settings overlay(const Settings& saved, const Launch& launch);

// The person changed the settings shown from `before` to `after`: each setting
// that differs is taken into `saved` and leaves `launch.given`, so it is written
// from now on.
void takeChanges(Settings& saved, Launch& launch, const Settings& before, const Settings& after);

// The options a game runs with under `settings`: the image, the machine on a
// thread of its own (`RunOptions::emulationThread`) whatever the settings say,
// and where a disassembly is open, `--disasm` set to its folder with the sound's
// and the picture's threads on.
[[nodiscard]] player::RunOptions runOptionsFor(const Settings& settings, const std::filesystem::path& image,
                                               const std::optional<std::filesystem::path>& disassembly);

// The run options of the launch's first game: `shown`, the settings with the
// launch's options over them (`overlay`), the command line's image, and
// `--unthrottled` and `--disasm` as the command line gave them.
[[nodiscard]] player::RunOptions applyCommandLine(const Settings& shown, const player::CommandLine& commandLine);

// `item` put at the top of `recent`, any older entry for the same path dropped,
// and the list cut to `kRecentMost`.
void addRecent(std::vector<Recent>& recent, Recent item);

}  // namespace snaggletooth::snaggles
