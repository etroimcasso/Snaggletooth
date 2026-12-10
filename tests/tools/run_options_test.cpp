// The command line a game is run from: every option read into its value and
// named as given, the options one turns on through another, the two answers
// that print and exit, and each refusal's text and exit code, in the order the
// checks are made.

#include <array>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "gtest/gtest.h"
#include "player/run_options.h"

namespace snaggletooth::player {
namespace {

using Parsed = std::variant<CommandLine, Request, Refusal>;

Parsed parse(std::vector<std::string> arguments, ImagePolicy images = ImagePolicy::Required) {
  return parseCommandLine(arguments, "snes_player", images);
}

// The options of a command line that runs, failing the case where it does not.
CommandLine run(std::vector<std::string> arguments, ImagePolicy images = ImagePolicy::Required) {
  const Parsed parsed = parse(std::move(arguments), images);
  if (const Refusal* refusal = std::get_if<Refusal>(&parsed)) {
    ADD_FAILURE() << "refused: " << refusal->text;
    return {};
  }
  if (std::get_if<Request>(&parsed) != nullptr) {
    ADD_FAILURE() << "answered a request";
    return {};
  }
  return std::get<CommandLine>(parsed);
}

// The refusal of a command line, failing the case where it runs.
Refusal refused(std::vector<std::string> arguments, ImagePolicy images = ImagePolicy::Required) {
  const Parsed parsed = parse(std::move(arguments), images);
  if (const Refusal* refusal = std::get_if<Refusal>(&parsed)) return *refusal;
  ADD_FAILURE() << "not refused";
  return {};
}

// The option list snes_player prints before what was wrong.
const std::string kUsage =
    "usage: snes_player <image> [options]\n"
    "\n"
    "  --out <directory>           record the run there, named after the game: a video of\n"
    "                              every frame, the sound, a timing table, and a script\n"
    "                              that replays it\n"
    "  --seconds N                 quit after N seconds of game time\n"
    "  --scale N                   how big the window is, in multiples of the picture\n"
    "                              (default 3)\n"
    "  --input <script>            play back a recorded run instead of reading the controls\n"
    "  --input-dir <directory>     the same, using the script in there named after the game\n"
    "                              (or default.snaginput if there isn't one)\n"
    "  --config <file>             use your own controller mapping (--default-config shows\n"
    "                              the format)\n"
    "  --port1 automatic|controller|multitap|none\n"
    "                              what is in controller port 1: a controller while something\n"
    "                              drives it (default), a controller always, a multitap with\n"
    "                              four sockets, or nothing\n"
    "  --port2 automatic|controller|multitap|none\n"
    "                              the same for port 2\n"
    "  --region ntsc|pal           pick the console's region when the game doesn't say\n"
    "  --vsync on|off|auto         sync to the display, run at the console's own rate, or let\n"
    "                              the player choose based on your display (default auto)\n"
    "  --unthrottled               run as fast as the machine can go, with no pacing or vsync;\n"
    "                              the window shows the frame current at each refresh\n"
    "  --interlace weave|bob|off   how to show interlaced games (default weave)\n"
    "  --apu-thread                run the sound chip on its own thread; only where\n"
    "                              --ppu-thread alone cannot hold full speed\n"
    "  --ppu-thread                draw the picture on its own thread\n"
    "  --emulation-thread          run the machine on its own thread, so the game plays on\n"
    "                              while the system holds the window's\n"
    "  --ppu-verify                draw every line and check it against the frame before;\n"
    "                              for proving a run, not for playing one\n"
    "  --gpu-ppu                   draw the picture on the GPU with the core's own shader\n"
    "  --gpu-verify                draw every frame on the GPU and on the CPU and compare\n"
    "                              them; for proving a run, not for playing one\n"
    "  --disasm <directory>        disassemble the game as you play it, into a tree there; turns\n"
    "                              --apu-thread and --ppu-thread on\n"
    "  --disasm-buffer-memory <GB> the most RAM the disassembly's buffer takes (default 1)\n"
    "  --disasm-buffer-disk <GB>   the most its files hold (default 10)\n"
    "  --disasm-snapshot-disk <GB> the most the snapshot files hold (default 10)\n"
    "  --disasm-buffer-dir <directory>\n"
    "                              the directory those files go in, used as given (default:\n"
    "                              buffer under the --disasm directory)\n"
    "  --disasm-threads <n>        the threads that check the game's instructions (default: two\n"
    "                              fewer than this computer's cores)\n"
    "  --disasm-resume-at <percent>\n"
    "                              when the buffer fills and the game stops, how far it drains\n"
    "                              before the game resumes, and how far its RAM is written to\n"
    "                              files once RAM passes its ceiling (default 50)\n"
    "  --mute                      don't play the sound\n"
    "  --quiet                     don't print the run's status lines\n"
    "  --default-config            print the built-in controller mapping and exit\n"
    "  --user-files                print where the player keeps its files and exit\n"
    "\n";

// The option list and what was wrong, as a malformed command line prints them.
std::string usageWith(const std::string& why) { return kUsage + "snes_player: " + why + "\n"; }

}  // namespace

TEST(PlayerOptions, AnImageAloneTakesEveryDefault) {
  const CommandLine line = run({"game.sfc"});
  const RunOptions& o = line.options;
  EXPECT_EQ(o.image, "game.sfc");
  EXPECT_TRUE(line.given.empty());
  EXPECT_EQ(o.scale, 3u);
  EXPECT_EQ(o.seconds, 0u);
  EXPECT_EQ(o.vsync, Vsync::Auto);
  EXPECT_EQ(o.interlace, Interlace::Weave);
  EXPECT_FALSE(o.unthrottled);
  EXPECT_FALSE(o.apuThread);
  EXPECT_FALSE(o.ppuThread);
  EXPECT_FALSE(o.gpuPpu);
  EXPECT_FALSE(o.mute);
  EXPECT_FALSE(o.quiet);
  EXPECT_TRUE(o.disasmDir.empty());
  EXPECT_EQ(o.liveOptions.memoryBytes, 1'000'000'000u);
  EXPECT_EQ(o.liveOptions.diskBytes, 10'000'000'000u);
  EXPECT_EQ(o.liveOptions.snapshotBytes, 10'000'000'000u);
  EXPECT_EQ(o.liveOptions.threads, 0u);
  EXPECT_EQ(o.liveOptions.pause.resumePercent, 50u);
}

TEST(PlayerOptions, EveryOptionIsReadIntoItsValueAndNamedAsGiven) {
  const CommandLine line =
      run({"--out",         "rec",        "--seconds",    "20",       "--scale",       "4",      "--input",
           "run.snaginput", "--config",   "mine.snagpad", "--region", "pal",           "--vsync", "off",
           "--unthrottled", "--interlace", "bob",         "--apu-thread", "--ppu-thread", "--ppu-verify",
           "--gpu-ppu",     "--mute",     "--quiet",      "--disasm", "tree",          "--disasm-buffer-memory",
           "0.5",           "--disasm-buffer-disk", "2",  "--disasm-snapshot-disk", "3", "--disasm-buffer-dir",
           "buf",           "--disasm-threads", "6",      "--disasm-resume-at", "75",  "game.sfc"});
  const RunOptions& o = line.options;
  EXPECT_EQ(o.image, "game.sfc");
  EXPECT_EQ(o.outDir, "rec");
  EXPECT_EQ(o.seconds, 20u);
  EXPECT_EQ(o.scale, 4u);
  EXPECT_EQ(o.inputPath, "run.snaginput");
  EXPECT_EQ(o.configPath, "mine.snagpad");
  EXPECT_EQ(o.regionName, "pal");
  EXPECT_EQ(o.vsync, Vsync::Off);
  EXPECT_TRUE(o.unthrottled);
  EXPECT_EQ(o.interlace, Interlace::Bob);
  EXPECT_TRUE(o.apuThread);
  EXPECT_TRUE(o.ppuThread);
  EXPECT_TRUE(o.ppuVerify);
  EXPECT_TRUE(o.gpuPpu);
  EXPECT_FALSE(o.gpuVerify);
  EXPECT_TRUE(o.mute);
  EXPECT_TRUE(o.quiet);
  EXPECT_EQ(o.disasmDir, "tree");
  EXPECT_EQ(o.liveOptions.memoryBytes, 500'000'000u);
  EXPECT_EQ(o.liveOptions.diskBytes, 2'000'000'000u);
  EXPECT_EQ(o.liveOptions.snapshotBytes, 3'000'000'000u);
  EXPECT_EQ(o.liveOptions.bufferDirectory, "buf");
  EXPECT_EQ(o.liveOptions.threads, 6u);
  EXPECT_EQ(o.liveOptions.pause.resumePercent, 75u);
  const std::vector<Given> given{Given::Out,          Given::Seconds,          Given::Scale,
                                 Given::Input,        Given::Config,           Given::Region,
                                 Given::Vsync,        Given::Unthrottled,      Given::Interlace,
                                 Given::ApuThread,    Given::PpuThread,        Given::PpuVerify,
                                 Given::GpuPpu,       Given::Mute,             Given::Quiet,
                                 Given::Disasm,       Given::DisasmBufferMemory, Given::DisasmBufferDisk,
                                 Given::DisasmSnapshotDisk, Given::DisasmBufferDir, Given::DisasmThreads,
                                 Given::DisasmResumeAt};
  EXPECT_EQ(line.given, given);
}

TEST(PlayerOptions, AnOptionGivenTwiceTakesTheLastValueAndIsNamedOnce) {
  const CommandLine line = run({"--scale", "2", "--input-dir", "inputs", "game.sfc", "--scale", "5", "--vsync", "on",
                                "--interlace", "off"});
  EXPECT_EQ(line.options.scale, 5u);
  EXPECT_EQ(line.options.inputDir, "inputs");
  EXPECT_EQ(line.options.vsync, Vsync::On);
  EXPECT_EQ(line.options.interlace, Interlace::Off);
  EXPECT_EQ(line.given, (std::vector<Given>{Given::Scale, Given::InputDir, Given::Vsync, Given::Interlace}));
}

TEST(PlayerOptions, OneOptionTurnsOthersOnWithoutNamingThem) {
  const CommandLine verify = run({"game.sfc", "--gpu-verify"});
  EXPECT_TRUE(verify.options.gpuPpu);
  EXPECT_TRUE(verify.options.gpuVerify);
  EXPECT_EQ(verify.given, std::vector<Given>{Given::GpuVerify});

  const CommandLine disasm = run({"game.sfc", "--disasm", "tree"});
  EXPECT_TRUE(disasm.options.apuThread);
  EXPECT_TRUE(disasm.options.ppuThread);
  EXPECT_EQ(disasm.given, std::vector<Given>{Given::Disasm});

  EXPECT_EQ(run({"game.sfc", "--scale", "0"}).options.scale, 1u) << "a scale of 0 reads as 1";
}

TEST(PlayerOptions, TheEmulationThreadIsOffUnlessGiven) {
  // Nothing else turns it on: not an image alone, not the machine's two threads,
  // not the GPU, not a disassembly, which turns those two threads on.
  EXPECT_FALSE(run({"game.sfc"}).options.emulationThread);
  EXPECT_FALSE(run({"game.sfc", "--apu-thread", "--ppu-thread", "--gpu-ppu", "--unthrottled"}).options.emulationThread);
  const CommandLine disasm = run({"game.sfc", "--disasm", "tree"});
  EXPECT_FALSE(disasm.options.emulationThread);
  EXPECT_TRUE(disasm.options.ppuThread);

  // Given, it is on and named, and it changes no other option.
  const CommandLine given = run({"game.sfc", "--emulation-thread"});
  EXPECT_TRUE(given.options.emulationThread);
  EXPECT_EQ(given.given, std::vector<Given>{Given::EmulationThread});
  EXPECT_FALSE(given.options.apuThread);
  EXPECT_FALSE(given.options.ppuThread);
  EXPECT_FALSE(given.options.gpuPpu);
  EXPECT_FALSE(given.options.unthrottled);
  EXPECT_EQ(given.options.vsync, Vsync::Auto);

  // It is given beside any other option, twice as once.
  const CommandLine beside = run({"--emulation-thread", "game.sfc", "--disasm", "tree", "--gpu-ppu", "--seconds", "5",
                                  "--emulation-thread", "--input", "run.snaginput", "--out", "rec", "--unthrottled"});
  EXPECT_TRUE(beside.options.emulationThread);
  EXPECT_TRUE(beside.options.gpuPpu);
  EXPECT_TRUE(beside.options.unthrottled);
  EXPECT_EQ(beside.options.disasmDir, "tree");
  EXPECT_EQ(beside.given, (std::vector<Given>{Given::EmulationThread, Given::Disasm, Given::GpuPpu, Given::Seconds,
                                              Given::Input, Given::Out, Given::Unthrottled}));

  // The option list says what it is for, after the picture's thread.
  const Refusal misspelled = refused({"game.sfc", "--emulation-threads"});
  EXPECT_EQ(misspelled.code, 2);
  EXPECT_NE(misspelled.text.find("  --ppu-thread                draw the picture on its own thread\n"
                              "  --emulation-thread          run the machine on its own thread, so the game plays on\n"
                              "                              while the system holds the window's\n"
                              "  --ppu-verify "),
            std::string::npos);
  EXPECT_NE(misspelled.text.find("snes_player: `--emulation-threads` is not an option\n"), std::string::npos);
}

TEST(PlayerOptions, ThePortKindsAreReadAndDefaultToAutomatic) {
  const std::array<PortSetting, 2> automatic{PortSetting::Automatic, PortSetting::Automatic};
  EXPECT_EQ(run({"game.sfc"}).options.ports, automatic);
  EXPECT_EQ(run({"game.sfc", "--disasm", "tree", "--gpu-ppu"}).options.ports, automatic) << "nothing else sets them";

  const CommandLine both = run({"--port2", "multitap", "game.sfc", "--port1", "none"});
  EXPECT_EQ(both.options.ports, (std::array<PortSetting, 2>{PortSetting::None, PortSetting::Multitap}));
  EXPECT_EQ(both.given, (std::vector<Given>{Given::Port2, Given::Port1}));

  const std::pair<std::string, PortSetting> kinds[] = {
      {"automatic", PortSetting::Automatic},
      {"controller", PortSetting::Controller},
      {"multitap", PortSetting::Multitap},
      {"none", PortSetting::None},
  };
  for (const auto& [word, kind] : kinds) {
    const CommandLine one = run({"game.sfc", "--port1", word});
    EXPECT_EQ(one.options.ports, (std::array<PortSetting, 2>{kind, PortSetting::Automatic})) << word;
    EXPECT_EQ(one.given, std::vector<Given>{Given::Port1}) << word;
    const CommandLine two = run({"game.sfc", "--port2", word, "--port2", word});
    EXPECT_EQ(two.options.ports, (std::array<PortSetting, 2>{PortSetting::Automatic, kind})) << word;
    EXPECT_EQ(two.given, std::vector<Given>{Given::Port2}) << word << ": named once";
  }
  EXPECT_EQ(run({"game.sfc", "--port1", "multitap", "--port1", "controller"}).options.ports[0],
            PortSetting::Controller)
      << "the last value given";
}

TEST(PlayerOptions, APortKindWithARecordedRunIsRefused) {
  for (const std::string flag : {"--input", "--input-dir"}) {
    const Refusal one = refused({"game.sfc", "--port1", "multitap", flag, "a"});
    EXPECT_EQ(one.text, "--port1 names what is in a port, and a recorded run says that itself; give one or the other\n")
        << flag;
    EXPECT_EQ(one.code, 2) << flag;
    const Refusal two = refused({flag, "a", "game.sfc", "--port2", "automatic", "--port1", "none"});
    EXPECT_EQ(two.text, "--port2 names what is in a port, and a recorded run says that itself; give one or the other\n")
        << flag << ": the first given is named, an automatic port included";
  }
  // The check is made last, after the two recorded runs.
  EXPECT_EQ(refused({"game.sfc", "--port1", "none", "--input", "a", "--input-dir", "b"}).text,
            "--input and --input-dir both name a recorded run; give one\n");
  EXPECT_EQ(refused({"game.sfc", "--port1", "none", "--input", "a", "--disasm-threads", "2"}).text,
            "--disasm-threads sets the disassembly's threads; it has nothing to do without --disasm\n");
}

TEST(PlayerOptions, TheTwoPrintingOptionsAnswerAsSoonAsTheyAreRead) {
  const Parsed config = parse({"--default-config"});
  ASSERT_TRUE(std::holds_alternative<Request>(config));
  EXPECT_EQ(std::get<Request>(config), Request::PrintDefaultConfig);
  const Parsed files = parse({"--user-files"});
  ASSERT_TRUE(std::holds_alternative<Request>(files));
  EXPECT_EQ(std::get<Request>(files), Request::PrintUserFiles);
  // Whatever follows is not read, a malformed option included.
  const Parsed after = parse({"game.sfc", "--user-files", "--region", "moon"});
  ASSERT_TRUE(std::holds_alternative<Request>(after));
  EXPECT_EQ(std::get<Request>(after), Request::PrintUserFiles);
  // Whatever comes before is read, and refuses first.
  const Refusal before = refused({"--region", "moon", "--default-config"});
  EXPECT_EQ(before.text, usageWith("--region is ntsc or pal, not `moon`"));
}

TEST(PlayerOptions, AMissingImageIsRefusedWithTheOptionList) {
  const Refusal refusal = refused({"--mute"});
  EXPECT_EQ(refusal.text, usageWith("no image: give the cartridge to play"));
  EXPECT_EQ(refusal.code, 2);
}

TEST(PlayerOptions, AnOptionalImageMayBeLeftOut) {
  const CommandLine line = run({"--mute"}, ImagePolicy::Optional);
  EXPECT_TRUE(line.options.image.empty());
  EXPECT_TRUE(line.options.mute);
  EXPECT_EQ(run({"game.sfc"}, ImagePolicy::Optional).options.image, "game.sfc");
}

TEST(PlayerOptions, AnOptionalImagesOptionListSaysSo) {
  const Parsed parsed = parseCommandLine(std::vector<std::string>{"--scale"}, "snaggles", ImagePolicy::Optional);
  ASSERT_TRUE(std::holds_alternative<Refusal>(parsed));
  const Refusal& refusal = std::get<Refusal>(parsed);
  const std::string head =
      "usage: snaggles [<image> | <disassembly folder>] [options]\n"
      "\n"
      "Opens the game, or the disassembly in the folder, as it starts; with neither, it\n"
      "opens with no game.\n"
      "\n"
      "  --out <directory> ";
  EXPECT_EQ(refusal.text.substr(0, head.size()), head);
  // The options after the head are snes_player's, and what was wrong comes last.
  const std::string options = kUsage.substr(kUsage.find("\n\n") + 2u);
  EXPECT_NE(refusal.text.find(options), std::string::npos);
  EXPECT_EQ(refusal.text.substr(refusal.text.size() - 32u), "snaggles: --scale needs a value\n");
  EXPECT_EQ(refusal.code, 2);
}

TEST(PlayerOptions, EachMalformedOptionIsRefusedWithWhatWasWrong) {
  const std::vector<std::pair<std::vector<std::string>, std::string>> cases{
      {{"game.sfc", "--out"}, "--out needs a value"},
      {{"game.sfc", "--seconds"}, "--seconds needs a value"},
      {{"game.sfc", "--disasm-threads"}, "--disasm-threads needs a value"},
      {{"game.sfc", "--seconds", "soon"}, "--seconds needs a number"},
      {{"game.sfc", "--scale", "big"}, "--scale needs a number"},
      {{"game.sfc", "--region", "jp"}, "--region is ntsc or pal, not `jp`"},
      {{"game.sfc", "--vsync", "maybe"}, "--vsync is on, off or auto, not `maybe`"},
      {{"game.sfc", "--interlace", "comb"}, "--interlace is weave, bob or off"},
      {{"game.sfc", "--port1"}, "--port1 needs a value"},
      {{"game.sfc", "--port2", "tap"}, "--port2 is automatic, controller, multitap or none, not `tap`"},
      {{"game.sfc", "--port1", "Multitap"}, "--port1 is automatic, controller, multitap or none, not `Multitap`"},
      {{"game.sfc", "--disasm-buffer-memory", "lots"}, "--disasm-buffer-memory needs a size in GB, such as 1 or 0.5"},
      {{"game.sfc", "--disasm-buffer-disk", "-1"}, "--disasm-buffer-disk needs a size in GB, such as 1 or 0.5"},
      {{"game.sfc", "--disasm-snapshot-disk", ""}, "--disasm-snapshot-disk needs a size in GB, such as 1 or 0.5"},
      {{"game.sfc", "--disasm-threads", "0"}, "--disasm-threads needs a number, 1 or more"},
      {{"game.sfc", "--disasm-threads", "12345"}, "--disasm-threads needs a number, 1 or more"},
      {{"game.sfc", "--disasm-resume-at", "101"}, "--disasm-resume-at is a percent from 0 to 100"},
      {{"game.sfc", "--disasm-resume-at", "5%"}, "--disasm-resume-at is a percent from 0 to 100"},
      {{"game.sfc", "--fast"}, "`--fast` is not an option"},
      {{"game.sfc", "other.sfc"}, "`other.sfc` is a second image after `game.sfc`; give one, and put a path with "
                                  "spaces in quotes"},
  };
  for (const auto& [arguments, why] : cases) {
    const Refusal refusal = refused(arguments);
    EXPECT_EQ(refusal.text, usageWith(why)) << arguments.back();
    EXPECT_EQ(refusal.code, 2) << arguments.back();
  }
}

TEST(PlayerOptions, AnUnknownOptionBeforeTheImageIsTakenAsTheImage) {
  const Refusal refusal = refused({"--fast", "game.sfc"});
  EXPECT_EQ(refusal.text, usageWith("`game.sfc` is a second image after `--fast`; give one, and put a path with spaces "
                                    "in quotes"));
}

TEST(PlayerOptions, ADisassemblyOptionWithoutDisasmIsRefusedNamingTheFirst) {
  const std::vector<std::pair<std::string, std::string>> cases{
      {"--disasm-buffer-memory", "buffer's RAM ceiling"},
      {"--disasm-buffer-disk", "buffer's files' ceiling"},
      {"--disasm-snapshot-disk", "snapshot files' ceiling"},
      {"--disasm-buffer-dir", "buffer's directory"},
      {"--disasm-threads", "threads"},
      {"--disasm-resume-at", "resume level"},
  };
  for (const auto& [flag, thing] : cases) {
    const Refusal refusal = refused({"game.sfc", flag, "1", "--disasm-threads", "2"});
    EXPECT_EQ(refusal.text, flag + " sets the disassembly's " + thing + "; it has nothing to do without --disasm\n");
    EXPECT_EQ(refusal.code, 2);
  }
}

TEST(PlayerOptions, BothRecordedRunOptionsAreRefused) {
  const Refusal refusal = refused({"game.sfc", "--input", "a.snaginput", "--input-dir", "inputs"});
  EXPECT_EQ(refusal.text, "--input and --input-dir both name a recorded run; give one\n");
  EXPECT_EQ(refusal.code, 2);
}

TEST(PlayerOptions, TheChecksAfterTheOptionsRunInTheirOrder) {
  // A missing image is said before a disassembly option without --disasm, and that
  // before the two recorded runs.
  EXPECT_EQ(refused({"--disasm-threads", "2", "--input", "a", "--input-dir", "b"}).text,
            usageWith("no image: give the cartridge to play"));
  EXPECT_EQ(refused({"game.sfc", "--disasm-threads", "2", "--input", "a", "--input-dir", "b"}).text,
            "--disasm-threads sets the disassembly's threads; it has nothing to do without --disasm\n");
  // An option read before a malformed one does not hold the malformed one off.
  EXPECT_EQ(refused({"--input", "a", "--input-dir", "b", "game.sfc", "--scale"}).text,
            usageWith("--scale needs a value"));
}

}  // namespace snaggletooth::player
