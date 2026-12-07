#include "snaggles/app.h"

#include <algorithm>
#include <exception>
#include <iostream>
#include <span>
#include <string>
#include <utility>

#include "SDL3/SDL.h"
#include "imgui.h"
#include "player/display.h"
#include "player/user_files.h"
#include "snaggles/dialogs.h"
#include "snaggles/menu_platform.h"

namespace snaggletooth::snaggles {
namespace {

// A progressive frame's size, which a game's window opens at times the scale.
constexpr unsigned kWidth = 256u;
constexpr unsigned kShortHeight = 224u;

// The Settings window, in points.
constexpr int kSettingsWidth = 680;
constexpr int kSettingsHeight = 480;

constexpr std::uint64_t kSettingsFrameNanos = 1'000'000'000u / 60u;
constexpr std::uint64_t kMenusNanos = 50'000'000u;

// A chord as the menus carry it, its key as SDL names it.
MenuChord menuChordOf(const player::Chord& chord) {
  return MenuChord{.modifiers = chord.modifiers, .key = SDL_GetScancodeName(static_cast<SDL_Scancode>(chord.key))};
}

// A refusal's text as an alert's: its line, without the newline that ends it.
std::string alertText(std::string text) {
  while (!text.empty() && text.back() == '\n') text.pop_back();
  return text;
}

std::string quoted(const std::filesystem::path& path) { return "“" + path.filename().string() + "”"; }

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

}  // namespace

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

App::~App() { closeSettings(); }

int App::run() {
  registerEvents();
  installMenuBar();
  refreshHotkeys();
  idle();
  if (!launch_.options.image.empty()) {
    const std::filesystem::path image = launch_.options.image;
    queue(applyCommandLine(shown(), launch_), Recent{.kind = Recent::Kind::Game, .path = std::filesystem::absolute(image)});
  } else if (thisPlatform() == Platform::Mac) {
    askForFile(Ask::OpenGame, nullptr);
  }
  while (!quit_) {
    if (session_) {
      if (!session_->step()) endGame();
      continue;
    }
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
  closeSettings();
  return 0;
}

player::SessionHooks App::hooks() {
  player::SessionHooks hooks;
  hooks.event = [this](const SDL_Event& event) { return take(event); };
  hooks.idle = [this] { idle(); };
  hooks.keyboardNeedsFocus = true;
  hooks.menuTakes = [this](const player::Chord& chord) { return menuTakes(chord); };
  hooks.pauseAnyGame = true;
  // SDL starts at launch, before any game, so the pads connected then are announced
  // to Snaggles's own loop; each game takes them as it opens.
  hooks.takeConnectedPads = true;
  return hooks;
}

player::RunOptions App::optionsFor(const std::filesystem::path& image) const {
  if (!launchApplies_) return runOptionsFor(shown(), image, std::nullopt);
  player::CommandLine line = launch_;
  line.options.image = image.string();
  return applyCommandLine(shown(), line);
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
  const auto refuse = [&](const std::string& text) {
    alert(quoted(image) + " Can't Be Opened", alertText(text), nullptr);
  };
  auto session = std::make_unique<player::GameSession>(options, hooks());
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
  const player::WindowSize size = player::windowSize(kWidth, kShortHeight, options.scale);
  window_ = SDL_CreateWindow(image.stem().string().c_str(), static_cast<int>(size.width),
                             static_cast<int>(size.height), session->windowFlags());
  if (window_ == nullptr) {
    session.reset();
    requests_.reset();
    return refuse(std::string("A window can't be opened: ") + SDL_GetError());
  }
  session_ = std::move(session);
  if (const std::optional<player::Refusal> refused = session_->open(window_)) {
    session_.reset();
    SDL_DestroyWindow(window_);
    window_ = nullptr;
    requests_.reset();
    return refuse(refused->text);
  }
  addRecent(saved_.recent, entry);
  save();
  refreshHotkeys();
}

void App::endGame() {
  static_cast<void>(session_->close());
  session_.reset();
  requests_.reset();
  if (window_ != nullptr) SDL_DestroyWindow(window_);
  window_ = nullptr;
  launchApplies_ = false;
  refreshHotkeys();
  idle();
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
    if (!session_ && settingsWindow_ == nullptr) askForFile(Ask::OpenGame, nullptr);
    return true;
  }
  if (event.type == SDL_EVENT_QUIT) {
    // The game sees it too, and ends as its window's close button ends it.
    quit_ = true;
    pending_.reset();
    return false;
  }
  if (settingsWindow_ != nullptr && SDL_GetWindowFromEvent(&event) == settingsWindow_) {
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
      closeSettings();
    } else {
      settingsHost_->event(event);
    }
    return true;
  }
  // Away from the Mac the window's close button quits, the game ending first.
  if (thisPlatform() != Platform::Mac && event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && window_ != nullptr &&
      SDL_GetWindowFromEvent(&event) == window_) {
    quit_ = true;
    pending_.reset();
  }
  return false;
}

