#include "snaggles/settings_view.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "player/pause.h"
#include "snaggles/menu.h"

namespace snaggletooth::snaggles {
namespace {

// What one drawing collects: the settings as the person leaves them, what they
// asked for, and where everything went.
struct Drawing {
  Settings after;
  bool changed = false;
  std::optional<Ask> choose;
  std::optional<unsigned> preset;
  SettingsLayout* layout = nullptr;
  float labels = 0.0f;  // where a labelled control begins, past its label
  MappingActions mapping;
};

constexpr ImVec4 kHint{0.62f, 0.62f, 0.66f, 1.0f};
constexpr ImVec4 kRed{0.94f, 0.36f, 0.36f, 1.0f};
constexpr const char* kNextGame = "Changes take effect the next time you open a game.";

void record(Drawing& d, const std::string& key) {
  if (d.layout == nullptr) return;
  const ImVec2 min = ImGui::GetItemRectMin();
  const ImVec2 max = ImGui::GetItemRectMax();
  d.layout->controls[key] = player::PanelRect{.left = min.x, .top = min.y, .right = max.x, .bottom = max.y};
}

void said(Drawing& d, const char* text) {
  if (d.layout != nullptr) d.layout->said.emplace_back(text);
}

// A sentence in the window's own color, wrapped at the window's edge.
void sentence(Drawing& d, const char* text) {
  ImGui::TextWrapped("%s", text);
  said(d, text);
}

// What a setting does, in the quieter color under it.
void hint(Drawing& d, const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text, kHint);
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
  said(d, text);
}

void problem(Drawing& d, const char* text) {
  ImGui::PushStyleColor(ImGuiCol_Text, kRed);
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
  said(d, text);
}

// A control's label at the left, the control after it at the column.
void label(Drawing& d, const char* text) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(text);
  said(d, text);
  ImGui::SameLine(d.labels);
  ImGui::SetNextItemWidth(-1.0f);
}

void gap() { ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y)); }

// A pop-up menu of `choices`, showing `shown`; answers the index chosen. While it
// is open each choice is recorded as its label, a space and the choice.
std::optional<int> choice(Drawing& d, const char* text, const char* id, const std::string& shown,
                          const std::vector<std::string>& choices) {
  label(d, text);
  std::optional<int> picked;
  const bool open = ImGui::BeginCombo(id, shown.c_str());
  record(d, text);
  said(d, shown.c_str());
  if (open) {
    for (std::size_t i = 0; i < choices.size(); ++i) {
      if (ImGui::Selectable(choices[i].c_str(), choices[i] == shown)) picked = static_cast<int>(i);
      record(d, std::string(text) + " " + choices[i]);
    }
    ImGui::EndCombo();
  }
  return picked;
}

bool checkbox(Drawing& d, const char* text, bool value, bool& out) {
  bool shown = value;
  const bool clicked = ImGui::Checkbox(text, &shown);
  said(d, text);
  record(d, text);
  if (clicked) {
    out = shown;
    d.changed = true;
  }
  return clicked;
}

// A typed field: the text kept in `kept` between drawings, answered as `read`
// reads it, or underlined with `wrong` while it does not read.
template <typename Read>
void typed(Drawing& d, const char* text, const char* id, std::string& kept, const char* suffix, const char* wrong,
           Read&& read) {
  label(d, text);
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%s", kept.c_str());
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
  if (ImGui::InputText(id, buffer, sizeof(buffer))) kept = buffer;
  record(d, text);
  if (suffix != nullptr) {
    ImGui::SameLine();
    ImGui::TextUnformatted(suffix);
  }
  if (!read(kept)) problem(d, wrong);
}

std::string fileName(const std::string& path) {
  const std::filesystem::path p(path);
  const std::string name = p.filename().string();
  return name.empty() ? path : name;
}

std::optional<std::uint64_t> wholeSeconds(const std::string& text) {
  std::uint64_t seconds = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seconds);
  if (error != std::errc{} || end != text.data() + text.size() || text.empty()) return std::nullopt;
  return seconds;
}

