#include "snaggles/project.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

#include "player/live_disasm.h"
#include "snaggletooth/snes/cartridge.h"

namespace snaggletooth::snaggles {
namespace {

[[nodiscard]] std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
  return text;
}

// A file name with no folder in it: not empty, no separator of any platform, and
// neither `.` nor `..`.
[[nodiscard]] bool plainName(std::string_view name) {
  if (name.empty() || name == "." || name == "..") return false;
  return name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos &&
         name.find(':') == std::string_view::npos;
}

// The name a folder is shown by: its last part, a trailing separator ignored.
[[nodiscard]] std::string folderName(const std::filesystem::path& folder) {
  const std::filesystem::path named = folder.has_filename() ? folder : folder.parent_path();
  return named.filename().string();
}

[[nodiscard]] std::string quoted(const std::filesystem::path& folder) { return "“" + folderName(folder) + "”"; }

}  // namespace

std::optional<Project> parseProject(std::string_view text) {
  std::string section;
  std::optional<std::string> game;
  std::optional<player::Sha1> hash;
  while (!text.empty()) {
    const std::size_t end = text.find('\n');
    const std::string_view line = trim(text.substr(0, end));
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1u);
    if (line.empty() || line.front() == '#') continue;
    if (line.front() == '[') {
      section = line.back() == ']' ? std::string(trim(line.substr(1u, line.size() - 2u))) : std::string();
      continue;
    }
    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos || section != "project") continue;
    const std::string_view name = trim(line.substr(0, equals));
    const std::string_view value = trim(line.substr(equals + 1u));
    if (name == "game") game = std::string(value);
    if (name == "sha1") hash = player::sha1FromHex(value);
  }
  if (!game || !plainName(*game) || !hash) return std::nullopt;
  return Project{.folder = {}, .game = *game, .sha1 = *hash};
}

std::string writeProject(const Project& project) {
  return "# A Snaggles disassembly. Snaggles writes this file; open the folder with File ▸ Open Disassembly…\n"
         "[project]\n"
         "game = " +
         project.game + "\nsha1 = " + player::hexOf(project.sha1) + "\n";
}

std::filesystem::path projectImage(const Project& project) { return project.folder / project.game; }

std::filesystem::path projectFileFor(const std::filesystem::path& folder) {
  return folder / (folderName(folder) + kProjectExtension);
}

std::vector<std::filesystem::path> projectFiles(const std::filesystem::path& folder) {
  std::vector<std::filesystem::path> files;
  std::error_code error;
  for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
    if (it->path().extension() == kProjectExtension && it->is_regular_file(error)) files.push_back(it->path());
  }
  std::sort(files.begin(), files.end());
  return files;
}

Alert alertFor(ProjectRefusal refusal, const std::filesystem::path& folder, std::string_view game) {
  switch (refusal) {
    case ProjectRefusal::NotADisassembly:
      return {quoted(folder) + " Isn't a Disassembly", "Choose a folder made with New Disassembly."};
    case ProjectRefusal::NotYet:
      return {quoted(folder) + " Isn't a Snaggles Disassembly Yet",
              "Choose the game it was made from, and Snaggles will open it."};
    case ProjectRefusal::MoreThanOne:
      return {quoted(folder) + " Holds More Than One Disassembly",
              "Keep one .snagdism file in the folder and open it again."};
    case ProjectRefusal::GameMissing:
      return {"The Game in " + quoted(folder) + " Is Missing",
              "The disassembly needs " + std::string(game) + " in its folder."};
    case ProjectRefusal::GameChanged:
      return {"The Game in " + quoted(folder) + " Has Changed",
              "It isn't the game this disassembly was made from. Put the original back in the folder and open the "
              "disassembly again."};
    case ProjectRefusal::None:
      break;
  }
  return {};
}

Alert alertFor(FolderCheck check, const std::filesystem::path& folder) {
  constexpr const char* kText = "Choose an empty folder, or one holding this game's disassembly.";
  switch (check) {
    case FolderCheck::AnotherGame: return {quoted(folder) + " Holds Another Game's Disassembly", kText};
    case FolderCheck::NotEmpty: return {quoted(folder) + " Isn't Empty", kText};
    case FolderCheck::Empty:
    case FolderCheck::ThisGame: break;
  }
  return {};
}

std::optional<std::vector<std::uint8_t>> readBytes(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) return std::nullopt;
  return bytes;
}

std::optional<Project> openProject(const std::filesystem::path& folder, ProjectRefusal& refusal, std::string& game) {
  refusal = ProjectRefusal::None;
  game.clear();
  const std::vector<std::filesystem::path> files = projectFiles(folder);
  if (files.size() > 1u) {
    refusal = ProjectRefusal::MoreThanOne;
    return std::nullopt;
  }
  if (files.empty()) {
    std::error_code error;
    refusal = std::filesystem::is_regular_file(folder / kManifestName, error) ? ProjectRefusal::NotYet
                                                                              : ProjectRefusal::NotADisassembly;
    return std::nullopt;
  }
  const std::optional<std::vector<std::uint8_t>> text = readBytes(files.front());
  std::optional<Project> project =
      text ? parseProject(std::string_view(reinterpret_cast<const char*>(text->data()), text->size())) : std::nullopt;
  if (!project) {
    refusal = ProjectRefusal::NotADisassembly;
    return std::nullopt;
  }
  project->folder = folder;
  game = project->game;
  const std::optional<std::vector<std::uint8_t>> rom = readBytes(projectImage(*project));
  if (!rom) {
    refusal = ProjectRefusal::GameMissing;
    return std::nullopt;
  }
  if (player::gameHash(*rom) != project->sha1) {
    refusal = ProjectRefusal::GameChanged;
    return std::nullopt;
  }
  return project;
}

FolderCheck checkFolder(const std::filesystem::path& folder, std::span<const std::uint8_t> rom,
                        std::string_view gameName) {
  const player::Sha1 hash = player::gameHash(rom);
  const std::vector<std::filesystem::path> files = projectFiles(folder);
  if (!files.empty()) {
    for (const std::filesystem::path& file : files) {
      const std::optional<std::vector<std::uint8_t>> text = readBytes(file);
      const std::optional<Project> project =
          text ? parseProject(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()))
               : std::nullopt;
      if (!project || project->sha1 != hash) return FolderCheck::AnotherGame;
    }
    return FolderCheck::ThisGame;
  }
  std::error_code error;
  if (std::filesystem::is_regular_file(folder / kManifestName, error)) {
    std::span<const std::uint8_t> image = rom;
    if (readCopierHeader(image)) image = image.subspan(kCopierHeaderBytes);
    bool found = false;
    std::size_t entries = 0;
    std::size_t regions = 0;
    std::string refused;
    return player::LiveDisassembly::readable(image, folder, found, entries, regions, refused) ? FolderCheck::ThisGame
                                                                                            : FolderCheck::AnotherGame;
  }
  for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
    const std::string name = it->path().filename().string();
    if (name.starts_with('.')) continue;
    if (name == gameName && it->is_regular_file(error)) {
      const std::optional<std::vector<std::uint8_t>> copy = readBytes(it->path());
      if (copy && player::gameHash(*copy) == hash) continue;
    }
    return FolderCheck::NotEmpty;
  }
  return FolderCheck::Empty;
}

}  // namespace snaggletooth::snaggles
