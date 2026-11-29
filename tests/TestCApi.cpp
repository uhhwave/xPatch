#include <gtest/gtest.h>

#include <vector>

#include "xPatch/libxpatch.h"

TEST(CApiTest, RoundTrip) {
  std::vector<uint8_t> oldData(2048);
  for (size_t i = 0; i < oldData.size(); ++i) oldData[i] = static_cast<uint8_t>(i * 17);
  std::vector<uint8_t> newData = oldData;
  newData[900] = 0x5A;

  uint8_t* patch = nullptr;
  size_t patchSize = 0;
  ASSERT_EQ(xpatch_diff(oldData.data(), oldData.size(), newData.data(), newData.size(), &patch, &patchSize), 0)
      << xpatch_last_error();
  ASSERT_NE(patch, nullptr);

  uint8_t* output = nullptr;
  size_t outputSize = 0;
  ASSERT_EQ(xpatch_apply(oldData.data(), oldData.size(), patch, patchSize, &output, &outputSize), 0)
      << xpatch_last_error();
  EXPECT_EQ(std::vector<uint8_t>(output, output + outputSize), newData);

  xpatch_free(patch);
  xpatch_free(output);
}

TEST(CApiTest, WrongOldFileIsRejected) {
  std::vector<uint8_t> oldData(512, 0x11);
  std::vector<uint8_t> wrongData(512, 0x22);
  uint8_t* patch = nullptr;
  size_t patchSize = 0;
  ASSERT_EQ(xpatch_diff(oldData.data(), oldData.size(), oldData.data(), oldData.size(), &patch, &patchSize), 0);

  uint8_t* output = nullptr;
  size_t outputSize = 0;
  EXPECT_EQ(xpatch_apply(wrongData.data(), wrongData.size(), patch, patchSize, &output, &outputSize), -1);
  EXPECT_STREQ(xpatch_last_error(), "old file checksum mismatch: this patch is for a different version");

  xpatch_free(patch);
}

TEST(CApiTest, VersionIsEncoded) { EXPECT_EQ(xpatch_version(), 0x00030000u); }
