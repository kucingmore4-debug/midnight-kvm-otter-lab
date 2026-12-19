#pragma once

#include "base/common.h"

enum MemoryPermission {
  kNoAccess,
  kRead = 1,
  kWrite = 2,
  kExecute = 4,
  kReadWrite = kRead | kWrite,
  kReadExecute = kRead | kExecute,
  kReadWriteExecute = kRead | kWrite | kExecute,
};

class OSMemory {
public:
  static int PageSize();

  static void *Allocate(size_t size, MemoryPermission access);

  static void *Allocate(size_t size, MemoryPermission access, void *fixed_addr);

  static bool Free(void *address, size_t size);

  static bool Release(void *address, size_t size);

  static bool SetPermission(void *address, size_t size, MemoryPermission access);
};

class OSPrint {
public:
  static void Print(const char *format, ...);

  static void VPrint(const char *format, va_list args);
};

// Patch live code safely vs concurrent entry; thumb: armeabi-v7a only.
int dobby_patch_live_code(void *address, const uint8_t *buffer, uint32_t buffer_size, bool thumb);
// Initialize a not-yet-published code buffer; no concurrent entry possible.
int dobby_patch_unpublished_code(void *address, const uint8_t *buffer, uint32_t buffer_size);

#ifdef __cplusplus
extern "C" {
#endif

void ClearCache(void *start, void *end);

#ifdef __cplusplus
}
#endif
