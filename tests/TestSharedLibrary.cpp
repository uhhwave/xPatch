#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "xPatch/libxpatch.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

void* OpenLibrary() {
#ifdef _WIN32
  return reinterpret_cast<void*>(LoadLibraryA(XPATCH_SHARED_PATH));
#else
  return dlopen(XPATCH_SHARED_PATH, RTLD_NOW);
#endif
}

void* Symbol(void* library, const char* name) {
#ifdef _WIN32
  return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
  return dlsym(library, name);
#endif
}

void CloseLibrary(void* library) {
#ifdef _WIN32
  FreeLibrary(static_cast<HMODULE>(library));
#else
  dlclose(library);
#endif
}

using DiffWith = int (*)(const uint8_t*, size_t, const uint8_t*, size_t, const XPatchOptions*, uint8_t**, size_t*);
using ApplyWith = int (*)(const uint8_t*, size_t, const uint8_t*, size_t, const XPatchOptions*, uint8_t**, size_t*);
using FreeFn = void (*)(void*);
using VersionFn = uint32_t (*)();

}  // namespace

TEST(SharedLibraryTest, RoundTripThroughDynamicLoad) {
  void* library = OpenLibrary();
  ASSERT_NE(library, nullptr) << "cannot load " << XPATCH_SHARED_PATH;

  auto diff = reinterpret_cast<DiffWith>(Symbol(library, "xpatch_diff_with"));
  auto apply = reinterpret_cast<ApplyWith>(Symbol(library, "xpatch_apply_with"));
  auto freeBuffer = reinterpret_cast<FreeFn>(Symbol(library, "xpatch_free"));
  auto version = reinterpret_cast<VersionFn>(Symbol(library, "xpatch_version"));
  ASSERT_NE(diff, nullptr);
  ASSERT_NE(apply, nullptr);
  ASSERT_NE(freeBuffer, nullptr);
  ASSERT_NE(version, nullptr);
  EXPECT_EQ(version(), 0x00030000u);

  std::vector<uint8_t> oldData(1024);
  for (size_t i = 0; i < oldData.size(); ++i) oldData[i] = static_cast<uint8_t>(i * 31);
  std::vector<uint8_t> newData = oldData;
  newData[400] = 0x7F;

  uint8_t* patch = nullptr;
  size_t patchSize = 0;
  ASSERT_EQ(diff(oldData.data(), oldData.size(), newData.data(), newData.size(), nullptr, &patch, &patchSize), 0);

  uint8_t* output = nullptr;
  size_t outputSize = 0;
  ASSERT_EQ(apply(oldData.data(), oldData.size(), patch, patchSize, nullptr, &output, &outputSize), 0);
  EXPECT_EQ(std::vector<uint8_t>(output, output + outputSize), newData);

  freeBuffer(patch);
  freeBuffer(output);
  CloseLibrary(library);
}
