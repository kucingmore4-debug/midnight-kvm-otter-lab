#include "base/common.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/Interceptor.h"
#include "routing/InterceptRouting.h"
#include "routing/NearBranchTrampoline.h"

#include <pthread.h>
#include <stdint.h>

bool g_enable_near_trampoline = false;
dobby_alloc_near_code_callback_t custom_alloc_near_code_handler = nullptr;

static pthread_mutex_t routing_mutex;
static pthread_mutex_t allocator_mutex;
static pthread_once_t mutex_once = PTHREAD_ONCE_INIT;

static void init_mutexes() {
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&routing_mutex, &attr);
  pthread_mutex_init(&allocator_mutex, &attr);
  pthread_mutexattr_destroy(&attr);
}

__attribute__((constructor)) static void ctor() {
  DEBUG_LOG("================================");
  DEBUG_LOG("Dobby");
  DEBUG_LOG("dobby in debug log mode, disable with cmake flag \"-DDOBBY_DEBUG=OFF\"");
  DEBUG_LOG("================================");
}

void dobby_routing_lock() {
  pthread_once(&mutex_once, init_mutexes);
  pthread_mutex_lock(&routing_mutex);
}

void dobby_routing_unlock() {
  pthread_mutex_unlock(&routing_mutex);
}

void dobby_allocator_lock() {
  pthread_once(&mutex_once, init_mutexes);
  pthread_mutex_lock(&allocator_mutex);
}

void dobby_allocator_unlock() {
  pthread_mutex_unlock(&allocator_mutex);
}

static Interceptor::Entry *g_relocation_owner = nullptr;
static stl::vector<Interceptor::Entry *> g_retired_entries;

void dobby_set_relocation_owner(Interceptor::Entry *entry) {
  g_relocation_owner = entry;
}

void dobby_track_near_block(MemBlock block) {
  if (g_relocation_owner && block.addr())
    g_relocation_owner->extra_near_blocks.push_back(block);
}

void dobby_release_entry(Interceptor::Entry *entry) {
  if (!entry)
    return;
  if (entry->routing) {
    entry->routing->ReleaseResources();
    delete entry->routing;
    entry->routing = nullptr;
  }
  for (auto block : entry->extra_near_blocks)
    gNearMemoryAllocator.freeNearBlock(block, true);
  entry->extra_near_blocks.clear();
  if (entry->relocated.addr()) {
    MemBlock relocated = entry->relocated;
#if defined(__arm__)
    relocated.reset(relocated.addr() & ~(addr_t)1, relocated.size);
#endif
    gMemoryAllocator.freeMemBlock(relocated, true);
    entry->relocated.reset(0, 0);
  }
  if (entry->origin_code_) {
    operator delete(entry->origin_code_);
    entry->origin_code_ = nullptr;
  }
  delete entry;
}

void dobby_retire_entry(Interceptor::Entry *entry) {
  if (!entry)
    return;
  // Quarantine bounds reuse while stale origin pointers may still run.
  g_retired_entries.push_back(entry);
  while (g_retired_entries.size() > 1024) {
    auto *oldest = g_retired_entries[0];
    g_retired_entries.erase(g_retired_entries.begin());
    dobby_release_entry(oldest);
  }
}

PUBLIC int DobbyDestroy(void *address) {
  __FUNC_CALL_TRACE__();
  if (!address) {
    ERROR_LOG("address is 0x0");
    return -1;
  }
  RoutingLock lock;
  features::strip_code_pointer(address);
  addr_t target = (addr_t)address;
  features::arm_thumb_fix_addr(target);
  auto entry = gInterceptor.find(target);
  if (!entry)
    return -1;
  gInterceptor.remove(target);
  int ret = entry->restore_orig_code();
  dobby_retire_entry(entry);
  return ret;
}

PUBLIC void dobby_set_near_trampoline(bool enable) {
  RoutingLock lock;
  g_enable_near_trampoline = enable;
}

PUBLIC void dobby_register_alloc_near_code_callback(dobby_alloc_near_code_callback_t handler) {
  RoutingLock lock;
  features::strip_code_pointer(handler);
  custom_alloc_near_code_handler = handler;
}

PUBLIC void dobby_set_options(bool enable_near_trampoline, dobby_alloc_near_code_callback_t alloc_near_code_callback) {
  dobby_set_near_trampoline(enable_near_trampoline);
  dobby_register_alloc_near_code_callback(alloc_near_code_callback);
}
