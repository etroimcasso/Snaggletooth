// snes_disasm — disassembles a whole cartridge into a source tree.
//
//   snes_disasm <image> -o <directory> [--no-sound] [--boot-seconds N]
//                                      [--no-run] [--run-seconds N]
//                                      [--input <script> | --input-dir <directory>]
//                                      [--quiet]
//
// It writes `program.snagir`, the whole program in the intermediate
// representation, first; then `project.snagifest`, which says where every file's
// bytes land in the image, where the trace began, and where it stopped; the
// files lifted out of the banks; and the sound program the cartridge uploads
// at boot as a file of its own. It writes no bank file: `snes_render` writes
// those from the program file. The trace starts at the handlers the cartridge
// header names and follows control flow across banks; bytes execution cannot
// reach are written as data.
//
// When the directory already holds a manifest, its `entry` and `file` lines are
// read first: an entry a person added is traced with the vectors, and the file
// split it names is the one written. That is how the trace is carried past a
// jump table or a computed pointer — the manifest's `stop` lines say where.
//
// Each run is kept as a record under the directory's `runs/`
// (`docs/run-record.md`), and every later disassembly over the directory is made
// from all the records and its own run together: a second run over a directory
// keeps everything the first found, whether or not it finds it again, and adds
// what it finds itself. A run the directory already holds is not kept twice. No
// file in the directory is removed; `snes_verify` counts the files no line of the
// manifest names.
//
// The sound program is found by booting the cartridge on the machine and reading
// what reached the audio unit before its program started. --no-sound skips the
// boot; --boot-seconds bounds it (fifteen seconds of the master clock by default).
//
// The cartridge is also run, stepped, so the destinations its indirect jumps take
// and the landings its instructions do not name become entries, and so the
// lifted files can be written in their editable forms — a tile sheet at the
// depth the picture used it, with the palette the run held; a table under the
// unit the engine walked it. --no-run skips it: the tree is made from the
// records the directory holds, and a sheet no landing describes and a table no
// walk describes take those facts from the files already on disk; --run-seconds bounds
// it (sixty by default); --input replays a recorded run
// into the controller ports while it goes, so the run reaches what a player
// would; --input-dir names a directory of recorded runs, and the one named for
// the image (`rom/input_script.h`, `scriptFor`) is replayed when it is there,
// the directory's `default.snaginput` when it is not, and the ports stay empty only
// when the directory holds neither. With a run, the routines that built what the
// run carried are run again for every value every path bounds their index to
// (`rom/rom_enumerate.h`), and the summary says how many values ran, how many
// were kept and how many files they were lifted into.
//
// A copier's header ahead of the image is dropped, and the report says which
// copier wrote it and what it declares.
//
// What the tool is doing is written to standard error as it goes — each of the
// directory's run records as it is decompressed, the run, the second run and
// each boot with the seconds of the master clock spent against the bound,
// refreshed in place on a terminal and one line per ten seconds otherwise, and
// the trace, the analysis, the values, the writing and the compressing of the
// run's record each as one line — so a minute of emulation is not a minute of
// silence. --quiet turns it off; the results on standard output are the same
// either way.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "rom/progress.h"
#include "rom/rom_disasm.h"
#include "snaggletooth/snes/cartridge.h"

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr std::uint64_t kMasterPerSecond = 21'477'272ull;

[[noreturn]] void usage(const char* prog) {
  std::cerr << "usage: " << prog
            << " <image> -o <directory> [--no-sound] [--boot-seconds N] [--no-run] [--run-seconds N]"
               " [--input <script> | --input-dir <directory>] [--quiet]\n"
               "  the directory's project.snagifest, when present, supplies entries and the file split\n"
               "  the directory's runs/ keeps every run's record; the tree is made from all of them and this run\n"
               "  --input replays a recorded run into the controller ports while the cartridge runs;\n"
               "  --input-dir replays the run named for the image under that directory, if there is one\n"
               "  --quiet keeps the progress off standard error\n";
  std::exit(2);
}

