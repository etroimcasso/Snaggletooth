#pragma once

// The platform's own menu bar, drawn from the menu model (`menu.h`). Choosing an
// item pushes its command as an SDL event (`pushCommand`), which the main loop
// acts on.
//
//   snaggles::installMenuBar();                    // once, after SDL_Init and registerEvents
//   snaggles::attachMenuBar(window);               // each window the bar belongs to, once it is made
//   snaggles::updateMenuBar(snaggles::menuBar(state, snaggles::thisPlatform()));
//   snaggles::showMenuBar(window, false);          // before full screen is entered, on Windows
//
// On the Mac the bar is AppKit's own and replaces the one SDL makes: the
// application menu's standard items (Services, Hide Snaggles, Hide Others, Show
// All, Quit Snaggles), Minimize, Zoom and Bring All to Front are performed by
// AppKit; Quit Snaggles is SDL's quit; About Snaggles is the system's About
// panel with Snaggletooth's version. Each item is enabled and checked as the last
// model handed to `updateMenuBar` says, and carries its chord as its key
// equivalent where `menuCarries` says the menu can. A click on Snaggles's Dock
// icon while it shows no window pushes the request to show one (`pushReopen`).
// The bar is the application's, so `attachMenuBar` does nothing.
//
// On Windows the bar is a Win32 menu set on the window `attachMenuBar` names,
// each item's chord shown after its title, `&` marking the letter Alt reaches it
// by; the keys themselves stay the window's, and Snaggles takes its own chords
// from the key events. The menu is made again whenever the model changes.
// `showMenuBar` takes the menu off the window and puts it back: in full screen the
// window is the monitor's whole rectangle, the menu off it, and the menu is put
// back before full screen is left, since the window's size out of full screen is
// worked out with the menu on it. While the menu is off, a new model is kept and
// set on the window as it comes back.
//
// On Linux the bar is drawn with Dear ImGui over the window (`menu_drawn.h`), by
// the application, from the model it keeps, and not drawn in full screen; these
// calls do nothing there, and `showMenuBar` does nothing on the Mac, whose menu bar
// the system hides in full screen.
//
// Every call is made on the thread that called SDL_Init.

#include <vector>

#include "snaggles/menu.h"

struct SDL_Window;

namespace snaggletooth::snaggles {

void installMenuBar();
void attachMenuBar(SDL_Window* window);
void updateMenuBar(const std::vector<Menu>& bar);
void showMenuBar(SDL_Window* window, bool shown);

// Whether Snaggles is the application the person is using: AppKit's active
// application on the Mac, the foreground window's process on Windows, and a
// window of Snaggles's with the keyboard on Linux. A chooser or an alert of
// Snaggles's own keeps it active on the Mac and Windows.
[[nodiscard]] bool applicationActive();

}  // namespace snaggletooth::snaggles
