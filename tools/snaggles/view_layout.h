#pragma once

// What one drawing of a Snaggles view put where, for a caller that reads it
// back: every sentence and label it drew, in order, and each control's rectangle
// by its label, in the display's points.

#include <map>
#include <string>
#include <vector>

#include "player/panel.h"

namespace snaggletooth::snaggles {

struct ViewLayout {
  std::vector<std::string> said;
  std::map<std::string, player::PanelRect> controls;
};

}  // namespace snaggletooth::snaggles
