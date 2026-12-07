#pragma once

// The disassembly's stats, drawn with Dear ImGui's core into the frame the caller
// began, in either of two styles: filling a window of their own (`drawStats`), or
// as a window attached to the game's, over its picture (`drawAttachedStats`).
// Either shows what the game window's title says and what the last tree holds, a
// row each.
//
//   Speed        60.1 fps
//   RAM          412 MB of 1.0 GB
//   Files        0 MB of 10.0 GB
//   Snapshots    1.2 GB of 10.0 GB
//   Last tree    12 files, 4,301 instructions, 38 entries, 2 stops, 98% of bytes placed, 0 notes
//   Status       Working…
//
//   const snaggles::StatsModel model = snaggles::statsOf(session.disassembly().value(), session.rate(),
//                                                        session.disassemblyText());
//   snaggles::drawStats(model);   // inside a frame
//
// Speed is the rate while the game runs and the disassembly's own phrase while it
// is stopped or finishing (`Paused, 412 MB of 1.0 GB`, `Finishing the
// disassembly, the last tree is being made`). Last tree reads `None yet` until a
// tree is written. Status is `Working…` while the disassembly makes a tree, runs
// a command over it, or prepares, and `Idle` while it only watches the run.
// Nothing here opens a window.

#include <string>
#include <string_view>

#include "player/live_disasm.h"
#include "snaggles/settings.h"
#include "snaggles/view_layout.h"

namespace snaggletooth::snaggles {

struct StatsModel {
  std::string speed;
  std::string ram;
  std::string files;
  std::string snapshots;
  std::string lastTree;
  std::string status;
  friend bool operator==(const StatsModel&, const StatsModel&) = default;
};

// The rows for one look at the disassembly: `rate` is the title's rate, and
// `phrase` the disassembly's status as one phrase (`LiveDisassembly::statusText`),
// empty while the game runs.
[[nodiscard]] StatsModel statsOf(const player::LiveStatus& status, std::string_view rate, std::string_view phrase);

// A count with a comma between each three digits: `4,301`.
[[nodiscard]] std::string countText(std::size_t count);

// The rows over the whole display, a long one wrapped at its edge: the stats in a
// window of their own.
void drawStats(const StatsModel& model, ViewLayout* layout = nullptr);

struct StatsActions {
  bool closed = false;  // the close button was clicked
  bool moved = false;   // `place` or `collapsed` changed: the window was moved, collapsed or expanded
};

// The stats attached to the game's window: a Dear ImGui window titled
// `Disassembly` over the game's picture, which the person moves, collapses with
// the arrow in its title bar and closes with its close button. It opens at
// `place` where that has one and at the top right of the display where it does
// not, collapsed where `collapsed` says; both take where the person leaves it.
// `moving` is kept by the caller between drawings: whether the person is
// dragging the window, whose place is taken when the drag ends.
[[nodiscard]] StatsActions drawAttachedStats(const StatsModel& model, StatsPlace& place, bool& collapsed,
                                             bool& moving, ViewLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
