#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_X64)

#include "base/common.h"

#include "arch/x64/assembler-x64.h"
#include "arch/x86/x86_insn_decode.h"
#include "arch/x64/codegen-x64.h"
#include "memory/AssemblerCodeBuilder.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/InterceptRouting.h"
#include "routing/Trampoline.h"

using namespace zz::x64;

static addr_t allocate_indirect_stub(addr_t jmp_insn_addr) {
  uint32_t jmp_near_range = (uint32_t)2 * 1024 * 1024 * 1024;
  auto blk = gNearMemoryAllocator.allocNearDataBlock(sizeof(void *), jmp_insn_addr, jmp_near_range);
  auto stub_addr = blk.start();
  if (stub_addr == 0) {
    ERROR_LOG("Not found near forward stub");
    return 0;
  }

  DEBUG_LOG("forward stub: %p, offset: %lld", stub_addr, stub_addr - jmp_insn_addr);
  return stub_addr;
}

Trampoline *GenerateNormalTrampolineBuffer(addr_t from, addr_t to) {
  __FUNC_CALL_TRACE__();
  TurboAssembler turbo_assembler_(from);
#undef _
#define _ turbo_assembler_.

  auto jump_near_next_insn_addr = from + 6;
  addr_t forward_stub = allocate_indirect_stub(jump_near_next_insn_addr);
  if (forward_stub == 0)
    return nullptr;

  *(addr_t *)forward_stub = to;

  CodeGen codegen(&turbo_assembler_);
  codegen.JmpNearIndirect((addr_t)forward_stub);

  auto tramp_buffer = turbo_assembler_.code_buffer();
  auto tramp_block = tramp_buffer->dup();
  auto tramp = new Trampoline(TRAMPOLINE_X64_JMP, tramp_block);
  DEBUG_LOG("[trampoline] trampoline addr: %p(temp), %p(real), size: %d", tramp->addr(), from, tramp->size());
  debug_hex_log_buffer((uint8_t *)tramp->addr(), tramp->size());
  return tramp;
}

Trampoline *GenerateNearTrampolineBuffer(addr_t src, addr_t dst) {
  DEBUG_LOG("x64 near branch trampoline enable default");
  return nullptr;
}

size_t SmallPatchSize() {
  return 5;
}

size_t ShortFunctionLimit(addr_t addr) {
  size_t off = 0;
  while (off < 6) {
    x86_insn_decode_t insn = {};
    x86_options_t conf = {};
    conf.mode = 64;
    x86_insn_decode(&insn, (uint8_t *)(addr + off), &conf);
    if (insn.length == 0)
      return 0;
    uint8_t op = insn.primary_opcode;
    if (!insn.two_byte && (op == 0xeb || op == 0xe9)) {
      int64_t disp = op == 0xeb ? (int8_t)insn.immediate : (int32_t)insn.immediate;
      int64_t target = (int64_t)off + insn.length + disp;
      if (target > 6 && target <= 256)
        return 0;
      return off + insn.length < 6 ? off + insn.length : 0;
    }
    bool terminator = !insn.two_byte &&
                      (op == 0xc3 || op == 0xc2 || op == 0xcc || (op == 0xff && insn.modrm.reg == 4));
    if (terminator) {
      size_t limit = off + insn.length;
      while (limit < 6) {
        uint8_t pad = *(uint8_t *)(addr + limit);
        if (pad != 0x90 && pad != 0xcc)
          break;
        limit++;
      }
      return limit < 6 ? limit : 0;
    }
    off += insn.length;
  }
  return 0;
}

Trampoline *GenerateSmallTrampolineBuffer(addr_t src, addr_t dst, size_t limit) {
  (void)limit;
  const int64_t range = 0x7f000000LL;
  TurboAssembler turbo_assembler_(src);
  Trampoline *forward = nullptr;
  int64_t direct = (int64_t)dst - (int64_t)(src + 5);
  if (direct >= -range && direct < range) {
    turbo_assembler_.jmp(Immediate((int)direct));
  } else {
    MemBlock blk;
    if (!custom_alloc_near_code_handler)
      blk = gNearMemoryAllocator.allocNearCodeBlockHint(14, src, (size_t)range);
    if (!blk.addr())
      blk = gNearMemoryAllocator.allocNearCodeBlock(14, src, (size_t)range);
    if (!blk.addr() || llabs((long long)blk.addr() - (long long)src) >= range)
      return nullptr;
    TurboAssembler stub_assembler_(blk.addr());
    CodeGen codegen(&stub_assembler_);
    codegen.JmpNearIndirect(blk.addr() + 6);
    stub_assembler_.code_buffer()->Emit<int64_t>((int64_t)dst);
    stub_assembler_.fixed_addr = blk.addr();
    auto block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&stub_assembler_);
    if (!block.addr())
      return nullptr;
    forward = new Trampoline(TRAMPOLINE_X64_JMP, block);
    turbo_assembler_.jmp(Immediate((int)((int64_t)forward->addr() - (int64_t)(src + 5))));
  }
  return new Trampoline(TRAMPOLINE_X64_JMP, turbo_assembler_.code_buffer()->dup(), forward);
}

#endif
