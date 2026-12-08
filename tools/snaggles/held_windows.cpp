// Windows' tick under an alert: a thread timer, whose procedure the alert's own
// message loop calls. A menu's loop and a window's move or resize are served by
// the expose SDL sends its event watchers from inside them.

#include "snaggles/held.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <utility>

namespace {

std::function<void()> held;
UINT_PTR timer = 0;
unsigned alerts = 0;  // the alerts up, one inside another

VOID CALLBACK fire(HWND, UINT, UINT_PTR, DWORD) {
  if (held) held();
}

}  // namespace

namespace snaggletooth::snaggles {

void installHeldTicks(std::function<void()> tick) { held = std::move(tick); }

void heldTick() {
  if (held) held();
}

HeldAlert::HeldAlert() {
  if (alerts++ == 0u) timer = SetTimer(nullptr, 0, 10, fire);
}

HeldAlert::~HeldAlert() {
  if (--alerts != 0u || timer == 0) return;
  KillTimer(nullptr, timer);
  timer = 0;
}

}  // namespace snaggletooth::snaggles
