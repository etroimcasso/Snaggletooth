#include "snaggles/new_disassembly_view.h"

#include <string>

#include "imgui.h"

namespace snaggletooth::snaggles {
namespace {

constexpr ImVec4 kHint{0.62f, 0.62f, 0.66f, 1.0f};

void record(ViewLayout* layout, const std::string& key) {
  if (layout == nullptr) return;
  const ImVec2 min = ImGui::GetItemRectMin();
  const ImVec2 max = ImGui::GetItemRectMax();
  layout->controls[key] = player::PanelRect{.left = min.x, .top = min.y, .right = max.x, .bottom = max.y};
}

void said(ViewLayout* layout, const std::string& text) {
  if (layout != nullptr) layout->said.push_back(text);
}

// One chosen path's row: its label, what is chosen or `None chosen`, and Choose…
// at the right; answers whether Choose… was clicked.
bool chosenRow(const char* label, const char* id, const std::string& shown, float column, float right,
               ViewLayout* layout) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  said(layout, label);
  ImGui::SameLine(column);
  const float button = ImGui::CalcTextSize("Choose\xE2\x80\xA6").x + 2.0f * ImGui::GetStyle().FramePadding.x;
  const float room = ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x;
  if (shown.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    ImGui::TextUnformatted("None chosen");
    ImGui::PopStyleColor();
    said(layout, "None chosen");
  } else {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + room);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopTextWrapPos();
    said(layout, shown);
  }
  ImGui::SameLine(right - button);
  const bool clicked = ImGui::Button(id);
  record(layout, std::string(label) + " Choose");
  return clicked;
}

}  // namespace

NewDisassemblyActions drawNewDisassembly(const NewDisassemblyChoice& chosen, ViewLayout* layout) {
  NewDisassemblyActions did;
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::Begin("##new disassembly", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  // The content's right and bottom edges, in the window's own coordinates.
  const ImVec2 start = ImGui::GetCursorPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const float right = start.x + room.x;
  const float bottom = start.y + room.y;
  const float column = ImGui::CalcTextSize("Folder:").x + 2.0f * ImGui::GetStyle().ItemSpacing.x;
  did.chooseGame =
      chosenRow("Game:", "Choose\xE2\x80\xA6##game", chosen.game ? chosen.game->filename().string() : std::string(),
                column, right, layout);
  did.chooseFolder = chosenRow("Folder:", "Choose\xE2\x80\xA6##folder",
                               chosen.folder ? chosen.folder->string() : std::string(), column, right, layout);
  ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
  const char* const kCopied =
      "Snaggles copies the game into the folder, so the disassembly has everything it needs in one place.";
  ImGui::PushStyleColor(ImGuiCol_Text, kHint);
  ImGui::TextWrapped("%s", kCopied);
  ImGui::PopStyleColor();
  said(layout, kCopied);

  // Cancel and Create at the bottom right.
  const ImGuiStyle& style = ImGui::GetStyle();
  const float cancel = ImGui::CalcTextSize("Cancel").x + 2.0f * style.FramePadding.x;
  const float create = ImGui::CalcTextSize("Create").x + 2.0f * style.FramePadding.x;
  ImGui::SetCursorPos(ImVec2(right - cancel - create - style.ItemSpacing.x, bottom - ImGui::GetFrameHeight()));
  if (ImGui::Button("Cancel")) did.cancel = true;
  record(layout, "Cancel");
  said(layout, "Cancel");
  ImGui::SameLine();
  const bool ready = chosen.game.has_value() && chosen.folder.has_value();
  ImGui::BeginDisabled(!ready);
  if (ImGui::Button("Create") && ready) did.create = true;
  ImGui::EndDisabled();
  record(layout, "Create");
  said(layout, "Create");
  ImGui::End();
  return did;
}

}  // namespace snaggletooth::snaggles
