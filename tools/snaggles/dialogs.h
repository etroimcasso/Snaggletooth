#pragma once

// The system's own file and folder choosers and alerts, through SDL's dialog and
// message box calls, and the SDL events that carry what the menus and the
// choosers answer to Snaggles's main loop.
//
// A chooser answers on whatever thread the system calls back on, so its answer
// is pushed as an event and acted on where the loop polls it:
//
//   snaggles::registerEvents();                        // once, after SDL_Init
//   snaggles::askForFile(snaggles::Ask::OpenGame, window);
//   ...
//   if (const std::optional<snaggles::Answer> answer = snaggles::answerOf(event)) {
//     if (answer->path) open(*answer->path);           // nothing: the person cancelled
//   }
//
// The menus push their commands the same way (`pushCommand`, `commandOf`). Every
// other call is made on the thread that called `SDL_Init`.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "SDL3/SDL_events.h"
#include "SDL3/SDL_video.h"
#include "snaggles/menu.h"

namespace snaggletooth::snaggles {

// What a chooser answered: the path chosen, or nothing where the person cancelled
// or the chooser failed, with `error` the system's reason for a failure.
struct Answer {
  Ask ask = Ask::OpenGame;
  std::optional<std::filesystem::path> path;
  std::string error;
};

// Registers Snaggles's three events with SDL. Called once, after `SDL_Init`.
void registerEvents();

// The system's chooser for one file, or for one folder, as a sheet over
// `parent` where it is not null. A folder chosen as a place to put something —
// New Disassembly's folder, the recording folder, the buffer folder — can be made
// in the chooser: on the Mac that chooser is AppKit's own with its New Folder
// button (`askForNewFolder`); the choosers of Windows and Linux carry one already.
//
// On the Mac a game chosen with no window under the chooser — at launch, after a
// click on the Dock icon — is chosen in a panel of its own (`askForGame`), which
// leaves the menu bar working beside it; Open Game… brings it forward, and
// `dismissFreeChooser` closes it, answered as a cancel, when the person goes
// another way from the menus.
void askForFile(Ask ask, SDL_Window* parent);
void askForFolder(Ask ask, SDL_Window* parent);
#if defined(__APPLE__)
void askForNewFolder(Ask ask, SDL_Window* parent);
void askForGame(Ask ask, SDL_Window* parent);
void dismissFreeChooser();
// `window` floats over Snaggles's other windows while Snaggles is the active
// application and hides while it is not, as the Mac's inspector windows do, and
// shows over a game's window in full screen.
void floatOverSnaggles(SDL_Window* window);
#endif

// Pushes a chooser's answer, from any thread: the path chosen, or nothing for a
// chooser cancelled.
void pushAnswer(Ask ask, const std::optional<std::filesystem::path>& path);

// The chooser's answer `event` carries, which this takes; nothing for any other
// event.
[[nodiscard]] std::optional<Answer> answerOf(const SDL_Event& event);

// Pushes a menu's command, from any thread; and the command `event` carries.
void pushCommand(Command command, int value);
[[nodiscard]] std::optional<MenuCommand> commandOf(const SDL_Event& event);

// Pushes the request to show a window, which the Mac makes when its Dock icon is
// clicked; and whether `event` is that request.
void pushReopen();
[[nodiscard]] bool isReopen(const SDL_Event& event);

// The system's alert, an error with an OK button, over `parent` where it is not
// null; it waits for the person. A running game plays on under it and under
// `confirm`'s (`held.h`). On Linux both are windows of Snaggles's own, drawn
// with Dear ImGui (`alert_drawn.h`), and the system's alert is shown only where
// that window cannot be made; under the system's one there the game runs and
// its picture stands still.
void alert(const std::string& title, const std::string& text, SDL_Window* parent);

// The system's alert asking the person to go on, with Cancel, which Escape
// answers, and `accept`, which Return answers; it waits for the person and
// answers whether they chose `accept`.
[[nodiscard]] bool confirm(const std::string& title, const std::string& text, const std::string& accept,
                           SDL_Window* parent);

}  // namespace snaggletooth::snaggles
