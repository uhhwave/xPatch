#include <gtest/gtest.h>

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "xPatch/PatchFormat.hpp"

using namespace xpatch;

TEST(FormatTest, VarIntRoundTrip) {
  const std::vector<uint64_t> values{0, 1, 127, 128, 16383, 16384, 1ULL << 32, UINT64_MAX};
  for (uint64_t value : values) {
    std::ostringstream out(std::ios::binary);
    WriteVarInt(out, value);
    std::string encoded = out.str();
    Reader reader(Bytes(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size()));
    EXPECT_EQ(reader.VarInt(), value);
    EXPECT_EQ(reader.Remaining(), 0u);
  }
}

TEST(FormatTest, VarIntRejectsMalformed) {
  const std::string tooLong(11, static_cast<char>(0x80));
  Reader a(Bytes(reinterpret_cast<const uint8_t*>(tooLong.data()), tooLong.size()));
  EXPECT_THROW(a.VarInt(), PatchError);

  std::string overflow(9, static_cast<char>(0x80));
  overflow.push_back(static_cast<char>(0x02));  // payload 2 at shift 63
  Reader b(Bytes(reinterpret_cast<const uint8_t*>(overflow.data()), overflow.size()));
  EXPECT_THROW(b.VarInt(), PatchError);
}

TEST(FormatTest, HeaderIsLittleEndianAndRoundTrips) {
  PatchHeader written;
  written.oldSize = 0x0102030405060708ULL;
  written.newSize = 0x1122334455667788ULL;
  written.oldHash = 0x8877665544332211ULL;
  written.newHash = UINT64_MAX;

  std::ostringstream out(std::ios::binary);
  WriteHeader(out, written);
  std::string bytes = out.str();
  ASSERT_EQ(bytes.size(), kHeaderSize);
  EXPECT_EQ(static_cast<uint8_t>(bytes[8]), 0x08);

  Reader reader(Bytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  PatchHeader read = ReadHeader(reader);
  EXPECT_EQ(read.oldSize, written.oldSize);
  EXPECT_EQ(read.newSize, written.newSize);
  EXPECT_EQ(read.oldHash, written.oldHash);
  EXPECT_EQ(read.newHash, written.newHash);
  EXPECT_EQ(reader.Remaining(), 0u);
}

TEST(FormatTest, BadMagicAndVersionRejected) {
  PatchHeader header;
  std::ostringstream out(std::ios::binary);
  WriteHeader(out, header);
  std::string bytes = out.str();

  bytes[0] = 'X';
  Reader a(Bytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  EXPECT_THROW(ReadHeader(a), PatchError);

  bytes[0] = kMagic[0];
  bytes[4] = static_cast<char>(0xFF);
  Reader b(Bytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  EXPECT_THROW(ReadHeader(b), PatchError);

  Reader c(Bytes(reinterpret_cast<const uint8_t*>(bytes.data()), 8));
  EXPECT_THROW(ReadHeader(c), PatchError);
}

TEST(FormatTest, ReaderIsBounded) {
  const uint8_t data[] = {1, 2, 3};
  Reader reader(Bytes(data, sizeof(data)));
  EXPECT_EQ(reader.Byte(), 1);
  EXPECT_EQ(reader.Take(2).size(), 2u);
  EXPECT_EQ(reader.Remaining(), 0u);
  EXPECT_THROW(reader.Byte(), PatchError);
  EXPECT_THROW(reader.Take(1), PatchError);
}

TEST(FormatTest, HashIsStable) {
  const uint8_t data[] = {'a', 'b', 'c'};
  EXPECT_EQ(Hash64(Bytes(data, 3)), Hash64(Bytes(data, 3)));
  EXPECT_NE(Hash64(Bytes(data, 3)), Hash64(Bytes(data, 2)));
}
