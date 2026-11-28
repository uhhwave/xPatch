#include <gtest/gtest.h>

#include <vector>

#include "xPatch/ExecutableFormat.hpp"

using namespace xpatch;

namespace {

void Put16(std::vector<uint8_t>& data, size_t offset, uint16_t value) {
  data[offset] = static_cast<uint8_t>(value);
  data[offset + 1] = static_cast<uint8_t>(value >> 8);
}

void Put32(std::vector<uint8_t>& data, size_t offset, uint32_t value) {
  for (int i = 0; i < 4; ++i) data[offset + static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (8 * i));
}

void Put64(std::vector<uint8_t>& data, size_t offset, uint64_t value) {
  for (int i = 0; i < 8; ++i) data[offset + static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (8 * i));
}

void PutName(std::vector<uint8_t>& data, size_t offset, const char* name) {
  for (size_t i = 0; name[i] != '\0'; ++i) data[offset + i] = static_cast<uint8_t>(name[i]);
}

}  // namespace

TEST(ExecutableFormatTest, ParsesElf64TextSection) {
  std::vector<uint8_t> data(336, 0);
  data[0] = 0x7F;
  data[1] = 'E';
  data[2] = 'L';
  data[3] = 'F';
  data[4] = 2;
  data[5] = 1;
  Put16(data, 16, 2);    // ET_EXEC
  Put16(data, 18, 0x3E); // x86-64
  Put64(data, 40, 64);   // e_shoff
  Put16(data, 58, 64);   // e_shentsize
  Put16(data, 60, 3);    // e_shnum
  Put16(data, 62, 1);    // e_shstrndx

  Put32(data, 128, 7);   // shstrtab name
  Put32(data, 132, 3);   // SHT_STRTAB
  Put64(data, 128 + 24, 256);
  Put64(data, 128 + 32, 17);

  Put32(data, 192, 1);   // .text name
  Put32(data, 196, 1);   // SHT_PROGBITS
  Put64(data, 192 + 8, 6);
  Put64(data, 192 + 16, 0x400000);
  Put64(data, 192 + 24, 320);
  Put64(data, 192 + 32, 16);

  const char names[] = "\0.text\0.shstrtab\0";
  for (size_t i = 0; i < sizeof(names); ++i) data[256 + i] = static_cast<uint8_t>(names[i]);

  BinaryInfo info = ParseBinary(data);
  EXPECT_EQ(info.format, BinaryFormat::ELF64);
  ASSERT_EQ(info.sections.size(), 3u);
  EXPECT_EQ(info.sections[2].name, ".text");
  EXPECT_TRUE(info.sections[2].code);
  EXPECT_EQ(info.sections[2].virtualAddress, 0x400000u);
  EXPECT_EQ(info.sections[2].fileOffset, 320u);
}

TEST(ExecutableFormatTest, ParsesPe64TextSection) {
  std::vector<uint8_t> data(528, 0);
  data[0] = 'M';
  data[1] = 'Z';
  Put32(data, 0x3C, 0x40);
  data[0x40] = 'P';
  data[0x41] = 'E';

  const size_t coff = 0x44;
  Put16(data, coff + 2, 2);      // sections
  Put16(data, coff + 16, 240);   // optional size
  const size_t optional = coff + 20;
  Put16(data, optional, 0x20B);
  Put64(data, optional + 24, 0x140000000ULL);

  const size_t table = optional + 240;
  PutName(data, table, ".text");
  Put32(data, table + 8, 16);
  Put32(data, table + 12, 0x1000);
  Put32(data, table + 16, 16);
  Put32(data, table + 20, 512);
  Put32(data, table + 36, 0x60000020u);

  BinaryInfo info = ParseBinary(data);
  EXPECT_EQ(info.format, BinaryFormat::PE64);
  EXPECT_EQ(info.imageBase, 0x140000000ULL);
  ASSERT_FALSE(info.sections.empty());
  EXPECT_EQ(info.sections[0].name, ".text");
  EXPECT_TRUE(info.sections[0].code);
  EXPECT_EQ(info.sections[0].virtualAddress, 0x140001000ULL);
  EXPECT_EQ(info.sections[0].fileOffset, 512u);
}

TEST(ExecutableFormatTest, UnknownFormatIsSafe) {
  const std::vector<uint8_t> data(64, 0xCC);
  BinaryInfo info = ParseBinary(data);
  EXPECT_EQ(info.format, BinaryFormat::Unknown);
  EXPECT_TRUE(CodeSections(info, data.size()).empty());
}
