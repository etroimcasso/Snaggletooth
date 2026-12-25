// Snaggles's settings: the file's form and its defaults, a line that does not
// read, the window's size, full screen, the pixel shape and the interface size,
// the state slot, what is in each controller port, the run options a game takes from the settings, the launch's command line over them
// and what of it is written, and the recent list.

#include <algorithm>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "gtest/gtest.h"
#include "player/run_options.h"
#include "snaggles/settings.h"

namespace snaggletooth::snaggles {
namespace {

// A command line Snaggles runs, as its parse reads it.
player::CommandLine commandLine(std::vector<std::string> arguments) {
  const auto parsed = player::parseCommandLine(arguments, "snaggles", player::ImagePolicy::Optional);
  if (!std::holds_alternative<player::CommandLine>(parsed)) {
    ADD_FAILURE() << "the command line did not run";
    return {};
  }
  return std::get<player::CommandLine>(parsed);
}

// Every setting away from its default.
Settings everyChanged() {
  Settings s;
  s.region = "pal";
  s.vsync = player::Vsync::Off;
  s.interlace = player::Interlace::Bob;
  s.sound = false;
  s.windowSize = 5;
  s.windowWidth = 1000.5f;
  s.windowHeight = 700.0f;
  s.fullScreen = true;
  s.pixelShape = player::PixelShape::Television;
  s.interfaceSize = InterfaceSize::ExtraLarge;
  s.pauseInBackground = true;
  s.stateSlot = 9;
  s.mapping = "/maps/mine.snagpad";
  s.replay = Replay::Folder;
  s.replayPath = "/runs/inputs";
  s.ports = {player::PortSetting::None, player::PortSetting::Multitap};
  s.record = true;
  s.recordFolder = "/recordings/with spaces";
  s.pictureThread = true;
  s.soundThread = true;
  s.gpu = true;
  s.gitRepository = false;
  s.commitEachSession = false;
  s.ram = 1'500'000'000;
  s.files = 250'000'000;
  s.snapshots = 20'000'000'001;
  s.bufferFolder = "/scratch/buffer";
  s.threads = 6;
  s.resumeAt = 75;
  s.statsAttached = true;
  s.stats = StatsPlace{.x = 12.5f, .y = 40.0f};
  s.statsInGame = StatsPlace{.x = 300.25f, .y = 8.0f};
  s.statsCollapsed = true;
  s.checkLines = true;
  s.compareGpu = true;
  s.stopAfter = 90;
  s.statusLines = false;
  s.recent = {Recent{.kind = Recent::Kind::Game, .path = "/games/one.sfc"},
              Recent{.kind = Recent::Kind::Disassembly, .path = "/work/One Disasm"}};
  return s;
}

TEST(SnagglesSettings, TheDefaultsAreTheRunOptions) {
  const player::RunOptions defaults;
  const player::RunOptions o = runOptionsFor(Settings{}, "game.sfc", std::nullopt);
  EXPECT_EQ(o.image, "game.sfc");
  EXPECT_EQ(o.outDir, defaults.outDir);
  EXPECT_EQ(o.inputPath, defaults.inputPath);
  EXPECT_EQ(o.inputDir, defaults.inputDir);
  EXPECT_EQ(o.configPath, defaults.configPath);
  EXPECT_EQ(o.ports, defaults.ports);
  EXPECT_EQ(o.regionName, defaults.regionName);
  EXPECT_EQ(o.vsync, defaults.vsync);
  EXPECT_EQ(o.unthrottled, defaults.unthrottled);
  EXPECT_EQ(o.apuThread, defaults.apuThread);
  EXPECT_EQ(o.ppuThread, defaults.ppuThread);
  EXPECT_EQ(o.ppuVerify, defaults.ppuVerify);
  EXPECT_EQ(o.gpuPpu, defaults.gpuPpu);
  EXPECT_EQ(o.gpuVerify, defaults.gpuVerify);
  EXPECT_EQ(o.interlace, defaults.interlace);
  EXPECT_EQ(o.seconds, defaults.seconds);
  EXPECT_EQ(o.scale, defaults.scale);
  EXPECT_EQ(o.quiet, defaults.quiet);
  EXPECT_EQ(o.mute, defaults.mute);
  EXPECT_EQ(o.disasmDir, defaults.disasmDir);
  EXPECT_EQ(o.liveOptions.bufferDirectory, defaults.liveOptions.bufferDirectory);
  EXPECT_EQ(o.liveOptions.memoryBytes, defaults.liveOptions.memoryBytes);
  EXPECT_EQ(o.liveOptions.diskBytes, defaults.liveOptions.diskBytes);
  EXPECT_EQ(o.liveOptions.snapshotBytes, defaults.liveOptions.snapshotBytes);
  EXPECT_EQ(o.liveOptions.threads, defaults.liveOptions.threads);
  EXPECT_EQ(o.liveOptions.pause, defaults.liveOptions.pause);
}

TEST(SnagglesSettings, TheDefaultFileIsTheForm) {
  EXPECT_EQ(writeSettings(Settings{}),
            "# Snaggles's settings. Snaggles writes this file; the Settings window changes it.\n"
            "[general]\n"
            "region = automatic\n"
            "sync to display = automatic\n"
            "interlaced games = weave\n"
            "sound = on\n"
            "window size = 3\n"
            "window width = automatic\n"
            "window height = automatic\n"
            "full screen = off\n"
            "pixel shape = square\n"
            "interface size = medium\n"
            "pause in background = off\n"
            "state slot = 1\n"
            "[controls]\n"
            "mapping = automatic\n"
            "replay = off\n"
            "replay path =\n"
            "[input]\n"
            "port 1 = automatic\n"
            "port 2 = automatic\n"
            "[recording]\n"
            "record = off\n"
            "folder =\n"
            "[performance]\n"
            "picture thread = off\n"
            "sound thread = off\n"
            "gpu = off\n"
            "[disassembly]\n"
            "git repository = on\n"
            "commit each session = on\n"
            "ram = 1\n"
            "files = 10\n"
            "snapshots = 10\n"
            "buffer folder = automatic\n"
            "threads = automatic\n"
            "resume at = 50\n"
            "[stats window]\n"
            "attached = off\n"
            "x = automatic\n"
            "y = automatic\n"
            "in game x = automatic\n"
            "in game y = automatic\n"
            "collapsed = off\n"
            "[diagnostics]\n"
            "check lines = off\n"
            "compare gpu = off\n"
            "stop after = 0\n"
            "status lines = on\n"
            "[recent]\n");
  EXPECT_EQ(parseSettings(""), Settings{});
}

TEST(SnagglesSettings, AFileRoundTrips) {
  const Settings changed = everyChanged();
  const std::string text = writeSettings(changed);
  EXPECT_EQ(parseSettings(text), changed);
  EXPECT_NE(text.find("window size = 5\nwindow width = 1000.5\nwindow height = 700\nfull screen = on\n"
                      "pixel shape = tv\ninterface size = extra large\n"),
            std::string::npos);
  EXPECT_NE(text.find("ram = 1.5\n"), std::string::npos);
  EXPECT_NE(text.find("files = 0.25\n"), std::string::npos);
  EXPECT_NE(text.find("snapshots = 20.000000001\n"), std::string::npos);
  EXPECT_NE(text.find("folder = /recordings/with spaces\n"), std::string::npos);
  EXPECT_NE(text.find("[input]\nport 1 = none\nport 2 = multitap\n[recording]\n"), std::string::npos);
  EXPECT_NE(text.find("attached = on\nx = 12.5\ny = 40\nin game x = 300.25\nin game y = 8\ncollapsed = on\n"), std::string::npos);
  EXPECT_NE(text.find("game = /games/one.sfc\ndisassembly = /work/One Disasm\n"), std::string::npos);
  // Every value is the same with spaces around it and Windows line ends.
  std::string loose;
  for (const char c : text) {
    if (c == '=') {
      loose += "  =  ";
    } else if (c == '\n') {
      loose += " \r\n";
    } else {
      loose += c;
    }
  }
  EXPECT_EQ(parseSettings(loose), changed);
}

TEST(SnagglesSettings, ALineThatDoesNotReadLeavesTheDefault) {
  const Settings read = parseSettings(
      "[general]\n"
      "region = moon\n"
      "sync to display = sometimes\n"
      "interlaced games = comb\n"
      "sound = loud\n"
      "window size = 7\n"
      "window size = 0\n"
      "window width = wide\n"
      "window height = 0\n"
      "full screen = yes\n"
      "pixel shape = round\n"
      "interface size = huge\n"
      "pause in background = sometimes\n"
      "this line has no equals sign\n"
      "[controls]\n"
      "replay = maybe\n"
      "[input]\n"
      "port 1 = pad\n"
      "port 2 = Multitap\n"
      "[recording]\n"
      "record = yes\n"
      "[performance]\n"
      "gpu = 1\n"
      "[disassembly]\n"
      "ram = lots\n"
      "files = -1\n"
      "threads = 0\n"
      "resume at = 101\n"
      "[stats window]\n"
      "attached = sideways\n"
      "x = left\n"
      "in game y = up\n"
      "collapsed = maybe\n"
      "[diagnostics]\n"
      "stop after = soon\n"
      "[nowhere]\n"
      "region = pal\n"
      "[recent]\n"
      "game =\n"
      "film = /x.sfc\n");
  EXPECT_EQ(read, Settings{});
}

TEST(SnagglesSettings, TheWindowsSizeTheShapeAndTheInterfaceSizeAreReadAndWritten) {
  const Settings read = parseSettings(
      "[general]\n"
      "window size = 4\n"
      "window width = 812.5\n"
      "window height = 640\n"
      "full screen = on\n"
      "pixel shape = tv\n"
      "interface size = small\n");
  EXPECT_EQ(read.windowSize, 4u);
  ASSERT_TRUE(read.windowWidth.has_value());
  ASSERT_TRUE(read.windowHeight.has_value());
  EXPECT_EQ(*read.windowWidth, 812.5f);
  EXPECT_EQ(*read.windowHeight, 640.0f);
  EXPECT_TRUE(read.fullScreen);
  EXPECT_EQ(read.pixelShape, player::PixelShape::Television);
  EXPECT_EQ(read.interfaceSize, InterfaceSize::Small);
  // Each interface size is read as the file writes it, and is its factor.
  const std::vector<std::pair<std::string, InterfaceSize>> sizes{{"small", InterfaceSize::Small},
                                                                 {"medium", InterfaceSize::Medium},
                                                                 {"large", InterfaceSize::Large},
                                                                 {"extra large", InterfaceSize::ExtraLarge}};
  for (const auto& [name, size] : sizes) {
    Settings s;
    s.interfaceSize = size;
    EXPECT_NE(writeSettings(s).find("interface size = " + name + "\n"), std::string::npos) << name;
    EXPECT_EQ(parseSettings("[general]\ninterface size = " + name + "\n").interfaceSize, size) << name;
  }
  EXPECT_EQ(interfaceFactor(InterfaceSize::Small), 0.8f);
  EXPECT_EQ(interfaceFactor(InterfaceSize::Medium), 1.0f);
  EXPECT_EQ(interfaceFactor(InterfaceSize::Large), 1.25f);
  EXPECT_EQ(interfaceFactor(InterfaceSize::ExtraLarge), 1.5f);
  // A size stands on both sides or not at all, read or written.
  const Settings one = parseSettings("[general]\nwindow width = 900\n");
  EXPECT_FALSE(one.windowWidth.has_value());
  EXPECT_FALSE(one.windowHeight.has_value());
  Settings half;
  half.windowHeight = 500.0f;
  EXPECT_NE(writeSettings(half).find("window width = automatic\nwindow height = automatic\n"), std::string::npos);
  // `automatic` puts a side back.
  EXPECT_FALSE(parseSettings("[general]\nwindow width = 900\nwindow height = 600\nwindow width = automatic\n")
                   .windowWidth.has_value());
  // The size, full screen, the shape and the interface size each change only
  // themselves.
  Settings before;
  Settings after = before;
  after.pixelShape = player::PixelShape::Television;
  Launch none;
  Settings saved;
  takeChanges(saved, none, before, after);
  Settings expected;
  expected.pixelShape = player::PixelShape::Television;
  EXPECT_EQ(saved, expected);
  EXPECT_EQ(runOptionsFor(after, "g.sfc", std::nullopt).scale, runOptionsFor(before, "g.sfc", std::nullopt).scale);
}

TEST(SnagglesSettings, AScaleOnTheCommandLineReplacesAKeptSize) {
  Settings saved;
  saved.windowSize = 3;
  saved.windowWidth = 900.0f;
  saved.windowHeight = 700.0f;
  Launch launch = launchOf(commandLine({"game.sfc", "--scale", "2"}));
  const Settings shown = overlay(saved, launch);
  EXPECT_EQ(shown.windowSize, 2u);
  EXPECT_FALSE(shown.windowWidth.has_value()) << "the launch's first game opens at the preset";
  EXPECT_FALSE(shown.windowHeight.has_value());
  EXPECT_EQ(applyCommandLine(shown, commandLine({"game.sfc", "--scale", "2"})).scale, 2u);
  // Nothing of it is written while the launch's option stands.
  EXPECT_EQ(writeSettings(saved).find("window size = 2"), std::string::npos);
  EXPECT_NE(writeSettings(saved).find("window width = 900\nwindow height = 700\n"), std::string::npos);
  // A preset the person chooses is theirs, and clears the kept size.
  Settings chosen = shown;
  chosen.windowSize = 4;
  takeChanges(saved, launch, shown, chosen);
  EXPECT_EQ(saved.windowSize, 4u);
  EXPECT_FALSE(saved.windowWidth.has_value());
  EXPECT_FALSE(saved.windowHeight.has_value());
  EXPECT_TRUE(launch.given.empty());
  // Without the option the kept size stands over the preset.
  Settings kept;
  kept.windowWidth = 900.0f;
  kept.windowHeight = 700.0f;
  const Settings plain = overlay(kept, launchOf(commandLine({"game.sfc", "--mute"})));
  EXPECT_EQ(plain.windowWidth, std::optional<float>(900.0f));
}

// The slot Save State and Load State work, 1 to 10, 1 by default; a value outside
// them, or one that does not read, keeps 1. It is never a launch option.
TEST(SnagglesSettings, TheStateSlotIsReadAndWritten) {
  EXPECT_EQ(Settings{}.stateSlot, 1u);
  EXPECT_EQ(parseSettings("[general]\nstate slot = 10\n").stateSlot, 10u);
  EXPECT_EQ(parseSettings("[general]\nstate slot = 4\n").stateSlot, 4u);
  for (const char* value : {"0", "11", "two", "-3", ""}) {
    EXPECT_EQ(parseSettings(std::string("[general]\nstate slot = ") + value + "\n").stateSlot, 1u) << value;
  }
  Settings s;
  s.stateSlot = 6;
  const std::string written = writeSettings(s);
  EXPECT_NE(written.find("pause in background = off\nstate slot = 6\n[controls]\n"), std::string::npos) << written;
  EXPECT_EQ(parseSettings(written).stateSlot, 6u);
  EXPECT_EQ(parseSettings("[controls]\nstate slot = 6\n").stateSlot, 1u) << "a line of [general]";
}

TEST(SnagglesSettings, ThePortKindsAreReadAndWritten) {
  // Each kind on each port, read as the file writes it.
  const std::vector<std::pair<std::string, player::PortSetting>> kinds{
      {"automatic", player::PortSetting::Automatic},
      {"controller", player::PortSetting::Controller},
      {"multitap", player::PortSetting::Multitap},
      {"none", player::PortSetting::None}};
  for (const auto& [name, kind] : kinds) {
    Settings s;
    s.ports[1] = kind;
    EXPECT_NE(writeSettings(s).find("[input]\nport 1 = automatic\nport 2 = " + name + "\n"), std::string::npos)
        << name;
    const Settings read = parseSettings("[input]\nport 1 = " + name + "\n");
    EXPECT_EQ(read.ports[0], kind) << name;
    EXPECT_EQ(read.ports[1], player::PortSetting::Automatic) << name;
  }
  // The lines belong to `[input]`.
  EXPECT_EQ(parseSettings("[controls]\nport 2 = multitap\n").ports[1], player::PortSetting::Automatic);

  // A port's kind changes only itself.
  Settings before;
  Settings after = before;
  after.ports[0] = player::PortSetting::Controller;
  Launch none;
  Settings saved;
  takeChanges(saved, none, before, after);
  Settings expected;
  expected.ports[0] = player::PortSetting::Controller;
  EXPECT_EQ(saved, expected);

  // The command line's port is shown and run with, never written, and stands while
  // the person changes the other port.
  const player::CommandLine line = commandLine({"game.sfc", "--port2", "multitap"});
  Launch launch = launchOf(line);
  EXPECT_EQ(launch.given, std::vector<Setting>{Setting::Port2});
  Settings kept;
  const Settings shown = overlay(kept, launch);
  EXPECT_EQ(shown.ports[1], player::PortSetting::Multitap);
  EXPECT_EQ(applyCommandLine(shown, line).ports[1], player::PortSetting::Multitap);
  EXPECT_NE(writeSettings(kept).find("port 2 = automatic\n"), std::string::npos);
  Settings changed = shown;
  changed.ports[0] = player::PortSetting::None;
  takeChanges(kept, launch, shown, changed);
  EXPECT_EQ(kept.ports[0], player::PortSetting::None);
  EXPECT_EQ(kept.ports[1], player::PortSetting::Automatic);
  EXPECT_EQ(launch.given, std::vector<Setting>{Setting::Port2});
  EXPECT_EQ(overlay(kept, launch).ports[1], player::PortSetting::Multitap);
  // Changing the command line's port makes it the person's.
  Settings chosen = overlay(kept, launch);
  chosen.ports[1] = player::PortSetting::Controller;
  takeChanges(kept, launch, overlay(kept, launch), chosen);
  EXPECT_EQ(kept.ports[1], player::PortSetting::Controller);
  EXPECT_TRUE(launch.given.empty());
}

TEST(SnagglesSettings, TheRunOptionsFollowTheSettings) {
  const Settings s = everyChanged();
  const player::RunOptions o = runOptionsFor(s, "/games/two.sfc", std::nullopt);
  EXPECT_EQ(o.image, "/games/two.sfc");
  EXPECT_EQ(o.outDir, "/recordings/with spaces");
  EXPECT_EQ(o.inputPath, "");
  EXPECT_EQ(o.inputDir, "/runs/inputs");
  EXPECT_EQ(o.configPath, "/maps/mine.snagpad");
  EXPECT_EQ(o.ports[0], player::PortSetting::None);
  EXPECT_EQ(o.ports[1], player::PortSetting::Multitap);
  EXPECT_EQ(o.regionName, "pal");
  EXPECT_EQ(o.vsync, player::Vsync::Off);
  EXPECT_EQ(o.interlace, player::Interlace::Bob);
  EXPECT_TRUE(o.apuThread);
  EXPECT_TRUE(o.ppuThread);
  EXPECT_TRUE(o.ppuVerify);
  EXPECT_TRUE(o.gpuPpu);
  EXPECT_TRUE(o.gpuVerify);
  EXPECT_EQ(o.seconds, 90u);
  EXPECT_EQ(o.scale, 5u);
  EXPECT_TRUE(o.quiet);
  EXPECT_TRUE(o.mute);
  EXPECT_EQ(o.disasmDir, "");
  EXPECT_EQ(o.liveOptions.bufferDirectory, "/scratch/buffer");
  EXPECT_EQ(o.liveOptions.memoryBytes, 1'500'000'000u);
  EXPECT_EQ(o.liveOptions.diskBytes, 250'000'000u);
  EXPECT_EQ(o.liveOptions.snapshotBytes, 20'000'000'001u);
  EXPECT_EQ(o.liveOptions.threads, 6u);
  EXPECT_EQ(o.liveOptions.pause.resumePercent, 75u);

  // A replay named outright; a recording with no folder records nothing; comparing
  // the GPU's picture draws on the GPU.
  Settings other;
  other.replay = Replay::Script;
  other.replayPath = "/runs/one.snaginput";
  other.record = true;
  other.compareGpu = true;
  const player::RunOptions p = runOptionsFor(other, "g.sfc", std::nullopt);
  EXPECT_EQ(p.inputPath, "/runs/one.snaginput");
  EXPECT_EQ(p.inputDir, "");
  EXPECT_EQ(p.outDir, "");
  EXPECT_TRUE(p.gpuPpu);
  EXPECT_TRUE(p.gpuVerify);
}

TEST(SnagglesSettings, ADisassemblysTreeIsItsFolderWithBothThreads) {
  const player::RunOptions o = runOptionsFor(Settings{}, "/work/One Disasm/one.sfc", "/work/One Disasm");
  EXPECT_EQ(o.disasmDir, "/work/One Disasm");
  EXPECT_TRUE(o.apuThread);
  EXPECT_TRUE(o.ppuThread);
  EXPECT_EQ(o.liveOptions.bufferDirectory, "");
}

TEST(SnagglesSettings, EveryGameRunsOnItsOwnThread) {
  // Whatever the settings say, with a disassembly and without.
  EXPECT_TRUE(runOptionsFor(Settings{}, "game.sfc", std::nullopt).emulationThread);
  EXPECT_TRUE(runOptionsFor(everyChanged(), "game.sfc", std::nullopt).emulationThread);
  EXPECT_TRUE(runOptionsFor(Settings{}, "/work/One Disasm/one.sfc", "/work/One Disasm").emulationThread);

  // The launch's first game too, whether or not the command line gave the option.
  EXPECT_TRUE(applyCommandLine(Settings{}, commandLine({"game.sfc"})).emulationThread);
  EXPECT_TRUE(applyCommandLine(Settings{}, commandLine({"game.sfc", "--disasm", "/tree"})).emulationThread);
  const player::CommandLine given = commandLine({"game.sfc", "--emulation-thread", "--scale", "2"});
  EXPECT_TRUE(given.options.emulationThread);
  EXPECT_TRUE(applyCommandLine(Settings{}, given).emulationThread);

  // The option is no setting: the launch gave the window's size alone, and the
  // file has no line for it.
  const Launch launch = launchOf(given);
  EXPECT_EQ(launch.given, std::vector<Setting>{Setting::WindowSize});
  EXPECT_EQ(writeSettings(overlay(everyChanged(), launch)).find("emulation"), std::string::npos);
}

TEST(SnagglesSettings, TheCommandLineOverridesAndIsNotWritten) {
  const Settings saved = everyChanged();
  const player::CommandLine line =
      commandLine({"game.sfc", "--scale", "2", "--region", "ntsc", "--input", "a.snaginput", "--out", "/rec",
                   "--seconds", "5", "--vsync", "on", "--interlace", "off", "--config", "pad.snagpad", "--quiet",
                   "--mute", "--apu-thread", "--ppu-thread", "--ppu-verify", "--gpu-ppu", "--gpu-verify",
                   "--unthrottled", "--disasm", "/tree", "--disasm-buffer-memory", "2", "--disasm-buffer-disk", "3",
                   "--disasm-snapshot-disk", "4", "--disasm-buffer-dir", "/buf", "--disasm-threads", "3",
                   "--disasm-resume-at", "20"});
  const Launch launch = launchOf(line);
  // `--out` gives two settings, the record switch and its folder; `--unthrottled` and
  // `--disasm` give none.
  EXPECT_EQ(launch.given.size(), 22u);
  Settings shown = overlay(Settings{}, launch);
  EXPECT_EQ(shown.windowSize, 2u);
  EXPECT_EQ(shown.region, "ntsc");
  EXPECT_EQ(shown.replay, Replay::Script);
  EXPECT_EQ(shown.replayPath, "a.snaginput");
  EXPECT_TRUE(shown.record);
  EXPECT_EQ(shown.recordFolder, "/rec");
  EXPECT_EQ(shown.stopAfter, 5u);
  EXPECT_EQ(shown.vsync, player::Vsync::On);
  EXPECT_EQ(shown.interlace, player::Interlace::Off);
  EXPECT_EQ(shown.mapping, "pad.snagpad");
  EXPECT_FALSE(shown.statusLines);
  EXPECT_FALSE(shown.sound);
  EXPECT_TRUE(shown.soundThread);
  EXPECT_TRUE(shown.pictureThread);
  EXPECT_TRUE(shown.checkLines);
  EXPECT_TRUE(shown.gpu);
  EXPECT_TRUE(shown.compareGpu);
  EXPECT_EQ(shown.ram, 2'000'000'000u);
  EXPECT_EQ(shown.files, 3'000'000'000u);
  EXPECT_EQ(shown.snapshots, 4'000'000'000u);
  EXPECT_EQ(shown.bufferFolder, "/buf");
  EXPECT_EQ(shown.threads, 3u);
  EXPECT_EQ(shown.resumeAt, 20u);

  // What the command line did not give is the saved setting's, and the file
  // written is the saved settings alone.
  const Launch some = launchOf(commandLine({"game.sfc", "--scale", "2", "--mute"}));
  shown = overlay(saved, some);
  EXPECT_EQ(shown.windowSize, 2u);
  EXPECT_TRUE(!shown.sound);
  EXPECT_EQ(shown.region, "pal");
  EXPECT_EQ(shown.recent, saved.recent);
  EXPECT_EQ(writeSettings(saved), writeSettings(everyChanged()));

  // The launch's first game runs under them, with --unthrottled and --disasm as given.
  const player::RunOptions first = applyCommandLine(overlay(Settings{}, launch), line);
  EXPECT_EQ(first.image, "game.sfc");
  EXPECT_TRUE(first.unthrottled);
  EXPECT_EQ(first.disasmDir, "/tree");
  EXPECT_EQ(first.scale, 2u);
  EXPECT_EQ(first.liveOptions.threads, 3u);
  EXPECT_FALSE(applyCommandLine(Settings{}, commandLine({"game.sfc"})).unthrottled);
}

TEST(SnagglesSettings, ThePersonsChangeToAnOverriddenValueIsWritten) {
  Settings saved;
  Launch launch = launchOf(commandLine({"game.sfc", "--scale", "2", "--mute"}));
  const Settings before = overlay(saved, launch);
  Settings after = before;
  after.windowSize = 4;  // given on the command line, now the person's
  after.region = "pal";  // not given
  takeChanges(saved, launch, before, after);
  EXPECT_EQ(saved.windowSize, 4u);
  EXPECT_EQ(saved.region, "pal");
  EXPECT_TRUE(saved.sound);  // still the command line's, and not written
  ASSERT_EQ(launch.given.size(), 1u);
  EXPECT_EQ(launch.given.front(), Setting::Sound);
  const Settings shown = overlay(saved, launch);
  EXPECT_EQ(shown.windowSize, 4u);
  EXPECT_FALSE(shown.sound);
  // A replay's mode and its path are one setting.
  Settings replayed = after;
  replayed.replayPath = "/elsewhere";
  takeChanges(saved, launch, after, replayed);
  EXPECT_EQ(saved.replayPath, "/elsewhere");
}

TEST(SnagglesSettings, RecentKeepsTenNewestFirstWithoutDuplicates) {
  std::vector<Recent> recent;
  for (int i = 0; i < 12; ++i) {
    addRecent(recent, Recent{.kind = Recent::Kind::Game, .path = "/g/" + std::to_string(i) + ".sfc"});
  }
  ASSERT_EQ(recent.size(), kRecentMost);
  EXPECT_EQ(recent.front().path, "/g/11.sfc");
  EXPECT_EQ(recent.back().path, "/g/2.sfc");
  addRecent(recent, Recent{.kind = Recent::Kind::Game, .path = "/g/5.sfc"});
  ASSERT_EQ(recent.size(), kRecentMost);
  EXPECT_EQ(recent.front().path, "/g/5.sfc");
  EXPECT_EQ(std::count_if(recent.begin(), recent.end(), [](const Recent& r) { return r.path == "/g/5.sfc"; }), 1);
  EXPECT_EQ(recent[1].path, "/g/11.sfc");
  // A file of more than ten keeps the first ten; a cleared list writes none.
  Settings s;
  s.recent = recent;
  std::string text = writeSettings(s) + "game = /g/extra.sfc\n";
  EXPECT_EQ(parseSettings(text).recent, recent);
  s.recent.clear();
  text = writeSettings(s);
  EXPECT_EQ(text.substr(text.size() - 9u), "[recent]\n");
}

TEST(SnagglesSettings, SizesAreWrittenAsTheFlagsReadThem) {
  EXPECT_EQ(gigabytes(1'000'000'000u), "1");
  EXPECT_EQ(gigabytes(500'000'000u), "0.5");
  EXPECT_EQ(gigabytes(1'250'000'000u), "1.25");
  EXPECT_EQ(gigabytes(1u), "0.000000001");
  EXPECT_EQ(gigabytes(0u), "0");
  EXPECT_EQ(gigabytes(64'000'000'000u), "64");
}

}  // namespace
}  // namespace snaggletooth::snaggles
