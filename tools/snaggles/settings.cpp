#include "snaggles/settings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

#include "player/pause.h"
#include "player/user_files.h"

namespace snaggletooth::snaggles {
namespace {

[[nodiscard]] std::string_view trim(std::string_view text) {
  const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  return text;
}

[[nodiscard]] std::optional<bool> readSwitch(std::string_view value) {
  if (value == "on") return true;
  if (value == "off") return false;
  return std::nullopt;
}

[[nodiscard]] std::optional<std::uint64_t> readWhole(std::string_view value) {
  std::uint64_t number = 0;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
  if (error != std::errc{} || end != value.data() + value.size() || value.empty()) return std::nullopt;
  return number;
}

[[nodiscard]] std::optional<float> readPoints(std::string_view value) {
  if (value.empty()) return std::nullopt;
  const std::string text(value);
  char* end = nullptr;
  const float number = std::strtof(text.c_str(), &end);
  if (end != text.c_str() + text.size() || !std::isfinite(number)) return std::nullopt;
  return number;
}

[[nodiscard]] const char* switchText(bool on) { return on ? "on" : "off"; }

[[nodiscard]] std::string pointsText(const std::optional<float>& points) {
  if (!points) return "automatic";
  char text[32];
  std::snprintf(text, sizeof(text), "%.9g", static_cast<double>(*points));
  return text;
}

// Each setting's members, handed to `visit` one by one: a pointer to the member,
// or for one port's kind a function answering it from a `Settings`, either taken
// through `std::invoke`.
template <typename Visit>
void visitSetting(Setting setting, Visit&& visit) {
  switch (setting) {
    case Setting::Region: visit(&Settings::region); break;
    case Setting::Vsync: visit(&Settings::vsync); break;
    case Setting::Interlace: visit(&Settings::interlace); break;
    case Setting::Sound: visit(&Settings::sound); break;
    case Setting::WindowSize:
      visit(&Settings::windowSize);
      visit(&Settings::windowWidth);
      visit(&Settings::windowHeight);
      break;
    case Setting::FullScreen: visit(&Settings::fullScreen); break;
    case Setting::PixelShape: visit(&Settings::pixelShape); break;
    case Setting::InterfaceSize: visit(&Settings::interfaceSize); break;
    case Setting::PauseInBackground: visit(&Settings::pauseInBackground); break;
    case Setting::StateSlot: visit(&Settings::stateSlot); break;
    case Setting::Mapping: visit(&Settings::mapping); break;
    case Setting::Replay:
      visit(&Settings::replay);
      visit(&Settings::replayPath);
      break;
    case Setting::Port1:
    case Setting::Port2: {
      const std::size_t port = setting == Setting::Port1 ? 0u : 1u;
      visit([port](auto& s) -> decltype(auto) { return (s.ports[port]); });
      break;
    }
    case Setting::Record: visit(&Settings::record); break;
    case Setting::RecordFolder: visit(&Settings::recordFolder); break;
    case Setting::PictureThread: visit(&Settings::pictureThread); break;
    case Setting::SoundThread: visit(&Settings::soundThread); break;
    case Setting::Gpu: visit(&Settings::gpu); break;
    case Setting::GitRepository: visit(&Settings::gitRepository); break;
    case Setting::CommitEachSession: visit(&Settings::commitEachSession); break;
    case Setting::Ram: visit(&Settings::ram); break;
    case Setting::Files: visit(&Settings::files); break;
    case Setting::Snapshots: visit(&Settings::snapshots); break;
    case Setting::BufferFolder: visit(&Settings::bufferFolder); break;
    case Setting::Threads: visit(&Settings::threads); break;
    case Setting::ResumeAt: visit(&Settings::resumeAt); break;
    case Setting::StatsPlace:
      visit(&Settings::statsAttached);
      visit(&Settings::stats);
      visit(&Settings::statsInGame);
      visit(&Settings::statsCollapsed);
      break;
    case Setting::CheckLines: visit(&Settings::checkLines); break;
    case Setting::CompareGpu: visit(&Settings::compareGpu); break;
    case Setting::StopAfter: visit(&Settings::stopAfter); break;
    case Setting::StatusLines: visit(&Settings::statusLines); break;
  }
}

void copySetting(Settings& to, const Settings& from, Setting setting) {
  visitSetting(setting, [&](auto member) { std::invoke(member, to) = std::invoke(member, from); });
}

[[nodiscard]] bool sameSetting(const Settings& a, const Settings& b, Setting setting) {
  bool same = true;
  visitSetting(setting, [&](auto member) { same = same && std::invoke(member, a) == std::invoke(member, b); });
  return same;
}

// One `name = value` line of `section`, read into `settings`; a value that does
// not read leaves the setting as it was.
void readLine(Settings& s, std::string_view section, std::string_view name, std::string_view value) {
  if (section == "general") {
    if (name == "region") {
      if (value == "automatic") s.region.clear();
      if (value == "ntsc" || value == "pal") s.region = std::string(value);
    } else if (name == "sync to display") {
      if (value == "automatic") s.vsync = player::Vsync::Auto;
      if (value == "on") s.vsync = player::Vsync::On;
      if (value == "off") s.vsync = player::Vsync::Off;
    } else if (name == "interlaced games") {
      if (value == "weave") s.interlace = player::Interlace::Weave;
      if (value == "bob") s.interlace = player::Interlace::Bob;
      if (value == "off") s.interlace = player::Interlace::Off;
    } else if (name == "sound") {
      if (const auto on = readSwitch(value)) s.sound = *on;
    } else if (name == "window size") {
      if (const auto size = readWhole(value); size && *size >= 1u && *size <= 6u) {
        s.windowSize = static_cast<unsigned>(*size);
      }
    } else if (name == "window width" || name == "window height") {
      std::optional<float>& side = name == "window width" ? s.windowWidth : s.windowHeight;
      if (value == "automatic") {
        side.reset();
      } else if (const auto points = readPoints(value); points && *points >= 1.0f) {
        side = *points;
      }
    } else if (name == "full screen") {
      if (const auto on = readSwitch(value)) s.fullScreen = *on;
    } else if (name == "pixel shape") {
      if (value == "square") s.pixelShape = player::PixelShape::Square;
      if (value == "tv") s.pixelShape = player::PixelShape::Television;
    } else if (name == "interface size") {
      if (value == "small") s.interfaceSize = InterfaceSize::Small;
      if (value == "medium") s.interfaceSize = InterfaceSize::Medium;
      if (value == "large") s.interfaceSize = InterfaceSize::Large;
      if (value == "extra large") s.interfaceSize = InterfaceSize::ExtraLarge;
    } else if (name == "pause in background") {
      if (const auto on = readSwitch(value)) s.pauseInBackground = *on;
    } else if (name == "state slot") {
      if (const auto slot = readWhole(value); slot && *slot >= 1u && *slot <= player::kStateSlots) {
        s.stateSlot = static_cast<unsigned>(*slot);
      }
    }
  } else if (section == "controls") {
    if (name == "mapping") {
      s.mapping = value == "automatic" ? std::string() : std::string(value);
    } else if (name == "replay") {
      if (value == "off") s.replay = Replay::Off;
      if (value == "script") s.replay = Replay::Script;
      if (value == "folder") s.replay = Replay::Folder;
    } else if (name == "replay path") {
      s.replayPath = std::string(value);
    }
  } else if (section == "input") {
    if (name == "port 1" || name == "port 2") {
      for (const player::PortSetting kind : {player::PortSetting::Automatic, player::PortSetting::Controller,
                                             player::PortSetting::Multitap, player::PortSetting::None}) {
        if (value == player::portSettingName(kind)) s.ports[name == "port 1" ? 0u : 1u] = kind;
      }
    }
  } else if (section == "recording") {
    if (name == "record") {
      if (const auto on = readSwitch(value)) s.record = *on;
    } else if (name == "folder") {
      s.recordFolder = std::string(value);
    }
  } else if (section == "performance") {
    if (const auto on = readSwitch(value)) {
      if (name == "picture thread") s.pictureThread = *on;
      if (name == "sound thread") s.soundThread = *on;
      if (name == "gpu") s.gpu = *on;
    }
  } else if (section == "disassembly") {
    if (name == "git repository") {
      if (const auto on = readSwitch(value)) s.gitRepository = *on;
    } else if (name == "commit each session") {
      if (const auto on = readSwitch(value)) s.commitEachSession = *on;
    } else if (name == "ram" || name == "files" || name == "snapshots") {
      if (const auto bytes = player::parseGigabytes(value)) {
        (name == "ram" ? s.ram : name == "files" ? s.files : s.snapshots) = *bytes;
      }
    } else if (name == "buffer folder") {
      s.bufferFolder = value == "automatic" ? std::string() : std::string(value);
    } else if (name == "threads") {
      if (value == "automatic") {
        s.threads = 0;
      } else if (const auto threads = readWhole(value); threads && *threads >= 1u && *threads <= 1024u) {
        s.threads = static_cast<unsigned>(*threads);
      }
    } else if (name == "resume at") {
      if (const auto percent = readWhole(value); percent && *percent <= 100u) s.resumeAt = static_cast<unsigned>(*percent);
    }
  } else if (section == "stats window") {
    std::optional<float>* const place = name == "x"            ? &s.stats.x
                                        : name == "y"            ? &s.stats.y
                                        : name == "in game x"    ? &s.statsInGame.x
                                        : name == "in game y"    ? &s.statsInGame.y
                                                                 : nullptr;
    if (place != nullptr) {
      if (value == "automatic") {
        place->reset();
      } else if (const auto points = readPoints(value)) {
        *place = *points;
      }
    } else if (name == "attached") {
      if (const auto on = readSwitch(value)) s.statsAttached = *on;
    } else if (name == "collapsed") {
      if (const auto on = readSwitch(value)) s.statsCollapsed = *on;
    }
  } else if (section == "diagnostics") {
    if (name == "check lines") {
      if (const auto on = readSwitch(value)) s.checkLines = *on;
    } else if (name == "compare gpu") {
      if (const auto on = readSwitch(value)) s.compareGpu = *on;
    } else if (name == "stop after") {
      if (const auto seconds = readWhole(value)) s.stopAfter = *seconds;
    } else if (name == "status lines") {
      if (const auto on = readSwitch(value)) s.statusLines = *on;
    }
  } else if (section == "recent") {
    if (value.empty() || s.recent.size() >= kRecentMost) return;
    if (name == "game") s.recent.push_back(Recent{.kind = Recent::Kind::Game, .path = std::string(value)});
    if (name == "disassembly") s.recent.push_back(Recent{.kind = Recent::Kind::Disassembly, .path = std::string(value)});
  }
}

}  // namespace

const std::vector<Setting>& allSettings() {
  static const std::vector<Setting> every = {
      Setting::Region,        Setting::Vsync,        Setting::Interlace,   Setting::Sound,
      Setting::WindowSize,    Setting::FullScreen,   Setting::PixelShape,  Setting::InterfaceSize,
      Setting::PauseInBackground, Setting::StateSlot, Setting::Mapping, Setting::Replay,
      Setting::Port1,         Setting::Port2,        Setting::Record,
      Setting::RecordFolder,  Setting::PictureThread, Setting::SoundThread, Setting::Gpu,
      Setting::GitRepository, Setting::CommitEachSession, Setting::Ram,   Setting::Files,
      Setting::Snapshots,     Setting::BufferFolder, Setting::Threads,     Setting::ResumeAt,
      Setting::StatsPlace,    Setting::CheckLines,   Setting::CompareGpu,  Setting::StopAfter,
      Setting::StatusLines,
  };
  return every;
}

Settings parseSettings(std::string_view text) {
  Settings settings;
  std::string section;
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    std::string_view line = trim(text.substr(0, end));
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
    if (line.empty() || line.front() == '#') continue;
    if (line.front() == '[') {
      section = line.back() == ']' ? std::string(trim(line.substr(1u, line.size() - 2u))) : std::string();
      continue;
    }
    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos) continue;
    readLine(settings, section, trim(line.substr(0, equals)), trim(line.substr(equals + 1u)));
  }
  // The person's size is both sides or neither.
  if (!settings.windowWidth || !settings.windowHeight) {
    settings.windowWidth.reset();
    settings.windowHeight.reset();
  }
  return settings;
}

