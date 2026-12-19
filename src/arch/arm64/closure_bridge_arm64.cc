#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM64)

#include "base/common.h"

#include "routing/Trampoline.h"
#include "routing/common_bridge_handler.h"

extern "C" void closure_bridge_asm();

void closure_bridge_init() {
  __FUNC_CALL_TRACE__();
  closure_bridge_addr = (asm_func_t)closure_bridge_asm;
  features::strip_code_pointer(closure_bridge_addr);
}

#endif
