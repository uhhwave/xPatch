#pragma once

// Delta generation: index overlapping blocks of the old file with a rolling
// hash, then scan the new file for extendable matches.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xPatch/LiteralCodec.hpp"
#include "xPatch/PatchFormat.hpp"

namespace xpatch {

class RollingHash {
 public:
  static constexpr uint64_t kBase = 257;

  explicit RollingHash(size_t window) : window_(window) {
    power_ = 1;
    for (size_t i = 1; i < window_; ++i) power_ *= kBase;
  }

  static uint64_t HashSpan(Bytes data) {
    uint64_t h = 0;
    for (uint8_t b : data) h = h * kBase + b;
    return h;
  }

  uint64_t Hash(Bytes data) {
    current_ = HashSpan(data);
    return current_;
  }

  uint64_t Roll(uint8_t removed, uint8_t added) {
    current_ -= static_cast<uint64_t>(removed) * power_;
    current_ = current_ * kBase + added;
    return current_;
  }

  uint64_t Current() const { return current_; }

 private:
  size_t window_;
  uint64_t power_ = 1;
  uint64_t current_ = 0;
};

class DiffEngine {
 public:
  struct Options {
    size_t maxIndexEntries = 4'000'000;
    size_t indexStride = 8;
    size_t minCompressSize = 256;
    bool anchored = false;
    size_t anchorSize = kAnchorSize;
  };

  explicit DiffEngine(Bytes oldData, Options options = {}) : old_(oldData), options_(options) {
    BuildIndex();
  }

  void CreatePatch(Bytes newData, std::ostream& out) const {
    PatchHeader header;
    header.oldSize = old_.size();
    header.newSize = newData.size();
    header.oldHash = Hash64(old_);
    header.newHash = Hash64(newData);
    CreatePatch(newData, out, header);
  }

  void CreatePatch(Bytes newData, std::ostream& out, const PatchHeader& header) const {
    WriteHeader(out, header);
    for (const Op& op : MakeOps(newData)) WriteOp(out, op);
    out.put(static_cast<char>(OpCode::End));
  }

 private:
  struct Op {
    OpCode code = OpCode::End;
    uint64_t offset = 0;
    uint64_t length = 0;
    Bytes data;
    Bytes anchor;
    std::vector<uint8_t> compressed;
  };

  struct Match {
    size_t oldOffset = 0;
    size_t newOffset = 0;
    size_t length = 0;
  };

  Bytes old_;
  Options options_;
  std::unordered_map<uint64_t, std::vector<size_t>> index_;

  void BuildIndex() {
    if (old_.size() < kWindow) return;
    size_t stride = std::max<size_t>(1, options_.indexStride);
    if (old_.size() / stride > options_.maxIndexEntries)
      stride = old_.size() / std::max<size_t>(1, options_.maxIndexEntries);
    stride = std::min<size_t>(stride, kWindow / 2);

    index_.reserve(static_cast<size_t>(std::min<uint64_t>(old_.size() / stride, options_.maxIndexEntries)));
    for (size_t i = 0; i + kWindow <= old_.size(); i += stride) {
      index_[RollingHash::HashSpan(old_.subspan(i, kWindow))].push_back(i);
    }
  }

  Match FindBest(Bytes newData, size_t newPos, size_t minNewPos) const {
    Match best;
    if (newPos + kWindow > newData.size()) return best;
    auto it = index_.find(RollingHash::HashSpan(newData.subspan(newPos, kWindow)));
    if (it == index_.end()) return best;

    for (size_t oldOffset : it->second) {
      size_t forward = 0;
      while (oldOffset + forward < old_.size() && newPos + forward < newData.size() &&
             old_[oldOffset + forward] == newData[newPos + forward]) {
        ++forward;
      }
      if (forward < kMinMatch) continue;

      size_t backward = 0;
      const size_t limit = std::min(oldOffset, newPos - minNewPos);
      while (backward < limit && old_[oldOffset - backward - 1] == newData[newPos - backward - 1]) {
        ++backward;
      }

      if (forward + backward > best.length) {
        best = {oldOffset - backward, newPos - backward, forward + backward};
      }
    }
    return best;
  }

