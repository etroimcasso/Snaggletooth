#pragma once

// A Snaggles disassembly's history in Git: the folder made a local repository
// when the disassembly is created, and one commit at the end of each session of
// what that session wrote.
//
//   const snaggles::RunGit git = ...;   // runs `git` with the arguments handed over
//   const snaggles::Created made = snaggles::createHistory(folder, "game.sfc", true, git);
//   ...
//   const snaggles::Committed done =
//       snaggles::commitSession(folder, snaggles::sessionMessage(3, files, instructions, entries), git);
//
// `createHistory` runs `git init` in the folder where it is in no repository
// already, and writes `.gitignore` there unless the folder has one: the game's
// copy by its name and the buffer's folder, so neither is ever committed. It adds
// no remote and makes no commit; the first session's commit carries
// `.gitignore` and the `.snagdism` file.
//
// `commitSession` stages and commits the folder's own paths alone
// (`git add -A -- .`, then `git commit -m <message> -- .`, both run in the
// folder), so a disassembly inside a larger repository commits nothing staged
// elsewhere. A folder in no repository, or with nothing changed, makes no commit.
// The commit's author is whatever git's own configuration names.
//
// Nothing here starts a process itself: every git command goes through the
// `RunGit` it is handed.

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snaggletooth::snaggles {

// What one git command did: its exit status, or nothing where git could not be
// started; and what it printed, its standard error and output together.
struct GitResult {
  std::optional<int> status;
  std::string output;
};

// Runs `git` with `arguments` — `-C <folder>` and the command's own — to its end.
using RunGit = std::function<GitResult(const std::vector<std::string>& arguments)>;

// The `.gitignore` a new disassembly is given: the game's copy, anchored to the
// folder so only that file is meant, and the buffer's folder. Characters a
// pattern reads specially in the game's name are escaped.
[[nodiscard]] std::string gitignoreText(std::string_view game);

struct Created {
  bool started = true;      // git could be started
  bool repository = false;  // the folder is in a repository, its own or one around it
  bool made = false;        // `git init` made the folder's own
  std::string error;        // what git said where a command failed
};

// The history a new disassembly in `folder` begins with, for the game whose
// copy is `game`, where `makeRepository` asks for one: `git init` where the
// folder is in no repository, and in a repository of either kind `.gitignore`,
// unless the folder has one. Without `makeRepository` nothing is run or written.
[[nodiscard]] Created createHistory(const std::filesystem::path& folder, std::string_view game,
                                    bool makeRepository, const RunGit& git);

struct Committed {
  bool started = true;     // git could be started
  bool committed = false;  // a commit was made
  std::string error;       // what git said where a command failed
};

// One commit of everything under `folder` that changed, with `message`.
[[nodiscard]] Committed commitSession(const std::filesystem::path& folder, const std::string& message,
                                      const RunGit& git);

// A session's commit message: `Session <n>: <files> files, <instructions>
// instructions, <entries> entries`, where `n` is the run records the tree holds
// and the rest are the closing tree's.
[[nodiscard]] std::string sessionMessage(std::size_t session, std::size_t files, std::size_t instructions,
                                         std::size_t entries);

// The run records a tree in `folder` holds: the files under its `runs` folder.
[[nodiscard]] std::size_t runRecords(const std::filesystem::path& folder);

}  // namespace snaggletooth::snaggles
