#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_X64)

#include "base/common.h"
#include "platform/platform.h"

#include "memory/MemoryAllocator.h"
#include "routing/Interceptor.h"
#include "routing/ClosureTrampoline.h"
#include "routing/common_bridge_handler.h"

extern "C" void closure_trampoline_asm();
extern "C" void closure_trampoline_asm_end();

ClosureTrampoline *GenerateClosureTrampoline(void *carry_data, void *carry_handler, bool leave) {
  auto closure_tramp = new ClosureTrampoline(CLOSEURE_TRAMPOLINE_X64, CodeMemBlock{}, carry_data, carry_handler);

  if (!closure_bridge_addr) {
    closure_bridge_init();
  }

  auto closure_trampoline_asm_end_addr = (addr_t)closure_trampoline_asm_end;
  auto closure_trampoline_asm_addr = (addr_t)closure_trampoline_asm;

  auto tramp_size = closure_trampoline_asm_end_addr - closure_trampoline_asm_addr;
  uint8_t tramp_buf[64] = {0};
  uint32_t prefix = 0;
  if (leave) {
    // Dummy return slot: leave entry has no caller slot on the stack.
    tramp_buf[0] = 0x6a;
    tramp_buf[1] = 0x00;
    prefix = 2;
    tramp_size += prefix;
  }
  memcpy(tramp_buf + prefix, (void *)closure_trampoline_asm_addr, tramp_size - prefix);
  const uint32_t closure_tramp_off = prefix + 6 + 6;
  const uint32_t closure_bridge_addr_off = closure_tramp_off + 8;
  *(addr_t *)(tramp_buf + closure_tramp_off) = (addr_t)closure_tramp;
  *(addr_t *)(tramp_buf + closure_bridge_addr_off) = (addr_t)closure_bridge_addr;
  auto tramp_block = gMemoryAllocator.allocExecBlock(tramp_size);
  dobby_patch_unpublished_code((void *)tramp_block.addr(), tramp_buf, tramp_size);
  closure_tramp->buffer = tramp_block;
  DEBUG_LOG("closure trampoline addr: %p, size: %d", closure_tramp->addr(), closure_tramp->size());
  debug_hex_log_buffer((uint8_t *)closure_tramp->addr(), closure_tramp->size());
  return closure_tramp;
}

#endif
