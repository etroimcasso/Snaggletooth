#pragma once

// SHA-1, as FIPS 180-4 defines it: the hash the No-Intro catalogs give a
// cartridge's image, which names a game in two places — the game a Snaggles
// disassembly is of (`.snagdism`), and the game a saved state belongs to
// (`state_file.h`).
//
//   const std::array<std::uint8_t, 20> digest = player::sha1(bytes);
//   const std::string text = player::hexOf(digest);   // 40 lowercase digits
//
// `gameHash` hashes a game's file as both record it: without the copier header
// the file may carry ahead of the image (`readCopierHeader`), so a game with a
// header and the same game without one hash alike.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace snaggletooth::player {

using Sha1 = std::array<std::uint8_t, 20>;

[[nodiscard]] Sha1 sha1(std::span<const std::uint8_t> bytes);

// The bytes of `file` past any copier header, hashed.
[[nodiscard]] Sha1 gameHash(std::span<const std::uint8_t> file);

// The digest as 40 lowercase hexadecimal digits; and those digits read back,
// either case, or nothing where `text` is not 40 hexadecimal digits.
[[nodiscard]] std::string hexOf(const Sha1& digest);
[[nodiscard]] std::optional<Sha1> sha1FromHex(std::string_view text);

}  // namespace snaggletooth::player