// Whether standard error is a terminal, where a progress line is refreshed in place.
bool errorIsTerminal() {
#ifdef _WIN32
  return _isatty(_fileno(stderr)) != 0;
#else
  return isatty(2) != 0;
#endif
}

bool readFile(const std::filesystem::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string imagePath;
  std::string outDir;
  bool sound = true;
  std::uint64_t bootSeconds = 15;
  bool run = true;
  std::uint64_t runSeconds = 60;
  std::string inputPath;
  std::string inputDir;
  bool quiet = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto next = [&](const char* name) -> std::string {
      if (i + 1 >= argc) {
        std::cerr << name << " needs a value\n";
        usage(argv[0]);
      }
      return argv[++i];
    };
    if (arg == "-o") {
      outDir = next("-o");
    } else if (arg == "--no-run") {
      run = false;
    } else if (arg == "--run-seconds") {
      try {
        runSeconds = std::stoull(next("--run-seconds"));
      } catch (const std::exception&) {
        std::cerr << "--run-seconds needs a number\n";
        usage(argv[0]);
      }
    } else if (arg == "--input") {
      inputPath = next("--input");
    } else if (arg == "--input-dir") {
      inputDir = next("--input-dir");
    } else if (arg == "--no-sound") {
      sound = false;
    } else if (arg == "--quiet") {
      quiet = true;
    } else if (arg == "--boot-seconds") {
      try {
        bootSeconds = std::stoull(next("--boot-seconds"));
      } catch (const std::exception&) {
        std::cerr << "--boot-seconds needs a number\n";
        usage(argv[0]);
      }
    } else if (imagePath.empty()) {
      imagePath = arg;
    } else {
      usage(argv[0]);
    }
  }
  if (imagePath.empty() || outDir.empty()) usage(argv[0]);
  if (!inputPath.empty() && !inputDir.empty()) {
    std::cerr << "--input and --input-dir both name a recorded run; give one\n";
    return 2;
  }
  if ((!inputPath.empty() || !inputDir.empty()) && !run) {
    std::cerr << "--input replays a run; it has nothing to do under --no-run\n";
    return 2;
  }
  if (!inputDir.empty()) {
    const std::filesystem::path script = snaggletooth::disasm::scriptFor(inputDir, imagePath);
    if (std::filesystem::is_regular_file(script)) {
      inputPath = script.string();
      std::cout << "replaying " << script.string() << "\n";
    } else {
      std::cout << "no recorded run at " << script.string() << " and no default.snaginput beside it; the ports stay empty\n";
    }
  }

  snaggletooth::disasm::InputScript script;
  if (!inputPath.empty()) {
    std::string text;
    if (!readFile(inputPath, text)) {
      std::cerr << "cannot open " << inputPath << "\n";
      return 1;
    }
    std::string error;
    const std::optional<snaggletooth::disasm::InputScript> parsed =
        snaggletooth::disasm::parseInputScript(text, error);
    if (!parsed) {
      std::cerr << inputPath << ": " << error << "\n";
      return 1;
    }
    script = *parsed;
  }

  std::string bytes;
  if (!readFile(imagePath, bytes)) {
    std::cerr << "cannot open " << imagePath << "\n";
    return 1;
  }
  std::vector<std::uint8_t> rom(bytes.begin(), bytes.end());
  if (const std::optional<snaggletooth::CopierHeader> copier = snaggletooth::readCopierHeader(rom)) {
    rom.erase(rom.begin(), rom.begin() + static_cast<std::ptrdiff_t>(snaggletooth::kCopierHeaderBytes));
    std::cout << "dropped " << snaggletooth::describeCopierHeader(*copier, rom.size()) << "\n";
  }
  if (rom.empty()) {
    std::cerr << imagePath << " holds no cartridge image\n";
    return 1;
  }

  // The tree's own request: its files, the manifest's entries, file split and
  // earlier runs' findings when it holds one, and the records of its runs, each
  // said on standard error as it is decompressed.
  const std::filesystem::path directory(outDir);
  bool found = false;
  std::string error;
  snaggletooth::disasm::ProgressPrinter printer(std::cerr, errorIsTerminal());
  const snaggletooth::disasm::ProgressSink told =
      quiet ? snaggletooth::disasm::ProgressSink{} : snaggletooth::disasm::ProgressSink(std::ref(printer));
  std::optional<snaggletooth::disasm::CartridgeRequest> tree =
      snaggletooth::disasm::treeRequest(rom, directory, found, error, told);
  if (!tree) {
    std::cerr << error << "\n";
    return 1;
  }
  snaggletooth::disasm::CartridgeRequest& request = *tree;
  if (found) {
    std::cout << "read " << request.entries.size() << " entries and " << request.regions.size() << " files from "
              << (directory / "project.snagifest").string() << "\n";
  }
  if (request.records) {
    const std::size_t records = request.records->heads.size();
    std::cout << "read " << records << (records == 1u ? " run record" : " run records") << " from "
              << (directory / "runs").string() << "\n";
  }
  request.captureSound = sound;
  request.observeRun = run;
  request.runMasterCycles = runSeconds * kMasterPerSecond;
  request.input = script;
  request.bootMasterCycles = bootSeconds * kMasterPerSecond;
  request.progress = told;

  // A record that read when the tree was opened and does not read again when
  // the run is compared with it is refused as any record that does not read.
  std::optional<snaggletooth::disasm::CartridgeDisassembly> made;
  try {
    made = snaggletooth::disasm::disassembleCartridge(request);
  } catch (const std::runtime_error& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
  const snaggletooth::disasm::CartridgeDisassembly& disassembly = *made;
  if (!quiet) printer.stage("writing " + directory.string());
  if (!snaggletooth::disasm::writeProject(disassembly, directory, error, told)) {
    std::cerr << error << "\n";
    return 1;
  }

  std::size_t instructions = 0;
  for (const snaggletooth::disasm::RegionListing& region : disassembly.regions) {
    for (const snaggletooth::disasm::Line& line : region.listing.lines) {
      if (line.isCode) ++instructions;
    }
  }
  const snaggletooth::disasm::Placement placement = snaggletooth::disasm::placeBytes(disassembly);
  std::cout << disassembly.regions.size() << " files, " << instructions << " instructions, "
            << disassembly.entries.size() << " entries, " << disassembly.stops.size() << " stops\n";
  std::cout << "program.snagir: " << disassembly.program.nodes.size() << " nodes\n";
  if (disassembly.sound) {
    std::size_t placed = 0;
    for (const snaggletooth::disasm::UploadBlock& block : disassembly.sound->capture.blocks) {
      if (block.romOffset) ++placed;
    }
    std::cout << "sound program: entry " << snaggletooth::disasm::formatAddress(disassembly.sound->capture.entry, 16)
              << ", " << disassembly.sound->capture.blocks.size() << " blocks, " << placed
              << " matched to the image\n";
  }
  // The values the toolkit ran routines for, and the files what they built
  // was lifted into; said when there is either.
  const std::size_t enumeratedFiles = static_cast<std::size_t>(
      std::count_if(disassembly.assets.begin(), disassembly.assets.end(), [](const snaggletooth::disasm::AssetFile& a) {
        return a.kind == snaggletooth::disasm::MovedKind::Enumerated;
      }));
  if (disassembly.enumeration.planned != 0 || enumeratedFiles != 0) {
    std::cout << disassembly.enumeration.run << " of " << disassembly.enumeration.planned << " variants run, "
              << disassembly.enumeration.confined << " confined, " << enumeratedFiles << " enumerated files\n";
  }
  for (const std::string& note : disassembly.notes) std::cout << "note: " << note << "\n";
  std::cout << (placement.image.size() - placement.unplaced) << " of " << placement.image.size()
            << " bytes placed";
  if (placement.placedTwice != 0) std::cout << ", " << placement.placedTwice << " placed twice";
  std::cout << " -> " << directory.string() << "\n";
  return 0;
}
