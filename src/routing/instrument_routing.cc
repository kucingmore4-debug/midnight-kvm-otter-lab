#include "base/common.h"
#include "platform/android_compat.h"
#include "routing/InstrumentRouting.h"
#include "routing/Interceptor.h"

PUBLIC int DobbyInstrument(void *address, dobby_instrument_callback_t pre_handler) {
  __FUNC_CALL_TRACE__();
  if (!address) {
    ERROR_LOG("address is 0x0.");
    return -1;
  }
  RoutingLock lock;
  features::strip_code_pointer(address);
  addr_t target = (addr_t)address;
  features::arm_thumb_fix_addr(target);

  DEBUG_LOG("----- [DobbyInstrument: %p] -----", address);

  if (gInterceptor.find(target)) {
    ERROR_LOG("%p already been instrumented.", address);
    return -1;
  }

  compat::SavedProts saved;
  if (!compat::make_target_readable((void *)target, 64, &saved)) {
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
    return -1;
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