void general(Drawing& d, const Settings& s, const SettingsView& view) {
  Settings& a = d.after;
  const std::vector<std::string> regions{"Automatic", "NTSC (60 Hz)", "PAL (50 Hz)"};
  const int region = s.region == "ntsc" ? 1 : s.region == "pal" ? 2 : 0;
  if (const auto picked = choice(d, "Region:", "##region", regions[static_cast<std::size_t>(region)], regions)) {
    a.region = *picked == 1 ? "ntsc" : *picked == 2 ? "pal" : "";
    d.changed = true;
  }
  hint(d, "Automatic uses the region the game declares.");
  gap();
  const std::vector<std::string> syncs{"Automatic", "On", "Off"};
  if (const auto picked =
          choice(d, "Sync to Display:", "##sync", syncs[static_cast<std::size_t>(s.vsync)], syncs)) {
    a.vsync = static_cast<player::Vsync>(*picked);
    d.changed = true;
  }
  hint(d, "Automatic syncs when your display's refresh rate is within 1% of the console's.");
  gap();
  const std::vector<std::string> interlaces{"Weave", "Bob", "Off"};
  if (const auto picked = choice(d, "Interlaced Games:", "##interlace",
                                 interlaces[static_cast<std::size_t>(s.interlace)], interlaces)) {
    a.interlace = static_cast<player::Interlace>(*picked);
    d.changed = true;
  }
  hint(d, "Weave shows the full picture. Bob avoids combing in motion. Off shows each field at half height.");
  if (view.gameOpen) {
    gap();
    sentence(d, kNextGame);
  }
  ImGui::Separator();
  checkbox(d, "Play Sound", s.sound, a.sound);
  gap();
  std::vector<std::string> sizes;
  for (unsigned scale = 1u; scale <= 6u; ++scale) sizes.push_back(std::to_string(scale) + "×");
  const std::string size = view.customSize ? std::string("Custom") : std::to_string(s.windowSize) + "×";
  if (const auto picked = choice(d, "Window Size:", "##size", size, sizes)) {
    a.windowSize = static_cast<unsigned>(*picked) + 1u;
    a.windowWidth.reset();
    a.windowHeight.reset();
    d.preset = a.windowSize;
    d.changed = true;
  }
  gap();
  const std::vector<std::string> shapes{"Square", "TV"};
  const bool tv = s.pixelShape == player::PixelShape::Television;
  if (const auto picked = choice(d, "Pixel Shape:", "##shape", shapes[tv ? 1u : 0u], shapes)) {
    a.pixelShape = *picked == 1 ? player::PixelShape::Television : player::PixelShape::Square;
    d.changed = true;
  }
  hint(d, "TV shows the picture at the width a television gave it.");
  gap();
  const std::vector<std::string> interfaces{"Small", "Medium", "Large", "Extra Large"};
  if (const auto picked = choice(d, "Interface Size:", "##interface",
                                 interfaces[static_cast<std::size_t>(s.interfaceSize)], interfaces)) {
    a.interfaceSize = static_cast<InterfaceSize>(*picked);
    d.changed = true;
  }
  hint(d, thisPlatform() == Platform::Linux ? "The size of the menu bar and the panels Snaggles draws over the game."
                                            : "The size of the panels Snaggles draws over the game.");
  gap();
  checkbox(d, "Pause When Snaggles Is in the Background", s.pauseInBackground, a.pauseInBackground);
  hint(d, "The game pauses when you switch to another app, and resumes when you come back.");
}

void controls(Drawing& d, const Settings& s, SettingsEdits& edits, const SettingsView& view) {
  Settings& a = d.after;
  if (view.mapping != nullptr) {
    static const CaptureInput kNothingHeld;
    MappingLayout drawn;
    d.mapping = drawMapping(*view.mapping, edits.mapping, view.capture != nullptr ? *view.capture : kNothingHeld,
                            d.labels, d.layout != nullptr ? &drawn : nullptr);
    if (d.layout != nullptr) {
      d.layout->said.insert(d.layout->said.end(), drawn.said.begin(), drawn.said.end());
      d.layout->controls.insert(drawn.controls.begin(), drawn.controls.end());
    }
  }
  if (!view.mappingFile.empty()) {
    const std::string whole = "Snaggles writes " + fileName(view.mappingFile) +
                              " whole when you change the mapping. Comments in it are not kept.";
    hint(d, whole.c_str());
  }
  gap();
  ImGui::Separator();
  gap();
  const std::vector<std::string> replays{"Off", "Choose Script…", "Choose Folder…"};
  const std::string replay = s.replay == Replay::Off ? "Off" : fileName(s.replayPath);
  if (const auto picked = choice(d, "Replay a Recorded Run:", "##replay", replay, replays)) {
    if (*picked == 0) {
      a.replay = Replay::Off;
      a.replayPath.clear();
      d.changed = true;
    } else {
      d.choose = *picked == 1 ? Ask::ReplayScript : Ask::ReplayFolder;
    }
  }
  if (s.replay != Replay::Off) hint(d, s.replayPath.c_str());
  hint(d, "A replay plays the game from a recorded script. The keyboard and controllers do nothing while it plays.");
}