std::string gigabytes(std::uint64_t bytes) {
  constexpr std::uint64_t kBillion = 1'000'000'000u;
  std::string text = std::to_string(bytes / kBillion);
  std::uint64_t rest = bytes % kBillion;
  if (rest == 0u) return text;
  std::string decimals(9u, '0');
  for (std::size_t i = 9u; i-- > 0u; rest /= 10u) decimals[i] = static_cast<char>('0' + rest % 10u);
  decimals.erase(decimals.find_last_not_of('0') + 1u);
  return text + "." + decimals;
}

std::string writeSettings(const Settings& s) {
  std::string out = "# Snaggles's settings. Snaggles writes this file; the Settings window changes it.\n";
  const auto line = [&out](std::string_view name, std::string_view value) {
    out += name;
    out += value.empty() ? " =" : " = ";
    out += value;
    out += '\n';
  };
  out += "[general]\n";
  line("region", s.region.empty() ? "automatic" : s.region);
  line("sync to display", s.vsync == player::Vsync::Auto ? "automatic" : s.vsync == player::Vsync::On ? "on" : "off");
  line("interlaced games", s.interlace == player::Interlace::Weave ? "weave"
                           : s.interlace == player::Interlace::Bob ? "bob"
                                                                   : "off");
  line("sound", switchText(s.sound));
  line("window size", std::to_string(s.windowSize));
  const bool sized = s.windowWidth && s.windowHeight;
  line("window width", pointsText(sized ? s.windowWidth : std::nullopt));
  line("window height", pointsText(sized ? s.windowHeight : std::nullopt));
  line("full screen", switchText(s.fullScreen));
  line("pixel shape", s.pixelShape == player::PixelShape::Television ? "tv" : "square");
  line("interface size", s.interfaceSize == InterfaceSize::Small    ? "small"
                         : s.interfaceSize == InterfaceSize::Large  ? "large"
                         : s.interfaceSize == InterfaceSize::ExtraLarge ? "extra large"
                                                                        : "medium");
  line("pause in background", switchText(s.pauseInBackground));
  line("state slot", std::to_string(s.stateSlot));
  out += "[controls]\n";
  line("mapping", s.mapping.empty() ? "automatic" : s.mapping);
  line("replay", s.replay == Replay::Off ? "off" : s.replay == Replay::Script ? "script" : "folder");
  line("replay path", s.replayPath);
  out += "[input]\n";
  line("port 1", player::portSettingName(s.ports[0]));
  line("port 2", player::portSettingName(s.ports[1]));
  out += "[recording]\n";
  line("record", switchText(s.record));
  line("folder", s.recordFolder);
  out += "[performance]\n";
  line("picture thread", switchText(s.pictureThread));
  line("sound thread", switchText(s.soundThread));
  line("gpu", switchText(s.gpu));
  out += "[disassembly]\n";
  line("git repository", switchText(s.gitRepository));
  line("commit each session", switchText(s.commitEachSession));
  line("ram", gigabytes(s.ram));
  line("files", gigabytes(s.files));
  line("snapshots", gigabytes(s.snapshots));
  line("buffer folder", s.bufferFolder.empty() ? "automatic" : s.bufferFolder);
  line("threads", s.threads == 0u ? std::string("automatic") : std::to_string(s.threads));
  line("resume at", std::to_string(s.resumeAt));
  out += "[stats window]\n";
  line("attached", switchText(s.statsAttached));
  line("x", pointsText(s.stats.x));
  line("y", pointsText(s.stats.y));
  line("in game x", pointsText(s.statsInGame.x));
  line("in game y", pointsText(s.statsInGame.y));
  line("collapsed", switchText(s.statsCollapsed));
  out += "[diagnostics]\n";
  line("check lines", switchText(s.checkLines));
  line("compare gpu", switchText(s.compareGpu));
  line("stop after", std::to_string(s.stopAfter));
  line("status lines", switchText(s.statusLines));
  out += "[recent]\n";
  for (const Recent& item : s.recent) {
    line(item.kind == Recent::Kind::Game ? "game" : "disassembly", item.path.string());
  }
  return out;
}

