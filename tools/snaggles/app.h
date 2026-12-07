#pragma once

// Snaggles: the menus, the settings, the recent games, the Settings window, and
// at most one game at a time, each run as a `player::GameSession` in a window of
// its own.
//
//   snaggles::App app(commandLine);   // after SDL_Init
//   return app.run();
//
// Everything happens on one loop on the main thread. While a game runs, the loop
// is the session's own steps, and every event the session polls is offered to
// the application first: the menus' commands, the choosers' answers, the Settings
// window's events and the Dock's request to show a window are the application's,
// and everything else is the game's. With no game the loop waits for events a
// tenth of a second at a time.
//
// On the Mac the menu bar is the application: each game opens a window of its own,
// and closing the window, Stop and File ▸ Close Window end the game and Snaggles
// keeps running. With no game there is no window; at launch with no image, and
// when the Dock icon is clicked with no window, the Open Game chooser is shown.
// Quit Snaggles ends the game and then Snaggles.
//
// Options given on the command line override the settings for the first game,
// which opens at launch where an image was given (`settings.h`). Every game opens
// at 100 percent speed, or Unlimited where the command line gave `--unthrottled`
// for the first game.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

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
#include "snaggles/settings.h"
#include "snaggles/settings_view.h"

namespace snaggletooth::snaggles {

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
  // The game's close, then its window.
  void endGame();

  // An event the application takes, true; false leaves it to the game.
  bool take(const SDL_Event& event);
  void command(Command command, int value);
  void answered(const Answer& answer);
  // Once each step of the game and each pass of the loop without one: the menus
  // brought up to date, and the Settings window drawn.
  void idle();

  // The settings as the person sees them: the saved ones, with the launch's
  // options over them until the first game closes.
  [[nodiscard]] Settings shown() const;
  // The person changed the settings shown into `after`: what applies at once is
  // applied, and the file is written.
  void change(const Settings& after);
  void save();

  void openSettings();
  void closeSettings();
  // The Settings window drawn, at most sixty times a second, and what the person
  // did in it taken.
  void paintSettings();
  // The run options of a game opened from `image`: the settings as shown, and for
  // the launch's first game the command line's `--unthrottled` and `--disasm`.
  [[nodiscard]] player::RunOptions optionsFor(const std::filesystem::path& image) const;
  // A game to open once the one running, if any, has ended.
  void queue(player::RunOptions options, Recent entry);
  [[nodiscard]] player::SessionHooks hooks();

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
  SDL_Window* window_ = nullptr;  // the game's
  std::optional<player::CloseRequests> requests_;
  std::optional<player::RunOptions> pending_;  // a game to open once the one running has ended
  Recent pendingEntry_;
  bool quit_ = false;

  player::HotkeyMap hotkeys_;
  std::optional<MenuState> shownMenus_;  // the state the menu bar was last drawn from
  std::uint64_t menusAt_ = 0;            // when the menus were last brought up to date

  // The Settings window, while it is open.
  SDL_Window* settingsWindow_ = nullptr;
  SDL_Renderer* settingsRenderer_ = nullptr;
  std::unique_ptr<player::PanelHost> settingsHost_;
  SettingsEdits settingsEdits_;
  std::uint64_t settingsDrawnAt_ = 0;
};

}  // namespace snaggletooth::snaggles