void recording(Drawing& d, const Settings& s) {
  Settings& a = d.after;
  checkbox(d, "Record Each Game", s.record, a.record);
  gap();
  label(d, "Folder:");
  ImGui::TextUnformatted(s.recordFolder.empty() ? "None chosen" : s.recordFolder.c_str());
  said(d, s.recordFolder.empty() ? "None chosen" : s.recordFolder.c_str());
  ImGui::SameLine();
  if (ImGui::Button("Choose…##record")) d.choose = Ask::RecordFolder;
  record(d, "Recording Choose…");
  hint(d, "Saves a video, the sound, a timing table, and a script that replays the game, each named after the game.");
}

void performance(Drawing& d, const Settings& s, const SettingsView& view) {
  Settings& a = d.after;
  // A disassembly runs both threads, so while one is open the two boxes say so.
  const auto thread = [&](const char* text, bool value, bool& out) {
    ImGui::BeginDisabled(view.disassembling);
    checkbox(d, text, value || view.disassembling, out);
    ImGui::EndDisabled();
    if (view.disassembling) {
      ImGui::SameLine();
      hint(d, "On while disassembling.");
    }
  };
  thread("Draw the Picture on Its Own Thread", s.pictureThread, a.pictureThread);
  gap();
  thread("Run the Sound Chip on Its Own Thread", s.soundThread, a.soundThread);
  hint(d, "Turn this on only if the picture thread alone doesn't keep the game at full speed.");
  gap();
  checkbox(d, "Draw the Picture on the GPU", s.gpu, a.gpu);
}

void disassembly(Drawing& d, const Settings& s, SettingsEdits& edits, const SettingsView& view) {
  Settings& a = d.after;
  sentence(d, "These settings apply to every disassembly you open.");
  gap();
  checkbox(d, "Create a Git Repository", s.gitRepository, a.gitRepository);
  hint(d, "New disassemblies get their own Git repository. The game itself is never added to it.");
  gap();
  checkbox(d, "Commit Each Session", s.commitEachSession, a.commitEachSession);
  hint(d, "Snaggles commits the disassembly when each session ends.");
  gap();
  const auto size = [&d](const char* text, const char* id, std::string& kept, std::uint64_t now, std::uint64_t& out,
                         const char* wrong) {
    typed(d, text, id, kept, "GB", wrong, [&](const std::string& typedText) {
      const std::optional<std::uint64_t> bytes = player::parseGigabytes(typedText);
      if (bytes && *bytes != now) {
        out = *bytes;
        d.changed = true;
      }
      return bytes.has_value();
    });
  };
  size("RAM:", "##ram", edits.ram, s.ram, a.ram, "RAM: a size in GB, such as 1 or 0.5");
  size("Files:", "##files", edits.files, s.files, a.files, "Files: a size in GB, such as 10 or 2.5");
  size("Snapshots:", "##snapshots", edits.snapshots, s.snapshots, a.snapshots,
       "Snapshots: a size in GB, such as 10 or 2.5");
  gap();
  const std::vector<std::string> buffers{"Automatic", "Choose…"};
  if (const auto picked =
          choice(d, "Buffer Folder:", "##buffer", s.bufferFolder.empty() ? "Automatic" : fileName(s.bufferFolder), buffers)) {
    if (*picked == 0) {
      a.bufferFolder.clear();
      d.changed = true;
    } else {
      d.choose = Ask::BufferFolder;
    }
  }
  if (!s.bufferFolder.empty()) hint(d, s.bufferFolder.c_str());
  hint(d, "Automatic keeps the buffer in the game's disassembly folder.");
  gap();
  std::vector<std::string> threads{"Automatic"};
  for (unsigned n = 1u; n <= std::max(view.cores, 1u); ++n) threads.push_back(std::to_string(n));
  const std::string thread = s.threads == 0u ? "Automatic" : std::to_string(s.threads);
  if (const auto picked = choice(d, "Threads:", "##threads", thread, threads)) {
    a.threads = static_cast<unsigned>(*picked);
    d.changed = true;
  }
  hint(d, "Automatic uses two fewer than this computer's cores.");
  gap();
  label(d, "Resume At:");
  int percent = static_cast<int>(s.resumeAt);
  if (ImGui::SliderInt("##resume", &percent, 0, 100, "%d%%")) {
    a.resumeAt = static_cast<unsigned>(std::clamp(percent, 0, 100));
    d.changed = true;
  }
  record(d, "Resume At:");
  hint(d, "When the buffer fills, the game resumes once it has drained to this level.");
}

