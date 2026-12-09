// Windows's menu bar: a Win32 menu built from the menu model and set on the
// window, its commands caught by subclassing the window.

#include "snaggles/menu_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>

#include <string>
#include <vector>

#include "SDL3/SDL_properties.h"
#include "SDL3/SDL_video.h"
#include "snaggles/dialogs.h"

namespace snaggles = snaggletooth::snaggles;

namespace {

// Every item that is chosen rather than opened, its command identifier its place
// here plus one.
std::vector<snaggles::MenuItem> modelItems;
HWND attached = nullptr;
HMENU current = nullptr;
bool hidden = false;  // the menu is off the window, which is in full screen
constexpr UINT_PTR kSubclass = 1;

std::wstring wide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int count = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring text(static_cast<std::size_t>(count), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), count);
  return text;
}

void append(HMENU into, const snaggles::MenuItem& item) {
  if (item.separator) {
    AppendMenuW(into, MF_SEPARATOR, 0, nullptr);
    return;
  }
  // The chord after a tab, which Windows draws at the menu's right edge.
  const std::wstring text = wide(item.chord.empty() ? item.title : item.title + "\t" + item.chord);
  UINT flags = MF_STRING | (item.enabled ? MF_ENABLED : MF_GRAYED) | (item.checked ? MF_CHECKED : MF_UNCHECKED);
  if (!item.submenu.empty()) {
    const HMENU submenu = CreatePopupMenu();
    for (const snaggles::MenuItem& sub : item.submenu) append(submenu, sub);
    AppendMenuW(into, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(submenu), text.c_str());
    return;
  }
  modelItems.push_back(item);
  AppendMenuW(into, flags, static_cast<UINT_PTR>(modelItems.size()), text.c_str());
}

HMENU build(const std::vector<snaggles::Menu>& bar) {
  modelItems.clear();
  const HMENU menu = CreateMenu();
  for (const snaggles::Menu& top : bar) {
    const HMENU popup = CreatePopupMenu();
    for (const snaggles::MenuItem& item : top.items) append(popup, item);
    AppendMenuW(menu, MF_STRING | MF_POPUP, reinterpret_cast<UINT_PTR>(popup), wide(top.title).c_str());
  }
  return menu;
}

// A menu's command is sent to the window procedure rather than posted, so it is
// caught here, before SDL's procedure, and pushed as Snaggles's event.
LRESULT CALLBACK commands(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
  if (message == WM_COMMAND && HIWORD(wParam) == 0u) {
    const std::size_t id = LOWORD(wParam);
    if (id >= 1u && id <= modelItems.size()) {
      snaggles::pushCommand(modelItems[id - 1u].command, modelItems[id - 1u].value);
      return 0;
    }
  }
  return DefSubclassProc(window, message, wParam, lParam);
}

}  // namespace

namespace snaggletooth::snaggles {

void installMenuBar() {}

void attachMenuBar(SDL_Window* window) {
  const auto hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (hwnd == nullptr) return;
  attached = hwnd;
  hidden = false;
  SetWindowSubclass(hwnd, commands, kSubclass, 0);
  if (current != nullptr) {
    SetMenu(hwnd, current);
    DrawMenuBar(hwnd);
  }
}

void showMenuBar(SDL_Window* window, bool shown) {
  const auto hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (hwnd == nullptr || hwnd != attached || hidden == !shown) return;
  hidden = !shown;
  SetMenu(hwnd, shown ? current : nullptr);
  DrawMenuBar(hwnd);
}

bool applicationActive() {
  const HWND foreground = GetForegroundWindow();
  if (foreground == nullptr) return false;
  DWORD process = 0;
  GetWindowThreadProcessId(foreground, &process);
  return process == GetCurrentProcessId();
}

void updateMenuBar(const std::vector<Menu>& bar) {
  const HMENU made = build(bar);
  if (attached != nullptr && !hidden) {
    SetMenu(attached, made);
    DrawMenuBar(attached);
  }
  if (current != nullptr) DestroyMenu(current);
  current = made;
}

}  // namespace snaggletooth::snaggles
