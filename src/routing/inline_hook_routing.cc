#include "base/common.h"
#include "platform/android_compat.h"
#include "routing/InlineHookRouting.h"
#include "routing/Interceptor.h"

PUBLIC int DobbyHook(void *address, void *fake_func, void **out_origin_func) {
  __FUNC_CALL_TRACE__();
  if (!address || !fake_func) {
    ERROR_LOG("address is 0x0");
    return -1;
  }
  RoutingLock lock;
  features::strip_code_pointer(address);
  features::strip_code_pointer(fake_func);
  addr_t target = (addr_t)address;
  features::arm_thumb_fix_addr(target);

  DEBUG_LOG("----- [DobbyHook: %p] -----", address);

  if (gInterceptor.find(target)) {
    ERROR_LOG("%p already been hooked.", address);
    return -1;
  }

  compat::SavedProts saved;
  if (!compat::make_target_readable((void *)target, 64, &saved)) {
    ERROR_LOG("target page is not readable.");
    return -1;
  }

  auto entry = new Interceptor::Entry((addr_t)address);
  entry->fake_func_addr = (addr_t)fake_func;
  auto routing = new InlineHookRouting(entry, (addr_t)fake_func);
  entry->routing = routing;
  routing->BuildRouting();
  if (routing->error) {
    ERROR_LOG("build routing error.");
    compat::restore_prots(&saved);
    return -1;
  }

  if (out_origin_func) {
    *out_origin_func = (void *)entry->relocated.addr();
    features::strip_code_pointer(*out_origin_func);
  }
  gInterceptor.add(entry);
  routing->Active();
  bool restore_ok = compat::restore_prots(&saved);
  if (routing->error || !restore_ok) {
    gInterceptor.remove(target);
    ERROR_LOG("active routing error.");
    return -1;
  }
  return 0;
}
