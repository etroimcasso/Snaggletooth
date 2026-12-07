// snes_player — runs a cartridge in a window, with its sound and your controller,
// and records the run when asked to.
//
//   snes_player <image> [--out <directory>] [--seconds N] [--scale N]
//               [--input <script> | --input-dir <directory>] [--config <file>]
//               [--region ntsc|pal] [--vsync on|off|auto] [--unthrottled]
//               [--interlace weave|bob|off] [--apu-thread] [--ppu-thread] [--ppu-verify]
//               [--gpu-ppu] [--gpu-verify] [--mute] [--quiet]
//               [--disasm <directory>] [--disasm-buffer-memory <GB>] [--disasm-buffer-disk <GB>]
//               [--disasm-snapshot-disk <GB>] [--disasm-buffer-dir <directory>] [--disasm-threads <n>]
//               [--disasm-resume-at <percent>]
//   snes_player --default-config
//
// The window shows the picture the machine draws, frame by frame, at the console's
// own rate, with that rate in its title so what the run costs is visible while it
// runs, and the DSP's own 32 kHz stereo goes to the default playback device as the
// machine produces it. It closes when the window is closed or when --seconds of the
// master clock have been spent; nothing else stops it. A run started with --disasm
// closes when its disassembly is finished, as below. --mute leaves the sound where
// it is made, and a machine with no playback device runs silent and says so.
//
// The buttons come from the keyboard and from whatever gamepads are plugged in, each
// pad taken as it arrives and given the lowest port free. A pad is read by where its
// buttons SIT rather than by the letters printed on them, so every family plays the
// same way round; `--config` hands the tool a mapping of your own and
// `--default-config` prints the one it ships with. The whole form is
// `docs/pad-config.md`.
//
// A run driven by a recorded script instead is a run the keyboard and the pads leave
// alone: --input names a script and --input-dir a directory of them, from which the
// one named for the image is replayed, or the directory's default.snaginput when the
// image has none (`rom/input_script.h`). Two runs of one cartridge are then the same
// run, which is what makes two recordings worth setting beside each other.
//
// --out writes what the run produced into a directory, named after the image: an
// uncompressed AVI of every frame exactly as the machine drove it, a table of what
// each frame cost, the sound as a WAV, and the buttons as a script that replays the
// run. They come together — one run, one set of evidence — and without it the run
// keeps none of them, so nothing accumulates behind a run nobody asked to record.
//
// The machine runs at the rate the cartridge's own country byte asks for, so a 50 Hz
// cartridge boots and is paced at 50 Hz; --region overrides a cartridge that does not
// say.
//
// The run is then held to the panel it is shown on, where the panel is within one part
// in a hundred of the console: the window waits for a refresh and each refresh carries
// one new frame, so no frame is shown twice and none is torn. A 60 Hz console on a
// 60.000 Hz panel runs a sixth of a per cent slow by the wall clock — every cycle is
// still emulated exactly, and the sound is opened a sixth of a per cent slower so it
// stays with the picture. A panel at another rate entirely leaves the run on the
// console's own, and --vsync names either arrangement outright. Which one a run took is
// the first thing it says — after a warning, printed only by a Debug build, that the
// rates it reports are the build's rather than the emulator's.
//
// --unthrottled turns the pacing off: no frame waits for its deadline and vsync is
// off, so the machine runs as fast as the host allows. The window is still drawn no
// faster than its panel refreshes, because a present past that rate waits for the
// display on macOS, which would hold the run to it: each refresh shows the frame
// current at that moment, the frames between go by undrawn, and --out keeps every one.
// Its first line says so, and the mean rate is printed at exit as for every run.
//
// --apu-thread builds the machine with SnesConfig::apuThread on: the audio unit runs
// on a thread of the machine's own, beside the one that steps the console, for a host
// whose cores are each too slow to run the whole machine at speed. --ppu-thread builds
// it with SnesConfig::ppuThread on: the picture is drawn on a thread of the machine's
// own the same way. --ppu-thread is the one to turn on first; --apu-thread joins it
// only where it alone does not hold the console's frame rate. The picture and the
// sound are the same bytes either way; the work moves to another core, and the run's
// first lines say so.
//
// The machine draws a picture line only when something it reads has changed since
// the frame before, and takes it from that frame otherwise; the run's last line says
// how many lines it took and how many it drew. --ppu-verify builds the machine with
// SnesConfig::ppuVerify on: every line is drawn and compared with what the frame
// before would have stood in with, and the last line adds the count of disagreements,
// which is 0 on a machine that reuses exactly. It costs the reuse, so it is for
// proving a run and never for playing one.
//
// A cartridge that turns interlace on draws one field a frame, and the player weaves
// the two into the full-height picture the console's signal carried. --interlace names
// how: weave, the two fields interleaved for the sharp full-height picture the console
// drew, and the default; bob, each field on its own doubled to full height, no combing
// under motion; off, the field as the machine made it, half height. A run the cartridge
// did not interlace is untouched whatever the mode, and --out keeps whatever is shown.
//
// --gpu-ppu hands the machine a GPU device (SnesConfig::gpuPpu): the picture is drawn
// on the GPU by the core's own compute shader from each frame's timeline, every pixel
// the one the dot renderer draws, and the window shows the texture the shader left.
// The machine draws no pixel on the CPU then; the pads, the sound, the pacing, the
// recording and the rest of the run are as they are without it. The run's first lines
// say which shader format and driver the device took and how the window is presented.
// --gpu-verify turns it on and keeps the CPU drawing too, so every frame is drawn both
// ways and compared pixel for pixel, the last line saying how many differed; it is
// for proving a run, not for playing one. The player's device over SDL's GPU API is
// `sdl_gpu_device.h`; `docs/gpu-ppu.md` is the GPU PPU itself.
//
// --disasm <directory> disassembles the cartridge while it is played, into a tree
// there (`live_disasm.h`), and turns --apu-thread and --ppu-thread on. The thread
// that steps the console copies what the machine reports into a buffer; the
// disassembly's own threads work through it, and one more writes the tree, one
// tree after another, and runs snes_render and then snes_verify from the
// player's own directory over each. When the buffer reaches the ceilings the
// --disasm-buffer-* flags set, the game stops until it has drained to the
// --disasm-resume-at level (`pause.h`), which is also the level the buffer's
// RAM is written down to in files once RAM passes its own ceiling; the pause
// chord stops the game and resumes it by hand. A request to close — the
// window's, a signal's — starts the close, which plays the buffer to its end,
// writes the last tree and runs the two commands with the window still up;
// further requests are answered and end nothing (`close_requests.h`). Without
// --disasm none of it exists in the process.

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "SDL3/SDL.h"
#include "SDL3/SDL_main.h"  // SDL_SetMainReady, which the tool calls to keep its own main()
#include "player/close_requests.h"
#include "player/default_snagpad.h"
#include "player/display.h"
#include "player/run.h"
#include "player/run_options.h"

