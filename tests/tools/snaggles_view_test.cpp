// Snaggles's views, drawn and clicked in a Dear ImGui context with no backend:
// the Settings window — each tab's copy, the line a next-game setting carries
// while a game is open, the boxes and buttons answered, the thread boxes while a
// disassembly is open, and a size field that does not read; Linux's drawn menu
// bar and the window's empty state; the New Disassembly window; and the
// disassembly's stats in their own window and attached to the game's, with the
// attached one's collapse, close and move.

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "imgui.h"
#include "player/live_disasm.h"
#include "player/panel.h"
#include "snaggles/menu.h"
#include "snaggles/menu_drawn.h"
#include "snaggles/new_disassembly_view.h"
#include "snaggles/settings_view.h"
#include "snaggles/stats_view.h"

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
        "Play Sound", "Window Size:", "Pause When Snaggles Is in the Background",
        "The game pauses when you switch to another app, and resumes when you come back."}},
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

// ---- the other views ---------------------------------------------------------------

// A Dear ImGui context with no backend, as `Context` makes, in which each frame
// draws what a case hands it, and the mouse moved, pressed and let go between
// frames.
class Views {
 public:
  Views() : context_(ImGui::CreateContext()) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(768.0f, 672.0f);
    io.DeltaTime = 1.0f / 60.0f;
    player::stylePanel();
    io.Fonts->Build();
  }
  ~Views() { ImGui::DestroyContext(context_); }
  Views(const Views&) = delete;
  Views& operator=(const Views&) = delete;

  template <typename Draw>
  void frame(Draw&& draw) {
    ImGui::NewFrame();
    draw();
    ImGui::Render();
  }
  // Three frames, so every item has taken its place.
  template <typename Draw>
  void settle(Draw&& draw) {
    for (int i = 0; i < 3; ++i) frame(draw);
  }
  // The mouse on the middle of `rect`, pressed and let go, a frame each.
  template <typename Draw>
  void click(const player::PanelRect& rect, Draw&& draw) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.left + rect.right) / 2.0f, (rect.top + rect.bottom) / 2.0f);
    frame(draw);
    io.AddMouseButtonEvent(0, true);
    frame(draw);
    io.AddMouseButtonEvent(0, false);
    frame(draw);
  }
  // The mouse pressed on the middle of `rect`, moved by `dx` and `dy` over a few
  // frames, and let go.
  template <typename Draw>
  void drag(const player::PanelRect& rect, float dx, float dy, Draw&& draw) {
    ImGuiIO& io = ImGui::GetIO();
    const float x = (rect.left + rect.right) / 2.0f;
    const float y = (rect.top + rect.bottom) / 2.0f;
    io.AddMousePosEvent(x, y);
    frame(draw);
    io.AddMouseButtonEvent(0, true);
    frame(draw);
    for (int step = 1; step <= 4; ++step) {
      io.AddMousePosEvent(x + dx * static_cast<float>(step) / 4.0f, y + dy * static_cast<float>(step) / 4.0f);
      frame(draw);
    }
    io.AddMouseButtonEvent(0, false);
    frame(draw);
    frame(draw);
  }

 private:
  ImGuiContext* context_;
};

bool says(const ViewLayout& layout, const std::string& text) {
  return std::find(layout.said.begin(), layout.said.end(), text) != layout.said.end();
}

TEST(SnagglesMenuBar, EachMenuIsDrawnAndAnItemClickedAnswersItsCommand) {
  Views views;
  MenuState state;
  state.hasGame = true;
  state.running = true;
  const std::vector<Menu> bar = menuBar(state, Platform::Linux);
  std::optional<MenuCommand> chosen;
  float height = 0.0f;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const DrawnBar drawn = drawMenuBar(bar, &layout);
    if (drawn.chosen) chosen = drawn.chosen;
    height = drawn.height;
  };
  views.settle(draw);
  for (const char* const title : {"File", "Emulation", "View", "Window"}) EXPECT_TRUE(says(layout, title)) << title;
  EXPECT_GT(height, 0.0f);
  EXPECT_FALSE(says(layout, "Open Game…")) << "no menu is open";

  views.click(layout.controls["File"], draw);
  views.settle(draw);
  for (const char* const item : {"Open Game…", "New Disassembly…", "Open Disassembly…", "Open Recent", "Close Game",
                                 "Settings…", "Quit"}) {
    EXPECT_TRUE(says(layout, item)) << item;
  }
  ASSERT_TRUE(layout.controls["File/Open Game…"].drawn());
  EXPECT_FALSE(chosen.has_value());
  views.click(layout.controls["File/Open Game…"], draw);
  ASSERT_TRUE(chosen.has_value());
  EXPECT_EQ(*chosen, (MenuCommand{.command = Command::OpenGame, .value = 0}));
}

TEST(SnagglesMenuBar, ADimmedItemAnswersNothing) {
  Views views;
  const std::vector<Menu> bar = menuBar(MenuState{}, Platform::Linux);  // no game: Pause is dimmed
  std::optional<MenuCommand> chosen;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const DrawnBar drawn = drawMenuBar(bar, &layout);
    if (drawn.chosen) chosen = drawn.chosen;
  };
  views.settle(draw);
  views.click(layout.controls["Emulation"], draw);
  views.settle(draw);
  ASSERT_TRUE(layout.controls["Emulation/Pause"].drawn());
  views.click(layout.controls["Emulation/Pause"], draw);
  EXPECT_FALSE(chosen.has_value());
}

