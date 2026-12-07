#pragma once

// Snaggles's views drawn with Dear ImGui's core into the frame the caller began:
// Linux's menu bar, drawn from the menu model (`menu.h`), and the window's empty
// state on Windows and Linux while no game is open.
//
//   const snaggles::DrawnBar bar = snaggles::drawMenuBar(snaggles::menuBar(state, snaggles::Platform::Linux));
//   if (bar.chosen) act(*bar.chosen);          // the item clicked
//   pictureTop = bar.height;                   // the bar's height, which the picture is drawn under
//   if (const auto chosen = snaggles::drawEmptyState(recentTitles, pictureTop)) act(*chosen);
//
// The menu bar is Dear ImGui's main menu bar across the top of the display: each
// menu opens on a click, each item shows its chord at the right and its check,
// and an item that is not enabled is dimmed and answers nothing. The empty state
// fills the display under `top`, centered: `Open a game to start playing.`, an
// `Open Game…` button, and where there are recent games and disassemblies,
// `Recent` and a button for each of the first five, by its title. Nothing here
// opens a window or reads a key.

#include <optional>
#include <string>
#include <vector>

#include "snaggles/menu.h"
#include "snaggles/view_layout.h"

namespace snaggletooth::snaggles {

struct DrawnBar {
  std::optional<MenuCommand> chosen;  // the item clicked this drawing
  float height = 0.0f;                // the bar's height, in the display's points
};

// `layout`, where given, takes each menu's title and each item of an open menu,
// keyed `<menu>/<item>`, a submenu's items `<menu>/<submenu>/<item>`.
[[nodiscard]] DrawnBar drawMenuBar(const std::vector<Menu>& bar, ViewLayout* layout = nullptr);

// The most recent entries the empty state lists.
inline constexpr std::size_t kEmptyStateRecent = 5;

// `recent` is the recent list's titles, newest first (`recentTitles`); a button
// answers `OpenGame`, or `OpenRecent` with the entry's place in the list.
[[nodiscard]] std::optional<MenuCommand> drawEmptyState(const std::vector<std::string>& recent, float top,
                                                        ViewLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
