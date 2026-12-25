#include "snaggles/app.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <system_error>
#include <utility>

#include "SDL3/SDL.h"
#include "imgui.h"
#include "player/default_snagpad.h"
#include "player/display.h"
#include "player/user_files.h"
#include "snaggles/dialogs.h"
#include "snaggles/held.h"
#include "snaggles/history.h"
#include "snaggles/menu_drawn.h"
#include "snaggles/menu_platform.h"
#include "snaggles/new_disassembly_view.h"
#include "snaggles/project.h"
#include "player/sha1.h"
#include "snaggles/stats_view.h"

namespace snaggletooth::snaggles {
namespace {

// A progressive frame's lines, which a game's window opens at times the scale.
constexpr unsigned kShortHeight = 224u;

// The window the person may size and put in full screen, drawn at the display's
// own pixels.
constexpr SDL_WindowFlags kGameWindow = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;

// How long a size of the person's stands before it is kept.
constexpr std::uint64_t kKeepSizeNanos = 500'000'000u;

// Snaggles's own windows, in points.
constexpr int kSettingsWidth = 680;
constexpr int kSettingsHeight = 760;
// Where the controller mapping's presets are kept in the person's files, one `<name>.snagpad` each.
constexpr const char* kPresetsDir = "config/input/presets";
constexpr int kNewDisassemblyWidth = 480;
constexpr int kNewDisassemblyHeight = 200;
constexpr int kStatsWidth = 460;
constexpr int kStatsHeight = 190;
constexpr int kStatsGap = 12;  // between the game's window and the stats window it opens beside
constexpr std::uint64_t kStatsFrameNanos = 1'000'000'000u / 10u;

constexpr std::uint64_t kOwnFrameNanos = 1'000'000'000u / 60u;
constexpr std::uint64_t kMenusNanos = 50'000'000u;

// What the close calls the session's commit while it runs, and what the close
// panel says happens once it is done.
constexpr const char* kCommitStep = "committing the session";
constexpr const char* kClosingNote = "The game will close when done.";

// A chord as the menus carry it, its key as SDL names it.
MenuChord menuChordOf(const player::Chord& chord) {
  return MenuChord{.modifiers = chord.modifiers, .key = SDL_GetScancodeName(static_cast<SDL_Scancode>(chord.key))};
}

// A key pressed as the menus name a chord: its modifiers and its key as SDL
// names it.
MenuChord pressedChord(const SDL_KeyboardEvent& key) {
  std::uint8_t modifiers = 0;
  if ((key.mod & SDL_KMOD_CTRL) != 0) modifiers |= player::kModifierCtrl;
  if ((key.mod & SDL_KMOD_ALT) != 0) modifiers |= player::kModifierAlt;
  if ((key.mod & SDL_KMOD_SHIFT) != 0) modifiers |= player::kModifierShift;
  if ((key.mod & SDL_KMOD_GUI) != 0) modifiers |= player::kModifierCmd;
  return MenuChord{.modifiers = modifiers, .key = SDL_GetScancodeName(key.scancode)};
}

// A size in the window's coordinates, from a kept one in points.
player::WindowSize keptSize(const Settings& settings) {
  return player::WindowSize{.width = static_cast<unsigned>(std::lround(*settings.windowWidth)),
                            .height = static_cast<unsigned>(std::lround(*settings.windowHeight))};
}

// A refusal's text as an alert's: its line, without the newline that ends it.
std::string alertText(std::string text) {
  while (!text.empty() && text.back() == '\n') text.pop_back();
  return text;
}

std::string quoted(const std::filesystem::path& path) {
  const std::filesystem::path named = path.has_filename() ? path : path.parent_path();
  return "“" + named.filename().string() + "”";
}

void show(const Alert& said, SDL_Window* parent) { alert(said.title, said.text, parent); }

// The directory Snaggles's executable is in, where snes_render and snes_verify sit
// beside it for a disassembly to run. SDL's base path is that directory, except in
// the Mac's application bundle, where it is Contents/Resources and the executables
// are in Contents/MacOS.
std::filesystem::path commandsDirectory() {
  const char* const base = SDL_GetBasePath();
  if (base == nullptr) return {};
  const std::filesystem::path directory = std::filesystem::path(base).parent_path();
  if (directory.filename() == "Resources" && directory.parent_path().filename() == "Contents") {
    return directory.parent_path() / "MacOS";
  }
  return directory;
}

// `git` with `arguments`, its standard error and output read together, waited for.
GitResult runGit(const std::vector<std::string>& arguments) {
  std::vector<const char*> argv;
  argv.reserve(arguments.size() + 2u);
  argv.push_back("git");
  for (const std::string& argument : arguments) argv.push_back(argument.c_str());
  argv.push_back(nullptr);
  const SDL_PropertiesID properties = SDL_CreateProperties();
  SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
  SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
  SDL_Process* const process = SDL_CreateProcessWithProperties(properties);
  SDL_DestroyProperties(properties);
  GitResult result;
  if (process == nullptr) return result;
  std::size_t size = 0;
  int status = -1;
  if (void* const output = SDL_ReadProcess(process, &size, &status)) {
    result.output.assign(static_cast<const char*>(output), size);
    SDL_free(output);
  }
  result.status = status;
  SDL_DestroyProcess(process);
  return result;
}

// The bytes of the files Snaggles writes from a string.
std::span<const std::uint8_t> bytesOf(const std::string& text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

}  // namespace

// ---- Snaggles's own windows ----------------------------------------------------

bool OwnWindow::open(const char* title, int width, int height, SDL_WindowFlags flags, std::string& error) {
  window = SDL_CreateWindow(title, width, height, flags | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (window == nullptr) {
    error = SDL_GetError();
    return false;
  }
  renderer = SDL_CreateRenderer(window, nullptr);
  if (renderer == nullptr) {
    error = SDL_GetError();
    close();
    return false;
  }
  SDL_SetRenderVSync(renderer, 0);
  try {
    host = std::make_unique<player::PanelHost>(window, renderer, nullptr, SDL_GPU_TEXTUREFORMAT_INVALID);
  } catch (const std::exception& e) {
    error = e.what();
    close();
    return false;
  }
  // This window draws at the display's density, which Dear ImGui's framebuffer
  // scale already carries, so its text keeps its size in points.
  host->sizeInPoints();
  drawnAt = 0;
  SDL_RaiseWindow(window);
  return true;
}

void OwnWindow::close() {
  host.reset();
  if (renderer != nullptr) SDL_DestroyRenderer(renderer);
  if (window != nullptr) SDL_DestroyWindow(window);
  renderer = nullptr;
  window = nullptr;
}

bool OwnWindow::owns(const SDL_Event& event) const {
  return window != nullptr && SDL_GetWindowFromEvent(&event) == window;
}

// ---- the application -----------------------------------------------------------

App::App(player::CommandLine launch) : launch_(std::move(launch)) {
  launchSettings_ = launchOf(launch_);
  std::string error;
  filesRoot_ = player::userFilesRoot(error);
  if (!filesRoot_) {
    std::cerr << "no user files: " << error << " — Snaggles keeps no settings this time\n";
    return;
  }
  if (const auto bytes = player::UserFiles(*filesRoot_).read(kSettingsName)) {
    saved_ = parseSettings(std::string(bytes->begin(), bytes->end()));
  }
}

App::~App() {
  SDL_RemoveEventWatch(redrawWhileResized, this);
  releasePads();
  stats_.close();
  settings_.close();
  newDisassembly_.close();
  closeEmptyState();
  if (window_ != nullptr) SDL_DestroyWindow(window_);
}

bool SDLCALL App::redrawWhileResized(void* app, SDL_Event* event) {
  // The expose SDL sends from inside a loop of the system's carries 1: a window's
  // live resize on the Mac, and on Windows a menu's loop and a window's move or
  // resize. Whichever window it names, the game's picture and pads are served
  // first, then Snaggles's own window is drawn again. Every other event, from
  // whatever thread pushed it, is left alone.
  if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.data1 == 1) {
    App* const self = static_cast<App*>(app);
    if (self->session_) self->session_->whileHeld();
    self->redraw(event->window.windowID);
  }
  return true;
}

void App::followBackground() {
  if (!session_) {
    backgroundPaused_ = false;
    return;
  }
  const bool active = applicationActive();
  if (!active && shown().pauseInBackground && !backgroundPaused_ && session_->status().running) {
    session_->pause();
    backgroundPaused_ = true;
  } else if (active && backgroundPaused_) {
    backgroundPaused_ = false;
    if (session_->status().resumable) session_->resume();
  }
}

void App::redraw(SDL_WindowID window) {
  if (settings_.isOpen() && SDL_GetWindowID(settings_.window) == window) {
    settings_.drawnAt = 0;
    paintSettings();
  } else if (stats_.isOpen() && SDL_GetWindowID(stats_.window) == window) {
    stats_.drawnAt = 0;
    paintStats();
  }
}

int App::run() {
  registerEvents();
  SDL_AddEventWatch(redrawWhileResized, this);
  installMenuBar();
  installHeldTicks([this] {
    if (session_) session_->whileHeld();
  });
  refreshHotkeys();
  if (thisPlatform() != Platform::Mac) {
    startEmptyFollow();
    openEmptyState();
    if (window_ != nullptr && shown().fullScreen) SDL_SetWindowFullscreen(window_, true);
  }
  idle();
  if (!launch_.options.image.empty()) {
    const std::filesystem::path given = std::filesystem::absolute(launch_.options.image);
    std::error_code error;
    if (std::filesystem::is_directory(given, error)) {
      openDisassembly(given);
    } else {
      queue(applyCommandLine(shown(), launch_), Recent{.kind = Recent::Kind::Game, .path = given});
    }
  } else if (thisPlatform() == Platform::Mac) {
    askForFile(Ask::OpenGame, nullptr);
  }
  // A game running when Snaggles is asked to quit is played out to its own end first:
  // the disassembly's close, its last tree, the save's last write and the commit.
  for (;;) {
    if (session_) {
      if (!session_->step()) endGame();
      continue;
    }
    if (quit_) break;
    if (pending_) {
      openPending();
      continue;
    }
    SDL_Event event;
    if (SDL_WaitEventTimeout(&event, 100)) {
      do {
        static_cast<void>(take(event));
      } while (!quit_ && SDL_PollEvent(&event));
    }
    idle();
  }
  keepWindowSize(true);
  settings_.close();
  releasePads();
  newDisassembly_.close();
  return 0;
}

player::SessionHooks App::hooks(const std::optional<player::WindowFollow>& carried) {
  player::SessionHooks hooks;
  hooks.event = [this](const SDL_Event& event) { return take(event); };
  hooks.idle = [this] { idle(); };
  hooks.keyboardNeedsFocus = true;
  hooks.menuTakes = [this](const player::Chord& chord) { return menuTakes(chord); };
  hooks.pauseAnyGame = true;
  // SDL starts at launch, before any game, so the pads connected then are announced
  // to Snaggles's own loop; each game takes them as it opens.
  hooks.takeConnectedPads = true;
  // Linux's menu bar is drawn over every game; the stats over a game being
  // disassembled while they are attached to its window.
  if (thisPlatform() == Platform::Linux || disassembly_) hooks.overlay = [this] { return drawOver(); };
  hooks.closingNote = kClosingNote;
  // A state that can't be saved or loaded for a reason the person has to act on.
  hooks.alert = [this](const std::string& title, const std::string& text) { alert(title, text, window_); };
  const Settings s = shown();
  hooks.fit = player::Fit{.shape = s.pixelShape,
                          .interfaceScale = interfaceFactor(s.interfaceSize),
                          .followsScale = !(s.windowWidth && s.windowHeight),
                          .follow = carried};
  return hooks;
}

player::RunOptions App::optionsFor(const std::filesystem::path& image,
                                   const std::optional<std::filesystem::path>& disassembly) const {
  if (!launchApplies_ || disassembly) {
    player::RunOptions options = runOptionsFor(shown(), image, disassembly);
    if (launchApplies_) options.unthrottled = launch_.options.unthrottled;
    return options;
  }
  player::CommandLine line = launch_;
  line.options.image = image.string();
  return applyCommandLine(shown(), line);
}

bool App::mayReplace(const std::filesystem::path& opening) {
  if (!session_ || session_->status().closing) return true;
  const std::string text =
      disassembly_ ? "Its disassembly finishes first and writes its last tree, which can take a few minutes. " +
                         quoted(opening) + " opens once it's done."
                   : quoted(opening) + " opens once it closes.";
  return confirm("Close " + quoted(running_) + "?", text, "Close and Open", window_);
}

void App::queue(player::RunOptions options, Recent entry) {
  pending_ = std::move(options);
  pendingEntry_ = std::move(entry);
  if (session_) session_->requestStop();
}

void App::openPending() {
  if (!pending_ || session_) return;
  const player::RunOptions options = *std::exchange(pending_, std::nullopt);
  open(options, pendingEntry_);
}

void App::open(player::RunOptions options, const Recent& entry) {
  if (options.liveOptions.commands.empty()) options.liveOptions.commands = commandsDirectory();
  const std::filesystem::path image = options.image;
  disassembly_.reset();
  commit_.reset();
  if (entry.kind == Recent::Kind::Disassembly) {
    disassembly_ = entry.path;
    // The session's commit, the close's last step, on the disassembly's own thread.
    if (saved_.commitEachSession) {
      commit_ = std::make_shared<CommitReport>();
      options.liveOptions.closingStepName = kCommitStep;
      options.liveOptions.closingStep = [folder = entry.path, report = commit_](const player::TreeSummary& last) {
        const Committed done = commitSession(
            folder, sessionMessage(runRecords(folder), last.files, last.instructions, last.entries), runGit);
        if (done.started && done.error.empty()) return;
        const std::lock_guard lock(report->mutex);
        report->failure = done.started ? done.error : std::string("Git could not be started.");
      };
    }
  }
  const bool mac = thisPlatform() == Platform::Mac;
  const auto refuse = [&](const std::string& text) {
    disassembly_.reset();
    commit_.reset();
    alert(quoted(image) + " Can't Be Opened", alertText(text), mac ? nullptr : window_);
    if (!mac) openEmptyState();
  };
  // Away from the Mac the window carries on from the empty state. A window made
  // again for a game drawn on the GPU opens at the size the window had out of full
  // screen and enters full screen once the game is open, where the window was in it.
  const Settings s = shown();
  const bool remade = !mac && (options.gpuPpu || window_ == nullptr);
  const bool wasFullScreen = remade && fullScreen();
  std::optional<player::WindowFollow> carried;
  if (!mac) {
    carried = emptyFollow_;
    if (remade) {
      const player::WindowSize windowed = carried->returning.value_or(carried->asked);
      carried->asked = windowed;
      carried->fullScreen = false;
      carried->returning.reset();
    }
  }
  auto session = std::make_unique<player::GameSession>(options, hooks(carried));
  if (const std::optional<player::Refusal> refused = session->prepare()) return refuse(refused->text);
  // Under a disassembly, a request to close from outside the window starts the
  // disassembly's close and each one after it is answered, as snes_player does.
  if (!options.disasmDir.empty()) {
    requests_.emplace();
    session->setCloseRequests(&*requests_);
  }
  if (const std::optional<player::Refusal> refused = session->build()) {
    session.reset();
    requests_.reset();
    return refuse(refused->text);
  }
  if (mac) {
    // At the person's kept size, or the preset's, which the session sets again.
    const player::WindowSize size = s.windowWidth && s.windowHeight
                                        ? keptSize(s)
                                        : player::presetSize(options.scale, kShortHeight, aspect());
    window_ = SDL_CreateWindow(image.stem().string().c_str(), static_cast<int>(size.width),
                               static_cast<int>(size.height), session->windowFlags() | kGameWindow);
    if (window_ == nullptr) {
      session.reset();
      requests_.reset();
      return refuse(std::string("A window can't be opened: ") + SDL_GetError());
    }
  } else {
    // The empty state gives the window back. A window drawn through a renderer is
    // made again for a game drawn on the GPU, and the menu bar set on it again,
    // since the two cannot share a window one after the other on every platform.
    closeEmptyState();
    if (options.gpuPpu || window_ == nullptr) {
      int x = SDL_WINDOWPOS_UNDEFINED;
      int y = SDL_WINDOWPOS_UNDEFINED;
      if (window_ != nullptr) {
        SDL_GetWindowPosition(window_, &x, &y);
        SDL_DestroyWindow(window_);
      }
      const player::WindowSize size = carried->asked.width != 0u && carried->asked.height != 0u
                                          ? carried->asked
                                          : player::presetSize(options.scale, kShortHeight, aspect());
      window_ = SDL_CreateWindow(image.stem().string().c_str(), static_cast<int>(size.width),
                                 static_cast<int>(size.height), kGameWindow);
      if (window_ == nullptr) {
        session.reset();
        requests_.reset();
        std::cerr << "a window can't be opened: " << SDL_GetError() << "\n";
        quit_ = true;
        return;
      }
      SDL_SetWindowPosition(window_, x, y);
      attachMenuBar(window_);
      // The new window is held as the game takes it, should the game not open.
      emptyFollow_ = *carried;
    }
    SDL_SetWindowTitle(window_, image.stem().string().c_str());
  }
  minimum_.reset();
  limitWindow();
  gameOnGpu_ = options.gpuPpu;
  session_ = std::move(session);
  if (const std::optional<player::Refusal> refused = session_->open(window_)) {
    session_.reset();
    if (mac) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
    }
    requests_.reset();
    return refuse(refused->text);
  }
  // The slot the person last chose, in this game as in every other.
  session_->setStateSlot(saved_.stateSlot, false);
  running_ = entry.path;
  if ((mac && s.fullScreen) || wasFullScreen) SDL_SetWindowFullscreen(window_, true);
  if (disassembly_) {
    statsShown_ = true;
    showStats();
  }
  addRecent(saved_.recent, entry);
  save();
  refreshHotkeys();
}

void App::endGame() {
  keepWindowSize(true);
  // Away from the Mac the empty state holds the window as the game left it.
  if (const std::optional<player::WindowFollow> follow = session_->windowFollow()) emptyFollow_ = *follow;
  static_cast<void>(session_->close());
  session_.reset();
  requests_.reset();
  // The stats window first: away from the Mac it belongs to the game's window.
  statsShown_ = false;
  hideStats();
  if (thisPlatform() == Platform::Mac) {
    if (window_ != nullptr) SDL_DestroyWindow(window_);
    window_ = nullptr;
  } else {
    if (window_ != nullptr && std::exchange(gameOnGpu_, false)) {
      // A window the GPU device drew into is made again for the empty state's
      // renderer, at its size out of full screen and in its place, and enters full
      // screen where it was in it.
      int x = SDL_WINDOWPOS_UNDEFINED;
      int y = SDL_WINDOWPOS_UNDEFINED;
      SDL_GetWindowPosition(window_, &x, &y);
      const bool wasFullScreen = fullScreen();
      emptyFollow_.asked = emptyFollow_.returning.value_or(emptyFollow_.asked);
      emptyFollow_.fullScreen = false;
      emptyFollow_.returning.reset();
      SDL_DestroyWindow(window_);
      window_ = nullptr;
      openEmptyState();
      if (window_ != nullptr) {
        SDL_SetWindowPosition(window_, x, y);
        if (wasFullScreen) SDL_SetWindowFullscreen(window_, true);
      }
    } else {
      openEmptyState();
    }
  }
  launchApplies_ = false;
  const std::shared_ptr<CommitReport> report = std::exchange(commit_, nullptr);
  disassembly_.reset();
  refreshHotkeys();
  idle();
  if (report) {
    std::string failure;
    {
      const std::lock_guard lock(report->mutex);
      failure = report->failure;
    }
    if (!failure.empty()) alert("Snaggles Couldn't Save This Session in Git", failure, window_);
  }
}

bool App::take(const SDL_Event& event) {
  if (const std::optional<Answer> answer = answerOf(event)) {
    answered(*answer);
    return true;
  }
  if (const std::optional<MenuCommand> chosen = commandOf(event)) {
    command(chosen->command, chosen->value);
    return true;
  }
  if (isReopen(event)) {
    if (!session_ && !settings_.isOpen() && !newDisassembly_.isOpen()) askForFile(Ask::OpenGame, nullptr);
    return true;
  }
  if (event.type == SDL_EVENT_QUIT) {
    // The game sees it too, and ends as its window's close button ends it.
    quit_ = true;
    pending_.reset();
    return false;
  }
  if (settings_.owns(event)) {
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
      settings_.close();
      shownMenus_.reset();
    } else {
      settings_.host->event(event);
    }
    return true;
  }
  if (stats_.owns(event)) {
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
      statsShown_ = false;
      hideStats();
    } else if (event.type == SDL_EVENT_WINDOW_MOVED) {
      // Where the person leaves it is where it opens next time.
      saved_.stats.x = static_cast<float>(event.window.data1);
      saved_.stats.y = static_cast<float>(event.window.data2);
      save();
    } else {
      stats_.host->event(event);
    }
    return true;
  }
  if (newDisassembly_.owns(event)) {
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
      newDisassembly_.close();
      shownMenus_.reset();
    } else {
      newDisassembly_.host->event(event);
    }
    return true;
  }
  const bool ours = window_ != nullptr && SDL_GetWindowFromEvent(&event) == window_;
  if (ours) watchWindow(event);
  if (ours && chord(event)) return true;
  // With no game the empty state's context takes the window's events.
  if (ours && !session_ && emptyHost_ != nullptr) {
    emptyHost_->event(event);
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit_ = true;
    return true;
  }
  // Away from the Mac the window's close button quits, the game ending first.
  if (thisPlatform() != Platform::Mac && event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ours) {
    quit_ = true;
    pending_.reset();
  }
  return false;
}

