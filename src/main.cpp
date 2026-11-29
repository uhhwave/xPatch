#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <streambuf>
#include <vector>

#include "xPatch/DiffEngine.hpp"
#include "xPatch/ExecutableFormat.hpp"
#include "xPatch/FileIO.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"
#include "xPatch/RelocPatch.hpp"

using namespace xpatch;

namespace {

void Usage(std::ostream& out) {
  out << "xpatch 2.0.0 - verified binary delta patches\n\n"
      << "Usage:\n"
      << "  xpatch diff [--reloc] [--anchored] <old> <new> <patch>\n"
      << "  xpatch apply [--reloc] [--fuzzy] <old> <patch> <out> [--undo-out <file>]\n"
      << "  xpatch info  <patch>                show patch metadata\n"
      << "  xpatch map   <old> <new>            show which sections changed\n"
      << "  xpatch pack  <patch> <out.exe>      make a self-extracting updater\n"
      << "               [--title T] [--version V] [--target FILE]\n"
      << "  xpatch bench <old> <new>            compare patch sizes and timings\n"
      << "  xpatch verify <old> <patch>         check a patch without writing output\n"
      << "  xpatch --help | --version\n";
}

std::string Hex(uint64_t value) {
  std::ostringstream out;
  out << std::hex << std::setfill('0') << std::setw(16) << value;
  return out.str();
}

void RunDiff(const char* oldPath, const char* newPath, const char* patchPath, bool reloc, bool anchored) {
  MappedFile oldFile(oldPath);
  MappedFile newFile(newPath);
  AtomicFileWriter output(patchPath);
  DiffEngine::Options options;
  options.anchored = anchored;
  if (reloc) {
    CreateRelocPatch(oldFile.View(), newFile.View(), output.Stream(), options);
  } else {
    DiffEngine(oldFile.View(), options).CreatePatch(newFile.View(), output.Stream());
  }
  output.Commit();
  std::cerr << "patch written: " << std::filesystem::file_size(patchPath) << " bytes\n";
}

void RunApply(const char* oldPath, const char* patchPath, const char* newPath, bool reloc,
              const std::string& undoPath, bool fuzzy) {
  MappedFile oldFile(oldPath);
  MappedFile patchFile(patchPath);
  AtomicFileWriter output(newPath);
  std::optional<AtomicFileWriter> undo;
  if (!undoPath.empty()) undo.emplace(undoPath);
  std::ostream* undoStream = undo ? &undo->Stream() : nullptr;

  if (reloc) {
    ApplyRelocPatch(oldFile.View(), patchFile.View(), output.Stream(), undoStream, fuzzy);
  } else {
    PatchApplier::ApplyOptions options;
    options.undoOut = undoStream;
    options.fuzzy = fuzzy;
    PatchApplier::Apply(oldFile.View(), patchFile.View(), output.Stream(), options);
  }
  output.Commit();
  if (undo) undo->Commit();
  std::cerr << "patch applied and verified: " << std::filesystem::file_size(newPath) << " bytes\n";
  if (!undoPath.empty()) std::cerr << "undo patch written: " << undoPath << '\n';
}

void RunBench(const char* oldPath, const char* newPath) {
  MappedFile oldFile(oldPath);
  MappedFile newFile(newPath);
  std::cout << "new file: " << newFile.Size() << " bytes\n";

  auto row = [&](const char* label, auto&& generate) {
    const auto started = std::chrono::steady_clock::now();
    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    generate(stream);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    const size_t size = stream.str().size();
    const double ratio = newFile.Size() == 0 ? 0.0 : 100.0 * static_cast<double>(size) / newFile.Size();
    std::cout << std::left << std::setw(12) << label << std::right << std::setw(12) << size
              << std::fixed << std::setprecision(2) << std::setw(10) << ratio << std::defaultfloat
              << std::setw(8) << elapsed << " ms\n";
  };

  row("plain", [&](std::ostream& out) { DiffEngine(oldFile.View()).CreatePatch(newFile.View(), out); });
  row("reloc", [&](std::ostream& out) { CreateRelocPatch(oldFile.View(), newFile.View(), out); });
  DiffEngine::Options options;
  options.anchored = true;
  row("anchored", [&](std::ostream& out) {
    DiffEngine(oldFile.View(), options).CreatePatch(newFile.View(), out);
  });
}

std::vector<uint8_t> ReadAllBytes(const std::filesystem::path& path, const char* label) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error(std::string("cannot read ") + label + ": " + path.string());
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool PackCompatible(Bytes patch) {
  Reader reader(patch);
  const PatchHeader header = ReadHeader(reader);
  if (header.flags != 0) return false;
  for (;;) {
    const uint8_t op = reader.Byte();
    if (op == static_cast<uint8_t>(OpCode::End)) break;
    if (op == static_cast<uint8_t>(OpCode::Copy)) {
      reader.VarInt();
      reader.VarInt();
    } else if (op == static_cast<uint8_t>(OpCode::InsertRaw)) {
      reader.Take(static_cast<size_t>(reader.VarInt()));
    } else if (op == static_cast<uint8_t>(OpCode::InsertCompressed)) {
      reader.Take(static_cast<size_t>(reader.VarInt()));
      reader.Take(static_cast<size_t>(reader.VarInt()));
    } else {
      return false;
    }
  }
  return reader.Remaining() == 0;
}

void RunPack(const char* selfPath, const char* patchPath, const char* outPath, const std::string& title,
             const std::string& version, const std::string& target) {
  const std::filesystem::path directory = std::filesystem::path(selfPath).parent_path();
  const std::vector<uint8_t> patchBytes = ReadAllBytes(patchPath, "patch");
  if (!PackCompatible(patchBytes))
    throw std::runtime_error("packed updaters only support plain patches; regenerate without --reloc or --anchored");

#ifdef _WIN32
  const std::filesystem::path stubPath = directory / "xpatch_gui.exe";
  const std::filesystem::path dllPath = directory / "xpatch.dll";
  const std::vector<uint8_t> stubBytes = ReadAllBytes(stubPath, "GUI stub");
  const std::vector<uint8_t> dllBytes = ReadAllBytes(dllPath, "shared library");

  std::vector<uint8_t> payload;
  const char magic[] = "XPMD";
  payload.insert(payload.end(), magic, magic + 4);
  auto appendLength = [&](size_t value) {
    for (int i = 0; i < 4; ++i) payload.push_back(static_cast<uint8_t>(value >> (8 * i)));
  };
  appendLength(title.size());
  appendLength(version.size());
  appendLength(target.size());
  appendLength(dllBytes.size());
  appendLength(patchBytes.size());
  payload.insert(payload.end(), title.begin(), title.end());
  payload.insert(payload.end(), version.begin(), version.end());
  payload.insert(payload.end(), target.begin(), target.end());
  payload.insert(payload.end(), dllBytes.begin(), dllBytes.end());
  payload.insert(payload.end(), patchBytes.begin(), patchBytes.end());

  {
    AtomicFileWriter output(outPath);
    output.Stream().write(reinterpret_cast<const char*>(stubBytes.data()),
                          static_cast<std::streamsize>(stubBytes.size()));
    output.Commit();
  }
  HANDLE resource = BeginUpdateResourceW(std::filesystem::path(outPath).c_str(), FALSE);
  if (!resource) throw std::runtime_error("cannot open packed executable for resource update");
  if (!UpdateResourceW(resource, reinterpret_cast<LPCWSTR>(RT_RCDATA), L"XPATCH_PAYLOAD", 0, payload.data(),
                       static_cast<DWORD>(payload.size())) ||
      !EndUpdateResourceW(resource, FALSE)) {
    throw std::runtime_error("cannot embed patch resource");
  }
#else
  const std::filesystem::path stubPath = directory / "xpatch_stub";
  const std::vector<uint8_t> stubBytes = ReadAllBytes(stubPath, "stub");
  AtomicFileWriter output(outPath);
  output.Stream().write(reinterpret_cast<const char*>(stubBytes.data()),
                        static_cast<std::streamsize>(stubBytes.size()));
  output.Stream().write(reinterpret_cast<const char*>(patchBytes.data()),
                        static_cast<std::streamsize>(patchBytes.size()));
  uint8_t footer[16];
  std::memcpy(footer, "XPSTUB01", 8);
  StoreU64(footer + 8, patchBytes.size());
  output.Stream().write(reinterpret_cast<const char*>(footer), 16);
  output.Commit();
  std::filesystem::permissions(outPath, std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec |
                                            std::filesystem::perms::others_exec,
                               std::filesystem::perm_options::add);
#endif
  std::cerr << "self-extracting patch written: " << outPath << '\n';
}

class DiscardStream : public std::ostream {
  struct Buffer : std::streambuf {
    int overflow(int character) override { return character; }
  };
  Buffer buffer_;

