#pragma once

// Bounded, verified patch application. Every field of a patch is untrusted.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <vector>

#include "xPatch/LiteralCodec.hpp"
#include "xPatch/PatchFormat.hpp"

namespace xpatch {

class PatchApplier {
 public:
  static void Apply(Bytes oldData, Bytes patch, std::ostream& out) {
    Reader reader(patch);
    const PatchHeader header = ReadHeader(reader);

    Hasher64 oldHash;
    oldHash.Update(oldData);
    if (oldHash.Final() != header.oldHash)
      throw PatchError("old file checksum mismatch: this patch is for a different version");

    Hasher64 newHash;
    uint64_t produced = 0;

    for (;;) {
      const uint8_t code = reader.Byte();
      if (code == static_cast<uint8_t>(OpCode::End)) break;

      if (code == static_cast<uint8_t>(OpCode::Copy)) {
        const uint64_t offset = reader.VarInt();
        const uint64_t length = reader.VarInt();
        if (offset > oldData.size() || length > oldData.size() - offset)
          throw PatchError("copy instruction out of bounds");
        RequireRoom(length, header.newSize, produced);
        Write(out, oldData.subspan(static_cast<size_t>(offset), static_cast<size_t>(length)), newHash);
        produced += length;

      } else if (code == static_cast<uint8_t>(OpCode::InsertRaw) ||
                 code == static_cast<uint8_t>(OpCode::InsertCompressed)) {
        const uint64_t length = reader.VarInt();
        RequireRoom(length, header.newSize, produced);
        RequireSize(length);

        if (code == static_cast<uint8_t>(OpCode::InsertRaw)) {
          Write(out, reader.Take(static_cast<size_t>(length)), newHash);
        } else {
          const uint64_t compressedSize = reader.VarInt();
          RequireSize(compressedSize);
          const std::vector<uint8_t> plain =
              DecompressLiterals(reader.Take(static_cast<size_t>(compressedSize)), static_cast<size_t>(length));
          Write(out, Bytes(plain.data(), plain.size()), newHash);
        }
        produced += length;

      } else {
        throw PatchError("unknown opcode in patch");
      }
    }

    if (produced != header.newSize) throw PatchError("patch output size mismatch");
    if (newHash.Final() != header.newHash) throw PatchError("patched output checksum mismatch");
    if (reader.Remaining() != 0) throw PatchError("trailing data after patch");
  }

 private:
  static void RequireSize(uint64_t value) {
    if (value > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
      throw PatchError("patch field too large for this platform");
  }

  static void RequireRoom(uint64_t length, uint64_t targetSize, uint64_t produced) {
    if (length > targetSize - produced) throw PatchError("patch produces more data than declared");
  }

  static void Write(std::ostream& out, Bytes data, Hasher64& hash) {
    if (data.empty()) return;
    hash.Update(data);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out) throw PatchError("failed to write patched data");
  }
};

}  // namespace xpatch