bool App::chord(const SDL_Event& event) {
  if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) return false;
  // The full-screen key is taken before the game sees it, on every platform.
  if (isFullScreenKey(pressedChord(event.key), thisPlatform())) {
    command(Command::FullScreen, 0);
    return true;
  }
  if (thisPlatform() == Platform::Mac) return false;
  const SDL_Keymod mod = event.key.mod;
  if ((mod & SDL_KMOD_CTRL) == 0 || (mod & (SDL_KMOD_ALT | SDL_KMOD_SHIFT | SDL_KMOD_GUI)) != 0) return false;
  switch (event.key.scancode) {
    case SDL_SCANCODE_O: command(Command::OpenGame, 0); return true;
    case SDL_SCANCODE_W: command(Command::CloseGame, 0); return true;
    case SDL_SCANCODE_COMMA: command(Command::Settings, 0); return true;
    case SDL_SCANCODE_D:
      if (!disassembly_) return false;
      command(Command::ToggleStats, 0);
      return true;
    case SDL_SCANCODE_Q:
      if (thisPlatform() != Platform::Linux) return false;
      command(Command::Quit, 0);
      return true;
    default: return false;
  }
}

void App::command(Command command, int value) {
#if defined(__APPLE__)
  // Going another way from the menus closes a game chooser standing on its own.
  if (command == Command::NewDisassembly || command == Command::OpenDisassembly || command == Command::OpenRecent) {
    dismissFreeChooser();
  }
#endif
  switch (command) {
    case Command::Settings:
      openSettings();
      break;
    case Command::OpenGame:
      askForFile(Ask::OpenGame, window_);
      break;
    case Command::NewDisassembly:
      openNewDisassembly();
      break;
    case Command::OpenDisassembly:
      askForFolder(Ask::OpenDisassembly, window_);
      break;
    case Command::ToggleStats:
      if (disassembly_) {
        statsShown_ = !statsShown_;
        if (statsShown_) {
          showStats();
        } else {
          hideStats();
        }
      }
      break;
    case Command::OpenRecent: {
      if (value < 0 || static_cast<std::size_t>(value) >= saved_.recent.size()) break;
      const Recent entry = saved_.recent[static_cast<std::size_t>(value)];
      std::error_code error;
      if (!std::filesystem::exists(entry.path, error)) {
        alert(quoted(entry.path) + " Can't Be Found", "It may have been moved or renamed.", window_);
        std::erase(saved_.recent, entry);
        save();
        break;
      }
      if (!mayReplace(entry.path)) break;
      if (entry.kind == Recent::Kind::Disassembly) {
        openDisassembly(entry.path);
      } else {
        queue(optionsFor(entry.path, std::nullopt), entry);
      }
      break;
    }
    case Command::AttachStats:
      saved_.statsAttached = !saved_.statsAttached;
      save();
      if (disassembly_ && statsShown_) {
        if (saved_.statsAttached) {
          hideStats();
        } else {
          statsMoving_ = false;
          showStats();
        }
      }
      break;
    case Command::ClearRecent:
      saved_.recent.clear();
      save();
      break;
    case Command::CloseWindow:
    case Command::CloseGame:
      if (settings_.isOpen() && SDL_GetKeyboardFocus() == settings_.window) {
        settings_.close();
      } else if (newDisassembly_.isOpen() && SDL_GetKeyboardFocus() == newDisassembly_.window) {
        newDisassembly_.close();
      } else if (stats_.isOpen() && SDL_GetKeyboardFocus() == stats_.window) {
        statsShown_ = false;
        hideStats();
      } else if (session_) {
        session_->requestStop();
      }
      break;
    case Command::Quit:
      quit_ = true;
      pending_.reset();
      if (session_) session_->requestStop();
      break;
    case Command::Resume:
      if (session_) session_->resume();
      break;
    case Command::Pause:
      if (session_) session_->pause();
      break;
    case Command::Stop:
      if (session_) session_->requestStop();
      break;
    case Command::Reset:
      if (session_) session_->reset();
      break;
    case Command::SaveState:
      if (session_) session_->saveState();
      break;
    case Command::LoadState:
      if (session_) session_->loadState();
      break;
    case Command::StateSlot:
      if (session_ && value >= 1 && static_cast<unsigned>(value) <= player::kStateSlots) {
        session_->setStateSlot(static_cast<unsigned>(value));
      }
      break;
    case Command::NextSlot:
      if (session_) session_->stepStateSlot(1);
      break;
    case Command::PreviousSlot:
      if (session_) session_->stepStateSlot(-1);
      break;
    case Command::Speed:
      if (session_) {
        session_->setSpeed(value == 0 ? player::Speed{.percent = 100u, .unlimited = true}
                                      : player::Speed{.percent = static_cast<unsigned>(value), .unlimited = false});
      }
      break;
    case Command::WindowSize: {
      Settings after = shown();
      after.windowSize = static_cast<unsigned>(value);
      after.windowWidth.reset();
      after.windowHeight.reset();
      change(after);
      applyPreset(after.windowSize);
      break;
    }
    case Command::FullScreen:
      toggleFullScreen();
      break;
    case Command::PortKind: {
      Settings after = shown();
      after.ports[static_cast<std::size_t>(portOfValue(value))] = kindOfValue(value);
      change(after);
      break;
    }
    default:
      break;
  }
  shownMenus_.reset();
}

