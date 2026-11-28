#pragma once

// Instruction-aware relocation folding for x86-64 code sections.
//
// Relative CALL/JMP/Jcc and RIP-relative operands are rewritten to the absolute
// virtual address of their target before diffing. Two builds that move a caller
// but keep its target then share the same bytes. Decanonicalising after apply
// recomputes the displacement from the patched instruction's new position.
//
// shortcut: common x86-64 opcodes only, no VEX/EVEX, no ARM64, no cross-module
// targets whose high 32 address bits differ from the referring section.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "xPatch/ExecutableFormat.hpp"
#include "xPatch/PatchFormat.hpp"

namespace xpatch {

namespace detail {

inline uint32_t Load32LE(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[static_cast<size_t>(i)];
  return v;
}

inline void Store32LE(uint8_t* p, uint32_t value) {
  for (int i = 0; i < 4; ++i) p[static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (8 * i));
}

inline bool IsPrefix(uint8_t b) {
  return b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 ||
         b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65 || (b >= 0x40 && b <= 0x4F);
}

inline bool NoModrm0F(uint8_t op) {
  return op == 0x05 || op == 0x06 || op == 0x07 || op == 0x08 || op == 0x09 || op == 0x0B ||
         (op >= 0x30 && op <= 0x37) || op == 0xA2;
}

struct Decoded {
  uint8_t length = 0;
  int rel32Offset = -1;
};

inline Decoded Decode(const uint8_t* p, size_t available) {
  Decoded result;
  size_t i = 0;
  bool operand16 = false;
  bool address32 = false;
  bool rexW = false;
  bool rexB = false;
  bool vex0F = false;

  auto byte = [&]() -> uint8_t {
    if (i >= available || i >= 15) return 0;
    return p[i++];
  };

  while (i < available && i < 15) {
    const uint8_t prefix = p[i];
    if (prefix == 0xC5) {  // VEX2 always uses the 0F opcode map
      if (i + 2 > available || i + 2 > 15) return result;
      rexB = false;
      vex0F = true;
      i += 2;
      break;
    }
    if (prefix == 0xC4) {  // VEX3: map is the low five bits of byte 2
      if (i + 3 > available || i + 3 > 15) return result;
      rexB = (p[i + 1] & 0x04) != 0;
      vex0F = (p[i + 1] & 0x1F) == 1;
      i += 3;
      break;
    }
    if (prefix == 0x62) {  // EVEX uses the 0F or 0F38/3A maps
      if (i + 4 > available || i + 4 > 15) return result;
      rexB = (p[i + 2] & 0x04) != 0;
      vex0F = true;
      i += 4;
      break;
    }
    if (!IsPrefix(prefix)) break;
    ++i;
    if (prefix == 0x66) operand16 = true;
    if (prefix == 0x67) address32 = true;
    if (prefix >= 0x40 && prefix <= 0x4F) {
      rexW = (prefix & 0x08) != 0;
      rexB = (prefix & 0x01) != 0;
      break;  // REX must be the last prefix before the opcode.
    }
  }

  uint8_t op = byte();
  bool hasModrm = false;
  size_t immediate = 0;
  bool relative32 = false;

  if (vex0F || op == 0x0F) {
    const uint8_t op2 = vex0F ? op : byte();
    if (op2 >= 0x80 && op2 <= 0x8F) {
      relative32 = true;
    } else if (op2 == 0x38 || op2 == 0x3A) {
      byte();
      hasModrm = true;
      if (op2 == 0x3A) immediate = 1;
    } else if (op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6) {
      hasModrm = true;
      immediate = 1;
    } else if (!NoModrm0F(op2) && op2 != 0x77) {
      hasModrm = true;
    }
  } else if (op == 0xE8 || op == 0xE9) {
    relative32 = true;
  } else if (op == 0xC8) {
    immediate = 3;
  } else if (op == 0xCA || op == 0xC2) {
    immediate = 2;
  } else if (op == 0x6A || op == 0xCD || op == 0xD4 || op == 0xD5 || op == 0xE4 || op == 0xE5 ||
             op == 0xE6 || op == 0xE7 || op == 0xA8) {
    immediate = 1;
  } else if (op >= 0xB0 && op <= 0xB7) {
    immediate = 1;
  } else if (op >= 0xB8 && op <= 0xBF) {
    immediate = operand16 ? 2 : (rexW ? 8 : 4);
  } else if (op == 0x68) {
    immediate = operand16 ? 2 : 4;
  } else if (op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1) {
    hasModrm = true;
    immediate = 1;
  } else if (op == 0x81 || op == 0x69 || op == 0xC7) {
    hasModrm = true;
    immediate = operand16 ? 2 : 4;
  } else if (op == 0x6B) {
    hasModrm = true;
    immediate = 1;
  } else if (op == 0xC6) {
    hasModrm = true;
    immediate = 1;
  } else if (op == 0xF6) {
    hasModrm = true;
    if (i < available && ((p[i] >> 3) & 7) == 0) immediate = 1;
  } else if (op == 0xF7) {
    hasModrm = true;
    if (i < available && ((p[i] >> 3) & 7) == 0) immediate = operand16 ? 2 : 4;
  } else if (op >= 0xA0 && op <= 0xA3) {
    immediate = address32 ? 4 : (operand16 ? 2 : 8);
  } else if (op >= 0x50 && op <= 0x5F || op >= 0x90 && op <= 0x9F || op == 0xC9 || op == 0xCC ||
             op == 0xF1 || op >= 0xF4 && op <= 0xFD || op >= 0xA4 && op <= 0xA7 || op >= 0xAA && op <= 0xAF ||
             op == 0x6C || op == 0x6D || op == 0x6E || op == 0x6F || op >= 0x70 && op <= 0x7F || op == 0xEB ||
             op >= 0xE0 && op <= 0xE3) {
    // No ModRM and no immediate.
  } else {
    hasModrm = true;
  }

  if (relative32) {
    result.rel32Offset = static_cast<int>(i);
    i += 4;
  }

  if (hasModrm && i < available && i < 15) {
    const uint8_t modrm = byte();
    const uint8_t mode = modrm >> 6;
    const uint8_t rm = modrm & 7;
    size_t displacement = 0;
    bool ripRelative = false;
    if (mode != 3) {
      if (rm == 4) {
        const uint8_t sib = byte();
        if (mode == 0 && (sib & 7) == 5) displacement = 4;
      } else if (mode == 0 && rm == 5) {
        displacement = 4;
        ripRelative = !address32 && !rexB;
      } else if (mode == 1) {
        displacement = 1;
      } else if (mode == 2) {
        displacement = 4;
      }
    }
    if (ripRelative && result.rel32Offset < 0) result.rel32Offset = static_cast<int>(i);
    i += displacement;
  }

  i += immediate;
  if (i == 0 || i > 15 || i > available) return result;
  result.length = static_cast<uint8_t>(i);
  return result;
}

}  // namespace detail

inline std::vector<uint8_t> CanonicalizeCode(Bytes data) {
  const BinaryInfo info = ParseBinary(data);
  std::vector<uint8_t> out(data.begin(), data.end());
  for (const Section& section : CodeSections(info, data.size())) {
    size_t position = 0;
    while (position < section.fileSize) {
      const size_t at = static_cast<size_t>(section.fileOffset) + position;
      const detail::Decoded decoded = detail::Decode(out.data() + at, section.fileSize - position);
      if (decoded.length == 0) {
        ++position;
        continue;
      }
      if (decoded.rel32Offset >= 0) {
        const size_t field = at + static_cast<size_t>(decoded.rel32Offset);
        if (field + 4 <= out.size()) {
          const uint32_t disp = detail::Load32LE(out.data() + field);
          const uint64_t next = section.virtualAddress + position + static_cast<uint64_t>(decoded.rel32Offset) + 4;
          const uint64_t target = next + static_cast<int64_t>(static_cast<int32_t>(disp));
          detail::Store32LE(out.data() + field, static_cast<uint32_t>(target));
        }
      }
      position += decoded.length;
    }
  }
  return out;
}

inline bool DecanonicalizeCode(std::vector<uint8_t>& data) {
  const BinaryInfo info = ParseBinary(data);
  bool changed = false;
  for (const Section& section : CodeSections(info, data.size())) {
    size_t position = 0;
    while (position < section.fileSize) {
      const size_t at = static_cast<size_t>(section.fileOffset) + position;
      const detail::Decoded decoded = detail::Decode(data.data() + at, section.fileSize - position);
      if (decoded.length == 0) {
        ++position;
        continue;
      }
      if (decoded.rel32Offset >= 0) {
        const size_t field = at + static_cast<size_t>(decoded.rel32Offset);
        if (field + 4 <= data.size()) {
          const uint32_t low = detail::Load32LE(data.data() + field);
          const uint64_t next = section.virtualAddress + position + static_cast<uint64_t>(decoded.rel32Offset) + 4;
          const uint64_t target = (next & 0xFFFFFFFF00000000ULL) | low;
          const int64_t disp = static_cast<int64_t>(target) - static_cast<int64_t>(next);
          detail::Store32LE(data.data() + field, static_cast<uint32_t>(static_cast<int32_t>(disp)));
          changed = true;
        }
      }
      position += decoded.length;
    }
  }
  return changed;
}

}  // namespace xpatch
