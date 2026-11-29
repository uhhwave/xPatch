#pragma once

// Wire format and primitives for xPatch v2.
// All multi-byte integers are little-endian. Nothing is written by casting a
// struct to char*: the format is identical on every platform.

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace xpatch {

using Bytes = std::span<const uint8_t>;

inline constexpr std::array<uint8_t, 4> kMagic{'x', 'P', 'C', 'H'};
inline constexpr uint16_t kVersion = 3;
inline constexpr size_t kHeaderSize = 40;
inline constexpr uint32_t kWindow = 12;
inline constexpr uint32_t kMinMatch = 8;
inline constexpr uint8_t kFlagReloc = 0x01;  // code displacements folded into absolute targets
inline constexpr size_t kAnchorSize = 32;

enum class OpCode : uint8_t {
  End = 0x00,
  Copy = 0x01,
  InsertRaw = 0x02,
  InsertCompressed = 0x03,
  CopyAnchored = 0x04,
};

struct PatchError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// ---------- fixed-width little-endian helpers ----------

inline constexpr bool kLittleEndian = std::endian::native == std::endian::little;

inline uint16_t LoadU16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, sizeof(v));
  return kLittleEndian ? v : std::byteswap(v);
}

inline uint64_t LoadU64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, sizeof(v));
  return kLittleEndian ? v : std::byteswap(v);
}

inline void StoreU16(uint8_t* p, uint16_t v) {
  if (!kLittleEndian) v = std::byteswap(v);
  std::memcpy(p, &v, sizeof(v));
}

inline void StoreU64(uint8_t* p, uint64_t v) {
  if (!kLittleEndian) v = std::byteswap(v);
  std::memcpy(p, &v, sizeof(v));
}

inline uint64_t EncodeZigZag(int64_t value) {
  return (static_cast<uint64_t>(value) << 1) ^ static_cast<uint64_t>(value >> 63);
}

inline int64_t DecodeZigZag(uint64_t value) {
  return static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1);
}

inline uint64_t CheckedAdd(uint64_t a, uint64_t b) {
  if (b > std::numeric_limits<uint64_t>::max() - a) throw PatchError("integer overflow in patch");
  return a + b;
}

// ---------- hash (integrity, not cryptographic) ----------

class Hasher64 {
 public:
  void Update(Bytes bytes) {
    for (uint8_t b : bytes) {
      hash_ ^= b;
      hash_ *= 1099511628211ULL;
    }
  }
  uint64_t Final() const { return hash_; }

 private:
  uint64_t hash_ = 14695981039346656037ULL;
};

inline uint64_t Hash64(Bytes bytes) {
  Hasher64 h;
  h.Update(bytes);
  return h.Final();
}

// ---------- bounded reader ----------

class Reader {
 public:
  explicit Reader(Bytes data) : data_(data) {}

  size_t Remaining() const { return data_.size() - pos_; }

  uint8_t Byte() {
    if (pos_ >= data_.size()) throw PatchError("unexpected end of patch");
    return data_[pos_++];
  }

  Bytes Take(size_t n) {
    if (n > Remaining()) throw PatchError("unexpected end of patch");
    Bytes out = data_.subspan(pos_, n);
    pos_ += n;
    return out;
  }

  uint64_t VarInt() {
    uint64_t value = 0;
    int shift = 0;
    for (int i = 0; i < 10; ++i) {
      uint8_t byte = Byte();
      uint64_t payload = byte & 0x7F;
      if (shift == 63 && payload > 1) throw PatchError("varint overflow");
      value |= payload << shift;
      if ((byte & 0x80) == 0) return value;
      shift += 7;
    }
    throw PatchError("varint too long");
  }

 private:
  Bytes data_;
  size_t pos_ = 0;
};

inline void WriteVarInt(std::ostream& out, uint64_t value) {
  uint8_t buf[10];
  size_t n = 0;
  do {
    uint8_t byte = static_cast<uint8_t>(value & 0x7F);
    value >>= 7;
    if (value != 0) byte |= 0x80;
    buf[n++] = byte;
  } while (value != 0);
  out.write(reinterpret_cast<const char*>(buf), static_cast<std::streamsize>(n));
}

// ---------- header ----------

struct PatchHeader {
  uint64_t oldSize = 0;
  uint64_t newSize = 0;
  uint64_t oldHash = 0;
  uint64_t newHash = 0;
  uint8_t flags = 0;  // reserved, must be zero in v2
};

inline void WriteHeader(std::ostream& out, const PatchHeader& h) {
  std::array<uint8_t, kHeaderSize> buf{};
  std::copy(kMagic.begin(), kMagic.end(), buf.begin());
  StoreU16(buf.data() + 4, kVersion);
  buf[6] = h.flags;
  buf[7] = 0;
  StoreU64(buf.data() + 8, h.oldSize);
  StoreU64(buf.data() + 16, h.newSize);
  StoreU64(buf.data() + 24, h.oldHash);
  StoreU64(buf.data() + 32, h.newHash);
  out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
}

inline PatchHeader ReadHeader(Reader& reader) {
  Bytes b = reader.Take(kHeaderSize);
  if (!std::equal(kMagic.begin(), kMagic.end(), b.begin())) throw PatchError("bad patch magic (not an xPatch v2 file)");
  uint16_t version = LoadU16(b.data() + 4);
  if (version != kVersion) throw PatchError("unsupported patch version");
  if ((b[6] & ~kFlagReloc) != 0 || b[7] != 0) throw PatchError("unsupported patch flags");
  PatchHeader h;
  h.flags = b[6];
  h.oldSize = LoadU64(b.data() + 8);
  h.newSize = LoadU64(b.data() + 16);
  h.oldHash = LoadU64(b.data() + 24);
  h.newHash = LoadU64(b.data() + 32);
  return h;
}

}  // namespace xpatch
