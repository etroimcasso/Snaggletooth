// A Snaggles disassembly's folder: the `.snagdism` file read and written, what
// it refuses, the game's copy and the file named after the folder, the checks an
// open makes, and the folders New Disassembly takes and refuses, a tree written
// by the toolkit among them.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "rom/rom_disasm.h"
#include "snaggles/project.h"
#include "player/sha1.h"

namespace snaggletooth::snaggles {
namespace {

// A folder of this case's own, empty at the start of it.
class SnagglesProject : public ::testing::Test {
 protected:
  void SetUp() override {
    const ::testing::TestInfo* const which = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = std::filesystem::temp_directory_path() /
            ("snaggletooth-project-" + std::string(which == nullptr ? "case" : which->name()));
    std::filesystem::remove_all(root_);
    std::filesystem::create_directories(root_);
  }
  void TearDown() override { std::filesystem::remove_all(root_); }

  static void write(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  static void write(const std::filesystem::path& path, const std::string& text) {
    write(path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
  }

  // The tree the toolkit writes into `directory` for `rom`, with no run.
  static void tree(std::span<const std::uint8_t> rom, const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    bool found = false;
    std::string error;
    const std::optional<disasm::CartridgeRequest> request = disasm::treeRequest(rom, directory, found, error);
    ASSERT_TRUE(request.has_value()) << error;
    ASSERT_TRUE(disasm::writeProject(disasm::disassembleCartridge(*request), directory, error)) << error;
  }

  std::filesystem::path root_;
};

const player::Sha1 kAbc = *player::sha1FromHex("a9993e364706816aba3e25717850c26c9cd0d89d");

TEST_F(SnagglesProject, AProjectIsWrittenInItsFormAndReadsBack) {
  const Project project{.folder = {}, .game = "Some Game (USA).sfc", .sha1 = kAbc};
  const std::string text = writeProject(project);
  EXPECT_EQ(text,
            "# A Snaggles disassembly. Snaggles writes this file; open the folder with File ▸ Open Disassembly…\n"
            "[project]\n"
            "game = Some Game (USA).sfc\n"
            "sha1 = a9993e364706816aba3e25717850c26c9cd0d89d\n");
  EXPECT_EQ(parseProject(text), project);
  // Comments, blank lines, spaces and capital digits read as the form reads them.
  const std::optional<Project> spaced =
      parseProject("\n# mine\n[project]\n  game =  Some Game (USA).sfc  \r\nsha1=A9993E364706816ABA3E25717850C26C9CD0D89D\n");
  EXPECT_EQ(spaced, project);
  // A value outside `[project]` is not the project's.
  EXPECT_FALSE(parseProject("game = a.sfc\nsha1 = a9993e364706816aba3e25717850c26c9cd0d89d\n").has_value());
}

TEST_F(SnagglesProject, AGameThatIsNotAPlainFileNameIsRefused) {
  const std::string hash = "\nsha1 = a9993e364706816aba3e25717850c26c9cd0d89d\n";
  EXPECT_FALSE(parseProject("[project]" + hash).has_value()) << "missing";
  EXPECT_FALSE(parseProject("[project]\ngame =" + hash).has_value()) << "empty";
  EXPECT_FALSE(parseProject("[project]\ngame = games/a.sfc" + hash).has_value()) << "a separator";
  EXPECT_FALSE(parseProject("[project]\ngame = games\\a.sfc" + hash).has_value()) << "a Windows separator";
  EXPECT_FALSE(parseProject("[project]\ngame = C:a.sfc" + hash).has_value()) << "a drive";
  EXPECT_FALSE(parseProject("[project]\ngame = .." + hash).has_value()) << "the folder above";
  EXPECT_FALSE(parseProject("[project]\ngame = ." + hash).has_value()) << "the folder itself";
  EXPECT_TRUE(parseProject("[project]\ngame = ..a.sfc" + hash).has_value()) << "dots in a name";
}

TEST_F(SnagglesProject, AHashThatIsNotFortyHexadecimalDigitsIsRefused) {
  const std::string game = "[project]\ngame = a.sfc\n";
  EXPECT_FALSE(parseProject(game).has_value()) << "missing";
  EXPECT_FALSE(parseProject(game + "sha1 =\n").has_value()) << "empty";
  EXPECT_FALSE(parseProject(game + "sha1 = a9993e364706816aba3e25717850c26c9cd0d8\n").has_value()) << "38 digits";
  EXPECT_FALSE(parseProject(game + "sha1 = z9993e364706816aba3e25717850c26c9cd0d89d\n").has_value()) << "not hex";
}

TEST_F(SnagglesProject, TheGamesCopyAndTheFileNamedAfterTheFolder) {
  const Project project{.folder = root_ / "Chrono Disasm", .game = "game.sfc", .sha1 = kAbc};
  EXPECT_EQ(projectImage(project), root_ / "Chrono Disasm" / "game.sfc");
  EXPECT_EQ(projectFileFor(root_ / "Chrono Disasm"), root_ / "Chrono Disasm" / "Chrono Disasm.snagdism");
  EXPECT_EQ(projectFileFor(root_ / "Chrono Disasm" / ""), root_ / "Chrono Disasm" / "Chrono Disasm.snagdism")
      << "a trailing separator names the same folder";
}

TEST_F(SnagglesProject, AnOpenFindsTheOneFileAndChecksTheGame) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const std::filesystem::path folder = root_ / "Moving";
  std::filesystem::create_directories(folder);
  ProjectRefusal refusal = ProjectRefusal::None;
  std::string game;

  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::NotADisassembly) << "no file";
  const Alert none = alertFor(refusal, folder, game);
  EXPECT_EQ(none.title, "“Moving” Isn't a Disassembly");
  EXPECT_EQ(none.text, "Choose a folder made with New Disassembly.");