void App::answered(const Answer& answer) {
  if (!answer.path) {
    if (!answer.error.empty()) std::cerr << "the chooser could not be shown: " << answer.error << "\n";
    if (answer.ask == Ask::FirstGame) firstGameFor_.reset();
    return;
  }
  const std::filesystem::path& path = *answer.path;
  Settings after = shown();
  switch (answer.ask) {
    case Ask::OpenGame:
      if (!mayReplace(path)) return;
      queue(optionsFor(path, std::nullopt), Recent{.kind = Recent::Kind::Game, .path = path});
      return;
    case Ask::DisassemblyGame:
      newChoice_.game = path;
      return;
    case Ask::DisassemblyFolder:
      newChoice_.folder = path;
      return;
    case Ask::OpenDisassembly:
      if (!mayReplace(path)) return;
      openDisassembly(path);
      return;
    case Ask::FirstGame:
      if (const std::optional<std::filesystem::path> folder = std::exchange(firstGameFor_, std::nullopt)) {
        if (makeDisassembly(path, *folder)) openDisassembly(*folder);
      }
      return;
    case Ask::Mapping:
      importMapping(path);
      return;
    case Ask::ReplayScript:
      after.replay = Replay::Script;
      after.replayPath = path.string();
      break;
    case Ask::ReplayFolder:
      after.replay = Replay::Folder;
      after.replayPath = path.string();
      break;
    case Ask::RecordFolder:
      after.recordFolder = path.string();
      break;
    case Ask::BufferFolder:
      after.bufferFolder = path.string();
      break;
  }
  change(after);
}

