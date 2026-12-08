#pragma once

// An alert in a window of Snaggles's own, drawn with Dear ImGui (`alert_view.h`),
// for a platform whose system alert holds the main thread with no code of the
// application's running: Linux, where SDL shows the system's alert from another
// process and waits for it. The window is run here, on the main thread, in a
// loop that keeps serving a running game (`heldTick` in `held.h`) each pass, so
// the game plays on, picture and sound, while the alert is up.
//
//   if (snaggles::showDrawnAlert(asked, window) == snaggles::DrawnAlert::Accepted) closeAndOpen();
//
// The window is a child of `parent` and modal for it where `parent` is not
// null. While it is up the keys and the mouse are the alert's: every event of
// another window is let go, except a quit, a window's close request, a gamepad
// plugged in or pulled out, and the events Snaggles's menus and choosers push,
// which are kept and pushed again in order once the alert is answered. A quit
// answers the alert as Cancel does.
//
// Called on the thread that called SDL_Init.

#include "SDL3/SDL_video.h"
#include "snaggles/alert_view.h"

namespace snaggletooth::snaggles {

enum class DrawnAlert : std::uint8_t {
  Accepted,   // the button that goes on
  Cancelled,  // Cancel, the window's close button, or a quit
  NotShown,   // the window could not be made; nothing was shown
};

[[nodiscard]] DrawnAlert showDrawnAlert(const AlertModel& model, SDL_Window* parent);

}  // namespace snaggletooth::snaggles
