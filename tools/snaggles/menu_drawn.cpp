#include "snaggles/menu_drawn.h"

#include <algorithm>

#include "imgui.h"

namespace snaggletooth::snaggles {
namespace {

void record(ViewLayout* layout, const std::string& key) {
  if (layout == nullptr) return;
  const ImVec2 min = ImGui::GetItemRectMin();
  const ImVec2 max = ImGui::GetItemRectMax();
  layout->controls[key] = player::PanelRect{.left = min.x, .top = min.y, .right = max.x, .bottom = max.y};
}

void said(ViewLayout* layout, const std::string& text) {
  if (layout != nullptr) layout->said.push_back(text);
}

// The items of an open menu, a submenu opening as its item is hovered.
void items(const std::vector<MenuItem>& list, const std::string& path, std::optional<MenuCommand>& chosen,
           ViewLayout* layout) {
  for (const MenuItem& item : list) {
    if (item.separator) {
      ImGui::Separator();
      continue;
    }
    const std::string key = path + "/" + item.title;
    if (!item.submenu.empty()) {
      const bool open = ImGui::BeginMenu(item.title.c_str(), item.enabled);
      record(layout, key);
      said(layout, item.title);
      if (open) {
        items(item.submenu, key, chosen, layout);
        ImGui::EndMenu();
      }
      continue;
    }
    const bool clicked = ImGui::MenuItem(item.title.c_str(), item.chord.empty() ? nullptr : item.chord.c_str(),
                                         item.checked, item.enabled);
    record(layout, key);
    said(layout, item.title);
    if (clicked && item.enabled) chosen = MenuCommand{.command = item.command, .value = item.value};
  }
}

}  // namespace

DrawnBar drawMenuBar(const std::vector<Menu>& bar, ViewLayout* layout) {
  DrawnBar drawn;
  if (!ImGui::BeginMainMenuBar()) return drawn;
  drawn.height = ImGui::GetWindowSize().y;
  for (const Menu& menu : bar) {
    const bool open = ImGui::BeginMenu(menu.title.c_str());
    record(layout, menu.title);
    said(layout, menu.title);
    if (open) {
      items(menu.items, menu.title, drawn.chosen, layout);
      ImGui::EndMenu();
    }
  }
  ImGui::EndMainMenuBar();
  return drawn;
}

std::optional<MenuCommand> drawEmptyState(const std::vector<std::string>& recent, float top, ViewLayout* layout) {
  std::optional<MenuCommand> chosen;
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x, viewport->Pos.y + top));
  ImGui::SetNextWindowSize(ImVec2(viewport->Size.x, std::max(viewport->Size.y - top, 0.0f)));
  ImGui::Begin("##empty", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
  const ImGuiStyle& style = ImGui::GetStyle();
  const std::size_t listed = std::min(recent.size(), kEmptyStateRecent);
  const char* const kLine = "Open a game to start playing.";
  const char* const kOpen = "Open Game\xE2\x80\xA6";
  // The whole column's height, so it sits in the middle of the window.
  const float line = ImGui::GetTextLineHeightWithSpacing();
  const float button = ImGui::GetFrameHeightWithSpacing();
  float height = line + button;
  if (listed != 0u) height += style.ItemSpacing.y * 2.0f + line + button * static_cast<float>(listed);
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const float left = ImGui::GetCursorPosX();
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max((room.y - height) / 2.0f, 0.0f));
  const auto centered = [&](float width) { ImGui::SetCursorPosX(left + std::max((room.x - width) / 2.0f, 0.0f)); };
  const auto buttonWidth = [&](const std::string& text) {
    return ImGui::CalcTextSize(text.c_str()).x + 2.0f * style.FramePadding.x;
  };

  centered(ImGui::CalcTextSize(kLine).x);
  ImGui::TextUnformatted(kLine);
  said(layout, kLine);
  centered(buttonWidth(kOpen));
  if (ImGui::Button(kOpen)) chosen = MenuCommand{.command = Command::OpenGame, .value = 0};
  record(layout, kOpen);
  said(layout, kOpen);
  if (listed != 0u) {
    ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y));
    centered(ImGui::CalcTextSize("Recent").x);
    ImGui::TextDisabled("Recent");
    said(layout, "Recent");
    for (std::size_t i = 0; i < listed; ++i) {
      const std::string label = recent[i] + "##recent" + std::to_string(i);
      centered(buttonWidth(recent[i]));
      if (ImGui::Button(label.c_str())) {
        chosen = MenuCommand{.command = Command::OpenRecent, .value = static_cast<int>(i)};
      }
      record(layout, recent[i]);
      said(layout, recent[i]);
    }
  }
  ImGui::End();
  return chosen;
}

}  // namespace snaggletooth::snaggles