Settings App::shown() const { return launchApplies_ ? overlay(saved_, launchSettings_) : saved_; }

void App::change(const Settings& after) {
  const Settings before = shown();
  takeChanges(saved_, launchSettings_, before, after);
  const Settings now = shown();
  // Play Sound, Pixel Shape, Interface Size and what is in each controller port
  // apply at once, and Window Size where the person chose one (`applyPreset`); the
  // rest applies to the next game.
  if (session_ && now.sound != before.sound) session_->setMute(!now.sound);
  for (const JoypadPort port : {JoypadPort::One, JoypadPort::Two}) {
    const std::size_t at = static_cast<std::size_t>(port);
    if (session_ && now.ports[at] != before.ports[at]) session_->setPortKind(port, now.ports[at]);
  }
  if (now.pixelShape != before.pixelShape) {
    // A smaller window is allowed before the window takes the new shape's size, and
    // a larger one is required once it has (`limitWindow`).
    if (now.pixelShape == player::PixelShape::Square) limitWindow();
    if (session_) {
      session_->setPixelShape(now.pixelShape);
    } else if (window_ != nullptr && emptyRenderer_ != nullptr) {
      if (const std::optional<player::WindowSize> size = emptyFollow_.shaped(kShortHeight, aspect(), bandPoints())) {
        SDL_SetWindowSize(window_, static_cast<int>(size->width), static_cast<int>(size->height));
      }
    }
  }
  if (now.interfaceSize != before.interfaceSize) {
    const float factor = interfaceFactor(now.interfaceSize);
    if (session_) session_->setInterfaceScale(factor);
    if (emptyHost_ != nullptr) emptyHost_->scaleText(factor);
  }
  // Another mapping, a preset chosen or a file the launch named, applies at once.
  if (now.mapping != before.mapping) {
    readMapping();
    std::string error;
    if (session_ && mapping_.error.empty() && !session_->setMapping(mapping_.config, error)) {
      std::cerr << "the mapping could not be applied: " << error << "\n";
    }
    refreshHotkeys();
  }
  // The typed fields take the new values at the next drawing.
  settingsEdits_.seeded = false;
  save();
  shownMenus_.reset();
}

void App::save() {
  if (!filesRoot_) return;
  try {
    player::UserFiles(*filesRoot_).write(kSettingsName, bytesOf(writeSettings(saved_)));
  } catch (const std::exception& e) {
    std::cerr << "the settings could not be written: " << e.what() << "\n";
  }
}

