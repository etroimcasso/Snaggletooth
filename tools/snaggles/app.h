#pragma once

// Snaggles: the menus, the settings, the recent games and disassemblies, the
// Settings and New Disassembly windows, and at most one game at a time, run as a
// `player::GameSession` in the game's window.
//
//   snaggles::App app(commandLine);   // after SDL_Init
//   return app.run();
//
// The application is one loop on the main thread. While a game runs, the loop
// is the session's own steps, and every event the session polls is offered to
// the application first: the menus' commands, the choosers' answers, the events
// of Snaggles's own windows, Snaggles's chords and the Dock's request to show a
// window are the application's, and everything else is the game's. With no game
// the loop waits for events a tenth of a second at a time.
//
// Every game's machine runs on a thread of the session's own
// (`RunOptions::emulationThread`), so the game plays on, picture and sound,
// while the system holds the main thread: a menu held open, a window moved or
// resized, an alert up, the `Close “<running>”?` alert among them. Inside each
// of those loops the game's picture and pads are served by
// `GameSession::whileHeld`, called from the tick `held.h` installs and from the
// expose SDL sends its watchers; on Linux an alert is a window of Snaggles's own
// (`alert_drawn.h`), whose loop makes the same call. Pause, a disassembly's stop
// and Pause When Snaggles Is in the Background are what stop a game.
//
// On the Mac the menu bar is the application: each game opens a window of its own,
// and closing the window, Stop and File ▸ Close Window end the game and Snaggles
// keeps running. With no game there is no window; at launch with no image, and
// when the Dock icon is clicked with no window, the Open Game chooser is shown.
// Quit Snaggles ends the game and then Snaggles.
//
// On Windows and Linux the window is always there: with no game it shows its empty
// state (`menu_drawn.h`), the menu bar above it, and a game opens in it. Stop and
// File ▸ Close Game end the game and leave the window empty; the window's close
// button, Exit and Quit end the game and then Snaggles. The menus' chords — Ctrl+O,
// Ctrl+W, Ctrl+, , Ctrl+D, and Ctrl+Q on Linux — are taken from the keys while the
// window has the keyboard. Linux's menu bar is drawn over the window, the picture
// under it.
//
// A disassembly is a folder (`project.h`): New Disassembly copies the game into
// the folder, writes its `.snagdism` file and, as the settings ask, makes the
// folder a Git repository (`history.h`); Open Disassembly…, Open Recent and a
// folder on the command line open one, its game checked against the recorded
// hash. While a disassembly is open its stats (`stats_view.h`) show in one of two
// styles, which Window ▸ Attach Stats to Game Window chooses and the settings keep:
// a window of their own beside the game's — on the Mac floating over Snaggles's
// other windows while Snaggles is the active application, on Windows and Linux a
// utility window kept above the game's — or a window attached to the game's, over
// its picture. At the end of each session the close commits what it wrote.
//
// The game's window takes any size and full screen, the picture fitted to it at
// the display's own pixels (`player::SessionHooks::fit`, `fit.h`): at a Window Size
// preset the window is the picture times a whole multiple and follows it; once the
// person drags an edge the window keeps their size, which Snaggles keeps between
// launches once it has stood for half a second and opens the next window at; and a
// game opens in full screen where the last one was left in it. Full screen is View
// ▸ Enter Full Screen (⌘Return) and the window's green button on the Mac, View ▸ Full
// Screen (F11, and Alt+Return) on Windows and Linux. In full screen
// the Mac's system hides the menu bar, Windows's menu is taken off the window, and
// Linux's menu bar is not drawn; every key still works. Pixel Shape and Interface
// Size apply at once. Away from the Mac the empty window is held the same way
// between games, and a window made again for a game drawn the other way keeps its
// size, its place and its full screen.
//
// Options given on the command line override the settings for the first game,
// which opens at launch where an image or a disassembly's folder was given
// (`settings.h`). Every game opens at 100 percent speed, or Unlimited where the
// command line gave `--unthrottled` for the first game.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "SDL3/SDL_events.h"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_video.h"
#include "player/close_requests.h"
#include "player/panel_sdl.h"
#include "player/pad_config.h"
#include "player/run.h"
#include "player/run_options.h"
#include "snaggles/dialogs.h"
#include "snaggles/mapping_view.h"
#include "snaggles/menu.h"
#include "snaggles/new_disassembly_view.h"
#include "snaggles/settings.h"
#include "snaggles/settings_view.h"

