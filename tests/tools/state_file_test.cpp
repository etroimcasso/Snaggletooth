// A saved state's file: the header at its offsets over a state the moving example
// filled, the round trip to an equal state and the same bytes, each refusal in the
// header's order with the state handed in left as it was, the sentences said for
// each, and the game's hash taken past a copier header.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "examples/example_cartridges.h"
#include "gtest/gtest.h"
#include "player/sha1.h"
#include "player/state_file.h"
#include "snaggletooth/snes/cartridge.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {
namespace {

// The moving example run for a few frames, so every part of its state has moved
// off power-on.
SnesState movedState(Region region = Region::Ntsc) {
  SnesConfig config;
  const std::vector<std::uint8_t> image = examples::movingImage();
  config.rom = image;
  config.region = region;
  Snes machine(config);
  static_cast<void>(machine.run(8u * consoleClock(region).masterCyclesPerFrame));
  return machine.state();
}

StateIdentity identityOf(Region region = Region::Ntsc) {
  return StateIdentity{.game = sha1(examples::movingImage()), .region = region};
}

std::uint32_t read32(std::span<const std::uint8_t> bytes, std::size_t at) {
  return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1u]} << 8) | (std::uint32_t{bytes[at + 2u]} << 16) |
         (std::uint32_t{bytes[at + 3u]} << 24);
}

TEST(PlayerStateFile, TheHeaderSitsAtItsOffsetsAndTheStateFollowsIt) {
  const SnesState state = movedState();
  const StateIdentity identity = identityOf();
  const std::vector<std::uint8_t> file = writeStateFile(identity, state);
  const std::vector<std::uint8_t> body = state.asBytes();
  ASSERT_EQ(kStateHeaderBytes, 36u);
  ASSERT_EQ(file.size(), kStateHeaderBytes + body.size());
  EXPECT_EQ(std::vector<std::uint8_t>(file.begin(), file.begin() + 9),
            (std::vector<std::uint8_t>{'s', 'n', 'a', 'g', 's', 't', 'a', 't', 'e'}));
  EXPECT_EQ(file[9], 1u) << "the version, low byte";
  EXPECT_EQ(file[10], 0u) << "the version, high byte";
  EXPECT_EQ(file[11], 0u) << "NTSC";
  EXPECT_EQ(std::vector<std::uint8_t>(file.begin() + 12, file.begin() + 32),
            std::vector<std::uint8_t>(identity.game.begin(), identity.game.end()));
  EXPECT_EQ(read32(file, 32), state.byteSize());
  EXPECT_EQ(std::vector<std::uint8_t>(file.begin() + 36, file.end()), body);
  EXPECT_EQ(writeStateFile(identity, std::span<const std::uint8_t>(body)), file) << "the form over the bytes";

  const std::vector<std::uint8_t> pal = writeStateFile(identityOf(Region::Pal), movedState(Region::Pal));
  EXPECT_EQ(pal[11], 1u) << "PAL";
  EXPECT_EQ(stateFileRegion(pal), Region::Pal);
  EXPECT_EQ(stateFileRegion(file), Region::Ntsc);
}

TEST(PlayerStateFile, AFileReadsBackToAnEqualStateAndWritesTheSameBytes) {
  const SnesState state = movedState();
  const StateIdentity identity = identityOf();
  const std::vector<std::uint8_t> file = writeStateFile(identity, state);
  SnesState read;
  StateRefusal why = StateRefusal::AnotherGame;
  ASSERT_TRUE(readStateFile(file, identity, read, why));
  EXPECT_EQ(why, StateRefusal::None);
  EXPECT_TRUE(read == state);
  EXPECT_EQ(writeStateFile(identity, read), file);
}