void App::idle() {
  // A slot chosen from the keys is kept as one chosen from the menu is.
  if (session_ && session_->stateSlot() != saved_.stateSlot) {
    saved_.stateSlot = session_->stateSlot();
    save();
    shownMenus_.reset();
  }
  const std::uint64_t now = SDL_GetTicksNS();
  if (!shownMenus_ || now - menusAt_ >= kMenusNanos) {
    menusAt_ = now;
    const MenuState state = menuState();
    if (!shownMenus_ || state != *shownMenus_) {
      std::vector<Menu> bar = menuBar(state, thisPlatform());
      updateMenuBar(bar);
      drawnBar_ = std::move(bar);
      shownMenus_ = state;
    }
  }
  paintSettings();
  paintNewDisassembly();
  paintStats();
  followBackground();
  if (!session_) paintEmptyState();
  limitWindow();
  keepWindowSize(false);
}

MenuState App::menuState() const {
  MenuState state;
  state.hasGame = session_ != nullptr;
  if (session_) {
    const player::SessionStatus status = session_->status();
    state.running = status.running;
    state.resumable = status.resumable;
    state.closing = status.closing;
    state.disassembling = status.disassembling;
    state.loadsStates = status.loadsStates;
    state.speed = session_->speed();
  }
  state.stateSlot = session_ ? session_->stateSlot() : saved_.stateSlot;
  if (session_) {
    for (unsigned slot = 1; slot <= player::kStateSlots; ++slot) state.slotsKept[slot - 1u] = session_->stateKept(slot);
  }
  state.statsShown = state.disassembling && statsShown_;
  state.statsAttached = saved_.statsAttached;
  state.hasWindow = window_ != nullptr;
  state.fullScreen = fullScreen();
  state.scale = currentPreset();
  state.ports = shown().ports;
  state.recent = recentEntries(saved_.recent);
  for (const player::Hotkey hotkey : player::allHotkeys()) {
    const std::vector<player::Chord>& chords = hotkeys_.of(hotkey);
    if (!chords.empty()) state.chords[static_cast<std::size_t>(hotkey)] = menuChordOf(chords.front());
  }
  const SDL_Window* const focused = SDL_GetKeyboardFocus();
  state.ownWindowFocused = (settings_.isOpen() && focused == settings_.window) ||
                           (newDisassembly_.isOpen() && focused == newDisassembly_.window) ||
                           (stats_.isOpen() && focused == stats_.window);
  return state;
}

void App::refreshHotkeys() {
  if (session_) {
    hotkeys_ = session_->hotkeys();
  } else {
    std::string error;
    const std::optional<player::HotkeyMap> hotkeys = player::hotkeysFor(shown().mapping, error);
    hotkeys_ = hotkeys ? *hotkeys : player::HotkeyMap{};
  }
  shownMenus_.reset();
}

bool App::menuTakes(const player::Chord& chord) const {
  const std::vector<player::Hotkey>& hotkeys = player::allHotkeys();
  return std::any_of(hotkeys.begin(), hotkeys.end(), [&](player::Hotkey hotkey) {
    const std::vector<player::Chord>& chords = hotkeys_.of(hotkey);
    return !chords.empty() && chords.front() == chord && menuCarries(menuChordOf(chord), thisPlatform());
  });
}

// ---- the Settings and New Disassembly windows ------------------------------------

void App::openSettings() {
  if (settings_.isOpen()) {
    SDL_RaiseWindow(settings_.window);
    return;
  }
  std::string error;
  if (!settings_.open("Settings", kSettingsWidth, kSettingsHeight, SDL_WINDOW_RESIZABLE, error)) {
    alert("The Settings Window Can't Be Opened", error, window_);
    return;
  }
  settingsEdits_ = SettingsEdits{};
  readMapping();
  shownMenus_.reset();
}

std::vector<MappingPreset> App::readPresets(const player::PadConfig& shipped) const {
  std::vector<MappingPreset> presets;
  if (!filesRoot_) return presets;
  const std::filesystem::path folder = player::UserFiles(*filesRoot_).pathFor(kPresetsDir);
  std::error_code error;
  for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder, error)) {
    if (entry.path().extension() != ".snagpad") continue;
    std::ifstream in(entry.path(), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string refusal;
    std::optional<player::PadConfig> config = player::parsePadConfig(text, refusal);
    if (!config) {
      std::cerr << entry.path().string() << ": " << refusal << "\n";
      continue;
    }
    player::fillFrom(*config, shipped);
    presets.push_back(MappingPreset{.name = entry.path().stem().string(), .config = *config});
  }
  std::sort(presets.begin(), presets.end(),
            [](const MappingPreset& a, const MappingPreset& b) { return a.name < b.name; });
  return presets;
}

void App::selectPreset(const std::string& name) {
  Settings after = shown();
  after.mapping = name.empty() || !filesRoot_ ? std::string() : presetPath(name).string();
  if (after.mapping == shown().mapping) return;
  change(after);
}

std::filesystem::path App::presetPath(const std::string& name) const {
  return player::UserFiles(*filesRoot_).pathFor(std::string(kPresetsDir) + "/" + name + ".snagpad");
}

void App::importMapping(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    alert(quoted(path) + " Can't Be Imported", "Snaggles couldn't read it.", settings_.window);
    return;
  }
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::string error;
  const std::optional<player::PadConfig> theirs = player::parsePadConfig(text, error);
  if (!theirs) {
    alert(quoted(path) + " Can't Be Imported", error, settings_.window);
    return;
  }
  if (!filesRoot_) {
    static_cast<void>(player::userFilesRoot(error));
    alert(quoted(path) + " Can't Be Imported", error, settings_.window);
    return;
  }
  // The preset is named after the file; a name the Preset pop-up keeps for itself
  // (`default.snagpad`) is told apart by a word in front.
  std::string name = path.stem().string();
  if (!presetNameReads(name)) name = "Imported " + name;
  try {
    player::UserFiles(*filesRoot_).write(std::string(kPresetsDir) + "/" + name + ".snagpad", bytesOf(text));
  } catch (const std::exception& e) {
    alert(quoted(path) + " Can't Be Imported", e.what(), settings_.window);
    return;
  }
  selectPreset(name);
  readMapping();
}

void App::savePreset(const std::string& name) {
  if (!filesRoot_) {
    std::string error;
    static_cast<void>(player::userFilesRoot(error));
    alert("The Preset Can't Be Saved", error, settings_.window);
    return;
  }
  try {
    player::UserFiles(*filesRoot_)
        .write(std::string(kPresetsDir) + "/" + name + ".snagpad", bytesOf(player::writePadConfig(mapping_.config)));
  } catch (const std::exception& e) {
    alert("The Preset Can't Be Saved", e.what(), settings_.window);
    return;
  }
  selectPreset(name);
  readMapping();
}

void App::deletePreset(const std::string& name) {
  if (!filesRoot_) return;
  if (!confirm("Delete the Preset " + quoted(std::filesystem::path(name)) + "?", "This can't be undone.", "Delete", settings_.window)) {
    return;
  }
  static_cast<void>(player::UserFiles(*filesRoot_).remove(std::string(kPresetsDir) + "/" + name + ".snagpad"));
  if (shown().mapping == presetPath(name).string()) selectPreset(std::string());
  readMapping();
}

