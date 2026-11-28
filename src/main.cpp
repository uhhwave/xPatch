#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

#include "xPatch/DiffEngine.hpp"
#include "xPatch/FileIO.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"

using namespace xpatch;

namespace {

void Usage(std::ostream& out) {
  out << "xpatch 2.0.0 - verified binary delta patches\n\n"
      << "Usage:\n"
      << "  xpatch diff  <old> <new> <patch>    create a patch\n"
      << "  xpatch apply <old> <patch> <out>    apply and verify a patch\n"
      << "  xpatch info  <patch>                show patch metadata\n"
      << "  xpatch --help | --version\n";
}

std::string Hex(uint64_t value) {
  std::ostringstream out;
  out << std::hex << std::setfill('0') << std::setw(16) << value;
  return out.str();
}

void RunDiff(const char* oldPath, const char* newPath, const char* patchPath) {
  MappedFile oldFile(oldPath);
  MappedFile newFile(newPath);
  AtomicFileWriter output(patchPath);
  DiffEngine(oldFile.View()).CreatePatch(newFile.View(), output.Stream());
  output.Commit();
  std::cerr << "patch written: " << std::filesystem::file_size(patchPath) << " bytes\n";
}

void RunApply(const char* oldPath, const char* patchPath, const char* newPath) {
  MappedFile oldFile(oldPath);
  MappedFile patchFile(patchPath);
  AtomicFileWriter output(newPath);
  PatchApplier::Apply(oldFile.View(), patchFile.View(), output.Stream());
  output.Commit();
  std::cerr << "patch applied and verified: " << std::filesystem::file_size(newPath) << " bytes\n";
}

void RunInfo(const char* patchPath) {
  MappedFile patchFile(patchPath);
  Reader reader(patchFile.View());
  const PatchHeader header = ReadHeader(reader);

  uint64_t copies = 0;
  uint64_t inserts = 0;
  uint64_t compressed = 0;
  for (;;) {
    const uint8_t op = reader.Byte();
    if (op == static_cast<uint8_t>(OpCode::End)) break;
    if (op == static_cast<uint8_t>(OpCode::Copy)) {
      reader.VarInt();
      reader.VarInt();
      ++copies;
    } else if (op == static_cast<uint8_t>(OpCode::InsertRaw)) {
      reader.Take(static_cast<size_t>(reader.VarInt()));
      ++inserts;
    } else if (op == static_cast<uint8_t>(OpCode::InsertCompressed)) {
      reader.Take(static_cast<size_t>(reader.VarInt()));
      reader.Take(static_cast<size_t>(reader.VarInt()));
      ++inserts;
      ++compressed;
    } else {
      throw PatchError("unknown opcode in patch");
    }
  }
  if (reader.Remaining() != 0) throw PatchError("trailing data after patch");

  std::cout << "version:   " << kVersion << '\n'
            << "old size:  " << header.oldSize << "  " << Hex(header.oldHash) << '\n'
            << "new size:  " << header.newSize << "  " << Hex(header.newHash) << '\n'
            << "ops:       " << copies << " copy, " << inserts << " insert ("
            << compressed << " compressed)\n";
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    if (argc < 2) {
      Usage(std::cerr);
      return 1;
    }

    const std::string command = argv[1];
    if (command == "--help" || command == "-h" || command == "help") {
      Usage(std::cout);
      return 0;
    }
    if (command == "--version") {
      std::cout << "xpatch 2.0.0\n";
      return 0;
    }
    if (command == "diff") {
      if (argc != 5) {
        Usage(std::cerr);
        return 1;
      }
      RunDiff(argv[2], argv[3], argv[4]);
      return 0;
    }
    if (command == "apply") {
      if (argc != 5) {
        Usage(std::cerr);
        return 1;
      }
      RunApply(argv[2], argv[3], argv[4]);
      return 0;
    }
    if (command == "info") {
      if (argc != 3) {
        Usage(std::cerr);
        return 1;
      }
      RunInfo(argv[2]);
      return 0;
    }

    Usage(std::cerr);
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "xpatch: " << error.what() << '\n';
    return 1;
  }
}