// Each refusal, the file broken in one place, and the state handed in left as it
// was. Broken in two places, the earlier check in the header's order answers.
TEST(PlayerStateFile, EachRefusalLeavesTheStateAsItWasAndTheFirstInTheHeadersOrderAnswers) {
  const StateIdentity identity = identityOf();
  const std::vector<std::uint8_t> file = writeStateFile(identity, movedState());
  const SnesState before = SnesState{};
  const auto refusalOf = [&](const std::vector<std::uint8_t>& bytes) {
    SnesState into = before;
    StateRefusal why = StateRefusal::None;
    EXPECT_FALSE(readStateFile(bytes, identity, into, why));
    EXPECT_TRUE(into == before) << "the state handed in is untouched";
    return why;
  };

  EXPECT_EQ(refusalOf(std::vector<std::uint8_t>(file.begin(), file.begin() + 35)), StateRefusal::NotAStateFile);
  std::vector<std::uint8_t> magic = file;
  magic[8] = 'E';
  EXPECT_EQ(refusalOf(magic), StateRefusal::NotAStateFile);

  std::vector<std::uint8_t> version = file;
  version[10] = 1u;
  EXPECT_EQ(refusalOf(version), StateRefusal::AnotherFileVersion);

  std::vector<std::uint8_t> game = file;
  game[31] ^= 0x01u;
  EXPECT_EQ(refusalOf(game), StateRefusal::AnotherGame);

  std::vector<std::uint8_t> region = file;
  region[11] = 1u;
  EXPECT_EQ(refusalOf(region), StateRefusal::AnotherRegion);

  EXPECT_EQ(refusalOf(std::vector<std::uint8_t>(file.begin(), file.end() - 1)), StateRefusal::LengthDisagrees);
  std::vector<std::uint8_t> longer = file;
  longer.push_back(0u);
  EXPECT_EQ(refusalOf(longer), StateRefusal::LengthDisagrees);

  // The state's own version, the first two bytes after the header.
  std::vector<std::uint8_t> layout = file;
  layout[36] = static_cast<std::uint8_t>(SnesState::kBytesVersion + 1u);
  EXPECT_EQ(refusalOf(layout), StateRefusal::StateRefused);

  std::vector<std::uint8_t> twice = version;
  twice[31] ^= 0x01u;
  EXPECT_EQ(refusalOf(twice), StateRefusal::AnotherFileVersion);
  std::vector<std::uint8_t> gameAndRegion = game;
  gameAndRegion[11] = 1u;
  EXPECT_EQ(refusalOf(gameAndRegion), StateRefusal::AnotherGame);
  std::vector<std::uint8_t> regionAndLength(region.begin(), region.end() - 1);
  EXPECT_EQ(refusalOf(regionAndLength), StateRefusal::AnotherRegion);
  std::vector<std::uint8_t> lengthAndLayout(layout.begin(), layout.end() - 1);
  EXPECT_EQ(refusalOf(lengthAndLayout), StateRefusal::LengthDisagrees);
}

// A state of the same game on the other region's console, either way round.
TEST(PlayerStateFile, AStateOfTheOtherRegionIsRefusedAndNamesTheRegionItWasSavedOn) {
  const std::vector<std::uint8_t> pal = writeStateFile(identityOf(Region::Pal), movedState(Region::Pal));
  SnesState into;
  StateRefusal why = StateRefusal::None;
  EXPECT_FALSE(readStateFile(pal, identityOf(Region::Ntsc), into, why));
  EXPECT_EQ(why, StateRefusal::AnotherRegion);
  EXPECT_EQ(refusalText(why, stateFileRegion(pal)), "This state was saved on a PAL console.");
  const std::vector<std::uint8_t> ntsc = writeStateFile(identityOf(Region::Ntsc), movedState(Region::Ntsc));
  EXPECT_FALSE(readStateFile(ntsc, identityOf(Region::Pal), into, why));
  EXPECT_EQ(refusalText(why, stateFileRegion(ntsc)), "This state was saved on an NTSC console.");
}

TEST(PlayerStateFile, EachRefusalHasItsSentence) {
  EXPECT_EQ(refusalText(StateRefusal::None), "");
  EXPECT_EQ(refusalText(StateRefusal::NotAStateFile), "This file isn't a saved state.");
  EXPECT_EQ(refusalText(StateRefusal::AnotherFileVersion), "This state was saved by another version of Snaggletooth.");
  EXPECT_EQ(refusalText(StateRefusal::AnotherGame), "This state belongs to another game.");
  EXPECT_EQ(refusalText(StateRefusal::LengthDisagrees), "This file is cut short.");
  EXPECT_EQ(refusalText(StateRefusal::StateRefused), "This state was saved by another version of Snaggletooth.");
  EXPECT_EQ(stateFileRegion(std::vector<std::uint8_t>(10u, 1u)), Region::Ntsc) << "shorter than the header";
}

// The session names its game by the image past the copier header it drops; a
// disassembly names its game by `gameHash` of the file. The two agree for a file
// with a header and for one without.
TEST(PlayerStateFile, TheGamesHashIsTheImagesPastAnyCopierHeader) {
  const std::vector<std::uint8_t> image = examples::movingImage();
  std::vector<std::uint8_t> headed(kCopierHeaderBytes, 0x00u);
  headed.insert(headed.end(), image.begin(), image.end());
  ASSERT_TRUE(readCopierHeader(headed).has_value());
  const std::vector<std::uint8_t> dropped(headed.begin() + static_cast<std::ptrdiff_t>(kCopierHeaderBytes), headed.end());
  EXPECT_EQ(sha1(dropped), gameHash(headed));
  EXPECT_EQ(sha1(image), gameHash(image));
  EXPECT_EQ(identityOf().game, gameHash(headed));
}

}  // namespace
}  // namespace snaggletooth::player