void App::readMapping() {
  mapping_ = MappingView{};
  mapping_.keyName = [](player::KeyId key) { return std::string(SDL_GetScancodeName(static_cast<SDL_Scancode>(key))); };
  mapping_.idFor = [](std::string_view name) -> std::optional<player::KeyId> {
    const SDL_Scancode code = SDL_GetScancodeFromName(std::string(name).c_str());
    if (code == SDL_SCANCODE_UNKNOWN) return std::nullopt;
    return static_cast<player::KeyId>(code);
  };
  mapping_.keyboard = player::thisKeyboard();
  mapping_.escape = SDL_SCANCODE_ESCAPE;
  mapping_.modifierKeys = {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT,
                           SDL_SCANCODE_LALT,  SDL_SCANCODE_RALT,  SDL_SCANCODE_LGUI,   SDL_SCANCODE_RGUI};
  std::string error;
  const std::optional<player::PadConfig> shipped = player::parsePadConfig(player::kDefaultPadConfig, error);
  const std::optional<player::UserFiles> files =
      filesRoot_ ? std::optional<player::UserFiles>(player::UserFiles(*filesRoot_)) : std::nullopt;
  mappingPath_ = player::chooseConfigPath(shown().mapping, files ? &*files : nullptr);
  if (!shown().mapping.empty()) {
    const std::filesystem::path named(shown().mapping);
    mapping_.presetName = filesRoot_ && named.parent_path() == player::UserFiles(*filesRoot_).pathFor(kPresetsDir)
                              ? named.stem().string()
                              : named.filename().string();
  }
  mapping_.config = shipped.value_or(player::PadConfig{});
  mapping_.builtIn = mapping_.config;
  mapping_.presets = readPresets(shipped.value_or(player::PadConfig{}));
  if (mappingPath_.empty()) return;
  std::ifstream in(mappingPath_, std::ios::binary);
  if (!in) {
    mapping_.error = "cannot open " + mappingPath_;
    return;
  }
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::optional<player::PadConfig> theirs = player::parsePadConfig(text, error);
  if (!theirs) {
    mapping_.error = mappingPath_ + ": " + error;
    return;
  }
  if (shipped) player::fillFrom(*theirs, *shipped);
  mapping_.config = *theirs;
  // The person's own mapping, changed from the shipped one, reads as Custom.
  if (shown().mapping.empty() && mapping_.config != mapping_.builtIn) mapping_.presetName = "Custom";
}

void App::writeMapping(const std::string& text) {
  std::filesystem::path target = mappingPath_;
  if (target.empty()) {
    std::string error;
    if (!filesRoot_) {
      static_cast<void>(player::userFilesRoot(error));
      alert("The Mapping Can't Be Written", error, settings_.window);
      return;
    }
    target = player::UserFiles(*filesRoot_).pathFor(player::kDefaultPadConfigName);
  }
  try {
    player::UserFiles(target.parent_path()).write(target.filename().string(), bytesOf(text));
  } catch (const std::exception& e) {
    alert("The Mapping Can't Be Written", e.what(), settings_.window);
    return;
  }
  readMapping();
  if (session_ && mapping_.error.empty()) {
    std::string error;
    if (!session_->setMapping(mapping_.config, error)) std::cerr << "the mapping could not be applied: " << error << "\n";
  }
  refreshHotkeys();
}

void App::holdPads() {
  int count = 0;
  SDL_JoystickID* const ids = SDL_GetGamepads(&count);
  const std::span<const SDL_JoystickID> connected(ids, ids != nullptr ? static_cast<std::size_t>(count) : 0u);
  std::erase_if(heldPads_, [&](const HeldPad& pad) {
    if (std::find(connected.begin(), connected.end(), pad.id) != connected.end()) return false;
    SDL_CloseGamepad(pad.handle);
    return true;
  });
  for (const SDL_JoystickID id : connected) {
    if (std::any_of(heldPads_.begin(), heldPads_.end(), [id](const HeldPad& pad) { return pad.id == id; })) continue;
    if (SDL_Gamepad* const handle = SDL_OpenGamepad(id)) heldPads_.push_back(HeldPad{.id = id, .handle = handle});
  }
  SDL_free(ids);
}

void App::releasePads() {
  for (const HeldPad& pad : heldPads_) SDL_CloseGamepad(pad.handle);
  heldPads_.clear();
}

CaptureInput App::captureInput() const {
  CaptureInput input;
  if (settings_.isOpen() && SDL_GetKeyboardFocus() == settings_.window) {
    int count = 0;
    const bool* const state = SDL_GetKeyboardState(&count);
    for (int code = 0; code < count; ++code) {
      if (state[code]) input.keysDown.push_back(static_cast<player::KeyId>(code));
    }
    const SDL_Keymod held = SDL_GetModState();
    unsigned modifiers = 0;
    if ((held & SDL_KMOD_GUI) != 0) modifiers |= player::kModifierCmd;
    if ((held & SDL_KMOD_CTRL) != 0) modifiers |= player::kModifierCtrl;
    if ((held & SDL_KMOD_ALT) != 0) modifiers |= player::kModifierAlt;
    if ((held & SDL_KMOD_SHIFT) != 0) modifiers |= player::kModifierShift;
    input.modifiers = static_cast<std::uint8_t>(modifiers);
  }
  for (const HeldPad& pad : heldPads_) {
    const char* const name = SDL_GetGamepadName(pad.handle);
    input.pads.push_back(CapturePad{.input = player::padInputOf(pad.handle),
                                    .family = player::padFamilyOf(SDL_GetGamepadType(pad.handle)),
                                    .labels = player::faceLabelsOf(pad.handle),
                                    .name = name != nullptr ? name : ""});
  }
  return input;
}

void App::paintSettings() {
  if (!settings_.isOpen()) {
    releasePads();
    return;
  }
  const std::uint64_t now = SDL_GetTicksNS();
  if (now - settings_.drawnAt < kOwnFrameNanos) return;
  settings_.drawnAt = now;
  CaptureInput input;
  if (settingsOnControls_) {
    holdPads();
    input = captureInput();
  } else {
    releasePads();
  }
  const SettingsView view{.gameOpen = session_ != nullptr,
                          .disassembling = session_ && session_->status().disassembling,
                          .cores = static_cast<unsigned>(std::max(SDL_GetNumLogicalCPUCores(), 1)),
                          .customSize = !currentPreset().has_value(),
                          .mapping = &mapping_,
                          .capture = &input,
                          .mappingFile = mappingPath_};
  settings_.host->begin();
  SettingsLayout layout;
  const SettingsActions did = drawSettings(shown(), settingsEdits_, view, &layout);
  settingsOnControls_ = layout.tab == SettingsTab::Controls;
  SDL_SetRenderDrawColor(settings_.renderer, 28, 28, 32, 255);
  SDL_RenderClear(settings_.renderer);
  settings_.host->end(settings_.renderer);
  SDL_RenderPresent(settings_.renderer);
  const MappingActions& mapped = did.mapping;
  if (mapped.changed) writeMapping(player::writePadConfig(*mapped.changed));
  if (mapped.importFile) askForFile(Ask::Mapping, settings_.window);
  if (mapped.choosePreset) selectPreset(*mapped.choosePreset);
  // Default, chosen or by Reset All to Default, is the shipped mapping: it is
  // selected and the person's own mapping takes the shipped one again. A preset
  // selected before is left as it was.
  if (mapped.resetToBuiltIn || (mapped.choosePreset && mapped.choosePreset->empty())) {
    selectPreset(std::string());
    writeMapping(std::string(player::kDefaultPadConfig));
  }
  if (mapped.savePreset) savePreset(*mapped.savePreset);
  if (mapped.deletePreset) deletePreset(*mapped.deletePreset);
  if (did.changed) change(*did.changed);
  if (did.preset) applyPreset(*did.preset);
  if (did.choose) {
    const bool file = *did.choose == Ask::Mapping || *did.choose == Ask::ReplayScript;
    if (file) {
      askForFile(*did.choose, settings_.window);
    } else {
      askForFolder(*did.choose, settings_.window);
    }
  }
}

void App::openNewDisassembly() {
  if (newDisassembly_.isOpen()) {
    SDL_RaiseWindow(newDisassembly_.window);
    return;
  }
  std::string error;
  if (!newDisassembly_.open("New Disassembly", kNewDisassemblyWidth, kNewDisassemblyHeight, 0, error)) {
    alert("The New Disassembly Window Can't Be Opened", error, window_);
    return;
  }
  newChoice_ = NewDisassemblyChoice{};
  shownMenus_.reset();
}

