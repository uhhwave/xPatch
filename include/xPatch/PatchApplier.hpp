#pragma once

// Bounded, verified patch application. Every field of a patch is untrusted.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <sstream>
#include <vector>

#include "xPatch/LiteralCodec.hpp"
#include "xPatch/PatchFormat.hpp"

namespace xpatch {

class PatchApplier {
 public:
  struct ApplyOptions {
    bool verifyOldHash = true;
    bool verifyNewHash = true;
    bool fuzzy = false;
    std::ostream* undoOut = nullptr;
  };

  static void Apply(Bytes oldData, Bytes patch, std::ostream& out, const ApplyOptions& options = {}) {
    Reader reader(patch);
    const PatchHeader header = ReadHeader(reader);

    Hasher64 oldHash;
    oldHash.Update(oldData);
    const uint64_t oldHashValue = oldHash.Final();
    if (options.verifyOldHash && !options.fuzzy && oldHashValue != header.oldHash)
      throw PatchError("old file checksum mismatch: this patch is for a different version");

    std::ostringstream undoOps(std::ios::binary);
    std::vector<uint64_t> undoSource;
    if (options.undoOut != nullptr) undoSource.assign(oldData.size(), std::numeric_limits<uint64_t>::max());
    Hasher64 newHash;
    uint64_t produced = 0;
    uint64_t previousOffset = 0;

    for (;;) {
      const uint8_t code = reader.Byte();
      if (code == static_cast<uint8_t>(OpCode::End)) break;

      if (code == static_cast<uint8_t>(OpCode::Copy)) {
        const uint64_t offset = ReadOffset(reader, previousOffset);
        const uint64_t length = reader.VarInt();
        if (offset > oldData.size() || length > oldData.size() - offset)
          throw PatchError("copy instruction out of bounds");
        RequireRoom(length, header.newSize, produced);
        if (options.undoOut != nullptr) RecordUndo(undoSource, offset, produced, length);
        Write(out, oldData.subspan(static_cast<size_t>(offset), static_cast<size_t>(length)), newHash);
        produced += length;

      } else if (code == static_cast<uint8_t>(OpCode::CopyAnchored)) {
        const uint64_t anchorLength = reader.VarInt();
        RequireSize(anchorLength);
        const Bytes anchor = reader.Take(static_cast<size_t>(anchorLength));
        const uint64_t declaredOffset = ReadOffset(reader, previousOffset);
        const uint64_t length = reader.VarInt();
        uint64_t offset = declaredOffset;
        if (options.fuzzy) {
          offset = FindAnchor(oldData, anchor, declaredOffset);
        } else if (declaredOffset > oldData.size() || anchor.size() > oldData.size() - declaredOffset ||
                   !std::equal(anchor.begin(), anchor.end(),
                               oldData.begin() + static_cast<std::ptrdiff_t>(declaredOffset))) {
          throw PatchError("copy anchor mismatch: old file is not the expected build");
        }
        if (offset > oldData.size() || length > oldData.size() - offset)
          throw PatchError("anchored copy instruction out of bounds");
        RequireRoom(length, header.newSize, produced);
        if (options.undoOut != nullptr) RecordUndo(undoSource, offset, produced, length);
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
    if (options.verifyNewHash && newHash.Final() != header.newHash)
      throw PatchError("patched output checksum mismatch");
    if (reader.Remaining() != 0) throw PatchError("trailing data after patch");

    if (options.undoOut != nullptr) {
      uint64_t previousUndoOffset = 0;
      size_t position = 0;
      while (position < oldData.size()) {
        size_t end = position + 1;
        if (undoSource[position] == std::numeric_limits<uint64_t>::max()) {
          while (end < oldData.size() && undoSource[end] == std::numeric_limits<uint64_t>::max()) ++end;
          WriteUndoInsert(undoOps, oldData.subspan(position, end - position));
        } else {
          const uint64_t source = undoSource[position];
          while (end < oldData.size() && undoSource[end] == source + (end - position)) ++end;
          WriteUndoCopy(undoOps, source, end - position, previousUndoOffset);
        }
        position = end;
      }
      PatchHeader undo;
      undo.oldSize = header.newSize;
      undo.newSize = oldData.size();
      undo.oldHash = newHash.Final();
      undo.newHash = oldHashValue;
      WriteHeader(*options.undoOut, undo);
      const std::string ops = undoOps.str();
      options.undoOut->write(ops.data(), static_cast<std::streamsize>(ops.size()));
      options.undoOut->put(static_cast<char>(OpCode::End));
      if (!*options.undoOut) throw PatchError("failed to write undo patch");
    }
  }

 private:
  static uint64_t ReadOffset(Reader& reader, uint64_t& previous) {
    const int64_t delta = DecodeZigZag(reader.VarInt());
    if (delta < 0) {
      const uint64_t magnitude = static_cast<uint64_t>(-(delta + 1)) + 1;
      if (magnitude > previous) throw PatchError("copy offset underflow");
    }
    const uint64_t offset = previous + static_cast<uint64_t>(delta);
    previous = offset;
    return offset;
  }

  static void RecordUndo(std::vector<uint64_t>& source, uint64_t oldOffset, uint64_t newOffset, uint64_t length) {
    for (uint64_t i = 0; i < length; ++i) source[static_cast<size_t>(oldOffset + i)] = newOffset + i;
  }

  static void WriteUndoInsert(std::ostream& out, Bytes data) {
    if (data.empty()) return;
    out.put(static_cast<char>(OpCode::InsertRaw));
    WriteVarInt(out, data.size());
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  }

  static void WriteUndoCopy(std::ostream& out, uint64_t offset, uint64_t length, uint64_t& previous) {
    out.put(static_cast<char>(OpCode::Copy));
    WriteVarInt(out, EncodeZigZag(static_cast<int64_t>(offset) - static_cast<int64_t>(previous)));
    WriteVarInt(out, length);
    previous = offset;
  }

  static uint64_t FindAnchor(Bytes oldData, Bytes anchor, uint64_t declaredOffset) {
    if (anchor.empty() || anchor.size() > oldData.size()) throw PatchError("copy anchor not found");
    std::vector<uint64_t> hits;
    for (size_t i = 0; i + anchor.size() <= oldData.size(); ++i) {
      if (std::equal(anchor.begin(), anchor.end(), oldData.begin() + static_cast<std::ptrdiff_t>(i)))
        hits.push_back(i);
    }
    if (hits.empty()) throw PatchError("copy anchor not found in the old file");

    auto distance = [](uint64_t a, uint64_t b) { return a > b ? a - b : b - a; };
    uint64_t best = hits[0];
    uint64_t bestDistance = distance(best, declaredOffset);
    bool tied = false;
    for (size_t i = 1; i < hits.size(); ++i) {
      const uint64_t candidateDistance = distance(hits[i], declaredOffset);
      if (candidateDistance < bestDistance) {
        best = hits[i];
        bestDistance = candidateDistance;
        tied = false;
      } else if (candidateDistance == bestDistance) {
        tied = true;
      }
    }
    if (tied) throw PatchError("copy anchor is ambiguous in the old file");
    return best;
  }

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
