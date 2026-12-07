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

// A menu's command, as the platform's menu bar pushes it.
struct MenuCommand {
  Command command = Command::None;
  int value = 0;
};

// Registers Snaggles's three events with SDL. Called once, after `SDL_Init`.
void registerEvents();

// The system's chooser for one file, or for one folder, as a sheet over
// `parent` where it is not null.
void askForFile(Ask ask, SDL_Window* parent);
void askForFolder(Ask ask, SDL_Window* parent);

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
// null; it waits for the person.
void alert(const std::string& title, const std::string& text, SDL_Window* parent);

}  // namespace snaggletooth::snaggles