void App::paintNewDisassembly() {
  if (!newDisassembly_.isOpen()) return;
  const std::uint64_t now = SDL_GetTicksNS();
  if (now - newDisassembly_.drawnAt < kOwnFrameNanos) return;
  newDisassembly_.drawnAt = now;
  newDisassembly_.host->begin();
  const NewDisassemblyActions did = drawNewDisassembly(newChoice_);
  SDL_SetRenderDrawColor(newDisassembly_.renderer, 28, 28, 32, 255);
  SDL_RenderClear(newDisassembly_.renderer);
  newDisassembly_.host->end(newDisassembly_.renderer);
  SDL_RenderPresent(newDisassembly_.renderer);
  if (did.chooseGame) askForFile(Ask::DisassemblyGame, newDisassembly_.window);
  if (did.chooseFolder) askForFolder(Ask::DisassemblyFolder, newDisassembly_.window);
  if (did.cancel) {
    newDisassembly_.close();
    shownMenus_.reset();
  }
  if (did.create && newChoice_.game && newChoice_.folder) {
    const std::filesystem::path game = *newChoice_.game;
    const std::filesystem::path folder = *newChoice_.folder;
    if (mayReplace(folder) && makeDisassembly(game, folder)) {
      newDisassembly_.close();
      shownMenus_.reset();
      openDisassembly(folder);
    }
  }
}

// ---- disassemblies -------------------------------------------------------------

void App::openDisassembly(const std::filesystem::path& folder) {
  ProjectRefusal refusal = ProjectRefusal::None;
  std::string game;
  const std::optional<Project> project = openProject(folder, refusal, game);
  if (!project) {
    show(alertFor(refusal, folder, game), window_);
    if (refusal == ProjectRefusal::NotYet) {
      firstGameFor_ = folder;
      askForFile(Ask::FirstGame, window_);
    }
    return;
  }
  queue(optionsFor(projectImage(*project), folder), Recent{.kind = Recent::Kind::Disassembly, .path = folder});
}

bool App::makeDisassembly(const std::filesystem::path& game, const std::filesystem::path& folder) {
  SDL_Window* const parent = newDisassembly_.isOpen() ? newDisassembly_.window : window_;
  const std::optional<std::vector<std::uint8_t>> rom = readBytes(game);
  if (!rom) {
    alert(quoted(game) + " Can't Be Opened", "Snaggles couldn't read it.", parent);
    return false;
  }
  const std::string name = game.filename().string();
  const FolderCheck check = checkFolder(folder, *rom, name);
  if (check == FolderCheck::AnotherGame || check == FolderCheck::NotEmpty) {
    show(alertFor(check, folder), parent);
    return false;
  }
  // The game's copy, under its own file name, unless the folder holds it already.
  const std::filesystem::path copy = folder / name;
  std::error_code error;
  if (!std::filesystem::exists(copy, error)) {
    std::filesystem::copy_file(game, copy, error);
    if (error) {
      alert(quoted(game) + " Can't Be Copied", error.message(), parent);
      return false;
    }
  }
  // The project file, from the copy read back, unless the folder has one of this game.
  if (projectFiles(folder).empty()) {
    const std::optional<std::vector<std::uint8_t>> copied = readBytes(copy);
    if (!copied) {
      alert(quoted(copy) + " Can't Be Read", "Snaggles couldn't read the game's copy.", parent);
      return false;
    }
    const Project project{.folder = folder, .game = name, .sha1 = player::gameHash(*copied)};
    try {
      player::UserFiles(folder).write(projectFileFor(folder).filename().string(), bytesOf(writeProject(project)));
    } catch (const std::exception& e) {
      alert(quoted(folder) + " Can't Be Written To", e.what(), parent);
      return false;
    }
  }
  const Created created = createHistory(folder, name, saved_.gitRepository, runGit);
  if (!created.started && !gitUnavailableSaid_) {
    gitUnavailableSaid_ = true;
    alert("Git Isn't Available", "This disassembly has no history. Install Git to keep one.", parent);
  } else if (!created.error.empty()) {
    alert("Snaggles Couldn't Save This Session in Git", created.error, parent);
  }
  return true;
}

// ---- over the game -------------------------------------------------------------

float App::drawOver() {
  float band = 0.0f;
  if (thisPlatform() == Platform::Linux && !fullScreen()) {
    const DrawnBar bar = drawMenuBar(drawnBar_);
    // A command is taken between two runs of the machine, as a chord is.
    if (bar.chosen) pushCommand(bar.chosen->command, bar.chosen->value);
    barPoints_ = bar.height;
    // The window's context is sized in points; the band is the window's pixels.
    const float density = SDL_GetWindowPixelDensity(window_);
    band = bar.height * (density > 0.0f ? density : 1.0f);
  }
  if (disassembly_ && statsShown_ && saved_.statsAttached) drawAttached();
  return band;
}

void App::drawAttached() {
  const std::optional<player::LiveStatus> status = session_ ? session_->disassembly() : std::nullopt;
  if (!status) return;
  StatsPlace place = saved_.statsInGame;
  bool collapsed = saved_.statsCollapsed;
  const StatsActions did = drawAttachedStats(statsOf(*status, session_->rate(), session_->disassemblyText()), place,
                                             collapsed, statsMoving_);
  if (did.closed) {
    statsShown_ = false;
    shownMenus_.reset();
  }
  if (did.moved) {
    saved_.statsInGame = place;
    saved_.statsCollapsed = collapsed;
    save();
  }
}

// ---- the disassembly's stats window ------------------------------------------------

void App::showStats() {
  // Attached, the stats are drawn over the game by `drawOver`.
  if (stats_.isOpen() || !disassembly_ || window_ == nullptr || saved_.statsAttached) return;
  // A utility window away from the Mac, which those platforms keep above the game's
  // window it belongs to; on the Mac a floating window, set below.
  const SDL_WindowFlags flags =
      SDL_WINDOW_RESIZABLE | (thisPlatform() == Platform::Mac ? SDL_WindowFlags{0} : SDL_WINDOW_UTILITY);
  std::string error;
  if (!stats_.open("Disassembly", kStatsWidth, kStatsHeight, flags, error)) {
    std::cerr << "the disassembly's stats window can't be opened: " << error << "\n";
    statsShown_ = false;
    return;
  }
  if (thisPlatform() == Platform::Mac) {
#if defined(__APPLE__)
    floatOverSnaggles(stats_.window);
#endif
  } else {
    SDL_SetWindowParent(stats_.window, window_);
  }
  if (saved_.stats.x && saved_.stats.y) {
    SDL_SetWindowPosition(stats_.window, static_cast<int>(*saved_.stats.x), static_cast<int>(*saved_.stats.y));
  } else {
    // Beside the game's window, at its right edge.
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    if (SDL_GetWindowPosition(window_, &x, &y) && SDL_GetWindowSize(window_, &width, &height)) {
      SDL_SetWindowPosition(stats_.window, x + width + kStatsGap, y);
    }
  }
  // The game keeps the keyboard.
  SDL_RaiseWindow(window_);
  shownMenus_.reset();
}

void App::hideStats() {
  stats_.close();
  shownMenus_.reset();
}

void App::paintStats() {
  if (!stats_.isOpen() || !session_) return;
  const std::uint64_t now = SDL_GetTicksNS();
  if (now - stats_.drawnAt < kStatsFrameNanos) return;
  stats_.drawnAt = now;
  const std::optional<player::LiveStatus> status = session_->disassembly();
  if (!status) return;
  stats_.host->begin();
  drawStats(statsOf(*status, session_->rate(), session_->disassemblyText()));
  SDL_SetRenderDrawColor(stats_.renderer, 28, 28, 32, 255);
  SDL_RenderClear(stats_.renderer);
  stats_.host->end(stats_.renderer);
  SDL_RenderPresent(stats_.renderer);
}

// ---- the empty state, away from the Mac ------------------------------------------

