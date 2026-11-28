// Standalone applier used by `xpatch pack`. The payload is appended to this
// executable followed by a 16-byte footer: "XPSTUB01" and a little-endian size.

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "xPatch/FileIO.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"
#include "xPatch/RelocPatch.hpp"

namespace {

constexpr char kFooterMagic[] = "XPSTUB01";

std::vector<uint8_t> ReadPayload(const char* selfPath) {
  std::ifstream in(selfPath, std::ios::binary | std::ios::ate);
  if (!in) throw std::runtime_error("cannot open self");
  const std::streamoff size = in.tellg();
  if (size < 16) throw std::runtime_error("stub has no payload");
  in.seekg(size - 16);
  char footer[16];
  in.read(footer, 16);
  if (!in || std::memcmp(footer, kFooterMagic, 8) != 0)
    throw std::runtime_error("no xPatch payload attached");
  const uint64_t length = xpatch::LoadU64(reinterpret_cast<const uint8_t*>(footer) + 8);
  if (length > static_cast<uint64_t>(size - 16)) throw std::runtime_error("bad payload size");
  in.seekg(size - 16 - static_cast<std::streamoff>(length));
  std::vector<uint8_t> payload(static_cast<size_t>(length));
  in.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(length));
  if (!in) throw std::runtime_error("short payload read");
  return payload;
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    if (argc < 1) return 1;
    const std::vector<uint8_t> payload = ReadPayload(argv[0]);
    const xpatch::PatchHeader header = xpatch::ReadPatchHeader(payload);

    std::cout << "old file: ";
    std::string oldPath;
    std::getline(std::cin, oldPath);
    std::cout << "output file: ";
    std::string outputPath;
    std::getline(std::cin, outputPath);

    xpatch::MappedFile oldFile(oldPath);
    std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot create output file");

    if ((header.flags & xpatch::kFlagReloc) != 0) {
      xpatch::ApplyRelocPatch(oldFile.View(), payload, output);
    } else {
      xpatch::PatchApplier::Apply(oldFile.View(), payload, output);
    }
    std::cout << "patch applied and verified\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "xpatch stub: " << error.what() << '\n';
    return 1;
  }
}
