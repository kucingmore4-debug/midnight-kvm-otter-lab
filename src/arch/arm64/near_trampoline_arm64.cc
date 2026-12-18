#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM64)

#include "base/common.h"

#include "arch/arm64/assembler-arm64.h"
#include "arch/arm64/codegen-arm64.h"
#include "memory/AssemblerCodeBuilder.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/Trampoline.h"

using namespace zz::arm64;

#undef assert
#define assert(x)                                                                                                      \
  if (!(x)) {                                                                                                          \
    *(int *)0x41414141 = 0;                                                                                            \
  }

#define ARM64_B_XXX_RANGE ((1ull << 25) << 2)

static Trampoline *GenerateFastForwardTrampoline(addr_t src, addr_t dst) {
  __FUNC_CALL_TRACE__();
  DEBUG_LOG("fast forward trampoline: %p -> %p", src, dst);

  TurboAssembler turbo_assembler_;
#undef _
#define _ turbo_assembler_. // NOLINT: clang-tidy

  auto forward_tramp_insns_needed = 5 * 4;
  MemBlock blk;
  if (!custom_alloc_near_code_handler)
    blk = gNearMemoryAllocator.allocNearCodeBlockHint(forward_tramp_insns_needed, src, ARM64_B_XXX_RANGE);
  if (!blk.addr())
    blk = gNearMemoryAllocator.allocNearCodeBlock(forward_tramp_insns_needed, src, ARM64_B_XXX_RANGE);
  if (!blk.addr() || blk.addr() % 4 != 0 ||
      llabs((long long)blk.addr() - (long long)src) >= (long long)ARM64_B_XXX_RANGE) {
    ERROR_LOG("search near code block failed");
    return nullptr;
  }

  _ Emit(0xd503245f); // bti c
  _ ldr(TMP_REG_0, 8);
  _ br(TMP_REG_0);
  _ EmitInt64((uint64_t)dst);

  turbo_assembler_.fixed_addr = blk.addr();
  auto forward_tramp_block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
  if (!forward_tramp_block.addr()) {
    ERROR_LOG("write forward trampoline failed");
    return nullptr;
  }
  auto forward_tramp = new Trampoline(FORWARD_TRAMPOLINE_ARM64, forward_tramp_block);
  DEBUG_LOG("[forward trampoline] trampoline addr: %p, size: %d", forward_tramp->addr(), forward_tramp->size());
  debug_hex_log_buffer((uint8_t *)forward_tramp->addr(), forward_tramp->size());
  return forward_tramp;
}

Trampoline *GenerateNearTrampolineBuffer(addr_t src, addr_t dst) {
  __FUNC_CALL_TRACE__();
  DEBUG_LOG("near trampoline: %p -> %p", src, dst);

  TurboAssembler turbo_assembler_(src);
#undef _
#define _ turbo_assembler_. // NOLINT: clang-tidy

  int tramp_type = 0;
  Trampoline *forward_tramp = nullptr;
  _ Emit(0xd503245f);
  if (llabs((long long)dst - (long long)src) < ARM64_B_XXX_RANGE) {
    tramp_type = TRAMPOLINE_ARM64_B_XXX;
    DEBUG_LOG("[near trampoline] use [b, #label]");
    _ b(dst - (src + 4));
  } else {
    tramp_type = TRAMPOLINE_ARM64_B_XXX_AND_FORWARD_TRAMP;
    DEBUG_LOG("[near trampoline] use [b, #label] and forward trampoline");
    forward_tramp = GenerateFastForwardTrampoline(src, dst);
    if (!forward_tramp)
      return nullptr;
    _ b(forward_tramp->addr() - (src + 4));
  }

  auto tramp_buffer = turbo_assembler_.code_buffer();
  auto tramp_block = tramp_buffer->dup();
  auto tramp = new Trampoline(tramp_type, tramp_block, forward_tramp);
  DEBUG_LOG("[near trampoline] trampoline addr: %p(temp), %p(real), size: %d", tramp->addr(), src, tramp->size());
  debug_hex_log_buffer((uint8_t *)tramp->addr(), tramp->size());
  return tramp;
}

size_t SmallPatchSize() {
  return 4;
}

size_t ShortFunctionLimit(addr_t addr) {
  addr &= ~(addr_t)1;
  if (addr % 4)
    return 0;
  for (size_t off = 0; off <= 16; off += 4) {
    uint32_t insn = *(uint32_t *)(addr + off);
    if ((insn & 0x7c000000) == 0x14000000) {
      int64_t imm = (int32_t)(insn << 6) >> 4;
      int64_t target = (int64_t)off + imm;
      if (target > 20 && target <= 256)
        return 0;
      return off + 4;
    }
    bool terminator = (insn & 0xfffffc1f) == 0xd65f0000 ||
                      (insn & 0xfffffc1f) == 0xd61f0000 ||
                      (insn & 0xfffffc00) == 0xd61f0800 ||
                      insn == 0xd65f0bff || insn == 0xd65f0fff ||
                      insn == 0xd69f03e0 || insn == 0xd6bf03e0;
    if (terminator) {
      size_t limit = off + 4;
      while (limit <= 16 && *(uint32_t *)(addr + limit) == 0xd503201f)
        limit += 4;
      return limit > 20 ? 0 : limit;
    }
  }
  return 0;
}

Trampoline *GenerateSmallTrampolineBuffer(addr_t src, addr_t dst, size_t limit) {
  if (limit >= 8)
    return GenerateNearTrampolineBuffer(src, dst);
  TurboAssembler turbo_assembler_(src);
#undef _
#define _ turbo_assembler_.
  Trampoline *forward_tramp = nullptr;
  if (llabs((long long)dst - (long long)src) < ARM64_B_XXX_RANGE) {
    _ b(dst - src);
  } else {
    forward_tramp = GenerateFastForwardTrampoline(src, dst);
    if (!forward_tramp)
      return nullptr;
    _ b(forward_tramp->addr() - src);
  }
  auto tramp_block = turbo_assembler_.code_buffer()->dup();
  return new Trampoline(TRAMPOLINE_ARM64_B_XXX, tramp_block, forward_tramp);
}

#endif
