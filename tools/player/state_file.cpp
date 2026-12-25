#include "player/state_file.h"

#include <algorithm>

namespace snaggletooth::player {
namespace {

// Where each part of the header sits.
constexpr std::size_t kVersionAt = 9;
constexpr std::size_t kRegionAt = 11;
constexpr std::size_t kGameAt = 12;
constexpr std::size_t kCountAt = 32;

constexpr std::uint8_t kNtscByte = 0;
constexpr std::uint8_t kPalByte = 1;

[[nodiscard]] std::uint8_t regionByte(Region region) noexcept { return region == Region::Pal ? kPalByte : kNtscByte; }

[[nodiscard]] std::uint32_t read32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1u]} << 8) | (std::uint32_t{bytes[at + 2u]} << 16) |
         (std::uint32_t{bytes[at + 3u]} << 24);
}

}  // namespace

std::vector<std::uint8_t> writeStateFile(const StateIdentity& identity, const SnesState& state) {
  return writeStateFile(identity, state.asBytes());
}

std::vector<std::uint8_t> writeStateFile(const StateIdentity& identity, std::span<const std::uint8_t> body) {
  std::vector<std::uint8_t> out(kStateHeaderBytes);
  std::copy(kStateMagic.begin(), kStateMagic.end(), out.begin());
  out[kVersionAt] = static_cast<std::uint8_t>(kStateFileVersion & 0xFFu);
  out[kVersionAt + 1u] = static_cast<std::uint8_t>(kStateFileVersion >> 8);
  out[kRegionAt] = regionByte(identity.region);
  std::copy(identity.game.begin(), identity.game.end(), out.begin() + static_cast<std::ptrdiff_t>(kGameAt));
  const std::uint32_t count = static_cast<std::uint32_t>(body.size());
  for (std::size_t i = 0; i < 4u; ++i) out[kCountAt + i] = static_cast<std::uint8_t>(count >> (8u * i));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

bool readStateFile(std::span<const std::uint8_t> bytes, const StateIdentity& identity, SnesState& into,
                   StateRefusal& why) {
  const auto refuse = [&why](StateRefusal reason) {
    why = reason;
    return false;
  };
  if (bytes.size() < kStateHeaderBytes || !std::equal(kStateMagic.begin(), kStateMagic.end(), bytes.begin())) {
    return refuse(StateRefusal::NotAStateFile);
  }
  const std::uint16_t version =
      static_cast<std::uint16_t>(bytes[kVersionAt] | (static_cast<unsigned>(bytes[kVersionAt + 1u]) << 8));
  if (version != kStateFileVersion) return refuse(StateRefusal::AnotherFileVersion);
  if (!std::equal(identity.game.begin(), identity.game.end(), bytes.begin() + static_cast<std::ptrdiff_t>(kGameAt))) {
    return refuse(StateRefusal::AnotherGame);
  }
  if (bytes[kRegionAt] != regionByte(identity.region)) return refuse(StateRefusal::AnotherRegion);
  const std::span<const std::uint8_t> body = bytes.subspan(kStateHeaderBytes);
  if (body.size() != read32(bytes, kCountAt)) return refuse(StateRefusal::LengthDisagrees);
  if (!SnesState::fromBytes(body, into)) return refuse(StateRefusal::StateRefused);
  why = StateRefusal::None;
  return true;
}

Region stateFileRegion(std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() < kStateHeaderBytes) return Region::Ntsc;
  return bytes[kRegionAt] == kPalByte ? Region::Pal : Region::Ntsc;
}

std::string refusalText(StateRefusal why, Region fileRegion) {
  switch (why) {
    case StateRefusal::None: return {};
    case StateRefusal::NotAStateFile: return "This file isn't a saved state.";
    case StateRefusal::AnotherFileVersion:
    case StateRefusal::StateRefused: return "This state was saved by another version of Snaggletooth.";
    case StateRefusal::AnotherGame: return "This state belongs to another game.";
    case StateRefusal::AnotherRegion:
      return fileRegion == Region::Pal ? "This state was saved on a PAL console."
                                       : "This state was saved on an NTSC console.";
    case StateRefusal::LengthDisagrees: return "This file is cut short.";
  }
  return {};
}

}  // namespace snaggletooth::player
