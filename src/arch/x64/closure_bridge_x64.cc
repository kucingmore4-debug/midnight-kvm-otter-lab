#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_X64)

#include "base/common.h"

#include "routing/common_bridge_handler.h"

extern "C" void closure_bridge_asm();

void closure_bridge_init() {
  __FUNC_CALL_TRACE__();
  (void)&common_closure_bridge_handler; // keep the handler symbol emitted for the bridge asm
  closure_bridge_addr = (asm_func_t)closure_bridge_asm;
}

#endif
