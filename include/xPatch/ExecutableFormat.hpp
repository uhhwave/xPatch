#pragma once

// Minimal PE / ELF / Mach-O section reader. It only extracts file offsets and
// virtual addresses; it does not validate or load the image.
// shortcut: handcrafted headers only, no COFF/ELF relocations or Mach-O fat files.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "xPatch/PatchFormat.hpp"

namespace xpatch {

enum class BinaryFormat { Unknown, PE32, PE64, ELF32, ELF64, MachO64 };

struct Section {
  std::string name;
  uint64_t fileOffset = 0;
  uint64_t fileSize = 0;
  uint64_t virtualAddress = 0;
  bool code = false;
};

struct BinaryInfo {
  BinaryFormat format = BinaryFormat::Unknown;
  uint64_t imageBase = 0;
  std::vector<Section> sections;
};

namespace detail {

inline uint16_t Read16(Bytes b, size_t offset, bool little) {
  if (offset > b.size() || b.size() - offset < 2) throw PatchError("truncated executable header");
  if (little) return static_cast<uint16_t>(b[offset]) | static_cast<uint16_t>(b[offset + 1]) << 8;
  return static_cast<uint16_t>(b[offset]) << 8 | static_cast<uint16_t>(b[offset + 1]);
}

inline uint32_t Read32(Bytes b, size_t offset, bool little) {
  if (offset > b.size() || b.size() - offset < 4) throw PatchError("truncated executable header");
  uint32_t v = 0;
  if (little) {
    for (int i = 3; i >= 0; --i) v = (v << 8) | b[offset + static_cast<size_t>(i)];
  } else {
    for (int i = 0; i < 4; ++i) v = (v << 8) | b[offset + static_cast<size_t>(i)];
  }
  return v;
}

inline uint64_t Read64(Bytes b, size_t offset, bool little) {
  if (offset > b.size() || b.size() - offset < 8) throw PatchError("truncated executable header");
  uint64_t v = 0;
  if (little) {
    for (int i = 7; i >= 0; --i) v = (v << 8) | b[offset + static_cast<size_t>(i)];
  } else {
    for (int i = 0; i < 8; ++i) v = (v << 8) | b[offset + static_cast<size_t>(i)];
  }
  return v;
}

inline std::string ReadName(Bytes b, size_t offset, size_t limit) {
  std::string name;
  for (size_t i = 0; i < limit && offset + i < b.size(); ++i) {
    const char c = static_cast<char>(b[offset + i]);
    if (c == '\0') break;
    name.push_back(c);
  }
  return name;
}

}  // namespace detail

inline BinaryInfo ParseBinary(Bytes b) {
  BinaryInfo info;

  // PE: MZ in the DOS header, PE\0\0 at e_lfanew.
  if (b.size() >= 64 && b[0] == 'M' && b[1] == 'Z') {
    const uint32_t pe = detail::Read32(b, 0x3C, true);
    if (pe + 24 <= b.size() && std::memcmp(b.data() + pe, "PE\0\0", 4) == 0) {
      const size_t coff = static_cast<size_t>(pe) + 4;
      const uint16_t count = detail::Read16(b, coff + 2, true);
      const uint16_t optionalSize = detail::Read16(b, coff + 16, true);
      const size_t optional = coff + 20;
      const uint16_t magic = detail::Read16(b, optional, true);
      const bool pe64 = magic == 0x20B;
      if (pe64 || magic == 0x10B) {
        info.format = pe64 ? BinaryFormat::PE64 : BinaryFormat::PE32;
        info.imageBase = pe64 ? detail::Read64(b, optional + 24, true) : detail::Read32(b, optional + 28, true);
        const size_t table = optional + optionalSize;
        for (uint16_t i = 0; i < count; ++i) {
          const size_t s = table + static_cast<size_t>(i) * 40;
          if (s + 40 > b.size()) break;
          Section section;
          section.name = detail::ReadName(b, s, 8);
          const uint32_t rawSize = detail::Read32(b, s + 16, true);
          const uint32_t rawOffset = detail::Read32(b, s + 20, true);
          const uint32_t rva = detail::Read32(b, s + 12, true);
          const uint32_t characteristics = detail::Read32(b, s + 36, true);
          section.fileOffset = rawOffset;
          section.fileSize = rawSize;
          section.virtualAddress = info.imageBase + rva;
          section.code = (characteristics & 0x20000000u) != 0 || section.name == ".text";
          info.sections.push_back(section);
        }
        return info;
      }
    }
  }

  // ELF: 0x7f ELF, class at 4, data at 5.
  if (b.size() >= 16 && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F' &&
      (b[4] == 1 || b[4] == 2) && (b[5] == 1 || b[5] == 2)) {
    const bool is64 = b[4] == 2;
    const bool little = b[5] == 1;
    const size_t headerSize = is64 ? 64 : 52;
    if (b.size() < headerSize) return info;
    const uint64_t shoff = is64 ? detail::Read64(b, 0x28, little) : detail::Read32(b, 0x20, little);
    const uint16_t entrySize = is64 ? detail::Read16(b, 0x3A, little) : detail::Read16(b, 0x2E, little);
    const uint16_t count = is64 ? detail::Read16(b, 0x3C, little) : detail::Read16(b, 0x30, little);
    const uint16_t stringIndex = is64 ? detail::Read16(b, 0x3E, little) : detail::Read16(b, 0x32, little);
    const size_t minimum = is64 ? 64u : 40u;
    if (entrySize < minimum || count == 0) return info;

    struct RawSection {
      uint32_t name;
      uint64_t flags;
      uint64_t address;
      uint64_t offset;
      uint64_t size;
    };
    std::vector<RawSection> raw;
    for (uint16_t i = 0; i < count; ++i) {
      const size_t s = static_cast<size_t>(shoff) + static_cast<size_t>(i) * entrySize;
      if (s == 0 || s + minimum > b.size()) break;
      RawSection section;
      section.name = detail::Read32(b, s, little);
      section.flags = is64 ? detail::Read64(b, s + 8, little) : detail::Read32(b, s + 8, little);
      section.address = is64 ? detail::Read64(b, s + 16, little) : detail::Read32(b, s + 12, little);
      section.offset = is64 ? detail::Read64(b, s + 24, little) : detail::Read32(b, s + 16, little);
      section.size = is64 ? detail::Read64(b, s + 32, little) : detail::Read32(b, s + 20, little);
      raw.push_back(section);
    }
    if (stringIndex >= raw.size()) return info;

    size_t names = static_cast<size_t>(raw[stringIndex].offset);
    if (names > b.size()) names = b.size();
    info.format = is64 ? BinaryFormat::ELF64 : BinaryFormat::ELF32;
    for (const RawSection& section : raw) {
      Section out;
      out.name = detail::ReadName(b, names + section.name, b.size() - names);
      out.fileOffset = section.offset;
      out.fileSize = section.size;
      out.virtualAddress = section.address;
      out.code = (section.flags & 0x4u) != 0;
      info.sections.push_back(out);
    }
    return info;
  }

  // Mach-O 64-bit, little endian, non-fat.
  if (b.size() >= 32 && detail::Read32(b, 0, true) == 0xFEEDFACFu) {
    const uint32_t count = detail::Read32(b, 16, true);
    size_t offset = 32;
    info.format = BinaryFormat::MachO64;
    for (uint32_t i = 0; i < count; ++i) {
      if (offset + 8 > b.size()) break;
      const uint32_t kind = detail::Read32(b, offset, true);
      const uint32_t size = detail::Read32(b, offset + 4, true);
      if (size < 8 || offset + size > b.size()) break;
      if (kind == 0x19 && size >= 72) {
        const std::string segment = detail::ReadName(b, offset + 8, 16);
        const uint64_t address = detail::Read64(b, offset + 24, true);
        const uint32_t sections = detail::Read32(b, offset + 64, true);
        info.imageBase = address;
        for (uint32_t s = 0; s < sections; ++s) {
          const size_t base = offset + 72 + static_cast<size_t>(s) * 80;
          if (base + 80 > offset + size) break;
          Section out;
          out.name = detail::ReadName(b, base, 16);
          const std::string owner = detail::ReadName(b, base + 16, 16);
          out.fileOffset = detail::Read32(b, base + 48, true);
          out.fileSize = detail::Read64(b, base + 40, true);
          out.virtualAddress = detail::Read64(b, base + 32, true);
          const uint32_t flags = detail::Read32(b, base + 64, true);
          out.code = (flags & 0x80000000u) != 0 || owner == "__TEXT";
          info.sections.push_back(out);
        }
      }
      offset += size;
    }
    return info;
  }

  return info;
}

inline std::vector<Section> CodeSections(const BinaryInfo& info, uint64_t fileSize) {
  std::vector<Section> result;
  for (const Section& section : info.sections) {
    if (!section.code || section.fileSize == 0) continue;
    if (section.fileOffset > fileSize || section.fileSize > fileSize - section.fileOffset) continue;
    result.push_back(section);
  }
  return result;
}

}  // namespace xpatch
