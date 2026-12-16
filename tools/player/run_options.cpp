#include "player/run_options.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <utility>

#include "player/pause.h"

namespace snaggletooth::player {
namespace {

// The option list, then what was wrong with the command line, last, where it is
// read. Where the image is optional the first lines say so, and that a
// disassembly's folder opens the disassembly.
[[nodiscard]] Refusal usage(std::string_view program, ImagePolicy images, const std::string& why) {
  std::string text;
  text += "usage: ";
  text += program;
  if (images == ImagePolicy::Required) {
    text += " <image> [options]\n";
  } else {
    text +=
        " [<image> | <disassembly folder>] [options]\n"
        "\n"
        "Opens the game, or the disassembly in the folder, as it starts; with neither, it\n"
        "opens with no game.\n";
  }
  text +=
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
  text += program;
  text += ": ";
  text += why;
  text += "\n";
  return Refusal{.text = std::move(text), .code = 2};
}

[[nodiscard]] bool allDigits(const std::string& text) {
  return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

std::variant<CommandLine, Request, Refusal> parseCommandLine(std::span<const std::string> arguments,
                                                             std::string_view program, ImagePolicy images) {
  CommandLine line;
  RunOptions& options = line.options;
  const auto give = [&line](Given option) {
    if (std::find(line.given.begin(), line.given.end(), option) == line.given.end()) line.given.push_back(option);
  };
  // The first of the five options beside --disasm to be given, which needs it,
  // and what it sets, as the refusal names it.
  std::string needsDisasm;
  std::string needsDisasmThing;
  const auto needs = [&](const std::string& flag, const char* thing) {
    if (needsDisasm.empty()) {
      needsDisasm = flag;
      needsDisasmThing = thing;
    }
  };

  for (std::size_t at = 0; at < arguments.size(); ++at) {
    const std::string& arg = arguments[at];
    // The value after `arg`, or nothing where the command line ends first.
    const auto next = [&]() -> std::optional<std::string> {
      if (at + 1u >= arguments.size()) return std::nullopt;
      return arguments[++at];
    };
    const auto noValue = [&](const std::string& name) { return usage(program, images, name + " needs a value"); };

    if (arg == "--default-config") {
      return Request::PrintDefaultConfig;
    } else if (arg == "--user-files") {
      return Request::PrintUserFiles;
    } else if (arg == "--out" || arg == "--input" || arg == "--input-dir" || arg == "--config" ||
               arg == "--disasm" || arg == "--disasm-buffer-dir") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      if (arg == "--out") {
        options.outDir = *value;
        give(Given::Out);
      } else if (arg == "--input") {
        options.inputPath = *value;
        give(Given::Input);
      } else if (arg == "--input-dir") {
        options.inputDir = *value;
        give(Given::InputDir);
      } else if (arg == "--config") {
        options.configPath = *value;
        give(Given::Config);
      } else if (arg == "--disasm") {
        options.disasmDir = *value;
        give(Given::Disasm);
      } else {
        options.liveOptions.bufferDirectory = *value;
        give(Given::DisasmBufferDir);
        needs(arg, "buffer's directory");
      }
    } else if (arg == "--region") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      options.regionName = *value;
      if (options.regionName != "ntsc" && options.regionName != "pal") {
        return usage(program, images, "--region is ntsc or pal, not `" + options.regionName + "`");
      }
      give(Given::Region);
    } else if (arg == "--port1" || arg == "--port2") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      const std::size_t port = arg == "--port1" ? 0u : 1u;
      std::optional<PortSetting> kind;
      for (const PortSetting setting :
           {PortSetting::Automatic, PortSetting::Controller, PortSetting::Multitap, PortSetting::None}) {
        if (*value == portSettingName(setting)) kind = setting;
      }
      if (!kind) return usage(program, images, arg + " is automatic, controller, multitap or none, not `" + *value + "`");
      options.ports[port] = *kind;
      give(port == 0u ? Given::Port1 : Given::Port2);
    } else if (arg == "--vsync") {
      const std::optional<std::string> choice = next();
      if (!choice) return noValue(arg);
      if (*choice == "on") {
        options.vsync = Vsync::On;
      } else if (*choice == "off") {
        options.vsync = Vsync::Off;
      } else if (*choice == "auto") {
        options.vsync = Vsync::Auto;
      } else {
        return usage(program, images, "--vsync is on, off or auto, not `" + *choice + "`");
      }
      give(Given::Vsync);
    } else if (arg == "--seconds") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      try {
        options.seconds = std::stoull(*value);
      } catch (const std::exception&) {
        return usage(program, images, "--seconds needs a number");
      }
      give(Given::Seconds);
    } else if (arg == "--scale") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      try {
        options.scale = static_cast<unsigned>(std::stoul(*value));
      } catch (const std::exception&) {
        return usage(program, images, "--scale needs a number");
      }
      give(Given::Scale);
    } else if (arg == "--unthrottled") {
      options.unthrottled = true;
      give(Given::Unthrottled);
    } else if (arg == "--apu-thread") {
      options.apuThread = true;
      give(Given::ApuThread);
    } else if (arg == "--ppu-thread") {
      options.ppuThread = true;
      give(Given::PpuThread);
    } else if (arg == "--emulation-thread") {
      options.emulationThread = true;
      give(Given::EmulationThread);
    } else if (arg == "--ppu-verify") {
      options.ppuVerify = true;
      give(Given::PpuVerify);
    } else if (arg == "--gpu-ppu") {
      options.gpuPpu = true;
      give(Given::GpuPpu);
    } else if (arg == "--gpu-verify") {
      options.gpuPpu = true;
      options.gpuVerify = true;
      give(Given::GpuVerify);
    } else if (arg == "--interlace") {
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      const std::optional<Interlace> mode = parseInterlace(*value);
      if (!mode) return usage(program, images, "--interlace is weave, bob or off");
      options.interlace = *mode;
      give(Given::Interlace);
    } else if (arg == "--mute") {
      options.mute = true;
      give(Given::Mute);
    } else if (arg == "--quiet") {
      options.quiet = true;
      give(Given::Quiet);
    } else if (arg == "--disasm-buffer-memory" || arg == "--disasm-buffer-disk" || arg == "--disasm-snapshot-disk") {
      const bool memory = arg == "--disasm-buffer-memory";
      const bool snapshots = arg == "--disasm-snapshot-disk";
      const std::optional<std::string> value = next();
      if (!value) return noValue(arg);
      const std::optional<std::uint64_t> size = parseGigabytes(*value);
      if (!size) return usage(program, images, arg + " needs a size in GB, such as 1 or 0.5");
      LiveOptions& live = options.liveOptions;
      (memory ? live.memoryBytes : snapshots ? live.snapshotBytes : live.diskBytes) = *size;
      give(memory ? Given::DisasmBufferMemory : snapshots ? Given::DisasmSnapshotDisk : Given::DisasmBufferDisk);
      needs(arg, memory      ? "buffer's RAM ceiling"
                 : snapshots ? "snapshot files' ceiling"
                             : "buffer's files' ceiling");
    } else if (arg == "--disasm-threads") {
      const std::optional<std::string> text = next();
      if (!text) return noValue(arg);
      unsigned threads = 0;
      if (!text->empty() && text->size() <= 4u && allDigits(*text)) threads = static_cast<unsigned>(std::stoul(*text));
      if (threads == 0u) return usage(program, images, "--disasm-threads needs a number, 1 or more");
      options.liveOptions.threads = threads;
      give(Given::DisasmThreads);
      needs(arg, "threads");
    } else if (arg == "--disasm-resume-at") {
      const std::optional<std::string> text = next();
      if (!text) return noValue(arg);
      unsigned percent = 101;
      if (!text->empty() && text->size() <= 3u && allDigits(*text)) percent = static_cast<unsigned>(std::stoul(*text));
      if (percent > 100u) return usage(program, images, "--disasm-resume-at is a percent from 0 to 100");
      options.liveOptions.pause.resumePercent = percent;
      give(Given::DisasmResumeAt);
      needs(arg, "resume level");
    } else if (options.image.empty()) {
      options.image = arg;
    } else if (!arg.empty() && arg.front() == '-') {
      return usage(program, images, "`" + arg + "` is not an option");
    } else {
      return usage(program, images,
                   "`" + arg + "` is a second image after `" + options.image + "`; give one, and put a path with spaces in quotes");
    }
  }

  if (options.image.empty() && images == ImagePolicy::Required) {
    return usage(program, images, "no image: give the cartridge to play");
  }
  if (options.scale == 0u) options.scale = 1u;
  if (!needsDisasm.empty() && options.disasmDir.empty()) {
    return Refusal{.text = needsDisasm + " sets the disassembly's " + needsDisasmThing +
                           "; it has nothing to do without --disasm\n",
                   .code = 2};
  }
  // A disassembly takes every thread it can use, the machine's two included.
  if (!options.disasmDir.empty()) {
    options.apuThread = true;
    options.ppuThread = true;
  }
  if (!options.inputPath.empty() && !options.inputDir.empty()) {
    return Refusal{.text = "--input and --input-dir both name a recorded run; give one\n", .code = 2};
  }
  // A recorded run says what is in each port itself.
  if (!options.inputPath.empty() || !options.inputDir.empty()) {
    for (const Given option : line.given) {
      if (option != Given::Port1 && option != Given::Port2) continue;
      return Refusal{.text = std::string(option == Given::Port1 ? "--port1" : "--port2") +
                             " names what is in a port, and a recorded run says that itself; give one or the other\n",
                     .code = 2};
    }
  }
  return line;
}

}  // namespace snaggletooth::player
