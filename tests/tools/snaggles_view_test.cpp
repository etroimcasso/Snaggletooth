// Snaggles's Settings window, drawn and clicked in a Dear ImGui context with no
// backend: each tab's copy, the line a next-game setting carries while a game is
// open, the boxes and buttons answered, the thread boxes while a disassembly is
// open, and a size field that does not read.

#include <algorithm>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "imgui.h"
#include "player/panel.h"
#include "snaggles/settings_view.h"

namespace snaggletooth::snaggles {
namespace {

// A Dear ImGui context with no backend: the panel's style, a 560 by 480 display and
// Dear ImGui's own font's atlas built.
class Context {
 public:
  Context() : context_(ImGui::CreateContext()) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(560.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    player::stylePanel();
    io.Fonts->Build();
  }
  ~Context() { ImGui::DestroyContext(context_); }
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;

  SettingsActions frame(const Settings& shown, SettingsEdits& edits, const SettingsView& view,
                        SettingsLayout* layout = nullptr) {
    ImGui::NewFrame();
    const SettingsActions did = drawSettings(shown, edits, view, layout);
    ImGui::Render();
    return did;
  }

  // The tab drawn over three frames, so every control has taken its place.
  SettingsLayout tab(SettingsTab which, const Settings& shown, SettingsEdits& edits, const SettingsView& view) {
    edits.show = which;
    SettingsLayout layout;
    for (int i = 0; i < 3; ++i) static_cast<void>(frame(shown, edits, view, &layout));
    return layout;
  }

  // The mouse placed on the middle of `rect`, pressed and let go over three frames,
  // and what the drawing answered across them.
  SettingsActions click(const Settings& shown, SettingsEdits& edits, const SettingsView& view,
                        const player::PanelRect& rect) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.left + rect.right) / 2.0f, (rect.top + rect.bottom) / 2.0f);
    SettingsActions all = frame(shown, edits, view);
    io.AddMouseButtonEvent(0, true);
    merge(all, frame(shown, edits, view));
    io.AddMouseButtonEvent(0, false);
    merge(all, frame(shown, edits, view));
    return all;
  }

 private:
  static void merge(SettingsActions& into, const SettingsActions& from) {
    if (from.changed) into.changed = from.changed;
    if (from.choose) into.choose = from.choose;
  }

  ImGuiContext* context_;
};

bool says(const SettingsLayout& layout, const std::string& text) {
  return std::find(layout.said.begin(), layout.said.end(), text) != layout.said.end();
}

const std::string kNextGame = "Changes take effect the next time you open a game.";

TEST(SnagglesSettingsView, EachTabDrawsItsCopy) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8};
  struct Tab {
    SettingsTab tab;
    std::vector<std::string> copy;
  };
  const std::vector<Tab> tabs{
      {SettingsTab::General,
       {"Region:", "Automatic uses the region the game declares.", "Sync to Display:",
        "Automatic syncs when your display's refresh rate is within 1% of the console's.", "Interlaced Games:",
        "Weave shows the full picture. Bob avoids combing in motion. Off shows each field at half height.",
        "Play Sound", "Window Size:"}},
      {SettingsTab::Controls,
       {"Controller Mapping:",
        "Automatic uses default.snagpad in your Snaggles files if it's there, and the built-in mapping if not.",
        "Replay a Recorded Run:",
        "A replay plays the game from a recorded script. The keyboard and controllers do nothing while it plays."}},
      {SettingsTab::Recording,
       {"Record Each Game", "Folder:", "None chosen",
        "Saves a video, the sound, a timing table, and a script that replays the game, each named after the game."}},
      {SettingsTab::Performance,
       {"Draw the Picture on Its Own Thread", "Run the Sound Chip on Its Own Thread",
        "Turn this on only if the picture thread alone doesn't keep the game at full speed.",
        "Draw the Picture on the GPU"}},
      {SettingsTab::Disassembly,
       {"These settings apply to every disassembly you open.", "Create a Git Repository",
        "New disassemblies get their own Git repository. The game itself is never added to it.",
        "Commit Each Session", "Snaggles commits the disassembly when each session ends.", "RAM:", "Files:",
        "Snapshots:", "Buffer Folder:", "Automatic keeps the buffer in the game's disassembly folder.", "Threads:",
        "Automatic uses two fewer than this computer's cores.", "Resume At:",
        "When the buffer fills, the game resumes once it has drained to this level."}},
      {SettingsTab::Diagnostics,
       {"Check Every Picture Line", "Draws every line and checks it against the frame before. The game runs slower.",
        "Compare the GPU and CPU Pictures", "Draws every frame both ways and compares them. The game runs slower.",
        "Stop After:", "0 never stops.", "Print Status Lines",
        "Prints what the game is doing to the terminal Snaggles was started from."}},
  };
  for (const Tab& tab : tabs) {
    const SettingsLayout layout = context.tab(tab.tab, shown, edits, view);
    EXPECT_EQ(layout.tab, tab.tab);
    for (const std::string& text : tab.copy) EXPECT_TRUE(says(layout, text)) << text;
    EXPECT_FALSE(says(layout, kNextGame)) << "no game is open";
  }
  EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 0);
}

