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
  // did in it taken.
  void paintSettings();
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
  [[nodiscard]] player::SessionHooks hooks();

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
  // The empty window at the picture's size for the Window Size setting, Linux's
  // menu bar above it.
  void sizeEmptyWindow();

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
  float emptyTop_ = 0.0f;  // Linux's menu bar's height over the empty state
};

}  // namespace snaggletooth::snaggles