  void AddCopy(std::vector<Op>& ops, size_t oldOffset, size_t length) const {
    const bool anchored = options_.anchored && options_.anchorSize > 0 &&
                          oldOffset <= old_.size() && options_.anchorSize <= old_.size() - oldOffset;
    const OpCode code = anchored ? OpCode::CopyAnchored : OpCode::Copy;
    if (!ops.empty() && ops.back().code == code && ops.back().offset + ops.back().length == oldOffset) {
      ops.back().length += length;
    } else {
      Op op;
      op.code = code;
      op.offset = oldOffset;
      op.length = length;
      if (anchored) op.anchor = old_.subspan(oldOffset, options_.anchorSize);
      ops.push_back(op);
    }
  }

  static void AddInsert(std::vector<Op>& ops, Bytes data) {
    if (data.empty()) return;
    Op op;
    op.code = OpCode::InsertRaw;
    op.length = data.size();
    op.data = data;
    ops.push_back(op);
  }

  std::vector<Op> MakeOps(Bytes newData) const {
    std::vector<Op> ops;
    size_t emitted = 0;
    size_t newPos = 0;
    const size_t scanEnd = newData.size() >= kWindow ? newData.size() - kWindow : 0;

    RollingHash rolling(kWindow);
    if (newData.size() >= kWindow) rolling.Hash(newData.subspan(0, kWindow));

    while (newPos <= scanEnd) {
      Match best = FindBest(newData, newPos, emitted);
      if (best.length >= kMinMatch && newPos + 1 <= scanEnd) {
        // Lazy matching: a one-byte delay that finds a much longer match wins.
        Match next = FindBest(newData, newPos + 1, emitted);
        if (next.length > best.length + 1) best = {};
      }

      if (best.length >= kMinMatch) {
        if (best.newOffset > emitted) AddInsert(ops, newData.subspan(emitted, best.newOffset - emitted));
        AddCopy(ops, best.oldOffset, best.length);
        emitted = best.newOffset + best.length;
        newPos = emitted;
        if (newPos <= scanEnd) rolling.Hash(newData.subspan(newPos, kWindow));
        continue;
      }

      if (newPos < scanEnd) rolling.Roll(newData[newPos], newData[newPos + kWindow]);
      ++newPos;
    }

    if (emitted < newData.size()) AddInsert(ops, newData.subspan(emitted));

    for (Op& op : ops) {
      if (op.code == OpCode::InsertRaw && op.length >= options_.minCompressSize) {
        std::vector<uint8_t> compressed = CompressLiterals(op.data);
        if (!compressed.empty() && compressed.size() < op.length) {
          op.code = OpCode::InsertCompressed;
          op.compressed = std::move(compressed);
        }
      }
    }
    return ops;
  }

  static void WriteOp(std::ostream& out, const Op& op) {
    out.put(static_cast<char>(op.code));
    switch (op.code) {
      case OpCode::Copy:
        WriteVarInt(out, op.offset);
        WriteVarInt(out, op.length);
        break;
      case OpCode::CopyAnchored:
        WriteVarInt(out, op.anchor.size());
        if (!op.anchor.empty())
          out.write(reinterpret_cast<const char*>(op.anchor.data()), static_cast<std::streamsize>(op.anchor.size()));
        WriteVarInt(out, op.offset);
        WriteVarInt(out, op.length);
        break;
      case OpCode::InsertRaw:
        WriteVarInt(out, op.length);
        if (op.length != 0)
          out.write(reinterpret_cast<const char*>(op.data.data()), static_cast<std::streamsize>(op.length));
        break;
      case OpCode::InsertCompressed:
        WriteVarInt(out, op.length);
        WriteVarInt(out, op.compressed.size());
        if (!op.compressed.empty())
          out.write(reinterpret_cast<const char*>(op.compressed.data()),
                    static_cast<std::streamsize>(op.compressed.size()));
        break;
      case OpCode::End:
        break;
    }
  }
};

}  // namespace xpatch
