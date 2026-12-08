// On Linux the menu bar is drawn by the application and a move or a resize is an
// event, so no timer is installed and `HeldAlert` has nothing to run. The tick
// is kept for the loops of Snaggles's own that hold the main thread: the drawn
// alert's (`alert_drawn.h`), which Linux shows in place of the system's.

#include "snaggles/held.h"

#include <utility>

namespace {

std::function<void()> held;

}  // namespace

namespace snaggletooth::snaggles {

void installHeldTicks(std::function<void()> tick) { held = std::move(tick); }

void heldTick() {
  if (held) held();
}

HeldAlert::HeldAlert() = default;

HeldAlert::~HeldAlert() = default;

}  // namespace snaggletooth::snaggles
