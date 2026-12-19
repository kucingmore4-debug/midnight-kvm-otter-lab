#include "base/common.h"
#include "platform/android_compat.h"
#include "routing/InstrumentRouting.h"
#include "routing/Interceptor.h"

PUBLIC int DobbyInstrument(void *address, dobby_instrument_callback_t pre_handler) {
  __FUNC_CALL_TRACE__();
  if (!address || !pre_handler) {
    ERROR_LOG("address or callback is 0x0.");
    return -1;
  }
  RoutingLock lock;
  features::strip_code_pointer(address);
  addr_t target = (addr_t)address;
  features::arm_thumb_fix_addr(target);

#if defined(__aarch64__)
  if ((target & 3) != 0) {
    ERROR_LOG("misaligned arm64 target.");
    return -1;
  }
#endif
  DEBUG_LOG("----- [DobbyInstrument: %p] -----", address);

  if (gInterceptor.overlaps(target)) {
    ERROR_LOG("%p already been instrumented.", address);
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
  entry->pre_handler = pre_handler;
  auto routing = new InstrumentRouting(entry, pre_handler);
  entry->routing = routing;
  routing->BuildRouting();
  if (routing->error) {
    ERROR_LOG("build routing error.");
    compat::restore_prots(&saved);
    dobby_release_entry(entry);
    return -1;
  }

  gInterceptor.add(entry);
  routing->Active();
  bool restore_ok = compat::restore_prots(&saved);
  if (routing->error) {
    gInterceptor.remove(target);
    entry->restore_orig_code();
    dobby_retire_entry(entry);
    ERROR_LOG("active routing error.");
    return -1;
  }
  if (!restore_ok)
    ERROR_LOG("target protection restore failed; instrument remains active.");
  return 0;
}
