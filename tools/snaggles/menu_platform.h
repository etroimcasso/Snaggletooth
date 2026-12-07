#pragma once

// The platform's own menu bar, drawn from the menu model (`menu.h`). Choosing an
// item pushes its command as an SDL event (`pushCommand`), which the main loop
// acts on.
//
//   snaggles::installMenuBar();                    // once, after SDL_Init and registerEvents
//   snaggles::updateMenuBar(snaggles::menuBar(state, snaggles::thisPlatform()));
//
// On the Mac the bar is AppKit's own and replaces the one SDL makes: the
// application menu's standard items (Services, Hide Snaggles, Hide Others, Show
// All, Quit Snaggles), Minimize, Zoom and Bring All to Front are performed by
// AppKit; Quit Snaggles is SDL's quit; About Snaggles is the system's About
// panel with Snaggletooth's version. Each item is enabled and checked as the last
// model handed to `updateMenuBar` says, and carries its chord as its key
// equivalent where `menuCarries` says the menu can. A click on Snaggles's Dock
// icon while it shows no window pushes the request to show one (`pushReopen`).
// Every call is made on the thread that called SDL_Init.

#include <vector>

#include "snaggles/menu.h"

namespace snaggletooth::snaggles {

void installMenuBar();
void updateMenuBar(const std::vector<Menu>& bar);

}  // namespace snaggletooth::snaggles
