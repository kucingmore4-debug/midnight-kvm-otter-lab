#include "base/common.h"
#include "platform/platform.h"

#include <android/log.h>
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static const int kMmapFd = -1;
static const int kMmapFdOffset = 0;

static int GetProtectionFromMemoryPermission(MemoryPermission access) {
  int prot = 0;
  if (access & MemoryPermission::kRead)
    prot |= PROT_READ;
  if (access & MemoryPermission::kWrite)
    prot |= PROT_WRITE;
  if (access & MemoryPermission::kExecute)
    prot |= PROT_EXEC;
  return prot;
}

int OSMemory::PageSize() {
  static int size = [] {
    long value = sysconf(_SC_PAGESIZE);
    if (value < 4096 || (value & (value - 1)) != 0)
      return 4096;
    return (int)value;
  }();
  return size;
}

void *OSMemory::Allocate(size_t size, MemoryPermission access) {
  return OSMemory::Allocate(size, access, nullptr);
}

void *OSMemory::Allocate(size_t size, MemoryPermission access, void *fixed_address) {
  int prot = GetProtectionFromMemoryPermission(access);
  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
  if (fixed_address != nullptr) {
#if defined(MAP_FIXED_NOREPLACE)
    flags = flags | MAP_FIXED_NOREPLACE;
#else
    flags = flags | 0x100000; // Linux MAP_FIXED_NOREPLACE; never clobber a mapping.
#endif
  }
  void *result = mmap(fixed_address, size, prot, flags, kMmapFd, kMmapFdOffset);
  if (result == MAP_FAILED)
    return nullptr;
  return result;
}

bool OSMemory::Free(void *address, size_t size) {
  if (!address || size == 0 || reinterpret_cast<uintptr_t>(address) % PageSize() || size % PageSize())
    return false;
  return munmap(address, size) == 0;
}

bool OSMemory::Release(void *address, size_t size) {
  return Free(address, size);
}

bool OSMemory::SetPermission(void *address, size_t size, MemoryPermission access) {
  if (!address || size == 0 || reinterpret_cast<uintptr_t>(address) % PageSize() || size % PageSize())
    return false;
  int prot = GetProtectionFromMemoryPermission(access);
  int ret = mprotect(address, size, prot);
  if (ret) {
    ERROR_LOG("OSMemory::SetPermission: %s", ((const char *)strerror(errno)));
  }
  return ret == 0;
}

void OSPrint::Print(const char *format, ...) {
  va_list args;
  va_start(args, format);
  VPrint(format, args);
  va_end(args);
}

void OSPrint::VPrint(const char *format, va_list args) {
  __android_log_vprint(ANDROID_LOG_INFO, "Dobby", format, args);
}
