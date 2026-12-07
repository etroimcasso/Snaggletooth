#pragma once

// A Snaggles disassembly: a folder holding the tree the disassembly writes, a copy
// of the game, and the disassembly's own file, `<folder name>.snagdism`, which
// names the game's copy and records its SHA-1.
//
//   snaggles::ProjectRefusal refusal;
//   std::string game;
//   const std::optional<snaggles::Project> project = snaggles::openProject(folder, refusal, game);
//   if (!project) return show(snaggles::alertFor(refusal, folder, game));
//   run(snaggles::projectImage(*project), project->folder);
//
// The file is in the controller mapping's form: `#` begins a comment, `[project]`
// opens the section, and each value is `name = value`:
//
//   # A Snaggles disassembly. Snaggles writes this file; open the folder with File ▸ Open Disassembly…
//   [project]
//   game = <the game's file name, in this folder>
//   sha1 = <40 lowercase hexadecimal digits>
//
// A disassembly is found by the one `.snagdism` file in its folder, whatever the
// file is called, so renaming the folder or the file changes nothing. The hash is
// the game's without any copier header (`gameHash`), and every open hashes the
// copy again: a copy whose hash differs is not the game the disassembly was made
// from, and is not opened.
//
// New Disassembly takes a folder only where `checkFolder` answers `Empty` or
// `ThisGame`. Nothing here opens a window; `writeProject` and `parseProject`
// touch no disk.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "snaggles/sha1.h"

namespace snaggletooth::snaggles {

inline constexpr const char* kProjectExtension = ".snagdism";

// The file the tree's manifest is written to, which marks a folder holding a tree.
inline constexpr const char* kManifestName = "project.snagifest";

struct Project {
  std::filesystem::path folder;  // the disassembly's folder; `parseProject` leaves it empty
  std::string game;              // the game's file name, in the folder
  Sha1 sha1{};                   // the game's hash, `gameHash`
  friend bool operator==(const Project&, const Project&) = default;
};

// The project `text` gives, or nothing where `game` is missing, empty, or is not
// a plain file name — a separator, `.` or `..` — or `sha1` is not 40
// hexadecimal digits.
[[nodiscard]] std::optional<Project> parseProject(std::string_view text);
// The whole file for `project`.
[[nodiscard]] std::string writeProject(const Project& project);

// The game's copy: `folder / game`.
[[nodiscard]] std::filesystem::path projectImage(const Project& project);
// Where New Disassembly writes the file: `<folder>/<folder name>.snagdism`.
[[nodiscard]] std::filesystem::path projectFileFor(const std::filesystem::path& folder);

// The `.snagdism` files directly in `folder`, by name.
[[nodiscard]] std::vector<std::filesystem::path> projectFiles(const std::filesystem::path& folder);

// Why a folder does not open as a disassembly, each with the alert that says so.
enum class ProjectRefusal : std::uint8_t {
  None,
  NotADisassembly,  // no `.snagdism` file, or one that does not read
  NotYet,           // no `.snagdism` file, and a tree written by the toolkit
  MoreThanOne,      // two `.snagdism` files or more
  GameMissing,      // the game the file names is not in the folder
  GameChanged,      // the game's copy does not hash to the recorded SHA-1
};

// The alert's title and text for `refusal` over `folder`, the game's file name
// filling in where the text names it.
struct Alert {
  std::string title;
  std::string text;
};
[[nodiscard]] Alert alertFor(ProjectRefusal refusal, const std::filesystem::path& folder, std::string_view game);

// The disassembly in `folder`, its game's copy read and hashed against the
// recorded SHA-1; nothing, with `refusal` set, where the folder is not one that
// opens. `game` is the game the file names, where it names one.
[[nodiscard]] std::optional<Project> openProject(const std::filesystem::path& folder, ProjectRefusal& refusal,
                                                 std::string& game);

// What a folder chosen for New Disassembly already holds, for the game whose
// file is `rom`.
enum class FolderCheck : std::uint8_t {
  Empty,        // nothing, or only files whose names begin with `.`, or the game itself
  ThisGame,     // a `.snagdism` file of this game, or a tree written for this game
  AnotherGame,  // a `.snagdism` file of another game, or a tree written for another image or one that does not read
  NotEmpty,     // other files, and no tree
};
// `rom` is the game's file as it is on disk, its copier header included; the
// tree is checked as the disassembly checks it before a run
// (`player::LiveDisassembly::readable`). `gameName` is the game's file name,
// which a copy of the same game in the folder may carry.
[[nodiscard]] FolderCheck checkFolder(const std::filesystem::path& folder, std::span<const std::uint8_t> rom,
                                      std::string_view gameName);
// The alert New Disassembly shows for a folder it refuses: `AnotherGame` and
// `NotEmpty`; empty for the two it takes.
[[nodiscard]] Alert alertFor(FolderCheck check, const std::filesystem::path& folder);

// The bytes of the file at `path`, or nothing where it cannot be read.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readBytes(const std::filesystem::path& path);

}  // namespace snaggletooth::snaggles