 public:
  DiscardStream() : std::ostream(&buffer_) {}
};

void RunVerify(const char* oldPath, const char* patchPath) {
  MappedFile oldFile(oldPath);
  MappedFile patchFile(patchPath);
  const PatchHeader header = ReadPatchHeader(patchFile.View());
  DiscardStream discard;
  if ((header.flags & kFlagReloc) != 0)
    ApplyRelocPatch(oldFile.View(), patchFile.View(), discard);
  else
    PatchApplier::Apply(oldFile.View(), patchFile.View(), discard);
  std::cout << "patch verified\n";
}

const char* FormatName(BinaryFormat format) {
  switch (format) {
    case BinaryFormat::PE32: return "PE32";
    case BinaryFormat::PE64: return "PE32+";
    case BinaryFormat::ELF32: return "ELF32";
    case BinaryFormat::ELF64: return "ELF64";
    case BinaryFormat::MachO64: return "Mach-O 64";
    case BinaryFormat::Unknown: return "unknown";
  }
  return "unknown";
}

uint64_t ChangedBytes(const Section& oldSection, const Section& newSection, Bytes oldData, Bytes newData) {
  const uint64_t common = std::min(oldSection.fileSize, newSection.fileSize);
  uint64_t changed = 0;
  for (uint64_t i = 0; i < common; ++i) {
    const size_t a = static_cast<size_t>(oldSection.fileOffset + i);
    const size_t b = static_cast<size_t>(newSection.fileOffset + i);
    if (a < oldData.size() && b < newData.size() && oldData[a] != newData[b]) ++changed;
  }
  return changed + (oldSection.fileSize > newSection.fileSize ? oldSection.fileSize - newSection.fileSize
                                                              : newSection.fileSize - oldSection.fileSize);
}

void RunMap(const char* oldPath, const char* newPath) {
  MappedFile oldFile(oldPath);
  MappedFile newFile(newPath);
  const BinaryInfo oldInfo = ParseBinary(oldFile.View());
  const BinaryInfo newInfo = ParseBinary(newFile.View());

  std::cout << "old: " << FormatName(oldInfo.format) << " base " << Hex(oldInfo.imageBase) << '\n'
            << "new: " << FormatName(newInfo.format) << " base " << Hex(newInfo.imageBase) << '\n';

  std::map<std::string, const Section*> oldSections;
  std::map<std::string, const Section*> newSections;
  for (const Section& section : oldInfo.sections) oldSections[section.name] = &section;
  for (const Section& section : newInfo.sections) newSections[section.name] = &section;

  std::cout << std::left << std::setw(20) << "section" << std::right << std::setw(12) << "old"
            << std::setw(12) << "new" << std::setw(14) << "changed" << "  kind\n";
  for (const auto& [name, oldSection] : oldSections) {
    const auto other = newSections.find(name);
    const uint64_t changed = other == newSections.end()
                                 ? oldSection->fileSize
                                 : ChangedBytes(*oldSection, *other->second, oldFile.View(), newFile.View());
    const uint64_t newSize = other == newSections.end() ? 0 : other->second->fileSize;
    std::cout << std::left << std::setw(20) << name << std::right << std::setw(12) << oldSection->fileSize
              << std::setw(12) << newSize << std::setw(14) << changed
              << (oldSection->code ? "  code" : "  data") << '\n';
  }
  for (const auto& [name, section] : newSections) {
    if (oldSections.contains(name)) continue;
    std::cout << std::left << std::setw(20) << name << std::right << std::setw(12) << 0
              << std::setw(12) << section->fileSize << std::setw(14) << section->fileSize
              << (section->code ? "  code" : "  data") << '\n';
  }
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
    } else if (op == static_cast<uint8_t>(OpCode::CopyAnchored)) {
      reader.Take(static_cast<size_t>(reader.VarInt()));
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
    if (command == "diff" || command == "apply") {
      bool reloc = false;
      bool anchored = false;
      bool fuzzy = false;
      std::string undoPath;
      std::vector<std::string> positional;
      for (int i = 2; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--reloc") {
          reloc = true;
        } else if (argument == "--anchored") {
          anchored = true;
        } else if (argument == "--fuzzy") {
          fuzzy = true;
        } else if (argument == "--undo-out") {
          if (++i >= argc) {
            Usage(std::cerr);
            return 1;
          }
          undoPath = argv[i];
        } else {
          positional.push_back(argument);
        }
      }
      if (positional.size() != 3) {
        Usage(std::cerr);
        return 1;
      }
      if (command == "diff") {
        RunDiff(positional[0].c_str(), positional[1].c_str(), positional[2].c_str(), reloc, anchored);
      } else {
        RunApply(positional[0].c_str(), positional[1].c_str(), positional[2].c_str(), reloc, undoPath, fuzzy);
      }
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
    if (command == "map") {
      if (argc != 4) {
        Usage(std::cerr);
        return 1;
      }
      RunMap(argv[2], argv[3]);
      return 0;
    }
    if (command == "pack") {
      std::string title = "xPatch Update";
      std::string version = "1.0";
      std::string target = "App.exe";
      std::vector<std::string> positional;
      for (int i = 2; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--title" || argument == "--version" || argument == "--target") {
          if (++i >= argc) {
            Usage(std::cerr);
            return 1;
          }
          if (argument == "--title") title = argv[i];
          if (argument == "--version") version = argv[i];
          if (argument == "--target") target = argv[i];
        } else {
          positional.push_back(argument);
        }
      }
      if (positional.size() != 2) {
        Usage(std::cerr);
        return 1;
      }
      RunPack(argv[0], positional[0].c_str(), positional[1].c_str(), title, version, target);
      return 0;
    }
    if (command == "bench") {
      if (argc != 4) {
        Usage(std::cerr);
        return 1;
      }
      RunBench(argv[2], argv[3]);
      return 0;
    }
    if (command == "verify") {
      if (argc != 4) {
        Usage(std::cerr);
        return 1;
      }
      RunVerify(argv[2], argv[3]);
      return 0;
    }

    Usage(std::cerr);
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "xpatch: " << error.what() << '\n';
    return 1;
  }
}
