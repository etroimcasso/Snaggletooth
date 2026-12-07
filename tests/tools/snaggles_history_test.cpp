// A Snaggles disassembly's history in Git, over the git on the machine: the
// repository and `.gitignore` a new disassembly is given, a folder inside
// another repository given none of its own, a session's commit holding the tree
// and neither the game nor the buffer, and nothing changed making no commit.
// Each command is given an identity of the case's own; a machine with no git
// skips every case.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "gtest/gtest.h"
#include "snaggles/history.h"

#if !defined(_WIN32)
#include <sys/wait.h>
#endif

namespace snaggletooth::snaggles {
namespace {

[[nodiscard]] std::string quote(const std::string& argument) { return "\"" + argument + "\""; }

class SnagglesHistory : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = std::filesystem::temp_directory_path() /
            ("snaggletooth-history-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(root_);
    std::filesystem::create_directories(root_);
    if (git({"--version"}).status.value_or(1) != 0) GTEST_SKIP() << "git is not installed";
  }
  void TearDown() override {
    // Git marks its objects read-only, which Windows will not remove until they are writable.
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(root_, error), end; !error && it != end;
         it.increment(error)) {
      std::filesystem::permissions(it->path(), std::filesystem::perms::owner_write,
                                   std::filesystem::perm_options::add, error);
    }
    std::filesystem::remove_all(root_, error);
  }