namespace {

namespace player = snaggletooth::player;

// Whether this player was compiled without optimization. Every optimized build type
// defines NDEBUG and Debug does not, so its absence is how a Debug build is told
// apart. A Debug build runs the machine several times slower, and its frame rates say
// nothing about the emulator's own speed.
#ifdef NDEBUG
constexpr bool kDebugBuild = false;
#else
constexpr bool kDebugBuild = true;
#endif

// The picture's width and its height without overscan, which the window opens at
// times the scale.
constexpr unsigned kWidth = 256u;
constexpr unsigned kShortHeight = 224u;

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> arguments(argv + 1, argv + argc);
  const std::variant<player::CommandLine, player::Request, player::Refusal> parsed =
      player::parseCommandLine(arguments, argv[0], player::ImagePolicy::Required);
  if (const player::Refusal* refusal = std::get_if<player::Refusal>(&parsed)) {
    std::cerr << refusal->text;
    return refusal->code;
  }
  if (const player::Request* request = std::get_if<player::Request>(&parsed)) {
    if (*request == player::Request::PrintDefaultConfig) {
      std::cout << player::kDefaultPadConfig;
      return 0;
    }
    // The one way to learn the path without knowing the platform's rule. No
    // image, no window, nothing opened.
    std::string error;
    const std::optional<std::filesystem::path> root = player::userFilesRoot(error);
    if (!root) {
      std::cerr << "the platform did not say where a user's files go: " << error << "\n";
      return 1;
    }
    std::cout << root->string() << "\n";
    return 0;
  }
  const player::RunOptions& options = std::get<player::CommandLine>(parsed).options;

  // The first thing a run says, and said under --quiet too: every rate the run
  // reports after it is the build's, not the emulator's.
  if constexpr (kDebugBuild) {
    std::cerr << "this player is a Debug build: the machine runs several times slower than a "
                 "Release build, so expect frame rates below the console's. Build with "
                 "--config Release (docs/build-and-consume.md).\n";
  }

  // SDL is shut down by this once it has started, and it is declared before
  // everything that holds something SDL gave out — the window, the session's
  // renderer and texture, its audio stream, its gamepads — so those are all
  // destroyed first, on every path out of main. An audio stream destroyed after
  // the shutdown reaches a device the shutdown has already freed, which ends the
  // run in a segmentation fault however it was closed.
  struct Shutdown {
    bool started = false;
    ~Shutdown() {
      if (started) SDL_Quit();
    }
  } shutdown;
  // Under --disasm the requests to close from outside the window are counted in
  // place of SDL's own handling, which would end the loop on the first; the close
  // answers each one.
  std::optional<player::CloseRequests> requests;
  // The window the game is shown in. It is destroyed once the session has given
  // back the renderer that draws into it, before the rest of the session goes.
  struct Window {
    SDL_Window* handle = nullptr;
    ~Window() { destroy(); }
    void destroy() {
      if (handle != nullptr) SDL_DestroyWindow(handle);
      handle = nullptr;
    }
  } window;
  player::GameSession session(options, player::SessionHooks{});
  const auto refuse = [](const player::Refusal& refusal) {
    std::cerr << refusal.text;
    return refusal.code;
  };

  if (const std::optional<player::Refusal> refused = session.prepare()) return refuse(*refused);

  SDL_SetMainReady();
  if (!SDL_Init(session.subsystems())) {
    std::cerr << "cannot start SDL: " << SDL_GetError() << "\n";
    return 1;
  }
  shutdown.started = true;
  if (!options.disasmDir.empty()) {
    requests.emplace();
    session.setCloseRequests(&*requests);
  }

  if (const std::optional<player::Refusal> refused = session.build()) return refuse(*refused);

  // The window opens at a progressive frame's size times the scale, titled with the
  // image's name; the session resizes it to each frame's shape.
  const player::WindowSize initial = player::windowSize(kWidth, kShortHeight, options.scale);
  const std::string title = std::filesystem::path(options.image).stem().string();
  window.handle = SDL_CreateWindow(title.c_str(), static_cast<int>(initial.width), static_cast<int>(initial.height),
                                   session.windowFlags());
  if (window.handle == nullptr) {
    std::cerr << "cannot open a window: " << SDL_GetError() << "\n";
    return 1;
  }
  if (const std::optional<player::Refusal> refused = session.open(window.handle)) {
    const int code = refuse(*refused);
    window.destroy();
    return code;
  }

  while (session.step()) {
  }
  const int code = session.close();
  window.destroy();
  return code;
}