TEST(SnagglesMenuBar, TheEmptyStateOffersOpenGameAndTheFirstFiveRecentEntries) {
  Views views;
  const std::vector<std::string> recent = {"one.sfc", "two.sfc", "three — Disassembly", "four.smc", "five.sfc",
                                           "six.sfc", "seven.sfc"};
  std::optional<MenuCommand> chosen;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    if (const std::optional<MenuCommand> clicked = drawEmptyState(recent, 20.0f, &layout)) chosen = clicked;
  };
  views.settle(draw);
  EXPECT_TRUE(says(layout, "Open a game to start playing."));
  EXPECT_TRUE(says(layout, "Open Game…"));
  EXPECT_TRUE(says(layout, "Recent"));
  for (std::size_t i = 0; i < kEmptyStateRecent; ++i) EXPECT_TRUE(says(layout, recent[i])) << recent[i];
  EXPECT_FALSE(says(layout, "six.sfc"));
  EXPECT_GE(layout.controls["Open Game…"].top, 20.0f) << "under the menu bar";

  views.click(layout.controls["Open Game…"], draw);
  ASSERT_TRUE(chosen.has_value());
  EXPECT_EQ(*chosen, (MenuCommand{.command = Command::OpenGame, .value = 0}));
  chosen.reset();
  views.click(layout.controls["three — Disassembly"], draw);
  ASSERT_TRUE(chosen.has_value());
  EXPECT_EQ(*chosen, (MenuCommand{.command = Command::OpenRecent, .value = 2}));

  // With nothing recent there is no Recent heading.
  ViewLayout none;
  views.settle([&] { static_cast<void>(drawEmptyState({}, 0.0f, &none)); });
  EXPECT_TRUE(says(none, "Open Game…"));
  EXPECT_FALSE(says(none, "Recent"));
}

TEST(SnagglesNewDisassembly, NothingChosenDimsCreateAndEachButtonAnswers) {
  Views views;
  const NewDisassemblyChoice chosen;
  NewDisassemblyActions all;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const NewDisassemblyActions did = drawNewDisassembly(chosen, &layout);
    all.chooseGame = all.chooseGame || did.chooseGame;
    all.chooseFolder = all.chooseFolder || did.chooseFolder;
    all.cancel = all.cancel || did.cancel;
    all.create = all.create || did.create;
  };
  views.settle(draw);
  EXPECT_TRUE(says(layout, "Game:"));
  EXPECT_TRUE(says(layout, "Folder:"));
  EXPECT_EQ(std::count(layout.said.begin(), layout.said.end(), "None chosen"), 2);
  EXPECT_TRUE(says(layout,
                   "Snaggles copies the game into the folder, so the disassembly has everything it needs in one place."));
  views.click(layout.controls["Create"], draw);
  EXPECT_FALSE(all.create) << "Create waits for both";
  views.click(layout.controls["Game: Choose"], draw);
  EXPECT_TRUE(all.chooseGame);
  EXPECT_FALSE(all.chooseFolder);
  views.click(layout.controls["Folder: Choose"], draw);
  EXPECT_TRUE(all.chooseFolder);
  views.click(layout.controls["Cancel"], draw);
  EXPECT_TRUE(all.cancel);
  EXPECT_FALSE(all.create);
}

TEST(SnagglesNewDisassembly, WithBothChosenCreateAnswers) {
  Views views;
  NewDisassemblyChoice chosen;
  chosen.game = std::filesystem::path("/games") / "Some Game.sfc";
  bool created = false;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    created = created || drawNewDisassembly(chosen, &layout).create;
  };
  views.settle(draw);
  EXPECT_TRUE(says(layout, "Some Game.sfc")) << "the game by its file name";
  views.click(layout.controls["Create"], draw);
  EXPECT_FALSE(created) << "the folder is not chosen yet";
  chosen.folder = std::filesystem::path("/disassemblies") / "Some Game";
  views.settle(draw);
  EXPECT_TRUE(says(layout, chosen.folder->string())) << "the folder by its path";
  EXPECT_EQ(std::count(layout.said.begin(), layout.said.end(), "None chosen"), 0);
  views.click(layout.controls["Create"], draw);
  EXPECT_TRUE(created);
}

player::LiveStatus runningDisassembly() {
  player::LiveStatus status;
  status.buffer.memoryUsed = 412'000'000;
  status.buffer.memoryBytes = 1'000'000'000;
  status.buffer.diskUsed = 0;
  status.buffer.diskBytes = 10'000'000'000;
  status.buffer.snapshotFileBytes = 1'200'000'000;
  status.buffer.snapshotBytes = 10'000'000'000;
  return status;
}