  write(folder / "Renamed.snagdism", std::string("[project]\ngame = moving.sfc\n"));
  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::NotADisassembly) << "a file that does not read";

  write(folder / "Renamed.snagdism", writeProject(Project{.folder = {}, .game = "moving.sfc", .sha1 = player::gameHash(rom)}));
  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::GameMissing);
  EXPECT_EQ(game, "moving.sfc");
  const Alert missing = alertFor(refusal, folder, game);
  EXPECT_EQ(missing.title, "The Game in “Moving” Is Missing");
  EXPECT_EQ(missing.text, "The disassembly needs moving.sfc in its folder.");

  write(folder / "moving.sfc", rom);
  const std::optional<Project> opened = openProject(folder, refusal, game);
  ASSERT_TRUE(opened.has_value()) << "a file of any name opens";
  EXPECT_EQ(refusal, ProjectRefusal::None);
  EXPECT_EQ(opened->folder, folder);
  EXPECT_EQ(projectImage(*opened), folder / "moving.sfc");

  std::vector<std::uint8_t> changed = rom;
  changed[changed.size() / 2u] = static_cast<std::uint8_t>(changed[changed.size() / 2u] ^ 0x01u);
  write(folder / "moving.sfc", changed);
  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::GameChanged) << "one byte changed";
  const Alert changedAlert = alertFor(refusal, folder, game);
  EXPECT_EQ(changedAlert.title, "The Game in “Moving” Has Changed");
  EXPECT_EQ(changedAlert.text,
            "It isn't the game this disassembly was made from. Put the original back in the folder and open the "
            "disassembly again.");

  write(folder / "moving.sfc", rom);
  write(folder / "Second.snagdism", writeProject(Project{.folder = {}, .game = "moving.sfc", .sha1 = player::gameHash(rom)}));
  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::MoreThanOne);
  const Alert two = alertFor(refusal, folder, game);
  EXPECT_EQ(two.title, "“Moving” Holds More Than One Disassembly");
  EXPECT_EQ(two.text, "Keep one .snagdism file in the folder and open it again.");
}