TEST(SnagglesSettingsView, TheNextGameLineShowsWhileAGameIsOpen) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  const SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8};
  for (const SettingsTab tab : {SettingsTab::General, SettingsTab::Controls, SettingsTab::Recording,
                                SettingsTab::Performance, SettingsTab::Disassembly, SettingsTab::Diagnostics}) {
    const SettingsLayout layout = context.tab(tab, shown, edits, view);
    EXPECT_TRUE(says(layout, kNextGame)) << static_cast<int>(tab);
  }
  // On General it stands above Play Sound and Window Size, which apply at once.
  const SettingsLayout general = context.tab(SettingsTab::General, shown, edits, view);
  const auto at = [&](const std::string& text) {
    return std::find(general.said.begin(), general.said.end(), text) - general.said.begin();
  };
  EXPECT_LT(at(kNextGame), at("Play Sound"));
  EXPECT_LT(at("Interlaced Games:"), at(kNextGame));
}

TEST(SnagglesSettingsView, ABoxClickedChangesItsSetting) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  const SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8};
  SettingsLayout layout = context.tab(SettingsTab::General, shown, edits, view);
  ASSERT_TRUE(layout.controls["Play Sound"].drawn());
  SettingsActions did = context.click(shown, edits, view, layout.controls["Play Sound"]);
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_FALSE(did.changed->sound);
  Settings expected = shown;
  expected.sound = false;
  EXPECT_EQ(*did.changed, expected);

  layout = context.tab(SettingsTab::Disassembly, shown, edits, view);
  did = context.click(shown, edits, view, layout.controls["Create a Git Repository"]);
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_FALSE(did.changed->gitRepository);
  EXPECT_TRUE(did.changed->commitEachSession);
}

TEST(SnagglesSettingsView, ChooseAsksForTheRecordingFolder) {
  Context context;
  SettingsEdits edits;
  Settings shown;
  shown.recordFolder = "/recordings";
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8};
  SettingsLayout layout = context.tab(SettingsTab::Recording, shown, edits, view);
  EXPECT_TRUE(says(layout, "/recordings"));
  EXPECT_FALSE(says(layout, "None chosen"));
  const SettingsActions did = context.click(shown, edits, view, layout.controls["Recording Choose…"]);
  ASSERT_TRUE(did.choose.has_value());
  EXPECT_EQ(*did.choose, Ask::RecordFolder);
  EXPECT_FALSE(did.changed.has_value());
}

TEST(SnagglesSettingsView, TheThreadBoxesAreOnWhileDisassembling) {
  Context context;
  SettingsEdits edits;
  const Settings shown;  // both threads off
  const SettingsView view{.gameOpen = true, .disassembling = true, .cores = 8};
  SettingsLayout layout = context.tab(SettingsTab::Performance, shown, edits, view);
  EXPECT_EQ(std::count(layout.said.begin(), layout.said.end(), "On while disassembling."), 2);
  // Dimmed, so a click changes nothing.
  const SettingsActions did = context.click(shown, edits, view, layout.controls["Draw the Picture on Its Own Thread"]);
  EXPECT_FALSE(did.changed.has_value());
  // Without a disassembly neither line shows and the box answers.
  const SettingsView plain{.gameOpen = true, .disassembling = false, .cores = 8};
  layout = context.tab(SettingsTab::Performance, shown, edits, plain);
  EXPECT_FALSE(says(layout, "On while disassembling."));
  const SettingsActions clicked =
      context.click(shown, edits, plain, layout.controls["Draw the Picture on Its Own Thread"]);
  ASSERT_TRUE(clicked.changed.has_value());
  EXPECT_TRUE(clicked.changed->pictureThread);
}

TEST(SnagglesSettingsView, ASizeThatDoesNotReadIsRedAndChangesNothing) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8};
  SettingsLayout layout = context.tab(SettingsTab::Disassembly, shown, edits, view);
  EXPECT_TRUE(edits.seeded);
  EXPECT_EQ(edits.ram, "1");
  EXPECT_EQ(edits.files, "10");
  EXPECT_EQ(edits.snapshots, "10");
  EXPECT_FALSE(says(layout, "RAM: a size in GB, such as 1 or 0.5"));

  edits.ram = "lots";
  SettingsActions did = context.frame(shown, edits, view, &layout);
  EXPECT_TRUE(says(layout, "RAM: a size in GB, such as 1 or 0.5"));
  EXPECT_FALSE(did.changed.has_value());

  edits.ram = "2.5";
  did = context.frame(shown, edits, view, &layout);
  EXPECT_FALSE(says(layout, "RAM: a size in GB, such as 1 or 0.5"));
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->ram, 2'500'000'000u);

  edits.stopAfter = "soon";
  layout = context.tab(SettingsTab::Diagnostics, shown, edits, view);
  EXPECT_TRUE(says(layout, "Stop After: a whole number of seconds"));
}

}  // namespace
}  // namespace snaggletooth::snaggles