Launch launchOf(const player::CommandLine& commandLine) {
  using player::Given;
  const player::RunOptions& o = commandLine.options;
  Launch launch;
  Settings& s = launch.settings;
  const auto give = [&launch](Setting setting) {
    if (std::find(launch.given.begin(), launch.given.end(), setting) == launch.given.end()) {
      launch.given.push_back(setting);
    }
  };
  for (const Given option : commandLine.given) {
    switch (option) {
      case Given::Out:
        s.record = true;
        s.recordFolder = o.outDir;
        give(Setting::Record);
        give(Setting::RecordFolder);
        break;
      case Given::Seconds: s.stopAfter = o.seconds; give(Setting::StopAfter); break;
      case Given::Scale: s.windowSize = o.scale; give(Setting::WindowSize); break;
      case Given::Input:
        s.replay = Replay::Script;
        s.replayPath = o.inputPath;
        give(Setting::Replay);
        break;
      case Given::InputDir:
        s.replay = Replay::Folder;
        s.replayPath = o.inputDir;
        give(Setting::Replay);
        break;
      case Given::Config: s.mapping = o.configPath; give(Setting::Mapping); break;
      case Given::Region: s.region = o.regionName; give(Setting::Region); break;
      case Given::Vsync: s.vsync = o.vsync; give(Setting::Vsync); break;
      case Given::Interlace: s.interlace = o.interlace; give(Setting::Interlace); break;
      case Given::ApuThread: s.soundThread = true; give(Setting::SoundThread); break;
      case Given::PpuThread: s.pictureThread = true; give(Setting::PictureThread); break;
      case Given::PpuVerify: s.checkLines = true; give(Setting::CheckLines); break;
      case Given::GpuPpu: s.gpu = true; give(Setting::Gpu); break;
      case Given::GpuVerify: s.compareGpu = true; give(Setting::CompareGpu); break;
      case Given::Mute: s.sound = false; give(Setting::Sound); break;
      case Given::Quiet: s.statusLines = false; give(Setting::StatusLines); break;
      case Given::DisasmBufferMemory: s.ram = o.liveOptions.memoryBytes; give(Setting::Ram); break;
      case Given::DisasmBufferDisk: s.files = o.liveOptions.diskBytes; give(Setting::Files); break;
      case Given::DisasmSnapshotDisk: s.snapshots = o.liveOptions.snapshotBytes; give(Setting::Snapshots); break;
      case Given::DisasmBufferDir:
        s.bufferFolder = o.liveOptions.bufferDirectory.string();
        give(Setting::BufferFolder);
        break;
      case Given::DisasmThreads: s.threads = o.liveOptions.threads; give(Setting::Threads); break;
      case Given::DisasmResumeAt:
        s.resumeAt = o.liveOptions.pause.resumePercent;
        give(Setting::ResumeAt);
        break;
      case Given::Port1: s.ports[0] = o.ports[0]; give(Setting::Port1); break;
      case Given::Port2: s.ports[1] = o.ports[1]; give(Setting::Port2); break;
      case Given::Unthrottled:
      case Given::Disasm:
      case Given::EmulationThread:
        break;
    }
  }
  return launch;
}