void diagnostics(Drawing& d, const Settings& s, SettingsEdits& edits) {
  Settings& a = d.after;
  checkbox(d, "Check Every Picture Line", s.checkLines, a.checkLines);
  hint(d, "Draws every line and checks it against the frame before. The game runs slower.");
  gap();
  checkbox(d, "Compare the GPU and CPU Pictures", s.compareGpu, a.compareGpu);
  hint(d, "Draws every frame both ways and compares them. The game runs slower.");
  gap();
  typed(d, "Stop After:", "##stop", edits.stopAfter, "seconds of game time", "Stop After: a whole number of seconds",
        [&](const std::string& text) {
          const std::optional<std::uint64_t> seconds = wholeSeconds(text);
          if (seconds && *seconds != s.stopAfter) {
            a.stopAfter = *seconds;
            d.changed = true;
          }
          return seconds.has_value();
        });
  hint(d, "0 never stops.");
  gap();
  checkbox(d, "Print Status Lines", s.statusLines, a.statusLines);
  hint(d, "Prints what the game is doing to the terminal Snaggles was started from.");
}

}  // namespace

SettingsActions drawSettings(const Settings& shown, SettingsEdits& edits, const SettingsView& view,
                             SettingsLayout* layout) {
  if (!edits.seeded) {
    edits.ram = gigabytes(shown.ram);
    edits.files = gigabytes(shown.files);
    edits.snapshots = gigabytes(shown.snapshots);
    edits.stopAfter = std::to_string(shown.stopAfter);
    edits.seeded = true;
  }
  Drawing d{.after = shown,
            .changed = false,
            .choose = std::nullopt,
            .preset = std::nullopt,
            .layout = layout,
            .labels = 0.0f,
            .mapping = {}};
  if (layout != nullptr) *layout = SettingsLayout{};
  d.labels = ImGui::GetFontSize() * 11.0f;

  const ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##settings", nullptr,
               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  if (ImGui::BeginTabBar("##tabs")) {
    const std::optional<SettingsTab> show = std::exchange(edits.show, std::nullopt);
    const auto tab = [&](SettingsTab which, const char* name, auto&& body) {
      const ImGuiTabItemFlags flags = show == which ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
      if (!ImGui::BeginTabItem(name, nullptr, flags)) return;
      if (layout != nullptr) layout->tab = which;
      gap();
      body();
      if (view.gameOpen && which != SettingsTab::General) {
        gap();
        ImGui::Separator();
        sentence(d, kNextGame);
      }
      ImGui::EndTabItem();
    };
    tab(SettingsTab::General, "General", [&] { general(d, shown, view); });
    tab(SettingsTab::Controls, "Controls", [&] { controls(d, shown, edits, view); });
    tab(SettingsTab::Recording, "Recording", [&] { recording(d, shown); });
    tab(SettingsTab::Performance, "Performance", [&] { performance(d, shown, view); });
    tab(SettingsTab::Disassembly, "Disassembly", [&] { disassembly(d, shown, edits, view); });
    tab(SettingsTab::Diagnostics, "Diagnostics", [&] { diagnostics(d, shown, edits); });
    ImGui::EndTabBar();
  }
  ImGui::End();

  SettingsActions did;
  if (d.changed && d.after != shown) did.changed = d.after;
  did.choose = d.choose;
  did.preset = d.preset;
  did.mapping = std::move(d.mapping);
  return did;
}

}  // namespace snaggletooth::snaggles