TEST_F(SnagglesProject, NewDisassemblyTakesAnEmptyFolderOrThisGamesAndRefusesTheRest) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const std::vector<std::uint8_t> other = examples::threeBankImage();

  const std::filesystem::path empty = root_ / "empty";
  std::filesystem::create_directories(empty);
  EXPECT_EQ(checkFolder(empty, rom, "moving.sfc"), FolderCheck::Empty);
  write(empty / ".DS_Store", std::string("x"));
  EXPECT_EQ(checkFolder(empty, rom, "moving.sfc"), FolderCheck::Empty) << "a hidden file";
  write(empty / "moving.sfc", rom);
  EXPECT_EQ(checkFolder(empty, rom, "moving.sfc"), FolderCheck::Empty) << "the game itself";

  const std::filesystem::path others = root_ / "others";
  write(others / "notes.txt", std::string("mine"));
  EXPECT_EQ(checkFolder(others, rom, "moving.sfc"), FolderCheck::NotEmpty);
  write(empty / "moving.sfc", other);
  EXPECT_EQ(checkFolder(empty, rom, "moving.sfc"), FolderCheck::NotEmpty) << "another game under the name";
  const Alert notEmpty = alertFor(FolderCheck::NotEmpty, others);
  EXPECT_EQ(notEmpty.title, "“others” Isn't Empty");
  EXPECT_EQ(notEmpty.text, "Choose an empty folder, or one holding this game's disassembly.");

  const std::filesystem::path project = root_ / "project";
  write(project / "project.snagdism", writeProject(Project{.folder = {}, .game = "moving.sfc", .sha1 = player::gameHash(rom)}));
  EXPECT_EQ(checkFolder(project, rom, "moving.sfc"), FolderCheck::ThisGame);
  EXPECT_EQ(checkFolder(project, other, "other.sfc"), FolderCheck::AnotherGame);
  const Alert another = alertFor(FolderCheck::AnotherGame, project);
  EXPECT_EQ(another.title, "“project” Holds Another Game's Disassembly");
  EXPECT_EQ(another.text, "Choose an empty folder, or one holding this game's disassembly.");
  EXPECT_TRUE(alertFor(FolderCheck::Empty, project).title.empty());
  EXPECT_TRUE(alertFor(FolderCheck::ThisGame, project).title.empty());
}

TEST_F(SnagglesProject, ATreeWithNoProjectFileIsCheckedAgainstTheGameChosen) {
  const std::vector<std::uint8_t> rom = examples::movingImage();
  const std::filesystem::path folder = root_ / "Toolkit Tree";
  tree(rom, folder);
  ASSERT_TRUE(std::filesystem::is_regular_file(folder / kManifestName));

  ProjectRefusal refusal = ProjectRefusal::None;
  std::string game;
  EXPECT_FALSE(openProject(folder, refusal, game).has_value());
  EXPECT_EQ(refusal, ProjectRefusal::NotYet);
  const Alert notYet = alertFor(refusal, folder, game);
  EXPECT_EQ(notYet.title, "“Toolkit Tree” Isn't a Snaggles Disassembly Yet");
  EXPECT_EQ(notYet.text, "Choose the game it was made from, and Snaggles will open it.");

  EXPECT_EQ(checkFolder(folder, rom, "moving.sfc"), FolderCheck::ThisGame);
  // The same game behind a copier header: the tree is checked against the image.
  std::vector<std::uint8_t> headed(512u, 0x00u);
  headed.insert(headed.end(), rom.begin(), rom.end());
  EXPECT_EQ(checkFolder(folder, headed, "moving.smc"), FolderCheck::ThisGame);
  EXPECT_EQ(checkFolder(folder, examples::threeBankImage(), "other.sfc"), FolderCheck::AnotherGame);
}

}  // namespace
}  // namespace snaggletooth::snaggles