void App::command(Command command, int value) {
  switch (command) {
    case Command::Settings:
      openSettings();
      break;
    case Command::OpenGame:
      askForFile(Ask::OpenGame, window_);
      break;
    case Command::OpenRecent: {
      if (value < 0 || static_cast<std::size_t>(value) >= saved_.recent.size()) break;
      const Recent entry = saved_.recent[static_cast<std::size_t>(value)];
      if (entry.kind != Recent::Kind::Game) break;
      std::error_code error;
      if (!std::filesystem::exists(entry.path, error)) {
        alert(quoted(entry.path) + " Can't Be Found", "It may have been moved or renamed.", window_);
        std::erase(saved_.recent, entry);
        save();
        break;
      }
      queue(optionsFor(entry.path), entry);
      break;
    }
    case Command::ClearRecent:
      saved_.recent.clear();
      save();
      break;
    case Command::CloseWindow:
    case Command::CloseGame:
      if (settingsWindow_ != nullptr && SDL_GetKeyboardFocus() == settingsWindow_) {
        closeSettings();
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
    case Command::Speed:
      if (session_) {
        session_->setSpeed(value == 0 ? player::Speed{.percent = 100u, .unlimited = true}
                                      : player::Speed{.percent = static_cast<unsigned>(value), .unlimited = false});
      }
      break;
    case Command::WindowSize: {
      Settings after = shown();
      after.windowSize = static_cast<unsigned>(value);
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
    return;
  }
  const std::filesystem::path& path = *answer.path;
  Settings after = shown();
  switch (answer.ask) {
    case Ask::OpenGame:
      queue(optionsFor(path), Recent{.kind = Recent::Kind::Game, .path = path});
      return;
    case Ask::Mapping:
      after.mapping = path.string();
      break;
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
  // Play Sound and Window Size apply at once; the rest applies to the next game.
  if (session_) {
    if (now.sound != before.sound) session_->setMute(!now.sound);
    if (now.windowSize != before.windowSize) session_->setScale(now.windowSize);
  }
  if (!session_ && now.mapping != before.mapping) refreshHotkeys();
  // The typed fields take the new values at the next drawing.
  settingsEdits_.seeded = false;
  save();
  shownMenus_.reset();
}

void App::save() {
  if (!filesRoot_) return;
  const std::string text = writeSettings(saved_);
  try {
    player::UserFiles(*filesRoot_).write(
        kSettingsName, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
  } catch (const std::exception& e) {
    std::cerr << "the settings could not be written: " << e.what() << "\n";
  }
}

void App::idle() {
  const std::uint64_t now = SDL_GetTicksNS();
  if (!shownMenus_ || now - menusAt_ >= kMenusNanos) {
    menusAt_ = now;
    const MenuState state = menuState();
    if (!shownMenus_ || state != *shownMenus_) {
      updateMenuBar(menuBar(state, thisPlatform()));
      shownMenus_ = state;
    }
  }
  paintSettings();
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
    state.speed = session_->speed();
  }
  state.scale = shown().windowSize;
  state.recent = recentTitles(saved_.recent);
  if (!hotkeys_.pause.empty()) state.pauseChord = menuChordOf(hotkeys_.pause.front());
  if (!hotkeys_.reset.empty()) state.resetChord = menuChordOf(hotkeys_.reset.front());
  state.ownWindowFocused = settingsWindow_ != nullptr && SDL_GetKeyboardFocus() == settingsWindow_;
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
  const auto carried = [&](const std::vector<player::Chord>& chords) {
    return !chords.empty() && chords.front() == chord && menuCarries(menuChordOf(chord), thisPlatform());
  };
  return carried(hotkeys_.pause) || carried(hotkeys_.reset);
}

void App::openSettings() {
  if (settingsWindow_ != nullptr) {
    SDL_RaiseWindow(settingsWindow_);
    return;
  }
  settingsWindow_ = SDL_CreateWindow("Settings", kSettingsWidth, kSettingsHeight,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (settingsWindow_ == nullptr) {
    alert("The Settings Window Can't Be Opened", SDL_GetError(), window_);
    return;
  }
  settingsRenderer_ = SDL_CreateRenderer(settingsWindow_, nullptr);
  if (settingsRenderer_ == nullptr) {
    alert("The Settings Window Can't Be Opened", SDL_GetError(), window_);
    closeSettings();
    return;
  }
  SDL_SetRenderVSync(settingsRenderer_, 0);
  try {
    settingsHost_ = std::make_unique<player::PanelHost>(settingsWindow_, settingsRenderer_, nullptr,
                                                        SDL_GPU_TEXTUREFORMAT_INVALID);
  } catch (const std::exception& e) {
    alert("The Settings Window Can't Be Opened", e.what(), window_);
    closeSettings();
    return;
  }
  // The host scales its text by the window's pixel density, which a game's window,
  // a pixel to a point, leaves at one; this window draws at the display's density,
  // which Dear ImGui's framebuffer scale already carries, so its text keeps its own
  // size. The host left its context current.
  ImGui::GetStyle().FontScaleDpi = 1.0f;
  settingsEdits_ = SettingsEdits{};
  settingsDrawnAt_ = 0;
  SDL_RaiseWindow(settingsWindow_);
  shownMenus_.reset();
}

void App::closeSettings() {
  settingsHost_.reset();
  if (settingsRenderer_ != nullptr) SDL_DestroyRenderer(settingsRenderer_);
  if (settingsWindow_ != nullptr) SDL_DestroyWindow(settingsWindow_);
  settingsRenderer_ = nullptr;
  settingsWindow_ = nullptr;
  shownMenus_.reset();
}

void App::paintSettings() {
  if (settingsWindow_ == nullptr) return;
  const std::uint64_t now = SDL_GetTicksNS();
  if (now - settingsDrawnAt_ < kSettingsFrameNanos) return;
  settingsDrawnAt_ = now;
  const SettingsView view{.gameOpen = session_ != nullptr,
                          .disassembling = session_ && session_->status().disassembling,
                          .cores = static_cast<unsigned>(std::max(SDL_GetNumLogicalCPUCores(), 1))};
  settingsHost_->begin();
  const SettingsActions did = drawSettings(shown(), settingsEdits_, view);
  SDL_SetRenderDrawColor(settingsRenderer_, 28, 28, 32, 255);
  SDL_RenderClear(settingsRenderer_);
  settingsHost_->end(settingsRenderer_);
  SDL_RenderPresent(settingsRenderer_);
  if (did.changed) change(*did.changed);
  if (did.choose) {
    const bool file = *did.choose == Ask::Mapping || *did.choose == Ask::ReplayScript;
    if (file) {
      askForFile(*did.choose, settingsWindow_);
    } else {
      askForFolder(*did.choose, settingsWindow_);
    }
  }
}

}  // namespace snaggletooth::snaggles
