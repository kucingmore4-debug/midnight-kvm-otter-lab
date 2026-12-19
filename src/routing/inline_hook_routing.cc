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
  addr_t fake = (addr_t)fake_func;
  features::arm_thumb_fix_addr(fake);
#if defined(__aarch64__)
  if ((target & 3) != 0 || (fake & 3) != 0) {
    ERROR_LOG("misaligned arm64 target or fake.");
    return -1;
  }
#endif
  if (fake == target) {
    ERROR_LOG("self hook rejected.");
    return -1;
  }

  DEBUG_LOG("----- [DobbyHook: %p] -----", address);

  if (gInterceptor.overlaps(target)) {
    ERROR_LOG("%p already been hooked.", address);
    return -1;
  }

  compat::SavedProts saved;
  bool readable = false;
  const size_t windows[] = {64, 32, 16, 8};
  for (size_t window : windows) {
    if (compat::make_target_readable((void *)target, window, &saved)) {
      readable = true;
      break;
    }
  }
  if (!readable) {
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
    dobby_release_entry(entry);
    return -1;
  }

  if (out_origin_func) {
    *out_origin_func = (void *)entry->relocated.addr();
    features::strip_code_pointer(*out_origin_func);
  }
  gInterceptor.add(entry);
  routing->Active();
  bool restore_ok = compat::restore_prots(&saved);
  if (routing->error) {
    gInterceptor.remove(target);
    entry->restore_orig_code();
    if (out_origin_func)
      *out_origin_func = nullptr;
    dobby_retire_entry(entry);
    ERROR_LOG("active routing error.");
    return -1;
  }
  if (!restore_ok)
    ERROR_LOG("target protection restore failed; hook remains active.");
  return 0;
}
