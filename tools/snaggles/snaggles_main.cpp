// snaggles — Snaggletooth's emulator: a game in a window, with menus, settings
// kept between launches, and the games opened most recently.
//
//   snaggles [<image> | <disassembly folder>] [options]
//   snaggles --default-config
//   snaggles --user-files
//
// It takes every option snes_player takes, and each means what it means there
// (`tools/player/README.md`); the image is optional. With an image, Snaggles opens
// with that game running under the options; the options override the settings
// for that game alone and are not kept. With no image it opens with no game. A
// refused command line prints the option list and what was wrong, and exits with
// snes_player's codes; `--default-config` and `--user-files` print and exit as
// snes_player's do. The menus, the Settings window and the settings file are
// `tools/snaggles/README.md`.
//
// On the Mac Snaggles is an application, Snaggles.app, opened from the Finder or
// the Dock like any other, with no terminal; its command line is the executable
// inside it, Snaggles.app/Contents/MacOS/Snaggles, or `open Snaggles.app --args`.

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "SDL3/SDL.h"
#include "SDL3/SDL_main.h"  // SDL_SetMainReady, which the tool calls to keep its own main()
#include "player/default_snagpad.h"
#include "player/run.h"
#include "player/run_options.h"
#include "snaggles/app.h"

namespace {

namespace player = snaggletooth::player;

// Whether this build was compiled without optimization: every optimized build type
// defines NDEBUG and Debug does not.
#ifdef NDEBUG
constexpr bool kDebugBuild = false;
#else
constexpr bool kDebugBuild = true;
#endif

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> arguments(argv + 1, argv + argc);
#if defined(__APPLE__)
  // The process serial number the Finder can hand an application it opens is not
  // an option of Snaggles's.
  std::erase_if(arguments, [](const std::string& argument) { return argument.starts_with("-psn_"); });
#endif
  const std::variant<player::CommandLine, player::Request, player::Refusal> parsed =
      player::parseCommandLine(arguments, "snaggles", player::ImagePolicy::Optional);
  if (const player::Refusal* refusal = std::get_if<player::Refusal>(&parsed)) {
    std::cerr << refusal->text;
    return refusal->code;
  }
  if (const player::Request* request = std::get_if<player::Request>(&parsed)) {
    if (*request == player::Request::PrintDefaultConfig) {
      std::cout << player::kDefaultPadConfig;
      return 0;
    }
    std::string error;
    const std::optional<std::filesystem::path> root = player::userFilesRoot(error);
    if (!root) {
      std::cerr << "the platform did not say where a user's files go: " << error << "\n";
      return 1;
    }
    std::cout << root->string() << "\n";
    return 0;
  }

  if constexpr (kDebugBuild) {
    std::cerr << "Snaggles is a Debug build: the machine runs several times slower than a Release build, so "
                 "expect frame rates below the console's. Build with --config Release "
                 "(docs/build-and-consume.md).\n";
  }

  SDL_SetMainReady();
#if defined(__APPLE__)
  // On the Mac the menu bar is the application, which keeps running with no window.
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
#endif
#if defined(_WIN32)
  // Alt opens the window's menus, as it does in every Windows application.
  SDL_SetHint(SDL_HINT_WINDOWS_ENABLE_MENU_MNEMONICS, "1");
#endif
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
    std::cerr << "cannot start SDL: " << SDL_GetError() << "\n";
    return 1;
  }
  int code = 0;
  {
    // Everything that holds something SDL gave out is gone before SDL is shut down.
    snaggletooth::snaggles::App app(std::get<player::CommandLine>(parsed));
    code = app.run();
  }
  SDL_Quit();
  return code;
}
