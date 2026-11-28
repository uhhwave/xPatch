#pragma once

// Small canonical-Huffman codec, in-tree and purpose-built for INSERT runs.
// One pass builds a 256-byte code-length table, then symbols are bit-packed.
// Patch writers fall back to raw bytes whenever this cannot save space.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <queue>
#include <utility>
#include <vector>

#include "xPatch/PatchFormat.hpp"

namespace xpatch {
namespace detail {

inline constexpr uint8_t kMaxBits = 24;
inline constexpr size_t kTableSize = 256;

struct HuffNode {
  uint64_t frequency;
  int left = -1;
  int right = -1;
  int symbol = -1;
};

struct NodeGreater {
  bool operator()(const std::pair<uint64_t, size_t>& a, const std::pair<uint64_t, size_t>& b) const {
    return a.first > b.first;
  }
};

using Lengths = std::array<uint8_t, kTableSize>;
using Codes = std::array<uint32_t, kTableSize>;

struct DecodeTable {
  std::array<uint32_t, kMaxBits + 1> firstCode{};
  std::array<uint32_t, kMaxBits + 1> count{};
  std::array<uint32_t, kMaxBits + 1> firstSymbol{};
  std::vector<uint16_t> ordered;
};

inline Lengths BuildLengths(Bytes data) {
  std::array<uint64_t, kTableSize> frequency{};
  for (uint8_t b : data) ++frequency[b];

  Lengths lengths{};
  std::vector<HuffNode> nodes;
  std::priority_queue<std::pair<uint64_t, size_t>, std::vector<std::pair<uint64_t, size_t>>, NodeGreater> queue;
  for (size_t symbol = 0; symbol < kTableSize; ++symbol) {
    if (frequency[symbol] == 0) continue;
    nodes.push_back({frequency[symbol], -1, -1, static_cast<int>(symbol)});
    queue.push({frequency[symbol], nodes.size() - 1});
  }
  if (nodes.empty()) return lengths;
  if (nodes.size() == 1) {
    lengths[nodes[0].symbol] = 1;
    return lengths;
  }

  while (queue.size() > 1) {
    const auto [leftFreq, left] = queue.top();
    queue.pop();
    const auto [rightFreq, right] = queue.top();
    queue.pop();
    nodes.push_back({leftFreq + rightFreq, static_cast<int>(left), static_cast<int>(right), -1});
    queue.push({nodes.back().frequency, nodes.size() - 1});
  }

  const size_t root = queue.top().second;
  auto assign = [&](auto&& self, size_t index, uint8_t depth) -> bool {
    if (nodes[index].symbol >= 0) {
      lengths[nodes[index].symbol] = std::max<uint8_t>(depth, 1);
      return true;
    }
    if (depth >= kMaxBits) return false;
    return self(self, static_cast<size_t>(nodes[index].left), depth + 1) &&
           self(self, static_cast<size_t>(nodes[index].right), depth + 1);
  };
  if (!assign(assign, root, 0)) return Lengths{};
  return lengths;
}

inline std::pair<Codes, DecodeTable> BuildCodes(const Lengths& lengths) {
  Codes codes{};
  DecodeTable table;
  std::vector<std::pair<uint8_t, uint16_t>> sorted;
  for (size_t symbol = 0; symbol < kTableSize; ++symbol) {
    if (lengths[symbol] != 0) sorted.emplace_back(lengths[symbol], static_cast<uint16_t>(symbol));
  }
  std::sort(sorted.begin(), sorted.end());

  uint32_t code = 0;
  for (uint8_t length = 1; length <= kMaxBits; ++length) {
    table.firstCode[length] = code;
    for (const auto& [len, symbol] : sorted) {
      if (len == length) ++table.count[length];
    }
    code = (code + table.count[length]) << 1;
  }

  uint32_t index = 0;
  std::array<uint32_t, kMaxBits + 1> next{};
  for (uint8_t length = 1; length <= kMaxBits; ++length) {
    table.firstSymbol[length] = index;
    index += table.count[length];
  }
  table.ordered.reserve(sorted.size());
  for (const auto& [len, symbol] : sorted) {
    codes[symbol] = table.firstCode[len] + next[len]++;
    table.ordered.push_back(symbol);
  }
  return {codes, table};
}

class BitWriter {
 public:
  explicit BitWriter(std::vector<uint8_t>& out) : out_(out) {}

  void Write(uint32_t code, uint8_t length) {
    for (int i = static_cast<int>(length) - 1; i >= 0; --i) {
      buffer_ = (buffer_ << 1) | ((code >> i) & 1U);
      if (++bits_ == 8) {
        out_.push_back(static_cast<uint8_t>(buffer_));
        buffer_ = 0;
        bits_ = 0;
      }
    }
  }

