#include "snaggles/alert_drawn.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "SDL3/SDL.h"
#include "snaggles/app.h"
#include "snaggles/held.h"

namespace snaggletooth::snaggles {
namespace {

// The alert's window, in points: its width, and its height until the first
// drawing has measured the text.
constexpr int kAlertWidth = 440;
constexpr int kAlertHeight = 140;
// The longest one pass waits for an event, and the least time between two
// drawings of the alert.
constexpr Sint32 kPassMillis = 10;
constexpr std::uint64_t kFrameNanos = 1'000'000'000u / 60u;

// Whether an event of another window is kept for the application's own loop.
[[nodiscard]] bool kept(const SDL_Event& event) {
  return event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
         event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED ||
         event.type >= static_cast<Uint32>(SDL_EVENT_USER);
}

}  // namespace

DrawnAlert showDrawnAlert(const AlertModel& model, SDL_Window* parent) {
  OwnWindow box;
  std::string error;
  // Hidden until it is the parent's child, so the window system places it as one.
  if (!box.open("Snaggles", kAlertWidth, kAlertHeight, SDL_WINDOW_HIDDEN | SDL_WINDOW_UTILITY, error)) {
    return DrawnAlert::NotShown;
  }
  if (parent != nullptr && SDL_SetWindowParent(box.window, parent)) SDL_SetWindowModal(box.window, true);
  SDL_ShowWindow(box.window);
  SDL_RaiseWindow(box.window);

  std::vector<SDL_Event> later;
  AlertAnswer answer = AlertAnswer::None;
  bool sized = false;
  while (answer == AlertAnswer::None) {
    static_cast<void>(SDL_WaitEventTimeout(nullptr, kPassMillis));
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (box.owns(event)) {
        if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
          answer = AlertAnswer::Cancel;
        } else {
          box.host->event(event);
        }
      } else if (kept(event)) {
        later.push_back(event);
        if (event.type == SDL_EVENT_QUIT) answer = AlertAnswer::Cancel;
      }
    }
    // A running game's picture and pads, each pass.
    heldTick();
    const std::uint64_t now = SDL_GetTicksNS();
    if (now - box.drawnAt < kFrameNanos) continue;
    box.drawnAt = now;
    box.host->begin();
    if (!sized) {
      // The window's height is the text's, known once a frame of its context has begun.
      sized = true;
      const int height = static_cast<int>(std::ceil(alertHeight(model, static_cast<float>(kAlertWidth))));
      SDL_SetWindowSize(box.window, kAlertWidth, height);
    }
    const AlertAnswer drawn = drawAlert(model);
    SDL_SetRenderDrawColor(box.renderer, 28, 28, 32, 255);
    SDL_RenderClear(box.renderer);
    box.host->end(box.renderer);
    SDL_RenderPresent(box.renderer);
    if (answer == AlertAnswer::None) answer = drawn;
  }
  box.close();
  for (SDL_Event& event : later) SDL_PushEvent(&event);
  return answer == AlertAnswer::Accept ? DrawnAlert::Accepted : DrawnAlert::Cancelled;
}

}  // namespace snaggletooth::snaggles
