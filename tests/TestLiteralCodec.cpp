#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "xPatch/LiteralCodec.hpp"

using namespace xpatch;

namespace {

std::vector<uint8_t> RandomBytes(size_t size, uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::vector<uint8_t> data(size);
  for (uint8_t& b : data) b = static_cast<uint8_t>(rng());
  return data;
}

}  // namespace

TEST(LiteralCodecTest, RoundTripAllSizes) {
  for (size_t size : {size_t(0), size_t(1), size_t(17), size_t(255), size_t(256), size_t(4096)}) {
    std::vector<uint8_t> data = RandomBytes(size, 1234 + size);
    std::vector<uint8_t> compressed = CompressLiterals(data);
    if (data.empty()) {
      EXPECT_TRUE(compressed.empty());
      continue;
    }
    std::vector<uint8_t> restored = DecompressLiterals(compressed, data.size());
    EXPECT_EQ(restored, data) << "size " << size;
  }
}

TEST(LiteralCodecTest, TextCompresses) {
  std::string text;
  for (int i = 0; i < 200; ++i) text += "the quick brown fox jumps over the lazy dog\n";
  std::vector<uint8_t> data(text.begin(), text.end());
  std::vector<uint8_t> compressed = CompressLiterals(data);
  EXPECT_LT(compressed.size(), data.size() * 3 / 4);
  EXPECT_EQ(DecompressLiterals(compressed, data.size()), data);
}

TEST(LiteralCodecTest, SmallRunsUseCompactHeader) {
  std::vector<uint8_t> data(256, 0x41);
  std::vector<uint8_t> compressed = CompressLiterals(data);
  EXPECT_LT(compressed.size(), 260u);
  EXPECT_EQ(DecompressLiterals(compressed, data.size()), data);
}

TEST(LiteralCodecTest, CorruptionNeverCrashes) {
  std::string text;
  for (int i = 0; i < 100; ++i) text += "the quick brown fox jumps over the lazy dog\n";
  std::vector<uint8_t> data(text.begin(), text.end());
  std::vector<uint8_t> compressed = CompressLiterals(data);

  // Bitstream corruption must be caught or change the decoded bytes.
  for (size_t i = 256; i < compressed.size(); i += 7) {
    std::vector<uint8_t> broken = compressed;
    broken[i] ^= 0xFF;
    bool threw = false;
    bool differs = false;
    try {
      differs = DecompressLiterals(broken, data.size()) != data;
    } catch (const PatchError&) {
      threw = true;
    }
    EXPECT_TRUE(threw || differs) << "byte " << i;
  }

  // Table corruption must never crash; the patch hash is the integrity gate.
  for (size_t i = 0; i < 256; i += 31) {
    std::vector<uint8_t> broken = compressed;
    broken[i] ^= 0xFF;
    try {
      (void)DecompressLiterals(broken, data.size());
    } catch (const PatchError&) {
    }
  }
}

TEST(LiteralCodecTest, TruncatedStreamRejected) {
  std::vector<uint8_t> compressed = CompressLiterals(RandomBytes(1024, 7));
  compressed.resize(9);
  EXPECT_THROW(DecompressLiterals(compressed, 1024), PatchError);
}
