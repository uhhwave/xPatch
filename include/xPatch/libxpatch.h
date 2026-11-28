#ifndef LIBXPATCH_H
#define LIBXPATCH_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#ifdef XPATCH_BUILD_SHARED
#define XPATCH_API __declspec(dllexport)
#elif defined(XPATCH_USE_SHARED)
#define XPATCH_API __declspec(dllimport)
#else
#define XPATCH_API
#endif
#elif defined(XPATCH_BUILD_SHARED) || defined(XPATCH_USE_SHARED)
#define XPATCH_API __attribute__((visibility("default")))
#else
#define XPATCH_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct XPatchOptions {
  int reloc;     /* fold x86-64 relative operands */
  int anchored;  /* emit context signatures with COPY ops */
  int fuzzy;     /* relocate COPY ops by signature at apply time */
} XPatchOptions;

/* All functions return 0 on success and -1 on failure.
   Output buffers are allocated with xpatch's allocator and must be released
   with xpatch_free(). Error text lives in thread-local storage and stays valid
   until the next xpatch call on the same thread. */
XPATCH_API int xpatch_diff(const uint8_t* oldData, size_t oldSize, const uint8_t* newData, size_t newSize,
                           uint8_t** outPatch, size_t* outSize);
XPATCH_API int xpatch_diff_with(const uint8_t* oldData, size_t oldSize, const uint8_t* newData, size_t newSize,
                                const XPatchOptions* options, uint8_t** outPatch, size_t* outSize);
XPATCH_API int xpatch_apply(const uint8_t* oldData, size_t oldSize, const uint8_t* patch, size_t patchSize,
                            uint8_t** outNew, size_t* outSize);
XPATCH_API int xpatch_apply_with(const uint8_t* oldData, size_t oldSize, const uint8_t* patch, size_t patchSize,
                                 const XPatchOptions* options, uint8_t** outNew, size_t* outSize);

XPATCH_API void xpatch_free(void* buffer);
XPATCH_API const char* xpatch_last_error(void);
XPATCH_API uint32_t xpatch_version(void);  /* encoded as (major << 16) | minor */

#ifdef __cplusplus
}
#endif

#endif
