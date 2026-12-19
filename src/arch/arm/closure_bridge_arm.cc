#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM)

#include "base/common.h"

#include "arch/arm/assembler-arm.h"
#include "memory/AssemblerCodeBuilder.h"
#include "routing/common_bridge_handler.h"

using namespace zz;
using namespace zz::arm;

// Bridge frame must match the frozen DobbyRegisterContext layout.
static_assert(offsetof(DobbyRegisterContext, general) == 16, "r0 offset");
static_assert(offsetof(DobbyRegisterContext, lr) == 68, "lr offset");
static_assert(offsetof(DobbyRegisterContext, cpsr) == 72, "cpsr offset");
static_assert(offsetof(DobbyRegisterContext, fpscr) == 76, "fpscr offset");
static_assert(offsetof(DobbyRegisterContext, is_leave) == 80, "is_leave offset");
static_assert(offsetof(DobbyRegisterContext, want_leave) == 84, "want_leave offset");
static_assert(offsetof(DobbyRegisterContext, floating) == 88, "floating offset");
static_assert(sizeof(DobbyRegisterContext) == 344, "context size");

extern "C" __attribute__((weak)) unsigned long getauxval(unsigned long);

void closure_bridge_init() {
  __FUNC_CALL_TRACE__();
  if (closure_bridge_addr)
    return;

  bool has_neon = getauxval && (getauxval(16) & (1ul << 12)) != 0;

  TurboAssembler turbo_assembler_(0);
#define _ turbo_assembler_.
  auto emit = [&](uint32_t insn) { _ EmitARMInst(insn); };

  emit(0xe24ddf56); // sub sp, sp, #344
  _ str(r0, MemOperand(sp, 16));
  _ str(r1, MemOperand(sp, 20));
  _ str(r2, MemOperand(sp, 24));
  _ str(r3, MemOperand(sp, 28));
  _ str(r4, MemOperand(sp, 32));
  _ str(r5, MemOperand(sp, 36));
  _ str(r6, MemOperand(sp, 40));
  _ str(r7, MemOperand(sp, 44));
  _ str(r8, MemOperand(sp, 48));
  _ str(r9, MemOperand(sp, 52));
  _ str(r10, MemOperand(sp, 56));
  _ str(r11, MemOperand(sp, 60));
  _ str(r12, MemOperand(sp, 64));
  _ str(lr, MemOperand(sp, 68));

  emit(0xe28dcf56); // add r12, sp, #344
  _ str(r12, MemOperand(sp, 12));
  emit(0xe10fc000);
  _ str(r12, MemOperand(sp, 72));
  emit(0xeef1ca10);
  _ str(r12, MemOperand(sp, 76));
  emit(0xe28dc058); // add r12, sp, #88 (floating)
  emit(0xec8c0b20);
  if (has_neon) {
    emit(0xe28dc0d8); // add r12, sp, #216 (d16)
    emit(0xeccc0b20);
  } else {
    emit(0xe3a0c000);
    for (int off = 216; off < 344; off += 4)
      _ str(r12, MemOperand(sp, off));
  }

  _ mov(r0, Operand(sp));
  _ ldr(r1, MemOperand(sp, 64));
  _ CallFunction(ExternalReference((void *)common_closure_bridge_handler));

  emit(0xe28dc058); // add r12, sp, #88 (floating)
  emit(0xec9c0b20);
  if (has_neon) {
    emit(0xe28dc0d8); // add r12, sp, #216 (d16)
    emit(0xecdc0b20);
  }
  _ ldr(r12, MemOperand(sp, 76));
  emit(0xeee1ca10);
  _ ldr(r12, MemOperand(sp, 72));
  emit(0xe20cc33e);
  _ str(r12, MemOperand(sp, 0));
  _ ldr(r12, MemOperand(sp, 72));
  emit(0xe20cc80f);
  _ mov(lr, Operand(r12));
  _ ldr(r12, MemOperand(sp, 0));
  emit(0xe18cc00e);
  emit(0xe12cf00c);

  _ ldr(r0, MemOperand(sp, 16));
  _ ldr(r1, MemOperand(sp, 20));
  _ ldr(r2, MemOperand(sp, 24));
  _ ldr(r3, MemOperand(sp, 28));
  _ ldr(r4, MemOperand(sp, 32));
  _ ldr(r5, MemOperand(sp, 36));
  _ ldr(r6, MemOperand(sp, 40));
  _ ldr(r7, MemOperand(sp, 44));
  _ ldr(r8, MemOperand(sp, 48));
  _ ldr(r9, MemOperand(sp, 52));
  _ ldr(r10, MemOperand(sp, 56));
  _ ldr(r11, MemOperand(sp, 60));
  _ ldr(r12, MemOperand(sp, 64));
  _ ldr(lr, MemOperand(sp, 68));

  emit(0xe28ddf56); // add sp, sp, #344
  _ mov(pc, Operand(r12));

  auto code_block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
  closure_bridge_addr = (asm_func_t)code_block.addr();

  DEBUG_LOG("[closure bridge] closure bridge at %p", closure_bridge_addr);
}

#endif
