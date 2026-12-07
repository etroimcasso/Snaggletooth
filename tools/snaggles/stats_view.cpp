#include "snaggles/stats_view.h"

#include <cctype>

#include "imgui.h"
#include "imgui_internal.h"
#include "player/pause.h"

namespace snaggletooth::snaggles {
namespace {

constexpr ImVec4 kHint{0.62f, 0.62f, 0.66f, 1.0f};
constexpr float kMargin = 8.0f;  // from the game window's edges, where the attached window opens with no place of its own

[[nodiscard]] std::string ofCeiling(std::uint64_t used, std::uint64_t ceiling) {
  return player::sizeText(used) + " of " + player::sizeText(ceiling);
}

void row(const char* label, const std::string& value, bool wrap, ViewLayout* layout) {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::PushStyleColor(ImGuiCol_Text, kHint);
  ImGui::TextUnformatted(label);
  ImGui::PopStyleColor();
  ImGui::TableSetColumnIndex(1);
  if (wrap) {
    ImGui::TextWrapped("%s", value.c_str());
  } else {
    ImGui::TextUnformatted(value.c_str());
  }
  if (layout != nullptr) {
    layout->said.emplace_back(label);
    layout->said.push_back(value);
  }
}

// The six rows as a table: the labels in the quieter color, the values after them.
void rows(const StatsModel& model, bool wrap, ViewLayout* layout) {
  if (!ImGui::BeginTable("rows", 2, ImGuiTableFlags_SizingFixedFit)) return;
  ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed);
  ImGui::TableSetupColumn("value", wrap ? ImGuiTableColumnFlags_WidthStretch : ImGuiTableColumnFlags_WidthFixed);
  row("Speed", model.speed, wrap, layout);
  row("RAM", model.ram, wrap, layout);
  row("Files", model.files, wrap, layout);
  row("Snapshots", model.snapshots, wrap, layout);
  row("Last tree", model.lastTree, wrap, layout);
  row("Status", model.status, wrap, layout);
  ImGui::EndTable();
}

}  // namespace

std::string countText(std::size_t count) {
  std::string digits = std::to_string(count);
  for (std::size_t at = digits.size(); at > 3u; at -= 3u) digits.insert(at - 3u, ",");
  return digits;
}

StatsModel statsOf(const player::LiveStatus& status, std::string_view rate, std::string_view phrase) {
  StatsModel model;
  if (!phrase.empty()) {
    model.speed = std::string(phrase);
    model.speed[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(model.speed[0])));
  } else {
    model.speed = rate.empty() ? std::string("Measuring\xE2\x80\xA6") : std::string(rate);
  }
  const disasm::BufferedRun::Progress& buffer = status.buffer;
  model.ram = ofCeiling(buffer.memoryUsed, buffer.memoryBytes);
  model.files = ofCeiling(buffer.diskUsed, buffer.diskBytes);
  model.snapshots = ofCeiling(buffer.snapshotFileBytes, buffer.snapshotBytes);
  if (const std::optional<player::TreeSummary>& tree = status.lastTree) {
    const std::size_t percent = tree->imageBytes == 0u ? 0u : tree->placed * 100u / tree->imageBytes;
    model.lastTree = countText(tree->files) + " files, " + countText(tree->instructions) + " instructions, " +
                     countText(tree->entries) + " entries, " + countText(tree->stops) + " stops, " +
                     std::to_string(percent) + "% of bytes placed, " + countText(tree->notes) + " notes";
  } else {
    model.lastTree = "None yet";
  }
  const bool working = status.closing || (status.work != player::Work::Watching && status.work != player::Work::Done);
  model.status = working ? std::string("Working\xE2\x80\xA6") : std::string("Idle");
  return model;
}

void drawStats(const StatsModel& model, ViewLayout* layout) {
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::Begin("##stats", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  rows(model, true, layout);
  ImGui::End();
}

StatsActions drawAttachedStats(const StatsModel& model, StatsPlace& place, bool& collapsed, bool& moving,
                               ViewLayout* layout) {
  StatsActions did;
  if (place.x && place.y) {
    ImGui::SetNextWindowPos(ImVec2(*place.x, *place.y), ImGuiCond_Appearing);
  } else {
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - kMargin, kMargin), ImGuiCond_Appearing,
                            ImVec2(1.0f, 0.0f));
  }
  ImGui::SetNextWindowCollapsed(collapsed, ImGuiCond_Appearing);
  bool open = true;
  const bool shown = ImGui::Begin("Disassembly", &open,
                                  ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoFocusOnAppearing);
  ImGuiWindow* window = ImGui::GetCurrentWindow();
  if (layout != nullptr) {
    layout->said.emplace_back("Disassembly");
    const ImRect title = window->TitleBarRect();
    const float button = ImGui::GetFrameHeight();
    layout->controls["title"] = player::PanelRect{.left = title.Min.x, .top = title.Min.y, .right = title.Max.x,
                                                  .bottom = title.Max.y};
    // The close button at the title bar's right end, the collapse arrow at its left.
    layout->controls["close"] = player::PanelRect{.left = title.Max.x - button, .top = title.Min.y,
                                                  .right = title.Max.x, .bottom = title.Max.y};
    layout->controls["collapse"] = player::PanelRect{.left = title.Min.x, .top = title.Min.y,
                                                     .right = title.Min.x + button, .bottom = title.Max.y};
  }
  if (shown) rows(model, false, layout);
  // Where the person leaves the window: taken once a drag of it ends, and at once
  // for a collapse or an expand.
  const bool dragged = GImGui->MovingWindow == window;
  if (moving && !dragged) {
    place.x = window->Pos.x;
    place.y = window->Pos.y;
    did.moved = true;
  }
  moving = dragged;
  if (window->Collapsed != collapsed) {
    collapsed = window->Collapsed;
    did.moved = true;
  }
  ImGui::End();
  did.closed = !open;
  return did;
}

}  // namespace snaggletooth::snaggles
