// Snaggles's views, drawn and clicked in a Dear ImGui context with no backend:
// the Settings window — each tab's copy, the line a next-game setting carries
// while a game is open, the boxes, buttons and pop-up menus answered, the window's
// size, the pixel shape and the interface size, the thread boxes while a
// disassembly is open, and a size field that does not read; Linux's drawn menu
// bar and the window's empty state; the New Disassembly window; the
// disassembly's stats in their own window and attached to the game's, with the
// attached one's collapse, close and move; and the alert Linux draws.

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "imgui.h"
#include "player/default_snagpad.h"
#include "player/live_disasm.h"
#include "player/pad_config.h"
#include "player/panel.h"
#include "snaggles/alert_view.h"
#include "snaggles/mapping_view.h"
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
  // The pop-up menu labelled `label` opened with a click and its `choice` clicked,
  // on the General tab, and what the drawing answered.
  SettingsActions pick(const Settings& shown, SettingsEdits& edits, const SettingsView& view, const std::string& label,
                       const std::string& choice) {
    SettingsLayout layout = tab(SettingsTab::General, shown, edits, view);
    EXPECT_TRUE(layout.controls[label].drawn()) << label;
    static_cast<void>(click(shown, edits, view, layout.controls[label]));
    for (int i = 0; i < 2; ++i) static_cast<void>(frame(shown, edits, view, &layout));
    const std::string key = label + " " + choice;
    EXPECT_TRUE(layout.controls[key].drawn()) << key;
    return click(shown, edits, view, layout.controls[key]);
  }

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
    if (from.preset) into.preset = from.preset;
    if (from.mapping.changed) into.mapping.changed = from.mapping.changed;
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
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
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
       {"Replay a Recorded Run:",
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
  const SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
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
  const SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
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

TEST(SnagglesSettingsView, GeneralShowsThePixelShapeAndTheInterfaceSize) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  const SettingsView view{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
  const SettingsLayout layout = context.tab(SettingsTab::General, shown, edits, view);
  const auto at = [&](const std::string& text) {
    return std::find(layout.said.begin(), layout.said.end(), text) - layout.said.begin();
  };
  const std::string tv = "TV shows the picture at the width a television gave it.";
  const std::string panels = thisPlatform() == Platform::Linux
                                 ? "The size of the menu bar and the panels Snaggles draws over the game."
                                 : "The size of the panels Snaggles draws over the game.";
  for (const std::string& text : {std::string("Pixel Shape:"), std::string("Square"), tv,
                                  std::string("Interface Size:"), std::string("Medium"), panels}) {
    EXPECT_TRUE(says(layout, text)) << text;
  }
  // After Window Size and before Pause When Snaggles Is in the Background, and
  // under the next-game line, since both apply at once.
  EXPECT_LT(at("Window Size:"), at("Pixel Shape:"));
  EXPECT_LT(at("Pixel Shape:"), at(tv));
  EXPECT_LT(at(tv), at("Interface Size:"));
  EXPECT_LT(at("Interface Size:"), at(panels));
  EXPECT_LT(at(panels), at("Pause When Snaggles Is in the Background"));
  EXPECT_LT(at(kNextGame), at("Pixel Shape:"));

  // Each choice changes its own setting and nothing else.
  SettingsActions did = context.pick(shown, edits, view, "Pixel Shape:", "TV");
  ASSERT_TRUE(did.changed.has_value());
  Settings expected = shown;
  expected.pixelShape = player::PixelShape::Television;
  EXPECT_EQ(*did.changed, expected);
  EXPECT_FALSE(did.preset.has_value());
  const std::vector<std::pair<std::string, InterfaceSize>> sizes{{"Small", InterfaceSize::Small},
                                                                 {"Large", InterfaceSize::Large},
                                                                 {"Extra Large", InterfaceSize::ExtraLarge}};
  for (const auto& [name, size] : sizes) {
    did = context.pick(shown, edits, view, "Interface Size:", name);
    ASSERT_TRUE(did.changed.has_value()) << name;
    expected = shown;
    expected.interfaceSize = size;
    EXPECT_EQ(*did.changed, expected) << name;
  }
  // The settings' own values are what the two menus show.
  Settings other;
  other.pixelShape = player::PixelShape::Television;
  other.interfaceSize = InterfaceSize::ExtraLarge;
  const SettingsLayout shownOther = context.tab(SettingsTab::General, other, edits, view);
  EXPECT_TRUE(says(shownOther, "TV"));
  EXPECT_TRUE(says(shownOther, "Extra Large"));
  EXPECT_FALSE(says(shownOther, "Square"));
}

TEST(SnagglesSettingsView, WindowSizeReadsCustomAtASizeOfThePersons) {
  Context context;
  SettingsEdits edits;
  Settings shown;
  shown.windowWidth = 900.0f;
  shown.windowHeight = 700.0f;
  const SettingsView custom{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = true,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
  SettingsLayout layout = context.tab(SettingsTab::General, shown, edits, custom);
  EXPECT_TRUE(says(layout, "Custom"));
  EXPECT_FALSE(says(layout, "3×"));
  // The preset the setting already names is chosen again: the window takes it, and
  // the person's size is gone.
  SettingsActions did = context.pick(shown, edits, custom, "Window Size:", "3×");
  ASSERT_TRUE(did.preset.has_value());
  EXPECT_EQ(*did.preset, 3u);
  ASSERT_TRUE(did.changed.has_value());
  Settings expected = shown;
  expected.windowWidth.reset();
  expected.windowHeight.reset();
  EXPECT_EQ(*did.changed, expected);
  // At a preset the menu shows it.
  const SettingsView preset{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
  layout = context.tab(SettingsTab::General, Settings{}, edits, preset);
  EXPECT_TRUE(says(layout, "3×"));
  EXPECT_FALSE(says(layout, "Custom"));
  did = context.pick(Settings{}, edits, preset, "Window Size:", "5×");
  ASSERT_TRUE(did.preset.has_value());
  EXPECT_EQ(*did.preset, 5u);
  ASSERT_TRUE(did.changed.has_value());
  EXPECT_EQ(did.changed->windowSize, 5u);
}

TEST(SnagglesSettingsView, ChooseAsksForTheRecordingFolder) {
  Context context;
  SettingsEdits edits;
  Settings shown;
  shown.recordFolder = "/recordings";
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
  SettingsLayout layout = context.tab(SettingsTab::Recording, shown, edits, view);
  EXPECT_TRUE(says(layout, "/recordings"));
  EXPECT_FALSE(says(layout, "None chosen"));
  const SettingsActions did = context.click(shown, edits, view, layout.controls["Recording Choose…"]);
  ASSERT_TRUE(did.choose.has_value());
  EXPECT_EQ(*did.choose, Ask::RecordFolder);
  EXPECT_FALSE(did.changed.has_value());
}

TEST(SnagglesSettingsView, TheControlsTabCarriesTheMapping) {
  Context context;
  SettingsEdits edits;
  const Settings shown;
  std::string error;
  MappingView mapping;
  mapping.config = player::parsePadConfig(player::kDefaultPadConfig, error).value_or(player::PadConfig{});
  mapping.builtIn = mapping.config;
  const std::vector<std::string> names{"z", "x", "a", "s", "q",        "w",        "return", "backspace",
                                       "up", "down", "left", "right", "r", "p",   "space", "l",
                                       "=", "-", "keypad +", "keypad -", "0", "1", "2", "3",
                                       "4", "5", "6", "7", "8", "9"};
  mapping.keyName = [names](player::KeyId key) { return names.at(static_cast<std::size_t>(key)); };
  mapping.idFor = [names](std::string_view name) -> std::optional<player::KeyId> {
    std::string lower(name);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto at = std::find(names.begin(), names.end(), lower);
    if (at == names.end()) return std::nullopt;
    return static_cast<player::KeyId>(at - names.begin());
  };
  CaptureInput input;
  SettingsView view{.gameOpen = true,
                    .disassembling = false,
                    .cores = 8,
                    .customSize = false,
                    .mapping = &mapping,
                    .capture = &input,
                    .mappingFile = ""};
  SettingsLayout layout = context.tab(SettingsTab::Controls, shown, edits, view);
  const auto at = [&](const std::string& text) {
    return std::find(layout.said.begin(), layout.said.end(), text) - layout.said.begin();
  };
  for (const char* text : {"Preset:", "Reset All to Default", "Device:", "B", "Port:", "Hotkeys", "Reset:", "Pause:",
                           "Save State:", "Load State:", "Next Slot:", "Previous Slot:", "Slot 1:", "Slot 10:"}) {
    EXPECT_TRUE(says(layout, text)) << text;
  }
  EXPECT_LT(at("Slot 10:"), at("Replay a Recorded Run:")) << "the mapping first, then the replay";
  EXPECT_LT(at("Replay a Recorded Run:"), at(kNextGame)) << "the next-game line under the replay";

  ASSERT_TRUE(layout.controls["B Field"].drawn());
  static_cast<void>(context.click(shown, edits, view, layout.controls["B Field"]));
  input.keysDown = {14};  // space
  SettingsActions did = context.frame(shown, edits, view);
  ASSERT_TRUE(did.mapping.changed.has_value());
  EXPECT_EQ(did.mapping.changed->keyboard.keys[static_cast<std::size_t>(Button::B)], std::vector<std::string>{"space"});
  EXPECT_FALSE(did.changed.has_value()) << "the mapping is its own answer, not a setting";

  // A file of the person's in use: the tab says Snaggles writes it whole.
  const std::string whole =
      "Snaggles writes default.snagpad whole when you change the mapping. Comments in it are not kept.";
  EXPECT_FALSE(says(layout, whole));
  view.mappingFile = "/somewhere/config/input/default.snagpad";
  layout = context.tab(SettingsTab::Controls, shown, edits, view);
  EXPECT_TRUE(says(layout, whole));

  // With no mapping given the tab shows none.
  view.mapping = nullptr;
  layout = context.tab(SettingsTab::Controls, shown, edits, view);
  EXPECT_FALSE(says(layout, "Preset:"));
  EXPECT_TRUE(says(layout, "Replay a Recorded Run:"));
}

TEST(SnagglesSettingsView, TheThreadBoxesAreOnWhileDisassembling) {
  Context context;
  SettingsEdits edits;
  const Settings shown;  // both threads off
  const SettingsView view{.gameOpen = true, .disassembling = true, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
  SettingsLayout layout = context.tab(SettingsTab::Performance, shown, edits, view);
  EXPECT_EQ(std::count(layout.said.begin(), layout.said.end(), "On while disassembling."), 2);
  // Dimmed, so a click changes nothing.
  const SettingsActions did = context.click(shown, edits, view, layout.controls["Draw the Picture on Its Own Thread"]);
  EXPECT_FALSE(did.changed.has_value());
  // Without a disassembly neither line shows and the box answers.
  const SettingsView plain{.gameOpen = true, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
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
  const SettingsView view{.gameOpen = false, .disassembling = false, .cores = 8, .customSize = false,
                          .mapping = nullptr, .capture = nullptr, .mappingFile = ""};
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
  // `key` pressed and let go, a frame each.
  template <typename Draw>
  void press(ImGuiKey key, Draw&& draw) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(key, true);
    frame(draw);
    io.AddKeyEvent(key, false);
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
TEST(SnagglesAlert, AnAlertSaysItsTitleAndTextAndItsOneButtonAnswers) {
  Views views;
  const AlertModel model{.title = "“Some Game.sfc” Can't Be Found",
                         .text = "It may have been moved or renamed.",
                         .accept = "OK",
                         .cancellable = false};
  AlertAnswer answer = AlertAnswer::None;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const AlertAnswer drawn = drawAlert(model, &layout);
    if (drawn != AlertAnswer::None) answer = drawn;
  };
  views.settle(draw);
  EXPECT_EQ(layout.said, (std::vector<std::string>{model.title, model.text, "OK"}));
  EXPECT_EQ(layout.controls.count("Cancel"), 0u);
  EXPECT_EQ(answer, AlertAnswer::None);
  // The title is above the text, and the button under both at the bottom right.
  EXPECT_LE(layout.controls["<title>"].bottom, layout.controls["<text>"].top);
  EXPECT_LE(layout.controls["<text>"].bottom, layout.controls["OK"].top);
  EXPECT_GT(layout.controls["OK"].left, 768.0f / 2.0f);
  EXPECT_GT(layout.controls["OK"].bottom, 672.0f - 40.0f);

  views.click(layout.controls["OK"], draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  // Return answers it, and so does Escape, there being nothing else to answer.
  answer = AlertAnswer::None;
  views.press(ImGuiKey_Enter, draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  answer = AlertAnswer::None;
  views.press(ImGuiKey_Escape, draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  // A key held answers once, as it goes down.
  answer = AlertAnswer::None;
  views.settle(draw);
  EXPECT_EQ(answer, AlertAnswer::None);

  // An alert with a title alone says the title and its button.
  const AlertModel bare{.title = "The Settings Window Can't Be Opened", .text = "", .accept = "OK", .cancellable = false};
  ViewLayout plain;
  views.settle([&] {
    plain = ViewLayout{};
    static_cast<void>(drawAlert(bare, &plain));
  });
  EXPECT_EQ(plain.said, (std::vector<std::string>{bare.title, "OK"}));
  EXPECT_EQ(plain.controls.count("<text>"), 0u);
}

TEST(SnagglesAlert, AnAlertThatAsksHasCancelLeftOfTheButtonThatGoesOn) {
  Views views;
  const AlertModel model{.title = "Close “One Game.sfc”?",
                         .text = "“Two Game.sfc” opens once it closes.",
                         .accept = "Close and Open",
                         .cancellable = true};
  AlertAnswer answer = AlertAnswer::None;
  ViewLayout layout;
  const auto draw = [&] {
    layout = ViewLayout{};
    const AlertAnswer drawn = drawAlert(model, &layout);
    if (drawn != AlertAnswer::None) answer = drawn;
  };
  views.settle(draw);
  EXPECT_EQ(layout.said, (std::vector<std::string>{model.title, model.text, "Cancel", "Close and Open"}));
  const player::PanelRect cancel = layout.controls["Cancel"];
  const player::PanelRect accept = layout.controls["Close and Open"];
  EXPECT_LT(cancel.right, accept.left);
  EXPECT_EQ(cancel.top, accept.top);
  EXPECT_GT(cancel.left, 768.0f / 2.0f);
  EXPECT_LE(layout.controls["<text>"].bottom, cancel.top);
  EXPECT_EQ(answer, AlertAnswer::None);

  views.click(cancel, draw);
  EXPECT_EQ(answer, AlertAnswer::Cancel);
  answer = AlertAnswer::None;
  views.click(accept, draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  // Return goes on, on either Return key; Escape cancels.
  answer = AlertAnswer::None;
  views.press(ImGuiKey_Enter, draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  answer = AlertAnswer::None;
  views.press(ImGuiKey_KeypadEnter, draw);
  EXPECT_EQ(answer, AlertAnswer::Accept);
  answer = AlertAnswer::None;
  views.press(ImGuiKey_Escape, draw);
  EXPECT_EQ(answer, AlertAnswer::Cancel);
  // Another key answers nothing.
  answer = AlertAnswer::None;
  views.press(ImGuiKey_Space, draw);
  views.press(ImGuiKey_Y, draw);
  EXPECT_EQ(answer, AlertAnswer::None);
}

TEST(SnagglesAlert, TheHeightHoldsTheTextWholeHoweverLongItIs) {
  Views views;
  constexpr float kWidth = 440.0f;
  const AlertModel brief{.title = "Git Isn't Available",
                         .text = "This disassembly has no history. Install Git to keep one.",
                         .accept = "OK",
                         .cancellable = false};
  AlertModel wordy = brief;
  wordy.title = "Close “A Game With A Long Name Indeed, Long Enough To Pass The Window's Edge.sfc”?";
  wordy.text =
      "Its disassembly finishes first and writes its last tree, which can take a few minutes. "
      "“Another Game.sfc” opens once it's done. Its disassembly finishes first and writes "
      "its last tree, which can take a few minutes.";
  wordy.accept = "Close and Open";
  wordy.cancellable = true;
  float briefHeight = 0.0f;
  float wordyHeight = 0.0f;
  const AlertModel& lengthy = wordy;
  for (const AlertModel* const model : {&brief, &lengthy}) {
    // The height asked of a context, then a display of exactly that size drawn into.
    float height = 0.0f;
    views.frame([&] { height = alertHeight(*model, kWidth); });
    ImGui::GetIO().DisplaySize = ImVec2(kWidth, height);
    ViewLayout layout;
    views.settle([&] {
      layout = ViewLayout{};
      static_cast<void>(drawAlert(*model, &layout));
    });
    const player::PanelRect title = layout.controls["<title>"];
    const player::PanelRect text = layout.controls["<text>"];
    const player::PanelRect button = layout.controls[model->accept];
    EXPECT_GE(title.top, 0.0f) << model->title;
    EXPECT_LE(title.right, kWidth) << model->title;
    EXPECT_LE(text.right, kWidth) << model->title;
    EXPECT_LE(title.bottom, text.top) << model->title;
    EXPECT_LT(text.bottom, button.top) << model->title << ": the buttons clear the text";
    EXPECT_LE(button.bottom, height) << model->title;
    EXPECT_GT(button.bottom, height - 24.0f) << model->title << ": no room is left under the buttons";
    EXPECT_LE(button.right, kWidth) << model->title;
    (model == &brief ? briefHeight : wordyHeight) = height;
    if (model == &lengthy) {
      // The title and the text each wrapped onto more than one line.
      const float line = ImGui::GetTextLineHeight();
      EXPECT_GT(title.bottom - title.top, 1.5f * line);
      EXPECT_GT(text.bottom - text.top, 2.5f * line);
    }
  }
  EXPECT_GT(wordyHeight, briefHeight + 2.0f * 13.0f);
}

}  // namespace snaggletooth::snaggles
