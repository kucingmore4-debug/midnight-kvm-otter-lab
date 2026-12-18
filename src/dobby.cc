#include "base/common.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/Interceptor.h"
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
  entry->restore_orig_code();
  return 0;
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