namespace snaggletooth::snaggles {

// A window of Snaggles's own drawn with Dear ImGui: its SDL window, a renderer
// over it and the context.
struct OwnWindow {
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  std::unique_ptr<player::PanelHost> host;
  std::uint64_t drawnAt = 0;  // when it was last drawn

  // Opens the window at `width` by `height` points, its text at the display's
  // density; false, with `error` set, where it cannot be.
  [[nodiscard]] bool open(const char* title, int width, int height, SDL_WindowFlags flags, std::string& error);
  void close();
  [[nodiscard]] bool isOpen() const noexcept { return window != nullptr; }
  // Whether `event` is this window's.
  [[nodiscard]] bool owns(const SDL_Event& event) const;
};

class App {
 public:
  explicit App(player::CommandLine launch);
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Runs until the person quits; answers the exit code: 0.
  int run();

 private:
  // The game in `options.image`, with no game running: a game that does not open
  // is an alert, and Snaggles goes on with no game.
  void open(player::RunOptions options, const Recent& entry);
  // Opens the game the launch or the person asked for, once the game running has
  // ended.
  void openPending();
  // The game's close, then its window on the Mac, or the empty state elsewhere.
  void endGame();

  // An event the application takes, true; false leaves it to the game.
  bool take(const SDL_Event& event);
  // One of Snaggles's chords pressed in its window, away from the Mac: true where
  // `event` is one and was acted on.
  bool chord(const SDL_Event& event);
  void command(Command command, int value);
  void answered(const Answer& answer);
  // Once each step of the game and each pass of the loop without one: the menus
  // brought up to date, Snaggles's own windows drawn, and the empty state drawn
  // where there is one.
  void idle();

  // The settings as the person sees them: the saved ones, with the launch's
  // options over them until the first game closes.
  [[nodiscard]] Settings shown() const;
  // The person changed the settings shown into `after`: what applies at once is
  // applied, and the file is written.
  void change(const Settings& after);
  void save();

  void openSettings();
  // The Settings window drawn, at most sixty times a second, and what the person
  // did in it taken. While it shows the Controls tab every connected gamepad is held
  // open (`holdPads`) and the keyboard and the pads are read for the mapping's capture.
  void paintSettings();
  // The controller mapping the Controls tab shows, read again: the file a run
  // would read (`player::chooseConfigPath`), filled from the built-in one, or the
  // built-in one where there is none.
  void readMapping();
  // `text` written whole to the mapping's file, or to `config/input/default.snagpad`
  // in the person's files where the built-in mapping is in use, then the mapping
  // read again and handed to the running game and the menus' chords. A disk that
  // refuses is an alert, and nothing else changes.
  void writeMapping(const std::string& text);
  // The person's presets, each `config/input/presets/<name>.snagpad` that reads,
  // filled from `shipped`, by name; one that does not read is said on standard
  // error and left out.
  [[nodiscard]] std::vector<MappingPreset> readPresets(const player::PadConfig& shipped) const;
  // The mapping in use kept as the preset `name`, replacing one of that name, and
  // selected; a disk that refuses is an alert.
  void savePreset(const std::string& name);
  // The preset `name` removed, once the person confirms.
  void deletePreset(const std::string& name);
  // The mapping file `path` kept as a preset named after it, its text as it is,
  // and selected; a file that does not read, or a disk that refuses, is an alert.
  void importMapping(const std::filesystem::path& path);
  // The preset `name` selected, empty for Default: `[controls] mapping` names its
  // file, or nothing, and the mapping applies at once (`change`).
  void selectPreset(const std::string& name);
  // Where the preset `name` is kept: `config/input/presets/<name>.snagpad` in the
  // person's files. Needs the files' root.
  [[nodiscard]] std::filesystem::path presetPath(const std::string& name) const;
  // Every gamepad connected held open, each one SDL already holds the same
  // gamepad counted twice; the ones gone closed. `releasePads` closes them all.
  void holdPads();
  void releasePads();
  // What the keyboard, while the Settings window has its focus, and the held gamepads
  // hold now.
  [[nodiscard]] CaptureInput captureInput() const;
  void openNewDisassembly();
  void paintNewDisassembly();