Settings overlay(const Settings& saved, const Launch& launch) {
  Settings shown = saved;
  for (const Setting setting : launch.given) copySetting(shown, launch.settings, setting);
  return shown;
}

void takeChanges(Settings& saved, Launch& launch, const Settings& before, const Settings& after) {
  for (const Setting setting : allSettings()) {
    if (sameSetting(before, after, setting)) continue;
    copySetting(saved, after, setting);
    std::erase(launch.given, setting);
  }
}

player::RunOptions runOptionsFor(const Settings& s, const std::filesystem::path& image,
                                 const std::optional<std::filesystem::path>& disassembly) {
  player::RunOptions o;
  o.image = image.string();
  if (s.record) o.outDir = s.recordFolder;
  if (s.replay == Replay::Script) o.inputPath = s.replayPath;
  if (s.replay == Replay::Folder) o.inputDir = s.replayPath;
  o.configPath = s.mapping;
  o.ports = s.ports;
  o.regionName = s.region;
  o.vsync = s.vsync;
  o.interlace = s.interlace;
  o.apuThread = s.soundThread || disassembly.has_value();
  o.ppuThread = s.pictureThread || disassembly.has_value();
  // Every game runs with its machine on a thread of its own, so it plays on under a
  // menu, a dragged window and an alert.
  o.emulationThread = true;
  o.ppuVerify = s.checkLines;
  o.gpuPpu = s.gpu || s.compareGpu;
  o.gpuVerify = s.compareGpu;
  o.seconds = s.stopAfter;
  o.scale = std::max(s.windowSize, 1u);
  o.quiet = !s.statusLines;
  o.mute = !s.sound;
  if (disassembly) o.disasmDir = disassembly->string();
  o.liveOptions.bufferDirectory = s.bufferFolder;
  o.liveOptions.memoryBytes = s.ram;
  o.liveOptions.diskBytes = s.files;
  o.liveOptions.snapshotBytes = s.snapshots;
  o.liveOptions.threads = s.threads;
  o.liveOptions.pause.resumePercent = s.resumeAt;
  return o;
}

player::RunOptions applyCommandLine(const Settings& shown, const player::CommandLine& commandLine) {
  const player::RunOptions& given = commandLine.options;
  player::RunOptions o = runOptionsFor(shown, given.image, std::nullopt);
  o.unthrottled = given.unthrottled;
  if (!given.disasmDir.empty()) {
    o.disasmDir = given.disasmDir;
    o.apuThread = true;
    o.ppuThread = true;
  }
  return o;
}

void addRecent(std::vector<Recent>& recent, Recent item) {
  std::erase_if(recent, [&item](const Recent& kept) { return kept.path == item.path; });
  recent.insert(recent.begin(), std::move(item));
  if (recent.size() > kRecentMost) recent.resize(kRecentMost);
}

}  // namespace snaggletooth::snaggles