  // git, run through the shell with its output in a file of the case's own, with
  // an identity and a branch name of the case's own, and no signing.
  GitResult git(const std::vector<std::string>& arguments) const {
    const std::filesystem::path out = root_.parent_path() / (root_.filename().string() + ".out");
    std::string command =
        "git -c user.name=Snaggles -c user.email=snaggles@example.invalid -c init.defaultBranch=main "
        "-c commit.gpgsign=false";
    for (const std::string& argument : arguments) command += " " + quote(argument);
    command += " > " + quote(out.string()) + " 2>&1";
    const int status = std::system(command.c_str());
    GitResult result;
    {
      std::ifstream in(out, std::ios::binary);
      result.output.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(out);
#if defined(_WIN32)
    result.status = status;
#else
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    return result;
  }

  [[nodiscard]] RunGit runner() const {
    return [this](const std::vector<std::string>& arguments) { return git(arguments); };
  }

  // What `git -C <folder> <arguments...>` printed.
  [[nodiscard]] std::string in(const std::filesystem::path& folder, std::vector<std::string> arguments) const {
    arguments.insert(arguments.begin(), {"-C", folder.string()});
    return git(arguments).output;
  }

  static void write(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
  }

  [[nodiscard]] static std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  std::filesystem::path root_;
};

TEST_F(SnagglesHistory, CreateMakesARepositoryAndTheIgnoreFile) {
  const std::filesystem::path folder = root_ / "Game Disasm";
  std::filesystem::create_directories(folder);
  const Created created = createHistory(folder, "Game (U) [!].smc", true, runner());
  EXPECT_TRUE(created.started);
  EXPECT_TRUE(created.repository);
  EXPECT_TRUE(created.made);
  EXPECT_TRUE(created.error.empty()) << created.error;
  EXPECT_TRUE(std::filesystem::is_directory(folder / ".git"));
  EXPECT_EQ(read(folder / ".gitignore"), "/Game (U) \\[\\!\\].smc\n/buffer/\n");
  EXPECT_EQ(gitignoreText("#a*b?.sfc "), "/\\#a\\*b\\?.sfc\\ \n/buffer/\n");
  EXPECT_EQ(in(folder, {"log", "--oneline"}).find("Session"), std::string::npos) << "no commit on create";
  EXPECT_EQ(in(folder, {"remote"}), "") << "no remote";

  // A folder's own .gitignore is kept; with the setting off nothing is run or written.
  write(folder / ".gitignore", "mine\n");
  static_cast<void>(createHistory(folder, "other.sfc", true, runner()));
  EXPECT_EQ(read(folder / ".gitignore"), "mine\n");
  const std::filesystem::path off = root_ / "Off";
  std::filesystem::create_directories(off);
  const Created none = createHistory(off, "game.sfc", false, runner());
  EXPECT_FALSE(none.repository);
  EXPECT_FALSE(std::filesystem::exists(off / ".git"));
  EXPECT_FALSE(std::filesystem::exists(off / ".gitignore"));
}

TEST_F(SnagglesHistory, AFolderInsideARepositoryGetsNoneOfItsOwnAndCommitsOnlyItsPaths) {
  ASSERT_EQ(git({"-C", root_.string(), "init", "--quiet"}).status, 0);
  const std::filesystem::path folder = root_ / "Disasm";
  std::filesystem::create_directories(folder);
  const Created created = createHistory(folder, "game.sfc", true, runner());
  EXPECT_TRUE(created.repository);
  EXPECT_FALSE(created.made);
  EXPECT_FALSE(std::filesystem::exists(folder / ".git"));
  EXPECT_EQ(read(folder / ".gitignore"), "/game.sfc\n/buffer/\n");

  // Something staged in the outer repository stays staged and out of the session's commit.
  write(root_ / "elsewhere.txt", "outer\n");
  ASSERT_EQ(git({"-C", root_.string(), "add", "elsewhere.txt"}).status, 0);
  write(folder / "src" / "main.asm", "; code\n");
  const Committed done = commitSession(folder, sessionMessage(1, 1, 2, 3), runner());
  EXPECT_TRUE(done.committed) << done.error;
  const std::string files = in(root_, {"show", "--name-only", "--format=", "HEAD"});
  EXPECT_NE(files.find("Disasm/src/main.asm"), std::string::npos) << files;
  EXPECT_EQ(files.find("elsewhere.txt"), std::string::npos) << files;
  EXPECT_NE(in(root_, {"diff", "--cached", "--name-only"}).find("elsewhere.txt"), std::string::npos);
}

TEST_F(SnagglesHistory, ASessionsCommitHoldsTheTreeAndNotTheGameOrTheBuffer) {
  const std::filesystem::path folder = root_ / "Game Disasm";
  std::filesystem::create_directories(folder);
  ASSERT_TRUE(createHistory(folder, "game.sfc", true, runner()).made);
  write(folder / "game.sfc", "the game");
  write(folder / "buffer" / "chunk.bin", "buffered");
  write(folder / "Game Disasm.snagdism", "[project]\n");
  write(folder / "project.snagifest", "manifest\n");
  write(folder / "src" / "bank00.asm", "; bank\n");
  write(folder / "runs" / "one.snagrun", "record");
  EXPECT_EQ(runRecords(folder), 1u);
  const Committed done =
      commitSession(folder, sessionMessage(runRecords(folder), 12, 4301, 38), runner());
  EXPECT_TRUE(done.started);
  EXPECT_TRUE(done.committed) << done.error;
  EXPECT_EQ(in(folder, {"log", "-1", "--format=%s"}), "Session 1: 12 files, 4301 instructions, 38 entries\n");
  const std::string files = in(folder, {"ls-files"});
  for (const char* const kept :
       {".gitignore", "Game Disasm.snagdism", "project.snagifest", "src/bank00.asm", "runs/one.snagrun"}) {
    EXPECT_NE(files.find(kept), std::string::npos) << kept << " in " << files;
  }
  EXPECT_EQ(files.find("game.sfc"), std::string::npos) << files;
  EXPECT_EQ(files.find("buffer"), std::string::npos) << files;
}

TEST_F(SnagglesHistory, NothingChangedIsNoCommit) {
  const std::filesystem::path folder = root_ / "Disasm";
  std::filesystem::create_directories(folder);
  ASSERT_TRUE(createHistory(folder, "game.sfc", true, runner()).made);
  write(folder / "src" / "bank00.asm", "; bank\n");
  EXPECT_TRUE(commitSession(folder, sessionMessage(1, 1, 1, 1), runner()).committed);
  const Committed again = commitSession(folder, sessionMessage(1, 1, 1, 1), runner());
  EXPECT_FALSE(again.committed);
  EXPECT_TRUE(again.error.empty()) << again.error;
  EXPECT_EQ(in(folder, {"rev-list", "--count", "HEAD"}), "1\n");

  // A folder in no repository makes no commit and says nothing failed.
  const std::filesystem::path loose = root_ / "Loose";
  write(loose / "a.asm", "; a\n");
  const Committed none = commitSession(loose, sessionMessage(1, 1, 1, 1), runner());
  EXPECT_TRUE(none.started);
  EXPECT_FALSE(none.committed);
  EXPECT_TRUE(none.error.empty()) << none.error;
}

}  // namespace
}  // namespace snaggletooth::snaggles
