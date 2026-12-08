#pragma once

// An alert's contents, drawn with Dear ImGui's core into the frame the caller
// began: the title, the text under it, wrapped, and its buttons at the bottom
// right — the one that goes on, and Cancel to its left where the alert asks.
//
//   Close “Some Game.sfc”?
//   “Other Game.sfc” opens once it closes.
//                                    Cancel   Close and Open
//
//   const snaggles::AlertModel asked{.title = "Close “Some Game.sfc”?",
//                                    .text = "“Other Game.sfc” opens once it closes.",
//                                    .accept = "Close and Open",
//                                    .cancellable = true};
//   const float height = snaggles::alertHeight(asked, width);   // the window sized to fit
//   if (snaggles::drawAlert(asked) == snaggles::AlertAnswer::Accept) closeAndOpen();
//
// Return answers the button that goes on. Escape answers Cancel where there is
// one, and the one button where there is not. Nothing here opens a window;
// `alert_drawn.h` is the window these are drawn in.

#include <cstdint>
#include <string>

#include "snaggles/view_layout.h"

namespace snaggletooth::snaggles {

struct AlertModel {
  std::string title;
  std::string text;
  std::string accept = "OK";  // the button that goes on, which Return answers
  bool cancellable = false;   // a Cancel button to its left, which Escape answers
};

enum class AlertAnswer : std::uint8_t {
  None,    // the person has not answered
  Cancel,  // Cancel, or Escape where there is a Cancel
  Accept,  // the button that goes on, Return, or Escape where it is the one button
};

// The height, in the display's points, a display `width` points wide needs to
// hold `model` whole. Called with a Dear ImGui context current.
[[nodiscard]] float alertHeight(const AlertModel& model, float width);

// `layout`, where given, takes the title, the text and each button's label as
// said, each button's rectangle by its label, and the title's and the text's
// rectangles as `<title>` and `<text>`.
[[nodiscard]] AlertAnswer drawAlert(const AlertModel& model, ViewLayout* layout = nullptr);

}  // namespace snaggletooth::snaggles
