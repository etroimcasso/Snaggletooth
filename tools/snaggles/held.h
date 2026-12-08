#pragma once

// A game runs on a thread of its own (`player/run.h`), so it plays on while the
// system holds the main thread in a loop of the system's: a menu held open, a
// window's edge dragged, an alert up. The game's picture is presented and its
// pads are answered on the main thread, so something has to call into Snaggles
// from inside each of those loops. That is the tick installed here, with
// `player::GameSession::whileHeld` as what it calls:
//
//   snaggles::installMenuBar();
//   snaggles::installHeldTicks([this] {
//     if (session_) session_->whileHeld();
//   });
//   ...
//   {
//     const snaggles::HeldAlert held;       // for as long as the alert is up
//     SDL_ShowMessageBox(&box, &chosen);
//   }
//
// On the Mac the tick is an `NSTimer`, a 60th of a second apart, scheduled in the
// run loop's event-tracking and modal-panel modes and no other, so it fires
// while a menu is tracked, a window is resized or an alert is up, and at no
// other time. As a menu begins tracking the keyboard is reset
// (`SDL_ResetKeyboard`), since no key's release reaches SDL while the menu has
// the keys: a key held then lets go, and drives the game again when it is
// pressed again. `HeldAlert` does nothing there.
//
// On Windows SDL sends an expose event to its event watchers every 10 ms from
// inside a menu's loop and a window's move or resize, and resets the keyboard
// as each begins; the application calls `whileHeld` from its watcher, and
// `installHeldTicks` only keeps the tick. An alert runs a loop SDL has no timer
// in, so `HeldAlert` runs one for as long as it lives: a thread timer 10 ms
// apart whose procedure is the tick.
//
// On Linux the menu bar is drawn by Snaggles and a move or a resize is an event,
// so neither holds the main thread: `installHeldTicks` only keeps the tick and
// `HeldAlert` does nothing. The system's alert would hold it there, since SDL
// shows it from another process and waits for that process with no code of
// Snaggles's running, so on Linux Snaggles draws its alerts in a window of its
// own (`alert_drawn.h`), whose loop calls `heldTick` each pass.
//
// Every call is made on the thread that called SDL_Init, and the tick is called
// on it.

#include <functional>

namespace snaggletooth::snaggles {

// Keeps `tick` and, on the Mac, starts the timer and the keyboard's reset.
// Called once, after `installMenuBar`.
void installHeldTicks(std::function<void()> tick);

// Calls the tick `installHeldTicks` was handed, or does nothing before it: for a
// loop of Snaggles's own that holds the main thread, as the drawn alert's does.
void heldTick();

// Alive across one of the system's alerts.
class HeldAlert {
 public:
  HeldAlert();
  ~HeldAlert();
  HeldAlert(const HeldAlert&) = delete;
  HeldAlert& operator=(const HeldAlert&) = delete;
};

}  // namespace snaggletooth::snaggles
