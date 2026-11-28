#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "xPatch/DiffEngine.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"

using namespace xpatch;

namespace {

std::vector<uint8_t> RandomBytes(size_t size, uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::vector<uint8_t> data(size);
  for (uint8_t& b : data) b = static_cast<uint8_t>(rng());
  return data;
}

std::vector<uint8_t> MakePatch(Bytes oldData, Bytes newData) {
  std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
  DiffEngine(oldData).CreatePatch(newData, stream);
  const std::string bytes = stream.str();
  return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

std::vector<uint8_t> MakeAnchoredPatch(Bytes oldData, Bytes newData) {
  std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
  DiffEngine::Options options;
  options.anchored = true;
  DiffEngine(oldData, options).CreatePatch(newData, stream);
  const std::string bytes = stream.str();
  return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

std::vector<uint8_t> ApplyPatch(Bytes oldData, Bytes patch) {
  std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::Apply(oldData, patch, stream);
  const std::string bytes = stream.str();
  return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

void AppendVarInt(std::vector<uint8_t>& out, uint64_t value) {
  std::ostringstream stream(std::ios::binary);
  WriteVarInt(stream, value);
  const std::string bytes = stream.str();
  out.insert(out.end(), bytes.begin(), bytes.end());
}

std::vector<uint8_t> ManualPatch(const PatchHeader& header, const std::vector<uint8_t>& ops) {
  std::ostringstream stream(std::ios::binary);
  WriteHeader(stream, header);
  stream.write(reinterpret_cast<const char*>(ops.data()), static_cast<std::streamsize>(ops.size()));
  stream.put(static_cast<char>(OpCode::End));
  const std::string bytes = stream.str();
  return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

}  // namespace

TEST(PatchTest, EmptyAndTinyFiles) {
  const std::vector<uint8_t> empty;
  EXPECT_EQ(ApplyPatch(empty, MakePatch(empty, empty)), empty);

  const std::vector<uint8_t> oldData{'a', 'b', 'c'};
  const std::vector<uint8_t> newData{'x', 'y', 'z', 'w'};
  EXPECT_EQ(ApplyPatch(oldData, MakePatch(oldData, newData)), newData);
}

TEST(PatchTest, IdenticalFilesProduceTinyPatch) {
  const std::vector<uint8_t> data = RandomBytes(4096, 1);
  const std::vector<uint8_t> patch = MakePatch(data, data);
  EXPECT_LT(patch.size(), 64u);
  EXPECT_EQ(ApplyPatch(data, patch), data);
}

TEST(PatchTest, InsertDeleteAndModify) {
  const std::vector<uint8_t> oldData = RandomBytes(2048, 2);
  std::vector<uint8_t> newData = oldData;
  newData.insert(newData.begin() + 500, 64, 0xEE);
  newData.erase(newData.begin() + 1000, newData.begin() + 1050);
  newData[1500] ^= 0xFF;

  const std::vector<uint8_t> patch = MakePatch(oldData, newData);
  EXPECT_EQ(ApplyPatch(oldData, patch), newData);
}

TEST(PatchTest, ShiftedContentStillPatches) {
  const std::vector<uint8_t> oldData = RandomBytes(8192, 3);
  std::vector<uint8_t> newData(32, 0x11);
  newData.insert(newData.end(), oldData.begin(), oldData.end());
  newData.insert(newData.end(), 32, 0x22);

  const std::vector<uint8_t> patch = MakePatch(oldData, newData);
  EXPECT_LT(patch.size(), newData.size() / 2);
  EXPECT_EQ(ApplyPatch(oldData, patch), newData);
}

TEST(PatchTest, RandomEditsPropertyLoop) {
  for (uint64_t seed = 0; seed < 25; ++seed) {
    std::mt19937_64 rng(seed);
    std::vector<uint8_t> oldData = RandomBytes(4096 + seed * 37, 100 + seed);
    std::vector<uint8_t> newData = oldData;

    for (int i = 0; i < 5; ++i) {
      const size_t pos = static_cast<size_t>(rng() % newData.size());
      switch (rng() % 3) {
        case 0:
          newData.insert(newData.begin() + static_cast<std::ptrdiff_t>(pos), 1 + rng() % 100,
                         static_cast<uint8_t>(rng()));
          break;
        case 1:
          if (pos + 50 < newData.size())
            newData.erase(newData.begin() + static_cast<std::ptrdiff_t>(pos),
                          newData.begin() + static_cast<std::ptrdiff_t>(pos + 50));
          break;
        default:
          newData[pos] = static_cast<uint8_t>(rng());
          break;
      }
    }

    const std::vector<uint8_t> patch = MakePatch(oldData, newData);
    EXPECT_EQ(ApplyPatch(oldData, patch), newData) << "seed " << seed;
  }
}

TEST(PatchTest, LargeFileWithLocalizedChange) {
  const std::vector<uint8_t> oldData = RandomBytes(1024 * 1024, 9);
  std::vector<uint8_t> newData = oldData;
  for (size_t i = 400000; i < 401000; ++i) newData[i] = static_cast<uint8_t>(i);

  const std::vector<uint8_t> patch = MakePatch(oldData, newData);
  EXPECT_LT(patch.size(), newData.size() / 10);
  EXPECT_EQ(ApplyPatch(oldData, patch), newData);
}

TEST(PatchTest, LiteralCompressionIsUsed) {
  const std::vector<uint8_t> oldData;
  std::string text;
  for (int i = 0; i < 200; ++i) text += "the quick brown fox jumps over the lazy dog\n";
  const std::vector<uint8_t> newData(text.begin(), text.end());

  const std::vector<uint8_t> patch = MakePatch(oldData, newData);
  EXPECT_LT(patch.size(), newData.size() * 3 / 4);
  EXPECT_EQ(ApplyPatch(oldData, patch), newData);
}

TEST(PatchTest, AnchoredAndFuzzyApply) {
  const std::vector<uint8_t> oldData = RandomBytes(4096, 101);
  std::vector<uint8_t> newData = oldData;
  newData[2000] = 0x55;
  newData.insert(newData.begin() + 2500, 32, 0x66);

  const std::vector<uint8_t> patch = MakeAnchoredPatch(oldData, newData);
  EXPECT_EQ(ApplyPatch(oldData, patch), newData);

  std::vector<uint8_t> shifted = oldData;
  shifted.insert(shifted.begin(), 8, 0xEE);
  EXPECT_THROW(ApplyPatch(shifted, patch), PatchError);

  std::stringstream output(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::ApplyOptions options;
  options.fuzzy = true;
  PatchApplier::Apply(shifted, patch, output, options);
  EXPECT_EQ(output.str(), std::string(newData.begin(), newData.end()));
}

TEST(PatchTest, FuzzyPicksNearestRepeatedAnchor) {
  std::vector<uint8_t> oldData = RandomBytes(4096, 202);
  std::vector<uint8_t> anchor(oldData.begin() + 1000, oldData.begin() + 1032);
  std::copy(anchor.begin(), anchor.end(), oldData.begin() + 3000);

  std::vector<uint8_t> newData = oldData;
  newData[1032] = 0x33;

  const std::vector<uint8_t> patch = MakeAnchoredPatch(oldData, newData);
  oldData.insert(oldData.begin(), 8, 0x44);

  std::stringstream output(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::ApplyOptions options;
  options.fuzzy = true;
  PatchApplier::Apply(oldData, patch, output, options);
  EXPECT_EQ(output.str(), std::string(newData.begin(), newData.end()));
}

TEST(PatchTest, UndoRestoresOriginal) {
  const std::vector<uint8_t> oldData = RandomBytes(2048, 77);
  std::vector<uint8_t> newData = oldData;
  newData.insert(newData.begin() + 300, 64, 0x5A);
  newData.erase(newData.begin() + 900, newData.begin() + 960);

  const std::vector<uint8_t> patch = MakePatch(oldData, newData);
  std::stringstream undo(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::ApplyOptions options;
  options.undoOut = &undo;

  std::stringstream output(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::Apply(oldData, patch, output, options);
  const std::string applied = output.str();

  const std::string undoBytes = undo.str();
  std::stringstream restored(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::Apply(Bytes(reinterpret_cast<const uint8_t*>(applied.data()), applied.size()),
                      Bytes(reinterpret_cast<const uint8_t*>(undoBytes.data()), undoBytes.size()), restored);
  EXPECT_EQ(restored.str(), std::string(oldData.begin(), oldData.end()));
}

TEST(PatchTest, WrongOldFileRejected) {
  const std::vector<uint8_t> oldData = RandomBytes(2048, 10);
  const std::vector<uint8_t> wrong = RandomBytes(2048, 11);
  const std::vector<uint8_t> patch = MakePatch(oldData, oldData);
  EXPECT_THROW(ApplyPatch(wrong, patch), PatchError);
}

TEST(PatchTest, CorruptPatchesRejected) {
  const std::vector<uint8_t> oldData = RandomBytes(1024, 12);
  std::vector<uint8_t> patch = MakePatch(oldData, oldData);

  std::vector<uint8_t> badMagic = patch;
  badMagic[0] = 'X';
  EXPECT_THROW(ApplyPatch(oldData, badMagic), PatchError);

  std::vector<uint8_t> truncated(patch.begin(), patch.begin() + 10);
  EXPECT_THROW(ApplyPatch(oldData, truncated), PatchError);

  std::vector<uint8_t> trailing = patch;
  trailing.push_back(0x7F);
  EXPECT_THROW(ApplyPatch(oldData, trailing), PatchError);

  std::vector<uint8_t> badHash = patch;
  badHash[34] ^= 0x01;
  EXPECT_THROW(ApplyPatch(oldData, badHash), PatchError);

  PatchHeader header;
  header.oldSize = oldData.size();
  header.newSize = 1;
  header.oldHash = Hash64(oldData);
  header.newHash = 0;
  std::vector<uint8_t> ops{static_cast<uint8_t>(OpCode::Copy)};
  AppendVarInt(ops, oldData.size() + 100);
  AppendVarInt(ops, 1);
  EXPECT_THROW(ApplyPatch(oldData, ManualPatch(header, ops)), PatchError);

  std::vector<uint8_t> badVarint{static_cast<uint8_t>(OpCode::Copy), 0x80, 0x80, 0x80, 0x80,
                                 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
  EXPECT_THROW(ApplyPatch(oldData, ManualPatch(header, badVarint)), PatchError);
}
