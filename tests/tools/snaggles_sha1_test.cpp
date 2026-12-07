// SHA-1 as Snaggles hashes a disassembly's game: FIPS 180's example messages and
// the empty one, a generated image hashed here and by the system's own tool, and
// a game hashed without the copier header it carries.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "snaggles/sha1.h"
#include "snaggletooth/snes/cartridge.h"

namespace snaggletooth::snaggles {
namespace {

std::vector<std::uint8_t> bytesOf(const std::string& text) { return {text.begin(), text.end()}; }

std::string hashOf(const std::string& text) { return hexOf(sha1(bytesOf(text))); }

// A 4 MB image whose bytes run through every value in an order no simple
// pattern repeats at a block's length.
std::vector<std::uint8_t> generatedImage() {
  std::vector<std::uint8_t> image(4u * 1024u * 1024u);
  std::uint32_t state = 0x12345678u;
  for (std::uint8_t& byte : image) {
    state = state * 1664525u + 1013904223u;
    byte = static_cast<std::uint8_t>(state >> 24);
  }
  return image;
}

// The system's own tool's hash of `file`: `shasum -a 1` on the Mac and Linux,
// `certutil -hashfile <file> SHA1` on Windows; empty where the tool gave none.
std::string systemHash(const std::filesystem::path& file) {
  const std::filesystem::path out = file.string() + ".hash";
#if defined(_WIN32)
  const std::string command = "certutil -hashfile \"" + file.string() + "\" SHA1 > \"" + out.string() + "\"";
#else
  const std::string command = "shasum -a 1 \"" + file.string() + "\" > \"" + out.string() + "\"";
#endif
  if (std::system(command.c_str()) != 0) return {};
  std::ifstream in(out);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  // Both tools print the digest as the first run of 40 hexadecimal digits, which
  // certutil may space as pairs.
  std::string digits;
  for (const char c : text) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (hex) {
      digits += static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
      if (digits.size() == 40u) return digits;
    } else if (c != ' ') {
      digits.clear();
    }
  }
  return {};
}

TEST(SnagglesSha1, FipsExampleOneBlockMessage) {
  EXPECT_EQ(hashOf("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
}

TEST(SnagglesSha1, FipsExampleTwoBlockMessage) {
  EXPECT_EQ(hashOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}

TEST(SnagglesSha1, FipsExampleMillionAs) {
  EXPECT_EQ(hashOf(std::string(1'000'000, 'a')), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

TEST(SnagglesSha1, TheEmptyMessageAndTheDigitsReadBack) {
  EXPECT_EQ(hashOf(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  const Sha1 digest = sha1(bytesOf("abc"));
  EXPECT_EQ(sha1FromHex(hexOf(digest)), digest);
  EXPECT_EQ(sha1FromHex("A9993E364706816ABA3E25717850C26C9CD0D89D"), digest) << "either case reads";
  EXPECT_FALSE(sha1FromHex("a9993e364706816aba3e25717850c26c9cd0d89").has_value()) << "39 digits";
  EXPECT_FALSE(sha1FromHex("a9993e364706816aba3e25717850c26c9cd0d89dd").has_value()) << "41 digits";
  EXPECT_FALSE(sha1FromHex("g9993e364706816aba3e25717850c26c9cd0d89d").has_value()) << "not a digit";
}

TEST(SnagglesSha1, AnImageHashesAsTheSystemsToolHashesItAndItsCopierHeaderIsDropped) {
  const std::vector<std::uint8_t> image = generatedImage();
  const std::filesystem::path file = std::filesystem::temp_directory_path() / "snaggletooth-sha1-image.sfc";
  {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
  }
  const std::string theirs = systemHash(file);
  std::filesystem::remove(file);
  std::filesystem::remove(file.string() + ".hash");
  ASSERT_EQ(theirs.size(), 40u) << "the system's tool gave a digest";
  EXPECT_EQ(hexOf(sha1(image)), theirs);
  EXPECT_EQ(hexOf(gameHash(image)), theirs) << "an image with no header hashes whole";

  // The same image behind an unnamed copier header: 512 bytes past a multiple of 1 KB.
  std::vector<std::uint8_t> headed(kCopierHeaderBytes, 0x00u);
  headed.insert(headed.end(), image.begin(), image.end());
  ASSERT_TRUE(readCopierHeader(headed).has_value());
  EXPECT_EQ(hexOf(gameHash(headed)), theirs);
  EXPECT_NE(hexOf(sha1(headed)), theirs) << "the header is part of the file's own hash";
}

}  // namespace
}  // namespace snaggletooth::snaggles
