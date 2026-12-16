#pragma once

// The command line a game is run from, read into the values a run takes. Every
// option snes_player takes is read here, with nothing opened and no window made:
// the parse answers the run's options, one of the two answers that print and
// exit, or the refusal to print and the exit code to return.
//
//   std::vector<std::string> arguments(argv + 1, argv + argc);
//   const auto parsed = player::parseCommandLine(arguments, argv[0], player::ImagePolicy::Required);
//   if (const auto* refusal = std::get_if<player::Refusal>(&parsed)) {
//     std::cerr << refusal->text;
//     return refusal->code;
//   }
//
// A refusal's text is the whole of what the tool prints for it, its last line
// ending in a newline: a malformed option prints the option list and then what
// was wrong, with code 2; a `--disasm-*` option without `--disasm`, `--input`
// with `--input-dir`, and `--port1` or `--port2` with a recorded run, print one
// line, with code 2. The checks run in this order: each option as it is read,
// then a missing image, then a `--disasm-*` option without `--disasm`, then
// `--input` with `--input-dir`, then a port's kind with `--input` or
// `--input-dir`.
// `--default-config` and `--user-files` answer as soon as they are read, and
// whatever follows them is not read.
//
// A scale of 0 reads as 1. `--gpu-verify` turns `--gpu-ppu` on, and `--disasm`
// turns `--apu-thread` and `--ppu-thread` on. `--emulation-thread` is on only
// where it is given.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "player/display.h"
#include "player/interlace.h"
#include "player/live_disasm.h"
#include "player/pads.h"

namespace snaggletooth::player {

// Everything a run is started with.
struct RunOptions {
  std::string image;       // the cartridge's image; empty where the command line gave none
  std::string outDir;      // --out: where the recording goes; empty records nothing
  std::string inputPath;   // --input: the script the run replays
  std::string inputDir;    // --input-dir: the directory the script named for the image is found in
  std::string configPath;  // --config: the controller mapping; empty takes the user files' or the built-in one
  std::string regionName;  // --region: "ntsc" or "pal"; empty takes the cartridge's
  // --port1 and --port2: what is in each controller port.
  std::array<PortSetting, 2> ports{PortSetting::Automatic, PortSetting::Automatic};
  Vsync vsync = Vsync::Auto;
  bool unthrottled = false;
  bool apuThread = false;
  bool ppuThread = false;
  bool emulationThread = false;  // --emulation-thread: the machine on a thread of its own
  bool ppuVerify = false;
  bool gpuPpu = false;
  bool gpuVerify = false;
  Interlace interlace = Interlace::Weave;
  std::uint64_t seconds = 0;  // --seconds of the master clock; 0 runs until the window closes
  unsigned scale = 3u;        // the window, in multiples of the picture; never 0
  bool quiet = false;
  bool mute = false;
  std::string disasmDir;  // --disasm: the tree's directory; empty disassembles nothing
  // The --disasm-* options. The run fills `image`, and `commands` where it is empty,
  // with the directory the program is in (`SDL_GetBasePath`).
  LiveOptions liveOptions;
};

// Each option the command line can give, by its flag.
enum class Given : std::uint8_t {
  Out,                 // --out
  Seconds,             // --seconds
  Scale,               // --scale
  Input,               // --input
  InputDir,            // --input-dir
  Config,              // --config
  Region,              // --region
  Port1,               // --port1
  Port2,               // --port2
  Vsync,               // --vsync
  Unthrottled,         // --unthrottled
  Interlace,           // --interlace
  ApuThread,           // --apu-thread
  PpuThread,           // --ppu-thread
  EmulationThread,     // --emulation-thread
  PpuVerify,           // --ppu-verify
  GpuPpu,              // --gpu-ppu
  GpuVerify,           // --gpu-verify
  Mute,                // --mute
  Quiet,               // --quiet
  Disasm,              // --disasm
  DisasmBufferMemory,  // --disasm-buffer-memory
  DisasmBufferDisk,    // --disasm-buffer-disk
  DisasmSnapshotDisk,  // --disasm-snapshot-disk
  DisasmBufferDir,     // --disasm-buffer-dir
  DisasmThreads,       // --disasm-threads
  DisasmResumeAt,      // --disasm-resume-at
};

// A command line that runs a game: its options, and which options it gave, each
// once, in the order each was first given. An option the command line turned on
// through another (`--gpu-ppu` by `--gpu-verify`, the two threads by `--disasm`)
// is set in `options` and is not in `given`.
struct CommandLine {
  RunOptions options;
  std::vector<Given> given;
};

// What the tool prints to standard error for a command line it refuses, and the
// code it exits with.
struct Refusal {
  std::string text;
  int code = 2;
};

// The two options that print and exit: the built-in controller mapping, and
// where the user files are kept.
enum class Request : std::uint8_t { PrintDefaultConfig, PrintUserFiles };

// Whether a command line without an image is refused.
enum class ImagePolicy : std::uint8_t { Required, Optional };

// Reads `arguments`, the command line after the program's name; `program` is the
// name the option list and the refusals print.
[[nodiscard]] std::variant<CommandLine, Request, Refusal> parseCommandLine(std::span<const std::string> arguments,
                                                                           std::string_view program,
                                                                           ImagePolicy images);

}  // namespace snaggletooth::player