void App::startEmptyFollow() {
  const Settings s = shown();
  emptyFollow_ = player::WindowFollow{};
  if (s.windowWidth && s.windowHeight) {
    emptyFollow_.asked = keptSize(s);
  } else {
    static_cast<void>(emptyFollow_.choose(s.windowSize, kShortHeight, aspect(), 0u));
  }
}

void App::openEmptyState() {
  if (window_ == nullptr) {
    window_ = SDL_CreateWindow("Snaggles", static_cast<int>(emptyFollow_.asked.width),
                               static_cast<int>(emptyFollow_.asked.height), kGameWindow);
    if (window_ == nullptr) {
      std::cerr << "a window can't be opened: " << SDL_GetError() << "\n";
      quit_ = true;
      return;
    }
    attachMenuBar(window_);
    minimum_.reset();
    limitWindow();
  }
  SDL_SetWindowTitle(window_, "Snaggles");
  if (emptyRenderer_ == nullptr) emptyRenderer_ = SDL_CreateRenderer(window_, nullptr);
  if (emptyRenderer_ == nullptr) {
    std::cerr << "the window can't be drawn into: " << SDL_GetError() << "\n";
    return;
  }
  SDL_SetRenderVSync(emptyRenderer_, 0);
  if (emptyHost_ == nullptr) {
    try {
      emptyHost_ = std::make_unique<player::PanelHost>(window_, emptyRenderer_, nullptr, SDL_GPU_TEXTUREFORMAT_INVALID);
    } catch (const std::exception& e) {
      std::cerr << "the window's menus and buttons can't be drawn: " << e.what() << "\n";
      return;
    }
    // The window draws at the display's density, so the text is sized in points.
    emptyHost_->sizeInPoints();
  }
  emptyHost_->scaleText(interfaceFactor(shown().interfaceSize));
}

void App::closeEmptyState() {
  emptyHost_.reset();
  if (emptyRenderer_ != nullptr) SDL_DestroyRenderer(emptyRenderer_);
  emptyRenderer_ = nullptr;
}

void App::paintEmptyState() {
  if (emptyHost_ == nullptr || emptyRenderer_ == nullptr) return;
  emptyHost_->begin();
  float top = 0.0f;
  if (thisPlatform() == Platform::Linux && !fullScreen()) {
    const DrawnBar bar = drawMenuBar(drawnBar_);
    if (bar.chosen) pushCommand(bar.chosen->command, bar.chosen->value);
    top = bar.height;
    barPoints_ = bar.height;
  }
  const std::optional<MenuCommand> chosen = drawEmptyState(recentTitles(saved_.recent), top);
  if (chosen) pushCommand(chosen->command, chosen->value);
  SDL_SetRenderDrawColor(emptyRenderer_, 28, 28, 32, 255);
  SDL_RenderClear(emptyRenderer_);
  emptyHost_->end(emptyRenderer_);
  SDL_RenderPresent(emptyRenderer_);
  if (top != emptyTop_) {
    emptyTop_ = top;
    // A window at a preset grows by the menu bar, and shrinks by it in full screen.
    if (const std::optional<player::WindowSize> size = emptyFollow_.shaped(kShortHeight, aspect(), bandPoints())) {
      SDL_SetWindowSize(window_, static_cast<int>(size->width), static_cast<int>(size->height));
    }
  }
}

// ---- the game's window: its size, full screen and the picture's shape ---------------

player::PixelAspect App::aspect() const {
  const Settings s = shown();
  return player::pixelAspect(s.pixelShape, s.region == "pal" ? Region::Pal : Region::Ntsc);
}

bool App::fullScreen() const {
  return window_ != nullptr && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0u;
}

std::optional<unsigned> App::currentPreset() const {
  if (session_) return session_->preset();
  if (thisPlatform() != Platform::Mac) return emptyFollow_.preset;
  const Settings s = shown();
  if (s.windowWidth && s.windowHeight) return std::nullopt;
  return s.windowSize;
}

unsigned App::bandPoints() const {
  if (thisPlatform() != Platform::Linux || fullScreen()) return 0u;
  return static_cast<unsigned>(std::lround(barPoints_));
}

void App::limitWindow() {
  if (window_ == nullptr || fullScreen()) return;
  // The narrowest picture the shape gives is NTSC's, whichever region a game turns
  // out to be, so no preset is ever under the smallest size.
  const player::PixelAspect narrowest = player::pixelAspect(shown().pixelShape, Region::Ntsc);
  player::WindowSize least = player::presetSize(1u, kShortHeight, narrowest);
  least.height += bandPoints();
  if (minimum_ == least) return;
  minimum_ = least;
  SDL_SetWindowMinimumSize(window_, static_cast<int>(least.width), static_cast<int>(least.height));
}

void App::watchWindow(const SDL_Event& event) {
  if (event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN || event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN) {
    const bool entered = event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
    // On Windows the menu comes off the window once it is the monitor's, so the
    // picture has the whole screen; it was put back before full screen was left.
    if (entered) showMenuBar(window_, false);
    saved_.fullScreen = entered;
    save();
    shownMenus_.reset();
  }
  if (session_) return;
  // With no game the empty window follows its preset as a game's window does.
  if (event.type == SDL_EVENT_WINDOW_RESIZED) {
    if (!fullScreen() && event.window.data1 > 0 && event.window.data2 > 0) {
      emptyFollow_.resized(player::WindowSize{.width = static_cast<unsigned>(event.window.data1),
                                              .height = static_cast<unsigned>(event.window.data2)});
    }
  } else if (event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN) {
    emptyFollow_.entered();
  } else if (event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN) {
    if (const std::optional<player::WindowSize> size = emptyFollow_.left(kShortHeight, aspect(), bandPoints())) {
      SDL_SetWindowSize(window_, static_cast<int>(size->width), static_cast<int>(size->height));
    }
  }
}

void App::toggleFullScreen() {
  if (window_ == nullptr) return;
  const bool on = fullScreen();
  // Windows works out the window's size out of full screen with its menu on it.
  if (on) showMenuBar(window_, true);
  SDL_SetWindowFullscreen(window_, !on);
}

void App::applyPreset(unsigned scale) {
  seen_.reset();
  if (session_) {
    session_->setScale(scale);
    return;
  }
  if (window_ == nullptr) return;
  const player::WindowSize size = emptyFollow_.choose(scale, kShortHeight, aspect(), bandPoints());
  if (!emptyFollow_.fullScreen) SDL_SetWindowSize(window_, static_cast<int>(size.width), static_cast<int>(size.height));
}

void App::keepWindowSize(bool now) {
  if (window_ == nullptr || fullScreen()) return;
  if (currentPreset()) {
    seen_.reset();
    // A `--scale` the launch gave is never written, nor does it clear a kept size.
    const bool launched =
        launchApplies_ && std::find(launchSettings_.given.begin(), launchSettings_.given.end(), Setting::WindowSize) !=
                              launchSettings_.given.end();
    if (!launched && (saved_.windowWidth || saved_.windowHeight)) {
      saved_.windowWidth.reset();
      saved_.windowHeight.reset();
      save();
    }
    return;
  }
  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSize(window_, &width, &height) || width <= 0 || height <= 0) return;
  const player::WindowSize size{.width = static_cast<unsigned>(width), .height = static_cast<unsigned>(height)};
  if (saved_.windowWidth && saved_.windowHeight && keptSize(saved_) == size) {
    seen_.reset();
    return;
  }
  const std::uint64_t at = SDL_GetTicksNS();
  if (!now) {
    if (seen_ != size) {
      seen_ = size;
      seenAt_ = at;
      return;
    }
    if (at - seenAt_ < kKeepSizeNanos) return;
  }
  seen_.reset();
  // The size is the person's from now on, over a `--scale` the launch gave.
  saved_.windowWidth = static_cast<float>(width);
  saved_.windowHeight = static_cast<float>(height);
  std::erase(launchSettings_.given, Setting::WindowSize);
  save();
  shownMenus_.reset();
}

}  // namespace snaggletooth::snaggles