  // The run options of a game opened from `image`, with `disassembly` its
  // disassembly's folder where one is open: the settings as shown, and for the
  // launch's first game the command line's `--unthrottled` and `--disasm`.
  [[nodiscard]] player::RunOptions optionsFor(const std::filesystem::path& image,
                                              const std::optional<std::filesystem::path>& disassembly) const;
  // Whether the game or disassembly at `opening` may take the place of the one
  // running: true with none running or one already closing; otherwise the person
  // is asked, and told that a disassembly finishes before the next one opens.
  [[nodiscard]] bool mayReplace(const std::filesystem::path& opening);
  // A game to open once the one running, if any, has ended: the running one is
  // closed as Stop closes it, its disassembly finishing in full first.
  void queue(player::RunOptions options, Recent entry);
  // The session's hooks: the fitted picture at the settings' pixel shape and
  // interface size, the window carried on as `carried` holds it where it is given,
  // and otherwise held to the preset unless the person's size is kept.
  [[nodiscard]] player::SessionHooks hooks(const std::optional<player::WindowFollow>& carried);

  // The disassembly in `folder`, opened as `project.h` checks it; a folder with a
  // tree and no `.snagdism` file asks for the game it was made from.
  void openDisassembly(const std::filesystem::path& folder);
  // A disassembly made in `folder` for the game at `game`: checked, the game copied
  // in, its `.snagdism` file and its Git history begun, and opened. False where it
  // was refused, an alert said why.
  bool makeDisassembly(const std::filesystem::path& game, const std::filesystem::path& folder);

  // Drawn over the game at every present: Linux's menu bar, and the stats while
  // they are attached to the game's window. Answers the menu bar's height in the
  // window's pixels.
  float drawOver();
  void drawAttached();
  // The disassembly's stats window, a window of its own: opened where the person
  // left it, or beside the game's window; closed; and drawn a few times a second.
  void showStats();
  void hideStats();
  void paintStats();
  // The empty state's renderer and context over the window, made and drawn.
  void openEmptyState();
  void closeEmptyState();
  void paintEmptyState();
  // What the empty window is held to at launch: the person's kept size, or the
  // Window Size preset.
  void startEmptyFollow();

  // ---- the game's window: its size, full screen and the picture's shape ----

  // The pixel's aspect at the settings' shape, for the window's sizes before a game
  // says its region: PAL's where the settings name PAL, NTSC's otherwise.
  [[nodiscard]] player::PixelAspect aspect() const;
  [[nodiscard]] bool fullScreen() const;
  // The preset the window is held to, or nothing at a size of the person's.
  [[nodiscard]] std::optional<unsigned> currentPreset() const;
  // Linux's menu bar's height over the window in points, where it is drawn.
  [[nodiscard]] unsigned bandPoints() const;
  // The window's smallest size, the picture at 1× in the narrowest shape the
  // setting allows, and the band; set where it changed, outside full screen.
  void limitWindow();
  // The window's events Snaggles follows whoever has the game: full screen begun
  // and ended, kept in the settings, Windows's menu taken off and put back; with no
  // game, the empty window's size and full screen.
  void watchWindow(const SDL_Event& event);
  void toggleFullScreen();
  // The preset `scale` chosen, the window held to it.
  void applyPreset(unsigned scale);
  // A size of the person's that has stood for half a second, or at once where
  // `now`, kept in the settings; a preset standing clears it. Nothing in full
  // screen.
  void keepWindowSize(bool now);

