#include "snaggles/history.h"

#include <fstream>
#include <initializer_list>
#include <system_error>

namespace snaggletooth::snaggles {
namespace {

// The command `git -C <folder> <arguments...>`.
[[nodiscard]] GitResult inFolder(const RunGit& git, const std::filesystem::path& folder,
                                 std::initializer_list<std::string> arguments) {
  std::vector<std::string> line = {"-C", folder.string()};
  line.insert(line.end(), arguments);
  return git(line);
}

// What a failed command said, or its status where it said nothing.
[[nodiscard]] std::string failure(const GitResult& result) {
  std::string text = result.output;
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
  if (text.empty() && result.status) text = "git ended with status " + std::to_string(*result.status) + ".";
  return text;
}

// Whether `folder` is inside a repository's working tree; nothing where git
// could not be started.
[[nodiscard]] std::optional<bool> insideRepository(const RunGit& git, const std::filesystem::path& folder) {
  const GitResult result = inFolder(git, folder, {"rev-parse", "--is-inside-work-tree"});
  if (!result.status) return std::nullopt;
  return *result.status == 0 && result.output.starts_with("true");
}

}  // namespace

std::string gitignoreText(std::string_view game) {
  std::string pattern = "/";
  for (const char c : game) {
    if (c == '\\' || c == '[' || c == ']' || c == '*' || c == '?' || c == '!' || c == '#') pattern += '\\';
    pattern += c;
  }
  // A trailing space is dropped from a pattern unless it is escaped.
  if (!game.empty() && game.back() == ' ') pattern.insert(pattern.size() - 1u, "\\");
  return pattern + "\n/buffer/\n";
}

Created createHistory(const std::filesystem::path& folder, std::string_view game, bool makeRepository,
                      const RunGit& git) {
  Created created;
  if (!makeRepository) return created;
  const std::optional<bool> inside = insideRepository(git, folder);
  if (!inside) {
    created.started = false;
  } else if (*inside) {
    created.repository = true;
  } else {
    const GitResult init = inFolder(git, folder, {"init", "--quiet"});
    if (!init.status) {
      created.started = false;
    } else if (*init.status != 0) {
      created.error = failure(init);
    } else {
      created.repository = true;
      created.made = true;
    }
  }
  std::error_code error;
  const std::filesystem::path ignore = folder / ".gitignore";
  if (!std::filesystem::exists(ignore, error)) {
    std::ofstream out(ignore, std::ios::binary);
    out << gitignoreText(game);
  }
  return created;
}

Committed commitSession(const std::filesystem::path& folder, const std::string& message, const RunGit& git) {
  Committed done;
  const std::optional<bool> inside = insideRepository(git, folder);
  if (!inside) {
    done.started = false;
    return done;
  }
  if (!*inside) return done;
  const GitResult add = inFolder(git, folder, {"add", "-A", "--", "."});
  if (!add.status || *add.status != 0) {
    done.started = add.status.has_value();
    done.error = failure(add);
    return done;
  }
  // Nothing staged under the folder is no commit.
  const GitResult staged = inFolder(git, folder, {"diff", "--cached", "--quiet", "--", "."});
  if (staged.status && *staged.status == 0) return done;
  const GitResult commit = inFolder(git, folder, {"commit", "--quiet", "-m", message, "--", "."});
  if (!commit.status || *commit.status != 0) {
    done.started = commit.status.has_value();
    done.error = failure(commit);
    return done;
  }
  done.committed = true;
  return done;
}

std::string sessionMessage(std::size_t session, std::size_t files, std::size_t instructions, std::size_t entries) {
  return "Session " + std::to_string(session) + ": " + std::to_string(files) + " files, " +
         std::to_string(instructions) + " instructions, " + std::to_string(entries) + " entries";
}

std::size_t runRecords(const std::filesystem::path& folder) {
  std::size_t count = 0;
  std::error_code error;
  for (std::filesystem::directory_iterator it(folder / "runs", error), end; !error && it != end;
       it.increment(error)) {
    if (it->is_regular_file(error)) ++count;
  }
  return count;
}

}  // namespace snaggletooth::snaggles
