// Linux's menu bar is drawn by the application over its window (`menu_drawn.h`),
// so the platform's menu calls have nothing to do.

#include "snaggles/menu_platform.h"

#include "SDL3/SDL_keyboard.h"

namespace snaggletooth::snaggles {

void installMenuBar() {}

void attachMenuBar(SDL_Window* window) { static_cast<void>(window); }

void updateMenuBar(const std::vector<Menu>& bar) { static_cast<void>(bar); }

void showMenuBar(SDL_Window* window, bool shown) {
  static_cast<void>(window);
  static_cast<void>(shown);
}

bool applicationActive() { return SDL_GetKeyboardFocus() != nullptr; }

}  // namespace snaggletooth::snaggles
