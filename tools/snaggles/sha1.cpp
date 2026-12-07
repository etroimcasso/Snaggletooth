#include "snaggles/sha1.h"

#include <bit>

#include "snaggletooth/snes/cartridge.h"

namespace snaggletooth::snaggles {
namespace {

// FIPS 180-4 §5.3.1: the initial hash value.
constexpr std::array<std::uint32_t, 5> kInitial = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};

// §4.2.1: the constant of each twenty rounds.
constexpr std::array<std::uint32_t, 4> kRound = {0x5A827999u, 0x6ED9EBA1u, 0x8F1BBCDCu, 0xCA62C1D6u};

// §6.1.2: one 64-byte block folded into the hash.
void fold(std::array<std::uint32_t, 5>& hash, const std::uint8_t* block) {
  std::array<std::uint32_t, 80> w{};
  for (std::size_t t = 0; t < 16u; ++t) {
    w[t] = (std::uint32_t{block[4u * t]} << 24) | (std::uint32_t{block[4u * t + 1u]} << 16) |
           (std::uint32_t{block[4u * t + 2u]} << 8) | std::uint32_t{block[4u * t + 3u]};
  }
  for (std::size_t t = 16; t < 80u; ++t) w[t] = std::rotl(w[t - 3u] ^ w[t - 8u] ^ w[t - 14u] ^ w[t - 16u], 1);
  std::uint32_t a = hash[0];
  std::uint32_t b = hash[1];
  std::uint32_t c = hash[2];
  std::uint32_t d = hash[3];
  std::uint32_t e = hash[4];
  for (std::size_t t = 0; t < 80u; ++t) {
    // §4.1.1: Ch, Parity, Maj, Parity, twenty rounds each.
    std::uint32_t f = 0;
    if (t < 20u) {
      f = (b & c) ^ (~b & d);
    } else if (t < 40u || t >= 60u) {
      f = b ^ c ^ d;
    } else {
      f = (b & c) ^ (b & d) ^ (c & d);
    }
    const std::uint32_t temp = std::rotl(a, 5) + f + e + kRound[t / 20u] + w[t];
    e = d;
    d = c;
    c = std::rotl(b, 30);
    b = a;
    a = temp;
  }
  hash[0] += a;
  hash[1] += b;
  hash[2] += c;
  hash[3] += d;
  hash[4] += e;
}

}  // namespace

Sha1 sha1(std::span<const std::uint8_t> bytes) {
  std::array<std::uint32_t, 5> hash = kInitial;
  const std::size_t whole = bytes.size() / 64u;
  for (std::size_t i = 0; i < whole; ++i) fold(hash, bytes.data() + 64u * i);

  // §5.1.1: the message ends with a 1 bit, zeros, and its length in bits as 64
  // bits, filling one block or two.
  std::array<std::uint8_t, 128> tail{};
  const std::size_t left = bytes.size() - 64u * whole;
  for (std::size_t i = 0; i < left; ++i) tail[i] = bytes[64u * whole + i];
  tail[left] = 0x80u;
  const std::size_t blocks = left < 56u ? 1u : 2u;
  const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8u;
  for (std::size_t i = 0; i < 8u; ++i) {
    tail[64u * blocks - 1u - i] = static_cast<std::uint8_t>(bits >> (8u * i));
  }
  for (std::size_t i = 0; i < blocks; ++i) fold(hash, tail.data() + 64u * i);

  Sha1 digest{};
  for (std::size_t i = 0; i < 5u; ++i) {
    digest[4u * i] = static_cast<std::uint8_t>(hash[i] >> 24);
    digest[4u * i + 1u] = static_cast<std::uint8_t>(hash[i] >> 16);
    digest[4u * i + 2u] = static_cast<std::uint8_t>(hash[i] >> 8);
    digest[4u * i + 3u] = static_cast<std::uint8_t>(hash[i]);
  }
  return digest;
}

Sha1 gameHash(std::span<const std::uint8_t> file) {
  if (readCopierHeader(file)) file = file.subspan(kCopierHeaderBytes);
  return sha1(file);
}

std::string hexOf(const Sha1& digest) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string text;
  text.reserve(40);
  for (const std::uint8_t byte : digest) {
    text += kDigits[byte >> 4];
    text += kDigits[byte & 0x0Fu];
  }
  return text;
}

std::optional<Sha1> sha1FromHex(std::string_view text) {
  if (text.size() != 40u) return std::nullopt;
  const auto digit = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  Sha1 digest{};
  for (std::size_t i = 0; i < 20u; ++i) {
    const int high = digit(text[2u * i]);
    const int low = digit(text[2u * i + 1u]);
    if (high < 0 || low < 0) return std::nullopt;
    digest[i] = static_cast<std::uint8_t>((high << 4) | low);
  }
  return digest;
}

}  // namespace snaggletooth::snaggles
