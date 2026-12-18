#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM)

#include "base/common.h"

#include "arch/arm/assembler-arm.h"
#include "memory/AssemblerCodeBuilder.h"
#include "routing/ClosureTrampoline.h"
#include "routing/common_bridge_handler.h"

using namespace zz;
using namespace zz::arm;

ClosureTrampoline *GenerateClosureTrampoline(void *carry_data, void *carry_handler, bool leave) {
  (void)leave;
  auto closure_tramp = new ClosureTrampoline(TRAMPOLINE_UNKNOWN, CodeMemBlock{}, carry_data, carry_handler);

  if (!closure_bridge_addr) {
    closure_bridge_init();
  }

  TurboAssembler turbo_assembler_(0);
#define _ turbo_assembler_.

  PseudoLabel entry_label;
  PseudoLabel forward_bridge_label;

  _ Ldr(r12, &entry_label);
  _ Ldr(pc, &forward_bridge_label);
  _ bindLabel(&entry_label);
  _ EmitAddress((uint32_t)(uintptr_t)closure_tramp);
  _ bindLabel(&forward_bridge_label);
  _ EmitAddress((uint32_t)(uintptr_t)closure_bridge_addr);

  closure_tramp->buffer = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
  DEBUG_LOG("[closure trampoline] closure trampoline at %p, size: %d", (void *)closure_tramp->addr(),
            (int)closure_tramp->size());
  debug_hex_log_buffer((uint8_t *)closure_tramp->addr(), closure_tramp->size());
  return closure_tramp;
}

#endif