TEST(SnagglesStats, TheRowsSayTheRateTheSizesTheLastTreeAndTheWork) {
  player::LiveStatus status = runningDisassembly();
  StatsModel model = statsOf(status, "60.1 fps", "");
  EXPECT_EQ(model.speed, "60.1 fps");
  EXPECT_EQ(model.ram, "412 MB of 1.0 GB");
  EXPECT_EQ(model.files, "0 MB of 10.0 GB");
  EXPECT_EQ(model.snapshots, "1.2 GB of 10.0 GB");
  EXPECT_EQ(model.lastTree, "None yet");
  EXPECT_EQ(model.status, "Idle");
  EXPECT_EQ(statsOf(status, "", "").speed, "Measuring…") << "before the title's first rate";

  status.lastTree = player::TreeSummary{.files = 12, .instructions = 4301, .entries = 38, .stops = 2, .placed = 98,
                                        .imageBytes = 100, .notes = 0, .playedMaster = 0};
  status.work = player::Work::Tree;
  model = statsOf(status, "60.1 fps", "");
  EXPECT_EQ(model.lastTree, "12 files, 4,301 instructions, 38 entries, 2 stops, 98% of bytes placed, 0 notes");
  EXPECT_EQ(model.status, "Working…");

  // Stopped, and finishing: the disassembly's phrase, as a sentence.
  EXPECT_EQ(statsOf(status, "60.1 fps", "paused, 412 MB of 1.0 GB").speed, "Paused, 412 MB of 1.0 GB");
  status.work = player::Work::Watching;
  status.closing = true;
  model = statsOf(status, "60.1 fps", "finishing the disassembly, 1.2 GB to play, then the last tree");
  EXPECT_EQ(model.speed, "Finishing the disassembly, 1.2 GB to play, then the last tree");
  EXPECT_EQ(model.status, "Working…") << "the close works";
  status.closing = false;
  status.work = player::Work::Done;
  EXPECT_EQ(statsOf(status, "", "").status, "Idle");

  EXPECT_EQ(countText(0), "0");
  EXPECT_EQ(countText(999), "999");
  EXPECT_EQ(countText(1000), "1,000");
  EXPECT_EQ(countText(1234567), "1,234,567");
}

TEST(SnagglesStats, TheWindowDrawsEachRowLabelThenValue) {
  Views views;
  player::LiveStatus status = runningDisassembly();
  status.lastTree = player::TreeSummary{.files = 12, .instructions = 4301, .entries = 38, .stops = 2, .placed = 98,
                                        .imageBytes = 100, .notes = 0, .playedMaster = 0};
  const StatsModel model = statsOf(status, "60.1 fps", "");
  ViewLayout layout;
  views.settle([&] {
    layout = ViewLayout{};
    drawStats(model, &layout);
  });
  EXPECT_EQ(layout.said,
            (std::vector<std::string>{"Speed", "60.1 fps", "RAM", "412 MB of 1.0 GB", "Files", "0 MB of 10.0 GB",
                                      "Snapshots", "1.2 GB of 10.0 GB", "Last tree",
                                      "12 files, 4,301 instructions, 38 entries, 2 stops, 98% of bytes placed, 0 notes",
                                      "Status", "Idle"}));
  EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 0);
}

TEST(SnagglesStats, TheAttachedWindowDrawsItsRowsAndAnswersCollapseCloseAndAMove) {
  Views views;
  const StatsModel model = statsOf(runningDisassembly(), "60.1 fps", "");
  StatsPlace place;
  bool collapsed = false;
  bool moving = false;
  StatsActions all;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const StatsActions did = drawAttachedStats(model, place, collapsed, moving, &layout);
    all.closed = all.closed || did.closed;
    all.moved = all.moved || did.moved;
  };
  views.settle(draw);
  for (const char* const text : {"Disassembly", "Speed", "60.1 fps", "RAM", "412 MB of 1.0 GB", "Files", "Snapshots",
                                 "Last tree", "None yet", "Status", "Idle"}) {
    EXPECT_TRUE(says(layout, text)) << text;
  }
  // At the game window's top right with no place of its own.
  EXPECT_GT(layout.controls["title"].left, 768.0f / 2.0f);
  EXPECT_FALSE(all.moved);
  EXPECT_FALSE(place.x.has_value());

  // A drag moves it, and its place is taken when the drag ends.
  const float left = layout.controls["title"].left;
  views.drag(layout.controls["title"], -100.0f, 60.0f, draw);
  EXPECT_TRUE(all.moved);
  ASSERT_TRUE(place.x.has_value());
  ASSERT_TRUE(place.y.has_value());
  EXPECT_NEAR(*place.x, left - 100.0f, 2.0f);
  EXPECT_FALSE(moving);

  // The arrow collapses it at the frame after the click, and `collapsed` keeps it.
  all = StatsActions{};
  views.click(layout.controls["collapse"], draw);
  views.frame(draw);
  EXPECT_TRUE(all.moved);
  EXPECT_TRUE(collapsed);
  EXPECT_FALSE(says(layout, "Speed")) << "a collapsed window draws no rows";

  all = StatsActions{};
  views.click(layout.controls["close"], draw);
  EXPECT_TRUE(all.closed);
}

}  // namespace
}  // namespace snaggletooth::snaggles