  // While the person drags a window's edge the system's own loop holds the main
  // thread, and SDL sends that window's expose event each 60th of a second from
  // inside it to the watchers it calls at once (`SDL_AddEventWatch`); on Windows
  // it sends the same from inside a menu's loop and a window's move. The running
  // game's picture and pads are served there (`GameSession::whileHeld`), and
  // Snaggles's own windows are drawn again, so their contents follow the edge.
  static bool SDLCALL redrawWhileResized(void* app, SDL_Event* event);
  void redraw(SDL_WindowID window);
  // Under Pause When Snaggles Is in the Background: the running game paused when
  // Snaggles stops being the active application, and resumed when it is again,
  // where that pause was this one's.
  void followBackground();

  [[nodiscard]] MenuState menuState() const;
  // The chords the menus carry: the running game's mapping, or the mapping the
  // settings name.
  void refreshHotkeys();
  [[nodiscard]] bool menuTakes(const player::Chord& chord) const;

  player::CommandLine launch_;
  Launch launchSettings_;     // what the launch's command line gave, over the first game
  bool launchApplies_ = true;  // until the first game closes
  Settings saved_;
  std::optional<std::filesystem::path> filesRoot_;

  std::unique_ptr<player::GameSession> session_;
  SDL_Window* window_ = nullptr;  // the game's, and away from the Mac the empty state's
  bool gameOnGpu_ = false;        // the game in it draws on the GPU
  std::optional<player::CloseRequests> requests_;
  std::optional<player::RunOptions> pending_;  // a game to open once the one running has ended
  std::filesystem::path running_;              // the running game's image, or its disassembly's folder
  Recent pendingEntry_;
  bool quit_ = false;

  player::HotkeyMap hotkeys_;
  std::optional<MenuState> shownMenus_;  // the state the menu bar was last drawn from
  std::vector<Menu> drawnBar_;           // on Linux, the bar the window draws
  std::uint64_t menusAt_ = 0;            // when the menus were last brought up to date

  OwnWindow settings_;
  SettingsEdits settingsEdits_;
  bool settingsOnControls_ = false;  // the Settings window's last drawing showed the Controls tab
  MappingView mapping_;              // the mapping the Controls tab shows
  std::string mappingPath_;          // the person's file it was read from; empty for the built-in one
  struct HeldPad {
    SDL_JoystickID id;
    SDL_Gamepad* handle;
  };
  std::vector<HeldPad> heldPads_;  // the gamepads held open while the Controls tab shows

  OwnWindow newDisassembly_;
  NewDisassemblyChoice newChoice_;
  std::optional<std::filesystem::path> firstGameFor_;  // the folder whose game the chooser asks for
  bool gitUnavailableSaid_ = false;                     // `Git Isn't Available`, once a launch

  // The disassembly open with the game, and its stats window: whether the person
  // wants it shown while the disassembly is open.
  std::optional<std::filesystem::path> disassembly_;
  OwnWindow stats_;
  bool statsShown_ = false;
  bool statsMoving_ = false;  // the person is dragging the attached stats
  bool backgroundPaused_ = false;  // the game is paused because Snaggles went into the background
  // What the session's commit said, written on the disassembly's own thread and
  // read once the game has ended.
  struct CommitReport {
    std::mutex mutex;
    std::string failure;
  };
  std::shared_ptr<CommitReport> commit_;

  // The empty state, away from the Mac.
  SDL_Renderer* emptyRenderer_ = nullptr;
  std::unique_ptr<player::PanelHost> emptyHost_;
  float emptyTop_ = 0.0f;  // Linux's menu bar's height over the empty state, 0 in full screen
  // What the window is held to away from the Mac while no game has it; a game's
  // session takes it on and hands it back.
  player::WindowFollow emptyFollow_;

  float barPoints_ = 0.0f;  // Linux's menu bar's height, in points, last drawn
  std::optional<player::WindowSize> minimum_;  // the window's smallest size, as last set
  std::optional<player::WindowSize> seen_;     // a size of the person's not yet kept
  std::uint64_t seenAt_ = 0;                   // and when it was first seen
};

}  // namespace snaggletooth::snaggles