  void Flush() {
    if (bits_ != 0) {
      buffer_ <<= (8 - bits_);
      out_.push_back(static_cast<uint8_t>(buffer_));
      buffer_ = 0;
      bits_ = 0;
    }
  }

 private:
  std::vector<uint8_t>& out_;
  uint32_t buffer_ = 0;
  int bits_ = 0;
};

class BitReader {
 public:
  explicit BitReader(Bytes data) : data_(data) {}

  uint8_t Symbol(const DecodeTable& table) {
    uint32_t code = 0;
    for (uint8_t length = 1; length <= kMaxBits; ++length) {
      code = (code << 1) | NextBit();
      const uint32_t offset = code - table.firstCode[length];
      if (offset < table.count[length])
        return static_cast<uint8_t>(table.ordered[table.firstSymbol[length] + offset]);
    }
    throw PatchError("invalid Huffman code in compressed literals");
  }

 private:
  uint32_t NextBit() {
    if (bits_ == 0) {
      if (position_ >= data_.size()) throw PatchError("unexpected end of compressed literals");
      buffer_ = data_[position_++];
      bits_ = 8;
    }
    --bits_;
    return (buffer_ >> bits_) & 1U;
  }

  Bytes data_;
  size_t position_ = 0;
  uint8_t buffer_ = 0;
  int bits_ = 0;
};

}  // namespace detail

namespace detail {

// The code-length table is the dominant cost for small INSERT runs. Encode it
// as run-length pairs when that is smaller than the flat 256-byte form.
inline std::vector<uint8_t> EncodeLengths(const Lengths& lengths) {
  std::vector<uint8_t> runLength;
  runLength.push_back(1);
  size_t index = 0;
  while (index < kTableSize) {
    const uint8_t value = lengths[index];
    size_t run = 1;
    while (index + run < kTableSize && lengths[index + run] == value) ++run;
    runLength.push_back(value);
    size_t remaining = run;
    do {
      uint8_t byte = static_cast<uint8_t>(remaining & 0x7F);
      remaining >>= 7;
      if (remaining != 0) byte |= 0x80;
      runLength.push_back(byte);
    } while (remaining != 0);
    index += run;
  }
  if (runLength.size() <= kTableSize + 1) return runLength;

  std::vector<uint8_t> flat;
  flat.push_back(0);
  flat.insert(flat.end(), lengths.begin(), lengths.end());
  return flat;
}

inline Lengths DecodeLengths(Bytes data, size_t& consumed) {
  Lengths lengths{};
  if (data.empty() || data[0] > 1) throw PatchError("bad Huffman table encoding");
  if (data[0] == 0) {
    if (data.size() < kTableSize + 1) throw PatchError("compressed literal stream too short");
    std::copy_n(data.begin() + 1, kTableSize, lengths.begin());
    consumed = kTableSize + 1;
    return lengths;
  }

  size_t position = 1;
  size_t filled = 0;
  while (filled < kTableSize) {
    if (position >= data.size()) throw PatchError("compressed literal stream too short");
    const uint8_t value = data[position++];
    uint64_t run = 0;
    int shift = 0;
    uint8_t byte;
    do {
      if (position >= data.size() || shift > 28) throw PatchError("bad Huffman table run");
      byte = data[position++];
      run |= static_cast<uint64_t>(byte & 0x7F) << shift;
      shift += 7;
    } while ((byte & 0x80) != 0);
    for (uint64_t i = 0; i < run && filled < kTableSize; ++i) lengths[filled++] = value;
  }
  consumed = position;
  return lengths;
}

}  // namespace detail

inline std::vector<uint8_t> CompressLiterals(Bytes data) {
  if (data.empty()) return {};
  detail::Lengths lengths = detail::BuildLengths(data);
  if (lengths == detail::Lengths{}) return {};

  std::vector<uint8_t> out = detail::EncodeLengths(lengths);
  auto [codes, table] = detail::BuildCodes(lengths);
  detail::BitWriter writer(out);
  for (uint8_t b : data) writer.Write(codes[b], lengths[b]);
  writer.Flush();
  return out;
}

inline std::vector<uint8_t> DecompressLiterals(Bytes data, size_t expectedSize) {
  size_t headerSize = 0;
  detail::Lengths lengths = detail::DecodeLengths(data, headerSize);
  auto built = detail::BuildCodes(lengths);
  const detail::DecodeTable& table = built.second;

  detail::BitReader reader(data.subspan(headerSize));
  std::vector<uint8_t> out;
  out.reserve(expectedSize);
  for (size_t i = 0; i < expectedSize; ++i) out.push_back(reader.Symbol(table));
  return out;
}

}  // namespace xpatch
