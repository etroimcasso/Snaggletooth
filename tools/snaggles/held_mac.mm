// The Mac's tick inside the system's loops: an NSTimer in the run loop's
// event-tracking and modal-panel modes, and the keyboard reset as a menu begins
// tracking.

#include "snaggles/held.h"

#import <AppKit/AppKit.h>

#include <utility>

#include "SDL3/SDL_keyboard.h"

namespace {

std::function<void()> held;
NSTimer* timer = nil;
id menuObserver = nil;

}  // namespace

namespace snaggletooth::snaggles {

void installHeldTicks(std::function<void()> tick) {
  held = std::move(tick);
  if (timer != nil) return;
  // A menu held open and a window's live resize run the loop in the tracking
  // mode, an alert in the modal-panel mode. The timer is in those two and not in
  // the default mode, where the application's own loop is running.
  timer = [NSTimer timerWithTimeInterval:1.0 / 60.0
                                 repeats:YES
                                   block:^(NSTimer* fired) {
                                     (void)fired;
                                     if (held) held();
                                   }];
  [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSEventTrackingRunLoopMode];
  [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSModalPanelRunLoopMode];
  // The menu has the keys from here until it closes, and no release reaches SDL.
  menuObserver = [[NSNotificationCenter defaultCenter] addObserverForName:NSMenuDidBeginTrackingNotification
                                                                   object:nil
                                                                    queue:nil
                                                               usingBlock:^(NSNotification* note) {
                                                                 (void)note;
                                                                 SDL_ResetKeyboard();
                                                               }];
}

void heldTick() {
  if (held) held();
}

HeldAlert::HeldAlert() = default;

HeldAlert::~HeldAlert() = default;

}  // namespace snaggletooth::snaggles
