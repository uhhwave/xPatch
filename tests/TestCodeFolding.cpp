#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <vector>

#include "xPatch/CodeFolding.hpp"
#include "xPatch/RelocPatch.hpp"

using namespace xpatch;

namespace {

std::vector<uint8_t> ElfWithText(const std::vector<uint8_t>& code) {
  std::vector<uint8_t> data(320 + code.size(), 0);
  data[0] = 0x7F;
  data[1] = 'E';
  data[2] = 'L';
  data[3] = 'F';
  data[4] = 2;
  data[5] = 1;
  data[58] = 64;  // e_shentsize
  data[60] = 3;   // e_shnum
  data[62] = 1;   // e_shstrndx
  for (int i = 0; i < 8; ++i) data[40 + i] = static_cast<uint8_t>(64ULL >> (8 * i));

  data[128] = 7;
  data[132] = 3;
  data[152] = 0;
  data[153] = 1;  // shstrtab at 256
  data[160] = 17;

  data[192] = 1;
  data[196] = 1;
  data[200] = 6;
  data[208] = 0x00;
  data[209] = 0x00;
  data[210] = 0x40;
  data[216] = 64;
  data[217] = 1;
  data[224] = static_cast<uint8_t>(code.size());

  const char names[] = "\0.text\0.shstrtab\0";
  for (size_t i = 0; i < sizeof(names); ++i) data[256 + i] = static_cast<uint8_t>(names[i]);
  for (size_t i = 0; i < code.size(); ++i) data[320 + i] = code[i];
  return data;
}

}  // namespace

TEST(CodeFoldingTest, FoldsDirectAndRipRelativeDisplacements) {
  const std::vector<uint8_t> code{0xE8, 0, 0, 0, 0, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0xC3};
  const std::vector<uint8_t> original = ElfWithText(code);
  std::vector<uint8_t> folded = CanonicalizeCode(original);

  EXPECT_EQ(folded.size(), original.size());
  EXPECT_EQ(folded[321], 0x05);
  EXPECT_EQ(folded[328], 0x0C);
  EXPECT_EQ(DecanonicalizeCode(folded), true);
  EXPECT_EQ(folded, original);
}

TEST(CodeFoldingTest, Vex2ZeroUpperKeepsAlignment) {
  const uint8_t code[] = {0xC5, 0xF8, 0x77, 0x90, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0xC3};
  const detail::Decoded decoded = detail::Decode(code, sizeof(code));
  EXPECT_EQ(decoded.length, 3u);
  EXPECT_EQ(decoded.rel32Offset, -1);
}

TEST(CodeFoldingTest, NonExecutableBytesAreUntouched) {
  const std::vector<uint8_t> plain(64, 0xAB);
  EXPECT_EQ(CanonicalizeCode(plain), plain);
}

TEST(RelocPatchTest, RoundTrip) {
  const std::vector<uint8_t> code{0xE8, 0, 0, 0, 0, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0xC3};
  const std::vector<uint8_t> oldFile = ElfWithText(code);
  std::vector<uint8_t> newFile = oldFile;
  newFile[332] = 0xCC;

  std::stringstream patch(std::ios::in | std::ios::out | std::ios::binary);
  CreateRelocPatch(oldFile, newFile, patch);
  const std::string bytes = patch.str();

  std::stringstream output(std::ios::in | std::ios::out | std::ios::binary);
  ApplyRelocPatch(oldFile, Bytes(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()), output);
  EXPECT_EQ(output.str(), std::string(newFile.begin(), newFile.end()));
}
