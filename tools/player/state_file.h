#pragma once

// A saved state: the whole machine kept in a file, to be put back into a machine
// running the same game on the same console. The machine hands its state as bytes
// (`SnesState::asBytes`) and takes it back (`Snes::restore`); this is the file
// around those bytes, which says whose state it is.
//
// The file is a 36-byte header and then the state's bytes, every value
// little-endian at its fixed width:
//
//   offset  bytes  what
//   0       9      `snagstate` (kStateMagic)
//   9       2      the file's version, kStateFileVersion
//   11      1      the console's region: 0 NTSC, 1 PAL
//   12      20     the game's SHA-1 past any copier header (`gameHash`)
//   32      4      the state's byte count, `SnesState::byteSize`
//   36      count  `SnesState::asBytes`
//
//   const player::StateIdentity identity{.game = player::gameHash(file), .region = Region::Ntsc};
//   const std::vector<std::uint8_t> bytes = player::writeStateFile(identity, machine.state());
//   ...
//   SnesState state;
//   player::StateRefusal why = player::StateRefusal::None;
//   if (player::readStateFile(bytes, identity, state, why)) {
//     machine.restore(state);
//   } else {
//     say(player::refusalText(why));   // `This state belongs to another game.`
//   }
//
// A state carries the cartridge's save RAM, so putting one back puts the save back
// as it stood when the state was saved. It carries what each controller port held;
// the devices present theirs again at the next sample point. The state's own byte
// form has a version of its own (`SnesState::kBytesVersion`), which `fromBytes`
// checks, so a file of this version whose state another layout wrote is refused
// too. Nothing here opens a file: `UserFiles` (`user_files.h`) names, reads and
// writes it, `states/<game>/<slot>.snagstate` (`UserFiles::stateNameFor`).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "player/sha1.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

// The nine bytes every state file begins with.
inline constexpr std::array<std::uint8_t, 9> kStateMagic = {'s', 'n', 'a', 'g', 's', 't', 'a', 't', 'e'};
inline constexpr std::uint16_t kStateFileVersion = 1;
inline constexpr std::size_t kStateHeaderBytes = 36;

// What a state belongs to: the game, as the SHA-1 of its image past any copier
// header, and the console's region.
struct StateIdentity {
  Sha1 game{};
  Region region = Region::Ntsc;
  friend bool operator==(const StateIdentity&, const StateIdentity&) = default;
};

// Why a file does not read as a state of this game on this console.
enum class StateRefusal : std::uint8_t {
  None,
  NotAStateFile,       // shorter than the header, or not beginning with kStateMagic
  AnotherFileVersion,  // the header's version is not kStateFileVersion
  AnotherGame,         // the header's SHA-1 is not this game's
  AnotherRegion,       // the header's region is not this console's
  LengthDisagrees,     // the bytes after the header are not the count the header gives
  StateRefused,        // SnesState::fromBytes refused the bytes: another state layout, or bytes asBytes could not have written
};

// The file for `state` of `identity`: the header, then state.asBytes(). The second
// form takes the state's bytes as asBytes() gave them, for a side that copied them
// out of the machine and hands them on.
[[nodiscard]] std::vector<std::uint8_t> writeStateFile(const StateIdentity& identity, const SnesState& state);
[[nodiscard]] std::vector<std::uint8_t> writeStateFile(const StateIdentity& identity,
                                                       std::span<const std::uint8_t> stateBytes);

// Reads `bytes` as a state of `identity` into `into`, answering true; or answers
// false with `why` set and `into` as it was. The checks run in the header's order
// and stop at the first that fails: the length and the magic, the version, the
// game, the region, the count against the bytes after the header, then
// `SnesState::fromBytes`. A file `writeStateFile` wrote reads back to an equal
// state, and writing that again gives the same bytes.
[[nodiscard]] bool readStateFile(std::span<const std::uint8_t> bytes, const StateIdentity& identity, SnesState& into,
                                 StateRefusal& why);

// The sentence a notice or an alert shows for `why`: `This file isn't a saved
// state.`, `This state was saved by another version of Snaggletooth.` (another
// file version, or a state another layout wrote), `This state belongs to another
// game.`, `This state was saved on a PAL console.` or `… on an NTSC console.` (the
// file's region, for AnotherRegion), `This file is cut short.`; empty for None.
// `fileRegion` is read for AnotherRegion alone.
[[nodiscard]] std::string refusalText(StateRefusal why, Region fileRegion = Region::Ntsc);

// The region a state file's header gives, for `refusalText`; NTSC where `bytes` is
// shorter than the header.
[[nodiscard]] Region stateFileRegion(std::span<const std::uint8_t> bytes) noexcept;

}  // namespace snaggletooth::player
