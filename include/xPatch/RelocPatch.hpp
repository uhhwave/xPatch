#pragma once

// Relocation-aware patch creation and application. The patch itself is an
// ordinary v2 patch; its ops operate on canonicalised executable bytes and the
// header carries kFlagReloc so the applier knows to fold displacements back.

#include <ostream>
#include <sstream>
#include <string>
#include <vector>

#include "xPatch/CodeFolding.hpp"
#include "xPatch/DiffEngine.hpp"
#include "xPatch/PatchApplier.hpp"
#include "xPatch/PatchFormat.hpp"

namespace xpatch {

inline PatchHeader ReadPatchHeader(Bytes patch) {
  Reader reader(patch);
  return ReadHeader(reader);
}

inline void CreateRelocPatch(Bytes oldRaw, Bytes newRaw, std::ostream& out,
                             DiffEngine::Options options = {}) {
  const std::vector<uint8_t> oldCanonical = CanonicalizeCode(oldRaw);
  const std::vector<uint8_t> newCanonical = CanonicalizeCode(newRaw);

  PatchHeader header;
  header.oldSize = oldRaw.size();
  header.newSize = newRaw.size();
  header.oldHash = Hash64(oldRaw);
  header.newHash = Hash64(newRaw);
  header.flags = kFlagReloc;

  DiffEngine(oldCanonical, options).CreatePatch(newCanonical, out, header);
}

inline void ApplyRelocPatch(Bytes oldRaw, Bytes patch, std::ostream& out, std::ostream* undoOut = nullptr,
                            bool fuzzy = false) {
  const PatchHeader header = ReadPatchHeader(patch);
  if ((header.flags & kFlagReloc) == 0) throw PatchError("patch is not relocation-aware");
  if (header.oldSize != oldRaw.size()) throw PatchError("old file size mismatch");
  if (Hash64(oldRaw) != header.oldHash)
    throw PatchError("old file checksum mismatch: this patch is for a different version");

  const std::vector<uint8_t> oldCanonical = CanonicalizeCode(oldRaw);
  std::ostringstream buffer(std::ios::in | std::ios::out | std::ios::binary);
  PatchApplier::ApplyOptions options;
  options.verifyOldHash = false;
  options.verifyNewHash = false;
  options.fuzzy = fuzzy;
  PatchApplier::Apply(oldCanonical, patch, buffer, options);

  const std::string bytes = buffer.str();
  std::vector<uint8_t> newCanonical(bytes.begin(), bytes.end());
  DecanonicalizeCode(newCanonical);

  if (newCanonical.size() != header.newSize) throw PatchError("patch output size mismatch");
  if (Hash64(newCanonical) != header.newHash) throw PatchError("patched output checksum mismatch");
  if (undoOut != nullptr)
    DiffEngine(Bytes(newCanonical.data(), newCanonical.size())).CreatePatch(oldRaw, *undoOut);
  out.write(reinterpret_cast<const char*>(newCanonical.data()),
            static_cast<std::streamsize>(newCanonical.size()));
  if (!out) throw PatchError("failed to write patched data");
}

}  // namespace xpatch
