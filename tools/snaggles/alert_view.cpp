#include "snaggles/alert_view.h"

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

// The gap between the text and the buttons, in rows of spacing.
constexpr float kButtonGapRows = 3.0f;

}  // namespace

float alertHeight(const AlertModel& model, float width) {
  const ImGuiStyle& style = ImGui::GetStyle();
  const float wrap = width - 2.0f * style.WindowPadding.x;
  float height = 2.0f * style.WindowPadding.y;
  height += ImGui::CalcTextSize(model.title.c_str(), nullptr, false, wrap).y;
  if (!model.text.empty()) {
    height += style.ItemSpacing.y + ImGui::CalcTextSize(model.text.c_str(), nullptr, false, wrap).y;
  }
  height += kButtonGapRows * style.ItemSpacing.y + ImGui::GetFrameHeight();
  return height;
}

AlertAnswer drawAlert(const AlertModel& model, ViewLayout* layout) {
  AlertAnswer answer = AlertAnswer::None;
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::Begin("##alert", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  const ImVec2 start = ImGui::GetCursorPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const float right = start.x + room.x;
  const float bottom = start.y + room.y;

  ImGui::PushTextWrapPos(right);
  ImGui::TextUnformatted(model.title.c_str());
  record(layout, "<title>");
  said(layout, model.title);
  if (!model.text.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, kHint);
    ImGui::TextUnformatted(model.text.c_str());
    ImGui::PopStyleColor();
    record(layout, "<text>");
    said(layout, model.text);
  }
  ImGui::PopTextWrapPos();

  // The buttons at the bottom right, Cancel to the left of the one that goes on.
  const ImGuiStyle& style = ImGui::GetStyle();
  const std::string acceptId = model.accept + "##accept";
  const float accept = ImGui::CalcTextSize(model.accept.c_str()).x + 2.0f * style.FramePadding.x;
  const float cancel = model.cancellable ? ImGui::CalcTextSize("Cancel").x + 2.0f * style.FramePadding.x + style.ItemSpacing.x
                                         : 0.0f;
  ImGui::SetCursorPos(ImVec2(right - accept - cancel, bottom - ImGui::GetFrameHeight()));
  if (model.cancellable) {
    if (ImGui::Button("Cancel")) answer = AlertAnswer::Cancel;
    record(layout, "Cancel");
    said(layout, "Cancel");
    ImGui::SameLine();
  }
  if (ImGui::Button(acceptId.c_str())) answer = AlertAnswer::Accept;
  record(layout, model.accept);
  said(layout, model.accept);

  // The keys, where no button was clicked in this drawing.
  if (answer == AlertAnswer::None) {
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      answer = AlertAnswer::Accept;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      answer = model.cancellable ? AlertAnswer::Cancel : AlertAnswer::Accept;
    }
  }
  ImGui::End();
  return answer;
}

}  // namespace snaggletooth::snaggles
