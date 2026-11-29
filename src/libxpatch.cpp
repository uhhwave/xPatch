#include "xPatch/libxpatch.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <sstream>
#include <string>

#include "xPatch/DiffEngine.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"
#include "xPatch/RelocPatch.hpp"

namespace {

thread_local std::string lastError;

xpatch::Bytes View(const uint8_t* data, size_t size) {
  if (size == 0) return xpatch::Bytes();
  if (data == nullptr) throw xpatch::PatchError("null buffer with non-zero size");
  return xpatch::Bytes(data, size);
}

int Publish(const std::string& bytes, uint8_t** out, size_t* outSize) {
  if (out == nullptr || outSize == nullptr) {
    lastError = "null output pointer";
    return -1;
  }
  void* buffer = std::malloc(bytes.empty() ? 1 : bytes.size());
  if (buffer == nullptr) {
    lastError = "out of memory";
    return -1;
  }
  if (!bytes.empty()) std::memcpy(buffer, bytes.data(), bytes.size());
  *out = static_cast<uint8_t*>(buffer);
  *outSize = bytes.size();
  return 0;
}

}  // namespace

extern "C" int xpatch_diff_with(const uint8_t* oldData, size_t oldSize, const uint8_t* newData, size_t newSize,
                                const XPatchOptions* options, uint8_t** outPatch, size_t* outSize) {
  try {
    const xpatch::Bytes oldBytes = View(oldData, oldSize);
    const xpatch::Bytes newBytes = View(newData, newSize);
    XPatchOptions defaults{};
    if (options == nullptr) options = &defaults;

    xpatch::DiffEngine::Options engine;
    engine.anchored = options->anchored != 0;
    std::ostringstream output(std::ios::binary);
    if (options->reloc != 0) {
      xpatch::CreateRelocPatch(oldBytes, newBytes, output, engine);
    } else {
      xpatch::DiffEngine(oldBytes, engine).CreatePatch(newBytes, output);
    }
    return Publish(output.str(), outPatch, outSize);
  } catch (const std::exception& error) {
    lastError = error.what();
    return -1;
  }
}

extern "C" int xpatch_diff(const uint8_t* oldData, size_t oldSize, const uint8_t* newData, size_t newSize,
                           uint8_t** outPatch, size_t* outSize) {
  return xpatch_diff_with(oldData, oldSize, newData, newSize, nullptr, outPatch, outSize);
}

extern "C" int xpatch_apply_with(const uint8_t* oldData, size_t oldSize, const uint8_t* patch, size_t patchSize,
                                 const XPatchOptions* options, uint8_t** outNew, size_t* outSize) {
  try {
    const xpatch::Bytes oldBytes = View(oldData, oldSize);
    const xpatch::Bytes patchBytes = View(patch, patchSize);
    XPatchOptions defaults{};
    if (options == nullptr) options = &defaults;

    const xpatch::PatchHeader header = xpatch::ReadPatchHeader(patchBytes);
    const bool reloc = options->reloc != 0 || (header.flags & xpatch::kFlagReloc) != 0;
    const bool fuzzy = options->fuzzy != 0;

    std::ostringstream output(std::ios::binary);
    if (reloc) {
      xpatch::ApplyRelocPatch(oldBytes, patchBytes, output, nullptr, fuzzy);
    } else {
      xpatch::PatchApplier::ApplyOptions apply;
      apply.fuzzy = fuzzy;
      xpatch::PatchApplier::Apply(oldBytes, patchBytes, output, apply);
    }
    return Publish(output.str(), outNew, outSize);
  } catch (const std::exception& error) {
    lastError = error.what();
    return -1;
  }
}

extern "C" int xpatch_apply(const uint8_t* oldData, size_t oldSize, const uint8_t* patch, size_t patchSize,
                            uint8_t** outNew, size_t* outSize) {
  return xpatch_apply_with(oldData, oldSize, patch, patchSize, nullptr, outNew, outSize);
}

extern "C" void xpatch_free(void* buffer) { std::free(buffer); }

extern "C" const char* xpatch_last_error(void) { return lastError.c_str(); }

extern "C" uint32_t xpatch_version(void) { return static_cast<uint32_t>(3u << 16); }
