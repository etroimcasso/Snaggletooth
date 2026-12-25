// The panel over a stopped game: every line `panelOf` writes for each kind of
// stop and for the close, the resume it grants, and the drawing read and
// clicked in a Dear ImGui context with no backend; and the notice drawn over it.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "imgui.h"
#include "player/live_disasm.h"
#include "player/panel.h"
#include "player/pause.h"

namespace snaggletooth::player {
namespace {

constexpr std::uint64_t kGigabyte = 1'000'000'000u;
constexpr std::uint64_t kMegabyte = 1'000'000u;

// A stop at the ceilings: 6.0 GB held of 1.0 GB of RAM and 10.0 GB of files, the
// resume level at half of the two, 5.5 GB, and 1.2 GB of snapshot files against
// their 10.0 GB.
LiveStatus atTheCeilings() {
  LiveStatus status;
  status.buffer.held = 6u * kGigabyte;
  status.buffer.memoryUsed = kGigabyte;
  status.buffer.memoryBytes = kGigabyte;
  status.buffer.memoryLevel = 500u * kMegabyte;
  status.buffer.diskUsed = 5u * kGigabyte;
  status.buffer.diskBytes = 10u * kGigabyte;
  status.buffer.snapshotFileBytes = 1'200'000'000u;
  status.buffer.snapshotBytes = 10u * kGigabyte;
  status.atLimit = true;
  status.stopped = Stopped::AtLimit;
  status.ceiling = 11u * kGigabyte;
  status.resumeLevel = 5'500'000'000u;
  status.pause = PauseSettings{.resumePercent = 50, .hold = false};
  return status;
}

// The same buffer with its drain, its fill and the times they give.
LiveStatus atTheCeilingsWithRates() {
  LiveStatus status = atTheCeilings();
  status.drainBytesPerSecond = 610.0 * kMegabyte;
  status.secondsToResume = 0.8;
  status.secondsToEmpty = 9.8;
  status.fillBytesPerSecond = 120.0 * kMegabyte;
  status.secondsOfPlayAfter = 45.8;
  return status;
}

// A stop with RAM alone past its ceiling: 1.2 GB of RAM against 1.0 GB, the
// files with room, the RAM level the run reports 400 MB — a share of the RAM
// ceiling other than the ceilings' resume level, so the two cannot be mistaken.
LiveStatus ramPastItsCeiling() {
  LiveStatus status = atTheCeilings();
  status.buffer.held = 1'500'000'000u;
  status.buffer.memoryUsed = 1'200'000'000u;
  status.buffer.memoryLevel = 400u * kMegabyte;
  status.buffer.diskUsed = 300u * kMegabyte;
  status.atLimit = false;
  status.memoryStop = true;
  return status;
}

LiveStatus closingAt(Work work) {
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::No;
  status.closing = true;
  status.work = work;
  status.buffer.held = 12'300'000'000u;
  return status;
}

TEST(PlayerPanel, AStopAtTheCeilingsWithItsRatesSaysEveryPart) {
  const PanelModel model = panelOf(atTheCeilingsWithRates(), "Cmd+P");
  EXPECT_EQ(model.kind, PanelKind::AtCeilings);
  EXPECT_EQ(model.heading, "Stopped: the buffer is at its ceilings");
  EXPECT_EQ(model.summary, "The game resumes at 5.5 GB, in about 1 s.");
  EXPECT_EQ(model.meter, "6.0 GB of 11.0 GB");
  EXPECT_EQ(model.parts, "RAM 1.0 GB of 1.0 GB · files 5.0 GB of 10.0 GB · snapshots 1.2 GB of 10.0 GB");
  const std::vector<std::string> notes{
      "Draining at 610 MB a second; empty in about 10 s.",
      "The last stretch of play filled it at 120 MB a second: from 5.5 GB the game plays about 46 s before it "
      "stops again.",
  };
  EXPECT_EQ(model.notes, notes);
  EXPECT_FLOAT_EQ(model.fill, 6.0f / 11.0f);
  EXPECT_FLOAT_EQ(model.resumeAt, 0.5f);
  EXPECT_TRUE(model.mark);
  EXPECT_TRUE(model.controls);
  EXPECT_FALSE(model.canResume);
  EXPECT_EQ(model.chord, "Cmd+P");
  EXPECT_EQ(model.memoryBytes, kGigabyte);
  EXPECT_EQ(model.diskBytes, 10u * kGigabyte);
  EXPECT_EQ(model.snapshotBytes, 10u * kGigabyte);
  EXPECT_EQ(model.pause, (PauseSettings{.resumePercent = 50, .hold = false}));
}

// The snapshot files against their ceiling are the parts' last, in every stop
// whose parts are the buffer's.
TEST(PlayerPanel, AStopSaysTheSnapshotFilesAgainstTheirCeiling) {
  LiveStatus status = atTheCeilings();
  status.buffer.snapshotFileBytes = 0u;
  status.buffer.snapshotBytes = 500u * kMegabyte;
  EXPECT_EQ(panelOf(status, "Cmd+P").parts, "RAM 1.0 GB of 1.0 GB · files 5.0 GB of 10.0 GB · snapshots 0 MB of 500 MB");
  status.stopped = Stopped::ByHand;
  status.buffer.snapshotFileBytes = 2'500'000'000u;
  status.buffer.snapshotBytes = 3u * kGigabyte;
  const PanelModel byHand = panelOf(status, "Cmd+P");
  EXPECT_EQ(byHand.parts, "RAM 1.0 GB of 1.0 GB · files 5.0 GB of 10.0 GB · snapshots 2.5 GB of 3.0 GB");
  EXPECT_EQ(byHand.snapshotBytes, 3u * kGigabyte);
}

TEST(PlayerPanel, AStopAtTheCeilingsBeforeAnyRateSaysTheLevelAlone) {
  // A rate of nothing is no rate: the buffer neither drains nor filled.
  LiveStatus status = atTheCeilings();
  status.drainBytesPerSecond = 0.0;
  status.fillBytesPerSecond = 0.0;
  status.secondsOfPlayAfter = 10.0;
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_EQ(model.summary, "The game resumes at 5.5 GB.");
  EXPECT_TRUE(model.notes.empty());
}

// The session's opening is a sheet of its own: while the records are read,
// how many are, beside a meter of them; while the plan is made, a stripe with
// the plan's step; resumed when the plan is made or by the person.
TEST(PlayerPanel, TheOpeningIsASheetOfItsOwn) {
  LiveStatus status = atTheCeilingsWithRates();
  status.atLimit = false;
  status.stopped = Stopped::Opening;
  status.work = Work::Records;
  status.records = 14;
  status.recordsRead = 3;
  status.step = "decompressing runs/0003.snagrun.zst (5.5 MB)";
  const PanelModel reading = panelOf(status, "Cmd+P");
  EXPECT_EQ(reading.kind, PanelKind::Opening);
  EXPECT_EQ(reading.heading, "Preparing Disassembly");
  EXPECT_EQ(reading.summary,
            "Snaggletooth reads the sessions you've already played, so the disassembly can build on them as you "
            "play. The game starts automatically when it's ready.");
  EXPECT_EQ(reading.resumeLabel, "Run in Background");
  EXPECT_EQ(reading.meter, "3 of 14");
  EXPECT_FLOAT_EQ(reading.fill, 3.0f / 14.0f);
  EXPECT_FALSE(reading.indeterminate);
  EXPECT_EQ(reading.parts, "Reading earlier sessions\xE2\x80\xA6");
  const std::vector<std::string> cost{
      "If you play now, everything you play is saved to the buffer until preparation finishes. If the buffer "
      "fills, the game pauses until the disassembly catches up."};
  EXPECT_EQ(reading.notes, cost) << "what playing now costs; the rates are not the opening's";
  EXPECT_FALSE(reading.mark);
  EXPECT_TRUE(reading.controls);
  EXPECT_FALSE(reading.settings) << "the pause's two sections are not the opening's";
  EXPECT_TRUE(reading.canResume);
  EXPECT_EQ(reading.chord, "Cmd+P");

  // The stage names the step in progress in the person's words, as the count has it.
  status.work = Work::Plan;
  status.step = "tracing";
  status.stepNumber = 2;
  status.stepsTotal = 3;
  const PanelModel tracing = panelOf(status, "Cmd+P");
  EXPECT_EQ(tracing.kind, PanelKind::Opening);
  EXPECT_TRUE(tracing.indeterminate);
  EXPECT_EQ(tracing.parts, "Tracing the program\xE2\x80\xA6");
  EXPECT_EQ(tracing.stepNumber, 2u);

  status.step = "proving what every path reaches";
  status.stepNumber = 3;
  const PanelModel planning = panelOf(status, "Cmd+P");
  EXPECT_EQ(planning.kind, PanelKind::Opening);
  EXPECT_EQ(planning.heading, "Preparing Disassembly");
  EXPECT_TRUE(planning.indeterminate);
  EXPECT_TRUE(planning.meter.empty());
  EXPECT_EQ(planning.parts, "Working out what every path reaches\xE2\x80\xA6");
  EXPECT_EQ(planning.notes, cost);
  EXPECT_TRUE(planning.canResume);

  // Between the plan's end and the host's next look, the sheet still names the last step.
  status.work = Work::Watching;
  status.step.clear();
  EXPECT_EQ(panelOf(status, "").parts, "Working out what every path reaches\xE2\x80\xA6");
}

// A stop while the disassembly is still preparing is the pause's panel, with
// the preparation's progress, and only that, above it; once the first tree is
// begun the panel stands alone.
TEST(PlayerPanel, AStopWhileTheDisassemblyPreparesShowsItsProgressAbove) {
  LiveStatus status = atTheCeilingsWithRates();
  status.work = Work::Plan;
  status.step = "proving what every path reaches";
  status.stepNumber = 3;
  status.stepsTotal = 3;
  const PanelModel planning = panelOf(status, "Cmd+P");
  EXPECT_EQ(planning.kind, PanelKind::AtCeilings) << "the pause's panel";
  EXPECT_EQ(planning.heading, "Stopped: the buffer is at its ceilings");
  EXPECT_TRUE(planning.settings);
  EXPECT_EQ(planning.resumeLabel, "Resume");
  ASSERT_EQ(planning.notes.size(), 2u) << "the stop's own notes, and nothing of the preparation";
  EXPECT_EQ(planning.notes[0], "Draining at 610 MB a second; empty in about 10 s.");
  ASSERT_TRUE(planning.preparing.has_value());
  EXPECT_EQ(planning.preparing->heading, "Preparing Disassembly");
  EXPECT_TRUE(planning.preparing->indeterminate);
  EXPECT_TRUE(planning.preparing->meter.empty());
  EXPECT_EQ(planning.preparing->stage, "Working out what every path reaches\xE2\x80\xA6");

  status.stopped = Stopped::ByHand;
  status.work = Work::Records;
  status.records = 14;
  status.recordsRead = 5;
  const PanelModel reading = panelOf(status, "Cmd+P");
  EXPECT_EQ(reading.kind, PanelKind::ByHand);
  EXPECT_EQ(reading.heading, "Disassembly paused");
  ASSERT_TRUE(reading.preparing.has_value());
  EXPECT_FALSE(reading.preparing->indeterminate);
  EXPECT_FLOAT_EQ(reading.preparing->fill, 5.0f / 14.0f);
  EXPECT_EQ(reading.preparing->meter, "5 of 14");
  EXPECT_EQ(reading.preparing->stage, "Reading earlier sessions\xE2\x80\xA6");

  for (const Work work : {Work::Watching, Work::Tree, Work::Render, Work::Verify}) {
    status.work = work;
    EXPECT_FALSE(panelOf(status, "Cmd+P").preparing.has_value()) << "no progress once the first tree is begun";
  }
  status.work = Work::Plan;
  status.stopped = Stopped::Opening;
  EXPECT_FALSE(panelOf(status, "Cmd+P").preparing.has_value()) << "the opening's own sheet holds its progress";
  status.stopped = Stopped::No;
  status.closing = true;
  EXPECT_FALSE(panelOf(status, "Cmd+P").preparing.has_value()) << "the close is its own panel";
}

TEST(PlayerPanel, TheDrainIsSaidByWhatTheStatusHasOfIt) {
  LiveStatus status = atTheCeilings();
  status.drainBytesPerSecond = 610.0 * kMegabyte;
  EXPECT_EQ(panelOf(status, "").notes, (std::vector<std::string>{"Draining at 610 MB a second."}));
  status.drainBytesPerSecond.reset();
  status.secondsToEmpty = 9.8;
  EXPECT_EQ(panelOf(status, "").notes, (std::vector<std::string>{"Empty in about 10 s."}));
}

TEST(PlayerPanel, UnderHoldTheGameResumesWhenThePersonResumesIt) {
  LiveStatus status = atTheCeilingsWithRates();
  status.pause.hold = true;
  status.secondsToResume.reset();
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_EQ(model.summary, "The game resumes when you resume it.");
  EXPECT_EQ(model.notes.size(), 2u);
  EXPECT_TRUE(model.pause.hold);
}

TEST(PlayerPanel, AStopByHandResumesAtTheButtonWhateverTheBufferHolds) {
  LiveStatus status = atTheCeilings();
  status.stopped = Stopped::ByHand;
  const PanelModel model = panelOf(status, "Ctrl+P");
  EXPECT_EQ(model.kind, PanelKind::ByHand);
  EXPECT_EQ(model.heading, "Disassembly paused");
  EXPECT_EQ(model.summary, "The game resumes when you resume it.");
  EXPECT_EQ(model.meter, "6.0 GB of 11.0 GB");
  EXPECT_TRUE(model.notes.empty());
  EXPECT_TRUE(model.canResume);
}

TEST(PlayerPanel, AnEmptyBufferHasNoTimeToEmpty) {
  LiveStatus status = atTheCeilings();
  status.stopped = Stopped::ByHand;
  status.atLimit = false;
  status.buffer.held = 0u;
  status.buffer.memoryUsed = 0u;
  status.buffer.diskUsed = 0u;
  status.secondsToEmpty = 0.0;
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_EQ(model.meter, "0 MB of 11.0 GB");
  EXPECT_EQ(model.parts, "RAM 0 MB of 1.0 GB · files 0 MB of 10.0 GB · snapshots 1.2 GB of 10.0 GB");
  EXPECT_TRUE(model.notes.empty());
}

TEST(PlayerPanel, ACeilingOfNothingIsFullOnceAnythingIsHeld) {
  LiveStatus status = atTheCeilings();
  status.ceiling = 0u;
  status.resumeLevel = 0u;
  EXPECT_FLOAT_EQ(panelOf(status, "").fill, 1.0f);
  EXPECT_FLOAT_EQ(panelOf(status, "").resumeAt, 0.0f);
  status.buffer.held = 0u;
  EXPECT_FLOAT_EQ(panelOf(status, "").fill, 0.0f);
}

TEST(PlayerPanel, AStopWithRamPastItsCeilingSaysRamAgainstItsOwnCeiling) {
  LiveStatus status = ramPastItsCeiling();
  status.drainBytesPerSecond = 300.0 * kMegabyte;
  status.secondsToEmpty = 5.0;
  status.fillBytesPerSecond = 120.0 * kMegabyte;
  status.secondsOfPlayAfter = 45.8;
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_EQ(model.kind, PanelKind::RamPastCeiling);
  EXPECT_EQ(model.heading, "Stopped: the buffer's RAM is past its ceiling");
  EXPECT_EQ(model.summary, "The game resumes at 400 MB of RAM.");
  EXPECT_EQ(model.meter, "RAM 1.2 GB of 1.0 GB");
  EXPECT_EQ(model.parts, "Its files are being written: 300 MB of 10.0 GB.");
  EXPECT_EQ(model.notes, (std::vector<std::string>{"Draining at 300 MB a second; empty in about 5 s."}));
  EXPECT_FLOAT_EQ(model.fill, 1.0f);
  EXPECT_FLOAT_EQ(model.resumeAt, 0.4f);
  EXPECT_FALSE(model.canResume);
}

TEST(PlayerPanel, WhileTheBufferHoldsAnythingTheCloseMetersWhatItHasPlayed) {
  // 12.3 GB left of the 16.4 GB the buffer held once the close began: 4.1 GB
  // played. A tree from the middle of the session running over it is not the
  // close's stage.
  for (const Work work : {Work::Watching, Work::Tree, Work::Records, Work::Plan}) {
    const PanelModel model = panelOf(closingAt(work), "Cmd+P", 16'400'000'000u);
    EXPECT_EQ(model.kind, PanelKind::Closing);
    EXPECT_EQ(model.heading, "Finishing the disassembly");
    EXPECT_EQ(model.summary, "Playing what the buffer holds, then the last tree.");
    EXPECT_EQ(model.meter, "4.1 GB of 16.4 GB played");
    EXPECT_FLOAT_EQ(model.fill, 0.25f);
    EXPECT_FALSE(model.indeterminate);
    EXPECT_EQ(model.parts, "Draining at 610 MB a second; empty in about 10 s.");
    EXPECT_EQ(model.notes, (std::vector<std::string>{"The application will exit when done."}));
    EXPECT_FALSE(model.mark);
    EXPECT_FALSE(model.controls);
    EXPECT_FALSE(model.canResume);
  }
  // The most held is never less than what the buffer holds now.
  EXPECT_EQ(panelOf(closingAt(Work::Watching), "", 0u).meter, "0 MB of 12.3 GB played");
  LiveStatus empty = closingAt(Work::Watching);
  empty.buffer.held = 0u;
  const PanelModel nothing = panelOf(empty, "", 0u);
  EXPECT_EQ(nothing.meter, "nothing left to play");
  EXPECT_FLOAT_EQ(nothing.fill, 1.0f);
}

TEST(PlayerPanel, OnceTheBufferIsEmptyTheCloseNamesItsStageAndItsMeterMoves) {
  const std::vector<std::pair<Work, std::string>> said{
      {Work::Records, "Reading the run records: decompressing runs/0009.snagrun.zst (5.5 MB)."},
      {Work::Plan, "Planning the routines to run: proving what every path reaches."},
      {Work::Tree, "Writing the last tree: proving what every path reaches."},
      {Work::Render, "Running snes_render over the tree."},
      {Work::Verify, "Running snes_verify over the tree."},
      {Work::Done, "Closing the buffer."},
  };
  for (const auto& [work, summary] : said) {
    LiveStatus status = closingAt(work);
    status.buffer.held = 0u;
    status.step = work == Work::Records ? "decompressing runs/0009.snagrun.zst (5.5 MB)"
                                        : "proving what every path reaches";
    const PanelModel model = panelOf(status, "Cmd+P", 16'400'000'000u);
    EXPECT_EQ(model.summary, summary);
    EXPECT_TRUE(model.indeterminate);
    EXPECT_TRUE(model.meter.empty());
    EXPECT_TRUE(model.parts.empty());
    EXPECT_EQ(model.notes, (std::vector<std::string>{"The application will exit when done."}));
    EXPECT_FALSE(model.controls);
  }
  // The last tree's time left, where the session's last tree gives one.
  LiveStatus tree = closingAt(Work::Tree);
  tree.buffer.held = 0u;
  tree.treeSecondsLeft = 39.2;
  EXPECT_EQ(panelOf(tree, "").meter, "about 40 s left");
  EXPECT_EQ(panelOf(tree, "").summary, "Writing the last tree.");
  tree.treeSecondsLeft = 0.0;
  EXPECT_TRUE(panelOf(tree, "").meter.empty());
}

TEST(PlayerPanel, TheHostsClosingStepIsNamedAsItsSentenceAndTheClosingNoteIsTheCallers) {
  LiveStatus status = closingAt(Work::Host);
  status.buffer.held = 0u;
  status.step = "committing the session";
  const PanelModel model = panelOf(status, "Cmd+P", 16'400'000'000u);
  EXPECT_EQ(model.summary, "Committing the session.");
  EXPECT_TRUE(model.indeterminate);
  EXPECT_TRUE(model.meter.empty());
  EXPECT_EQ(model.notes, (std::vector<std::string>{"The application will exit when done."}));
  status.step.clear();
  EXPECT_TRUE(panelOf(status, "").summary.empty()) << "an unnamed step has no line";
  // A host whose close leaves the application running says so.
  for (const Work work : {Work::Watching, Work::Tree, Work::Host}) {
    LiveStatus closing = closingAt(work);
    closing.step = "committing the session";
    EXPECT_EQ(panelOf(closing, "", 0u, "The game will close when done.").notes,
              (std::vector<std::string>{"The game will close when done."}));
  }
}

TEST(PlayerPanel, ARunningGameHasNoPanel) {
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::No;
  status.atLimit = false;
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_EQ(model.kind, PanelKind::None);
  EXPECT_TRUE(model.heading.empty());
  EXPECT_TRUE(model.summary.empty());
  EXPECT_TRUE(model.meter.empty());
  EXPECT_TRUE(model.parts.empty());
  EXPECT_FLOAT_EQ(model.fill, 0.0f);
  EXPECT_TRUE(model.notes.empty());
  EXPECT_FALSE(model.controls);
  EXPECT_FALSE(model.canResume);
}

TEST(PlayerPanel, ResumeIsOfferedOnlyWhereTheRunGrantsIt) {
  // At the ceilings: over the level, refused; at the level, granted.
  LiveStatus status = atTheCeilings();
  EXPECT_FALSE(panelOf(status, "").canResume);
  status.buffer.held = status.resumeLevel;
  EXPECT_TRUE(panelOf(status, "").canResume);
  // Under the ceilings again, over the level: granted while RAM is at or under its ceiling.
  status = atTheCeilings();
  status.atLimit = false;
  EXPECT_TRUE(panelOf(status, "").canResume);
  status.buffer.memoryUsed = kGigabyte + 1u;
  EXPECT_FALSE(panelOf(status, "").canResume);

  // RAM past its ceiling: refused until RAM is at its level, the buffer is empty,
  // or RAM is back under its ceiling with the two ceilings not reached.
  status = ramPastItsCeiling();
  EXPECT_FALSE(panelOf(status, "").canResume);
  status.buffer.memoryUsed = status.buffer.memoryLevel;
  EXPECT_TRUE(panelOf(status, "").canResume);
  status = ramPastItsCeiling();
  status.buffer.held = 0u;
  EXPECT_TRUE(panelOf(status, "").canResume);
  // The run's ceilings and its RAM stop are read at different moments, so a RAM
  // stop can be read with the ceilings reached: then the RAM level alone grants it.
  status = ramPastItsCeiling();
  status.atLimit = true;
  status.buffer.memoryUsed = status.buffer.memoryLevel;
  EXPECT_TRUE(panelOf(status, "").canResume);
  status.buffer.memoryUsed = status.buffer.memoryLevel + 1u;
  EXPECT_FALSE(panelOf(status, "").canResume);
  status = ramPastItsCeiling();
  status.buffer.memoryUsed = 800u * kMegabyte;
  EXPECT_TRUE(panelOf(status, "").canResume);
  status.atLimit = true;
  EXPECT_FALSE(panelOf(status, "").canResume);
}

TEST(PlayerPanel, ARateUnderTenMegabytesASecondIsSaidInTenths) {
  LiveStatus status = atTheCeilingsWithRates();
  status.drainBytesPerSecond = 9'990'000.0;
  status.fillBytesPerSecond = 230'000.0;
  PanelModel model = panelOf(status, "Cmd+P");
  ASSERT_EQ(model.notes.size(), 2u);
  EXPECT_EQ(model.notes[0], "Draining at 9.9 MB a second; empty in about 10 s.");
  EXPECT_EQ(model.notes[1],
            "The last stretch of play filled it at 0.2 MB a second: from 5.5 GB the game plays about 46 s before it "
            "stops again.");
  status.drainBytesPerSecond = 10'000'000.0;
  status.fillBytesPerSecond = 99'000.0;
  model = panelOf(status, "Cmd+P");
  ASSERT_EQ(model.notes.size(), 2u);
  EXPECT_EQ(model.notes[0], "Draining at 10 MB a second; empty in about 10 s.");
  EXPECT_EQ(model.notes[1],
            "The last stretch of play filled it at under 0.1 MB a second: from 5.5 GB the game plays about 46 s "
            "before it stops again.");
}

TEST(PlayerPanel, ThePanelGrowsWithTheWindowPastTheDefaultScale) {
  EXPECT_FLOAT_EQ(panelTextScale(1u), 1.0f);
  EXPECT_FLOAT_EQ(panelTextScale(3u), 1.0f);
  EXPECT_FLOAT_EQ(panelTextScale(4u), 4.0f / 3.0f);
  EXPECT_FLOAT_EQ(panelTextScale(6u), 2.0f);
  EXPECT_FLOAT_EQ(panelTextScale(9u), 3.0f);
}

TEST(PlayerPanel, AFieldsSizeReadsBackToTheSameBytes) {
  EXPECT_EQ(gigabytesText(0u), "0");
  EXPECT_EQ(gigabytesText(kGigabyte), "1");
  EXPECT_EQ(gigabytesText(500u * kMegabyte), "0.5");
  EXPECT_EQ(gigabytesText(1'250'000'000u), "1.25");
  EXPECT_EQ(gigabytesText(10'000'000'001u), "10.000000001");
  for (const std::uint64_t bytes : {std::uint64_t{0u}, std::uint64_t{1u}, 500u * kMegabyte, 64u * kGigabyte,
                                    std::uint64_t{1'234'567'891u}}) {
    EXPECT_EQ(parseGigabytes(gigabytesText(bytes)), bytes);
  }
}

// A Dear ImGui context with no backend: the panel's style, an 800 by 600
// display and Dear ImGui's own font's atlas built, which is all the core needs
// to lay out and draw.
class Context {
 public:
  Context() : context_(ImGui::CreateContext()) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    stylePanel();
    io.Fonts->Build();
  }
  ~Context() { ImGui::DestroyContext(context_); }
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;

  // One frame with the panel in it.
  PanelActions frame(const PanelModel& model, PanelEdits& edits, PanelLayout* layout = nullptr) {
    ImGui::NewFrame();
    const PanelActions did = drawPanel(model, edits, layout);
    ImGui::Render();
    return did;
  }

  // The mouse placed on the middle of `rect`, pressed and let go over three
  // frames, and what the panel answered across them.
  PanelActions click(const PanelModel& model, PanelEdits& edits, const PanelRect& rect) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((rect.left + rect.right) / 2.0f, (rect.top + rect.bottom) / 2.0f);
    PanelActions all = frame(model, edits);
    io.AddMouseButtonEvent(0, true);
    merge(all, frame(model, edits));
    io.AddMouseButtonEvent(0, false);
    merge(all, frame(model, edits));
    return all;
  }

  // Where each control lands once the window has taken its size.
  PanelLayout layoutOf(const PanelModel& model, PanelEdits& edits) {
    PanelLayout layout;
    for (int i = 0; i < 3; ++i) static_cast<void>(frame(model, edits, &layout));
    return layout;
  }

 private:
  static void merge(PanelActions& into, const PanelActions& from) {
    into.toggle = into.toggle || from.toggle;
    if (from.pause) into.pause = from.pause;
    if (from.limits) into.limits = from.limits;
  }

  ImGuiContext* context_;
};

TEST(PlayerPanel, TheDrawingHoldsThePanelAndEveryControl) {
  Context context;
  PanelEdits edits;
  const PanelModel model = panelOf(atTheCeilingsWithRates(), "Cmd+P");
  const PanelLayout layout = context.layoutOf(model, edits);
  EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 0);
  for (const PanelRect& rect : {layout.bar, layout.resumeAt, layout.hold, layout.memory, layout.disk, layout.snapshots,
                                layout.apply, layout.resume}) {
    EXPECT_TRUE(rect.drawn());
  }
  // The fields take the model's ceilings at the first drawing.
  EXPECT_TRUE(edits.seeded);
  EXPECT_EQ(edits.memory, "1");
  EXPECT_EQ(edits.disk, "10");
  EXPECT_EQ(edits.snapshots, "10");
}

// The notice is one line at the bottom left, 8 points in from the display's
// edges, as wide as its text and its padding; drawn after the panel, it is the
// frame's last window.
TEST(PlayerPanel, TheNoticeIsOneLineAtTheBottomLeft) {
  Context context;
  // The notice drawn over three frames, so it has taken its size, and the text's
  // own size and the font's as the frame measures them.
  struct Drawn {
    PanelRect notice;
    float textWidth = 0.0f;
    float fontSize = 0.0f;
  };
  const auto drawn = [&](const std::string& text, bool withPanel) {
    Drawn out;
    PanelLayout layout;
    PanelEdits edits;
    const PanelModel model = panelOf(atTheCeilingsWithRates(), "Cmd+P");
    for (int i = 0; i < 3; ++i) {
      ImGui::NewFrame();
      if (withPanel) static_cast<void>(drawPanel(model, edits));
      drawNotice(text, &layout);
      out.textWidth = ImGui::CalcTextSize(text.c_str()).x;
      out.fontSize = ImGui::GetFontSize();
      ImGui::Render();
    }
    out.notice = layout.notice;
    return out;
  };
  const Drawn saved = drawn("State Saved in Slot 3", false);
  ASSERT_TRUE(saved.notice.drawn());
  const float point = saved.fontSize / 15.0f;
  EXPECT_FLOAT_EQ(saved.notice.left, 8.0f * point);
  EXPECT_FLOAT_EQ(saved.notice.bottom, 600.0f - 8.0f * point);
  EXPECT_NEAR(saved.notice.right - saved.notice.left, saved.textWidth + 16.0f * point, 2.0f)
      << "the text and 8 points either side";
  EXPECT_NEAR(saved.notice.bottom - saved.notice.top, saved.fontSize + 12.0f * point, 2.0f) << "one line";

  const Drawn empty = drawn("Slot 10 — Empty", true);
  EXPECT_FLOAT_EQ(empty.notice.left, saved.notice.left);
  EXPECT_FLOAT_EQ(empty.notice.bottom, saved.notice.bottom);
  EXPECT_LT(empty.notice.right, saved.notice.right) << "a shorter line is a narrower notice";
}

// The opening's sheet is drawn with its meter and Resume alone: neither of the
// pause's two sections, and Resume plays on.
TEST(PlayerPanel, TheOpeningIsDrawnWithResumeAlone) {
  Context context;
  PanelEdits edits;
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::Opening;
  status.work = Work::Plan;
  status.step = "tracing";
  const PanelModel model = panelOf(status, "Cmd+P");
  EXPECT_FALSE(model.settings);
  const PanelLayout layout = context.layoutOf(model, edits);
  EXPECT_TRUE(layout.bar.drawn());
  EXPECT_TRUE(layout.resume.drawn());
  for (const PanelRect& rect : {layout.resumeAt, layout.hold, layout.memory, layout.disk, layout.apply}) {
    EXPECT_FALSE(rect.drawn());
  }
  const PanelActions did = context.click(model, edits, layout.resume);
  EXPECT_TRUE(did.toggle);
  EXPECT_FALSE(did.pause);
  EXPECT_FALSE(did.limits);
  EXPECT_TRUE(panelOf(atTheCeilingsWithRates(), "").settings) << "a stop's panel has both sections";
  EXPECT_EQ(panelOf(atTheCeilingsWithRates(), "").resumeLabel, "Resume");
}

// A stop while the disassembly prepares is drawn as two windows, the progress
// the gap above the panel, the panel whole under it; the progress window's
// height is kept for centering the two at the next drawing.
TEST(PlayerPanel, TheProgressIsDrawnAboveThePanel) {
  Context context;
  PanelEdits edits;
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::ByHand;
  status.work = Work::Records;
  status.records = 14;
  status.recordsRead = 5;
  const PanelModel model = panelOf(status, "Cmd+P");
  const PanelLayout layout = context.layoutOf(model, edits);
  EXPECT_TRUE(layout.preparingBar.drawn());
  for (const PanelRect& rect : {layout.bar, layout.resumeAt, layout.hold, layout.memory, layout.disk, layout.apply,
                                layout.resume}) {
    EXPECT_TRUE(rect.drawn());
  }
  EXPECT_LT(layout.preparingBar.bottom, layout.bar.top) << "the progress above the panel";
  EXPECT_GT(edits.preparingHeight, 0.0f);
  EXPECT_TRUE(context.click(model, edits, layout.resume).toggle) << "the panel's one button resumes";

  PanelEdits alone;
  const PanelLayout without = context.layoutOf(panelOf(atTheCeilingsWithRates(), "Cmd+P"), alone);
  EXPECT_FALSE(without.preparingBar.drawn());
  EXPECT_EQ(alone.preparingHeight, 0.0f);
}

// The step bar: the opening's and the close's steps pass through to the model,
// and the bar is drawn under the meter only where there are steps, in the
// progress window too.
TEST(PlayerPanel, TheStepBarIsDrawnWhereThereAreSteps) {
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::Opening;
  status.work = Work::Plan;
  status.stepNumber = 2;
  status.stepsTotal = 3;
  const PanelModel opening = panelOf(status, "Cmd+P");
  EXPECT_EQ(opening.stepNumber, 2u);
  EXPECT_EQ(opening.stepsTotal, 3u);
  Context context;
  PanelEdits edits;
  const PanelLayout drawn = context.layoutOf(opening, edits);
  EXPECT_TRUE(drawn.steps.drawn());
  EXPECT_GT(drawn.steps.top, drawn.bar.top) << "under the meter";

  LiveStatus closing = closingAt(Work::Tree);
  closing.buffer.held = 0u;
  closing.stepNumber = 9;
  closing.stepsTotal = 13;
  const PanelModel close = panelOf(closing, "Cmd+P");
  EXPECT_EQ(close.stepNumber, 9u);
  EXPECT_EQ(close.stepsTotal, 13u);
  // The close's meter has no figure; the count still fits inside the sheet,
  // and the meter and the bar end at one edge.
  PanelEdits closeEdits;
  const PanelLayout closeLayout = context.layoutOf(close, closeEdits);
  ASSERT_TRUE(closeLayout.steps.drawn());
  EXPECT_FLOAT_EQ(closeLayout.steps.right, closeLayout.bar.right);
  const ImVec2 count = ImGui::CalcTextSize("9/13");
  EXPECT_LE(closeLayout.steps.right + ImGui::GetStyle().ItemSpacing.x * 2.0f + count.x,
            closeLayout.window.right - ImGui::GetStyle().WindowPadding.x + 0.5f)
      << "the count inside the sheet";

  status.stopped = Stopped::ByHand;
  const PanelModel paused = panelOf(status, "Cmd+P");
  ASSERT_TRUE(paused.preparing.has_value());
  EXPECT_EQ(paused.preparing->stepNumber, 2u);
  EXPECT_EQ(paused.preparing->stepsTotal, 3u);
  EXPECT_EQ(paused.stepsTotal, 0u) << "the pause's own panel has no steps";
  PanelEdits pausedEdits;
  const PanelLayout both = context.layoutOf(paused, pausedEdits);
  EXPECT_TRUE(both.preparingSteps.drawn());
  EXPECT_FALSE(both.steps.drawn());

  PanelEdits plainEdits;
  const PanelLayout plain = context.layoutOf(panelOf(atTheCeilingsWithRates(), "Cmd+P"), plainEdits);
  EXPECT_FALSE(plain.steps.drawn());
  EXPECT_FALSE(plain.preparingSteps.drawn());
}

TEST(PlayerPanel, TheResumeButtonAnswersOnlyWhereResumeIsGranted) {
  Context context;
  PanelEdits edits;
  PanelModel model = panelOf(atTheCeilings(), "Cmd+P");
  ASSERT_FALSE(model.canResume);
  PanelLayout layout = context.layoutOf(model, edits);
  EXPECT_FALSE(context.click(model, edits, layout.resume).toggle);

  model.canResume = true;
  layout = context.layoutOf(model, edits);
  const PanelActions did = context.click(model, edits, layout.resume);
  EXPECT_TRUE(did.toggle);
  EXPECT_FALSE(did.pause);
  EXPECT_FALSE(did.limits);
}

TEST(PlayerPanel, TheHoldBoxAnswersTheSettingsWithTheHoldFlipped) {
  Context context;
  PanelEdits edits;
  const PanelModel model = panelOf(atTheCeilings(), "Cmd+P");
  const PanelLayout layout = context.layoutOf(model, edits);
  const PanelActions did = context.click(model, edits, layout.hold);
  ASSERT_TRUE(did.pause);
  EXPECT_EQ(*did.pause, (PauseSettings{.resumePercent = 50, .hold = true}));
  EXPECT_FALSE(did.toggle);
}

TEST(PlayerPanel, TheSliderAnswersTheLevelWhereItIsClicked) {
  Context context;
  PanelEdits edits;
  const PanelModel model = panelOf(atTheCeilings(), "Cmd+P");
  const PanelLayout layout = context.layoutOf(model, edits);
  // The slider's frame is the item's left part, before its label: its far left is 0 %.
  PanelRect left = layout.resumeAt;
  left.right = left.left + 2.0f;
  const PanelActions did = context.click(model, edits, left);
  ASSERT_TRUE(did.pause);
  EXPECT_EQ(did.pause->resumePercent, 0u);
  EXPECT_FALSE(did.pause->hold);
}

TEST(PlayerPanel, ApplyAnswersTheTwoSizesExactAndNothingForASizeThatDoesNotRead) {
  Context context;
  PanelEdits edits{.memory = "2", .disk = "0.5", .snapshots = "10", .seeded = true, .preparingHeight = 0.0f};
  const PanelModel model = panelOf(atTheCeilings(), "Cmd+P");
  PanelLayout layout = context.layoutOf(model, edits);
  PanelActions did = context.click(model, edits, layout.apply);
  ASSERT_TRUE(did.limits);
  EXPECT_EQ(did.limits->memoryBytes, 2u * kGigabyte);
  EXPECT_EQ(did.limits->diskBytes, 500u * kMegabyte);

  edits = PanelEdits{.memory = "abc", .disk = "0.5", .snapshots = "10", .seeded = true, .preparingHeight = 0.0f};
  layout = context.layoutOf(model, edits);
  did = context.click(model, edits, layout.apply);
  EXPECT_FALSE(did.limits);
  EXPECT_EQ(edits.memory, "abc");

  edits = PanelEdits{.memory = "2", .disk = "0.5.1", .snapshots = "10", .seeded = true, .preparingHeight = 0.0f};
  layout = context.layoutOf(model, edits);
  did = context.click(model, edits, layout.apply);
  EXPECT_FALSE(did.limits);

  // The ceilings as they stand: nothing to apply.
  edits = PanelEdits{.memory = "1", .disk = "10", .snapshots = "10", .seeded = true, .preparingHeight = 0.0f};
  layout = context.layoutOf(model, edits);
  did = context.click(model, edits, layout.apply);
  EXPECT_FALSE(did.limits);
}

// The snapshot files' ceiling is a third field on the ceilings' line, inside the
// panel and before Apply: applied with the two exact, applied alone when it is
// the one that changed, and, when it does not read, nothing applied and a line
// under the ceilings that the two readable fields do not draw.
TEST(PlayerPanel, TheThirdSizeFieldReadsBackAndAppliesWithTheTwo) {
  Context context;
  const PanelModel model = panelOf(atTheCeilings(), "Cmd+P");
  PanelEdits edits{.memory = "2", .disk = "0.5", .snapshots = "1.25", .seeded = true, .preparingHeight = 0.0f};
  PanelLayout layout = context.layoutOf(model, edits);
  ASSERT_TRUE(layout.snapshots.drawn());
  EXPECT_LT(layout.disk.right, layout.snapshots.left) << "after the files' field";
  EXPECT_LT(layout.snapshots.right, layout.apply.left) << "before Apply";
  EXPECT_LE(layout.apply.right, layout.window.right) << "inside the panel";
  EXPECT_LT(layout.snapshots.top, layout.disk.bottom) << "on the files' line";
  EXPECT_GT(layout.snapshots.bottom, layout.disk.top) << "on the files' line";
  PanelActions did = context.click(model, edits, layout.apply);
  ASSERT_TRUE(did.limits);
  EXPECT_EQ(did.limits->memoryBytes, 2u * kGigabyte);
  EXPECT_EQ(did.limits->diskBytes, 500u * kMegabyte);
  EXPECT_EQ(did.limits->snapshotBytes, 1'250'000'000u);

  // The snapshots' ceiling alone changed.
  edits = PanelEdits{.memory = "1", .disk = "10", .snapshots = "0.5", .seeded = true, .preparingHeight = 0.0f};
  layout = context.layoutOf(model, edits);
  did = context.click(model, edits, layout.apply);
  ASSERT_TRUE(did.limits);
  EXPECT_EQ(did.limits->memoryBytes, kGigabyte);
  EXPECT_EQ(did.limits->diskBytes, 10u * kGigabyte);
  EXPECT_EQ(did.limits->snapshotBytes, 500u * kMegabyte);
  const float readableHeight = layout.window.bottom - layout.window.top;

  edits = PanelEdits{.memory = "2", .disk = "0.5", .snapshots = "lots", .seeded = true, .preparingHeight = 0.0f};
  layout = context.layoutOf(model, edits);
  did = context.click(model, edits, layout.apply);
  EXPECT_FALSE(did.limits);
  EXPECT_EQ(edits.snapshots, "lots");
  EXPECT_GT(layout.window.bottom - layout.window.top, readableHeight) << "the red line under the ceilings";
}

// Every vertex the frame drew, as positions in order.
std::vector<float> drawnVertices() {
  std::vector<float> at;
  const ImDrawData* data = ImGui::GetDrawData();
  for (const ImDrawList* list : data->CmdLists) {
    for (const ImDrawVert& vertex : list->VtxBuffer) {
      at.push_back(vertex.pos.x);
      at.push_back(vertex.pos.y);
    }
  }
  return at;
}

TEST(PlayerPanel, AStageOfTheCloseWithNoKnownEndMovesItsMeterWithTheClock) {
  Context context;
  PanelEdits edits;
  LiveStatus status = closingAt(Work::Records);
  status.buffer.held = 0u;
  const PanelModel model = panelOf(status, "Cmd+P");
  ASSERT_TRUE(model.indeterminate);
  static_cast<void>(context.layoutOf(model, edits));
  const std::vector<float> before = drawnVertices();
  ImGui::GetIO().DeltaTime = 0.4f;
  static_cast<void>(context.frame(model, edits));
  EXPECT_NE(drawnVertices(), before);
  // The close's meter with a fill moves too: its highlight sweeps with the clock.
  const PanelModel filled = panelOf(closingAt(Work::Watching), "Cmd+P", 16'400'000'000u);
  ASSERT_FALSE(filled.indeterminate);
  static_cast<void>(context.layoutOf(filled, edits));
  const std::vector<float> then = drawnVertices();
  static_cast<void>(context.frame(filled, edits));
  EXPECT_NE(drawnVertices(), then);
  // So does a stop's.
  const PanelModel level = panelOf(atTheCeilingsWithRates(), "Cmd+P");
  static_cast<void>(context.layoutOf(level, edits));
  const std::vector<float> levelThen = drawnVertices();
  static_cast<void>(context.frame(level, edits));
  EXPECT_NE(drawnVertices(), levelThen);
}

// The loading sheet's meter glides to each new figure and sweeps a highlight
// across its fill, the fill drawn whole beneath it; the progress window over
// a stop and the stop's own meter do the same.
TEST(PlayerPanel, AProgressMeterGlidesToEachFigureAndSweepsAHighlightOverItsFill) {
  Context context;
  PanelEdits edits;
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  LiveStatus status = atTheCeilingsWithRates();
  status.stopped = Stopped::Opening;
  status.work = Work::Records;
  status.records = 10;
  status.recordsRead = 2;
  const PanelLayout first = context.layoutOf(panelOf(status, "Cmd+P"), edits);
  const float track = first.bar.right - first.bar.left;
  ASSERT_TRUE(first.barFill.drawn());
  EXPECT_NEAR(first.barFill.right - first.barFill.left, track * 0.2f, 0.5f)
      << "the first look draws the figure as it stands";
  ASSERT_TRUE(first.barSweep.drawn());
  EXPECT_GE(first.barSweep.left, first.barFill.left) << "the highlight lies over the fill";
  EXPECT_FLOAT_EQ(first.barSweep.left, first.barFill.left) << "and runs into its rounded end";
  EXPECT_LE(first.barSweep.right, first.barFill.right);

  // The next figure: the fill is on its way after a frame, most of the way
  // after a third of a second, and there within a second.
  status.recordsRead = 6;
  const PanelModel six = panelOf(status, "Cmd+P");
  PanelLayout next;
  static_cast<void>(context.frame(six, edits, &next));
  const auto drawnFill = [&](const PanelLayout& at) { return (at.barFill.right - at.barFill.left) / track; };
  EXPECT_GT(drawnFill(next), 0.21f) << "on its way";
  EXPECT_LT(drawnFill(next), 0.59f) << "not there at once";
  for (int i = 0; i < 19; ++i) static_cast<void>(context.frame(six, edits, &next));
  EXPECT_GT(drawnFill(next), 0.2f + 0.4f * 0.9f) << "most of the way in a third of a second";
  for (int i = 0; i < 40; ++i) static_cast<void>(context.frame(six, edits, &next));
  EXPECT_NEAR(drawnFill(next), 0.6f, 0.5f / track) << "there";

  // The highlight moves with the clock, over the fill, which stays whole.
  const float sweptFrom = next.barSweep.left;
  ImGui::GetIO().DeltaTime = 0.4f;
  PanelLayout later;
  static_cast<void>(context.frame(six, edits, &later));
  ASSERT_TRUE(later.barSweep.drawn());
  EXPECT_NE(later.barSweep.left, sweptFrom);
  EXPECT_GE(later.barSweep.left, later.barFill.left);
  EXPECT_LE(later.barSweep.right, later.barFill.right);
  EXPECT_NEAR(drawnFill(later), 0.6f, 0.5f / track) << "the fill drawn whole beneath the highlight";

  // The progress window over a stop sweeps its fill the same way.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  status.stopped = Stopped::ByHand;
  const PanelLayout paused = context.layoutOf(panelOf(status, "Cmd+P"), edits);
  ASSERT_TRUE(paused.preparingFill.drawn());
  ASSERT_TRUE(paused.preparingSweep.drawn());
  EXPECT_GE(paused.preparingSweep.left, paused.preparingFill.left);
  EXPECT_LE(paused.preparingSweep.right, paused.preparingFill.right);

  // And so does the stop's own meter, the buffer's level.
  ASSERT_TRUE(paused.barFill.drawn());
  ASSERT_TRUE(paused.barSweep.drawn());
  EXPECT_GE(paused.barSweep.left, paused.barFill.left);
  EXPECT_LE(paused.barSweep.right, paused.barFill.right);
}

TEST(PlayerPanel, WhileClosingTheTextAndTheMeterAreDrawnAndNoControl) {
  Context context;
  PanelEdits edits;
  const PanelModel model = panelOf(closingAt(Work::Tree), "Cmd+P");
  const PanelLayout layout = context.layoutOf(model, edits);
  EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 0);
  EXPECT_TRUE(layout.bar.drawn());
  for (const PanelRect& rect : {layout.resumeAt, layout.hold, layout.memory, layout.disk, layout.apply,
                                layout.resume}) {
    EXPECT_FALSE(rect.drawn());
  }
}

}  // namespace
}  // namespace snaggletooth::player
