#include "snaggles/dialogs.h"

#include <cstdint>
#include <memory>

#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_messagebox.h"
#include "snaggles/alert_drawn.h"
#include "snaggles/held.h"

namespace snaggletooth::snaggles {
namespace {

// The three event types, registered once: a chooser's answer, a menu's command,
// and the request to show a window.
Uint32 answerEvent = 0;
Uint32 commandEvent = 0;
Uint32 reopenEvent = 0;

void SDLCALL answered(void* userdata, const char* const* files, int /*filter*/) {
  auto answer = std::make_unique<Answer>();
  answer->ask = static_cast<Ask>(reinterpret_cast<std::uintptr_t>(userdata));
  if (files == nullptr) {
    answer->error = SDL_GetError();
  } else if (files[0] != nullptr) {
    answer->path = std::filesystem::path(files[0]);
  }
  SDL_Event event{};
  event.type = answerEvent;
  event.user.data1 = answer.get();
  if (SDL_PushEvent(&event)) static_cast<void>(answer.release());
}

void* userdataOf(Ask ask) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(ask)); }

}  // namespace

void registerEvents() {
  if (answerEvent != 0u) return;
  const Uint32 first = SDL_RegisterEvents(3);
  answerEvent = first;
  commandEvent = first + 1u;
  reopenEvent = first + 2u;
}

void askForFile(Ask ask, SDL_Window* parent) {
#if defined(__APPLE__)
  // SDL's Mac chooser with no window under it is modal, which holds the menu bar.
  if (ask == Ask::OpenGame || ask == Ask::DisassemblyGame || ask == Ask::FirstGame) {
    askForGame(ask, parent);
    return;
  }
#endif
  static constexpr SDL_DialogFileFilter kGames[] = {{"SNES Games", "sfc;smc;swc;fig"}, {"All Files", "*"}};
  static constexpr SDL_DialogFileFilter kMappings[] = {{"Controller Mappings", "snagpad"}, {"All Files", "*"}};
  static constexpr SDL_DialogFileFilter kRuns[] = {{"Recorded Runs", "snaginput"}, {"All Files", "*"}};
  const SDL_DialogFileFilter* filters = ask == Ask::Mapping        ? kMappings
                                        : ask == Ask::ReplayScript ? kRuns
                                                                   : kGames;
  SDL_ShowOpenFileDialog(answered, userdataOf(ask), parent, filters, 2, nullptr, false);
}

void askForFolder(Ask ask, SDL_Window* parent) {
#if defined(__APPLE__)
  // SDL's Mac folder chooser has no New Folder button.
  if (ask == Ask::DisassemblyFolder || ask == Ask::RecordFolder || ask == Ask::BufferFolder) {
    askForNewFolder(ask, parent);
    return;
  }
#endif
  SDL_ShowOpenFolderDialog(answered, userdataOf(ask), parent, nullptr, false);
}

void pushAnswer(Ask ask, const std::optional<std::filesystem::path>& path) {
  auto answer = std::make_unique<Answer>();
  answer->ask = ask;
  answer->path = path;
  SDL_Event event{};
  event.type = answerEvent;
  event.user.data1 = answer.get();
  if (SDL_PushEvent(&event)) static_cast<void>(answer.release());
}

std::optional<Answer> answerOf(const SDL_Event& event) {
  if (answerEvent == 0u || event.type != answerEvent) return std::nullopt;
  const std::unique_ptr<Answer> answer(static_cast<Answer*>(event.user.data1));
  return *answer;
}

void pushCommand(Command command, int value) {
  SDL_Event event{};
  event.type = commandEvent;
  event.user.code = static_cast<Sint32>(command);
  event.user.data1 = reinterpret_cast<void*>(static_cast<std::intptr_t>(value));
  SDL_PushEvent(&event);
}

std::optional<MenuCommand> commandOf(const SDL_Event& event) {
  if (commandEvent == 0u || event.type != commandEvent) return std::nullopt;
  return MenuCommand{.command = static_cast<Command>(event.user.code),
                     .value = static_cast<int>(reinterpret_cast<std::intptr_t>(event.user.data1))};
}

void pushReopen() {
  SDL_Event event{};
  event.type = reopenEvent;
  SDL_PushEvent(&event);
}

bool isReopen(const SDL_Event& event) { return reopenEvent != 0u && event.type == reopenEvent; }

void alert(const std::string& title, const std::string& text, SDL_Window* parent) {
  // Linux's alerts are Snaggles's own windows, which hold nothing; the system's is
  // shown where that window cannot be made.
  if (thisPlatform() == Platform::Linux &&
      showDrawnAlert(AlertModel{.title = title, .text = text, .accept = "OK", .cancellable = false}, parent) !=
          DrawnAlert::NotShown) {
    return;
  }
  const HeldAlert held;
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), text.c_str(), parent);
}

bool confirm(const std::string& title, const std::string& text, const std::string& accept, SDL_Window* parent) {
  if (thisPlatform() == Platform::Linux) {
    const DrawnAlert drawn =
        showDrawnAlert(AlertModel{.title = title, .text = text, .accept = accept, .cancellable = true}, parent);
    if (drawn != DrawnAlert::NotShown) return drawn == DrawnAlert::Accepted;
  }
  constexpr int kCancel = 0;
  constexpr int kAccept = 1;
  const SDL_MessageBoxButtonData buttons[] = {
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCancel, "Cancel"},
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, kAccept, accept.c_str()},
  };
  const SDL_MessageBoxData box{.flags = SDL_MESSAGEBOX_WARNING | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT,
                               .window = parent,
                               .title = title.c_str(),
                               .message = text.c_str(),
                               .numbuttons = 2,
                               .buttons = buttons,
                               .colorScheme = nullptr};
  int chosen = kCancel;
  const HeldAlert held;
  if (!SDL_ShowMessageBox(&box, &chosen)) return false;
  return chosen == kAccept;
}

}  // namespace snaggletooth::snaggles
