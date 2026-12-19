#include "base/common.h"
#include "memory/NearMemoryAllocator.h"
#include "platform/ProcessRuntime.h"
#include "platform/platform.h"
#include "routing/Interceptor.h"

#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

dobby_alloc_near_code_callback_t custom_alloc_near_code_handler = nullptr;

static pthread_mutex_t allocator_mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

void dobby_allocator_lock() {
  pthread_mutex_lock(&allocator_mutex);
}

void dobby_allocator_unlock() {
  pthread_mutex_unlock(&allocator_mutex);
}

void dobby_set_relocation_owner(Interceptor::Entry *) {
}

void dobby_track_near_block(MemBlock) {
}

int OSMemory::PageSize() {
  return 4096;
}

void *OSMemory::Allocate(size_t size, MemoryPermission, void *fixed_address) {
  static uintptr_t next_hint = 0x20000000;
  void *hint = fixed_address ? fixed_address : (void *)next_hint;
  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
  if (fixed_address) {
#if defined(MAP_FIXED_NOREPLACE)
    flags |= MAP_FIXED_NOREPLACE;
#endif
  }
  void *result = mmap(hint, size, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
  if (result == MAP_FAILED)
    return nullptr;
  if (!fixed_address)
    next_hint = ((uintptr_t)result + size + 0xffff) & ~(uintptr_t)0xffff;
  return result;
}

void *OSMemory::Allocate(size_t size, MemoryPermission access) {
  return Allocate(size, access, nullptr);
}

bool OSMemory::Free(void *address, size_t size) {
  return address && munmap(address, size) == 0;
}

bool OSMemory::Release(void *address, size_t size) {
  return Free(address, size);
}

bool OSMemory::SetPermission(void *address, size_t size, MemoryPermission) {
  return address && mprotect(address, size, PROT_READ | PROT_WRITE | PROT_EXEC) == 0;
}

void OSPrint::Print(const char *, ...) {
}

void OSPrint::VPrint(const char *, va_list) {
}

int dobby_patch_unpublished_code(void *address, const uint8_t *buffer, uint32_t buffer_size) {
  if (!address || !buffer)
    return -1;
  memcpy(address, buffer, buffer_size);
  __builtin___clear_cache((char *)address, (char *)address + buffer_size);
  return 0;
}

extern "C" void ClearCache(void *start, void *end) {
  __builtin___clear_cache((char *)start, (char *)end);
}

stl::vector<MemRegion> ProcessRuntime::getMemoryLayout() {
  return {};
}

stl::vector<RuntimeModule> ProcessRuntime::getModuleMap() {
  return {};
}

RuntimeModule ProcessRuntime::getModule(const char *) {
  return RuntimeModule{0};
}
