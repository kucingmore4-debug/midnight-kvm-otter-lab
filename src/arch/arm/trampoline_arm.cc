#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM)

#include "base/common.h"

#include "arch/arm/assembler-arm.h"
#include "arch/arm/codegen-arm.h"
#include "arch/arm/InstructionRelocationARM.h"
#include "memory/AssemblerCodeBuilder.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/Trampoline.h"

using namespace zz::arm;

static Trampoline *generate_arm_trampoline(addr_t from, addr_t to) {
  TurboAssembler turbo_assembler_(from);

  CodeGen codegen(&turbo_assembler_);
  codegen.LiteralLdrBranch((uint32_t)to);

  auto tramp_block = turbo_assembler_.code_buffer()->dup();
  auto tramp = new Trampoline(TRAMPOLINE_UNKNOWN, tramp_block);
  DEBUG_LOG("[trampoline] trampoline addr: %p(temp), %p(real), size: %d", (void *)tramp->addr(), (void *)from,
            (int)tramp->size());
  debug_hex_log_buffer((uint8_t *)tramp->addr(), tramp->size());
  return tramp;
}

static Trampoline *generate_thumb_trampoline(addr_t from, addr_t to) {
  ThumbTurboAssembler thumb_turbo_assembler_(from);
#define _ thumb_turbo_assembler_.

  _ AlignThumbNop();
  // LDR literal base is Align(PC, 4); at a 2-mod-4 target the literal
  // sits 2 bytes past that base, so imm must be 2, not 0.
  addr_t insn_addr = from + thumb_turbo_assembler_.pc_offset();
  int32_t literal_imm = (int32_t)((insn_addr + 4) - ((insn_addr + 4) & ~(addr_t)3));
  _ t2_ldr(pc, MemOperand(pc, literal_imm));
  _ EmitAddress((uint32_t)to);

  auto tramp_block = thumb_turbo_assembler_.code_buffer()->dup();
  auto tramp = new Trampoline(TRAMPOLINE_UNKNOWN, tramp_block);
  DEBUG_LOG("[trampoline] trampoline addr: %p(temp), %p(real), size: %d", (void *)tramp->addr(), (void *)from,
            (int)tramp->size());
  debug_hex_log_buffer((uint8_t *)tramp->addr(), tramp->size());
  return tramp;
}

static Trampoline *generate_forward_trampoline(addr_t src, addr_t dst, bool thumb, size_t range);

// 8-byte [b, nop] patch: no literal for other threads to read mid-install.
static Trampoline *generate_branch_trampoline(addr_t from, addr_t to) {
  bool thumb = (from & THUMB_ADDRESS_FLAG) != 0;
  addr_t base = from & ~(addr_t)THUMB_ADDRESS_FLAG;
  Trampoline *forward = nullptr;
  if (thumb) {
    const int64_t range = 1 << 24;
    ThumbTurboAssembler assembler_(base);
    int64_t direct = (int64_t)(to & ~(addr_t)1) - (int64_t)(base + 4);
    if ((to & 1) && direct >= -range && direct < range) {
      assembler_.t2_b((uint32_t)direct);
    } else {
      forward = generate_forward_trampoline(base, to, true, (size_t)range);
      if (!forward)
        return nullptr;
      assembler_.t2_b((uint32_t)((int64_t)forward->addr() - (int64_t)(base + 4)));
    }
    assembler_.t1_nop();
    assembler_.t1_nop();
    return new Trampoline(TRAMPOLINE_UNKNOWN, assembler_.code_buffer()->dup(), forward);
  }
  const int64_t range = 1 << 25;
  TurboAssembler assembler_(base);
  int64_t direct = (int64_t)to - (int64_t)(base + 8);
  if (!(to & 1) && direct >= -range && direct < range) {
    assembler_.b((int)direct);
  } else {
    forward = generate_forward_trampoline(base, to, false, (size_t)range);
    if (!forward)
      return nullptr;
    assembler_.b((int)((int64_t)forward->addr() - (int64_t)(base + 8)));
  }
  assembler_.EmitAddress(0xe320f000);
  return new Trampoline(TRAMPOLINE_UNKNOWN, assembler_.code_buffer()->dup(), forward);
}

Trampoline *GenerateNormalTrampolineBuffer(addr_t from, addr_t to) {
  __FUNC_CALL_TRACE__();
  // ldr-literal fallback: near alloc failed, or thumb at 2 mod 4 (non-atomic).
  addr_t base = from & ~(addr_t)THUMB_ADDRESS_FLAG;
  if (!(from & THUMB_ADDRESS_FLAG) || base % 4 == 0) {
    if (auto *tramp = generate_branch_trampoline(from, to))
      return tramp;
  }
  if (from & THUMB_ADDRESS_FLAG) {
    return generate_thumb_trampoline(from - THUMB_ADDRESS_FLAG, to);
  }
  return generate_arm_trampoline(from, to);
}

Trampoline *GenerateNearTrampolineBuffer(addr_t src, addr_t dst) {
  return nullptr;
}

size_t SmallPatchSize() {
  return 4;
}

static bool arm_terminator(uint32_t insn) {
  if ((insn >> 28) != 0xe)
    return false;
  return (insn & 0x0ffffff0) == 0x012fff10 ||
         (insn & 0x0ffff000) == 0x01a0f000 ||
         ((insn & 0x0e100000) == 0x08100000 && (insn & 0x8000)) ||
         (insn & 0x0c10f000) == 0x0410f000 ||
         (insn & 0x0ff0f000) == 0x0250f000;
}

static bool thumb32_terminator(uint16_t h, uint16_t h2) {
  if ((h & 0xfe50) == 0xe810 && (h2 & 0x8000))
    return true;
  if ((h & 0xff70) == 0xf850 && (h2 & 0xf000) == 0xf000)
    return true;
  return false;
}

size_t ShortFunctionLimit(addr_t addr) {
  if (addr & THUMB_ADDRESS_FLAG) {
    addr_t base = addr & ~(addr_t)THUMB_ADDRESS_FLAG;
    size_t window = (base & 2) ? 10 : 8;
    size_t off = 0;
    while (off < window) {
      uint16_t h = *(uint16_t *)(base + off);
      if ((h & 0xf800) == 0xe800 || (h & 0xf800) == 0xf000 || (h & 0xf800) == 0xf800) {
        uint16_t h2 = *(uint16_t *)(base + off + 2);
        if ((h & 0xf800) == 0xf000 && (h2 & 0xd000) == 0x9000) {
          int32_t sign = (h >> 10) & 1;
          int32_t j1 = (h2 >> 13) & 1, j2 = (h2 >> 11) & 1;
          int32_t imm = (sign << 24) | ((!(j1 ^ sign)) << 23) | ((!(j2 ^ sign)) << 22) |
                        ((h & 0x3ff) << 12) | ((h2 & 0x7ff) << 1);
          if (sign)
            imm -= 1 << 25;
          int64_t target = (int64_t)off + 4 + imm;
          if (target > (int64_t)window && target <= 256)
            return 0;
          return off + 4 < window ? off + 4 : 0;
        }
        if (thumb32_terminator(h, h2))
          return off + 4 < window ? off + 4 : 0;
        off += 4;
        continue;
      }
      if ((h & 0xf800) == 0xe000) {
        int32_t imm = (int32_t)((h & 0x7ff) << 21) >> 20;
        int64_t target = (int64_t)off + 4 + imm;
        if (target > (int64_t)window && target <= 256)
          return 0;
        return off + 2 < window ? off + 2 : 0;
      }
      bool terminator = (h & 0xff80) == 0x4700 ||
                        (h & 0xff00) == 0xbd00 ||
                        (h & 0xff87) == 0x4687;
      if (terminator) {
        size_t limit = off + 2;
        while (limit + 2 <= window && *(uint16_t *)(base + limit) == 0xbf00)
          limit += 2;
        return limit < window ? limit : 0;
      }
      off += 2;
    }
    return 0;
  }
  if (addr % 4)
    return 0;
  uint32_t insn = *(uint32_t *)addr;
  if ((insn >> 28) == 0xe && (insn & 0x0f000000) == 0x0a000000) {
    int64_t imm = (int32_t)(insn << 8) >> 6;
    int64_t target = 8 + imm;
    if (target > 8 && target <= 256)
      return 0;
    return 4;
  }
  if (arm_terminator(insn)) {
    uint32_t next = *(uint32_t *)(addr + 4);
    if (next == 0xe320f000 || next == 0xe1a00000)
      return 0;
    return 4;
  }
  return 0;
}

static Trampoline *generate_forward_trampoline(addr_t src, addr_t dst, bool thumb, size_t range) {
  MemBlock blk;
  if (!custom_alloc_near_code_handler)
    blk = gNearMemoryAllocator.allocNearCodeBlockHint(8, src, range);
  if (!blk.addr())
    blk = gNearMemoryAllocator.allocNearCodeBlock(8, src, range);
  if (!blk.addr() || blk.addr() % 4 != 0 || llabs((long long)blk.addr() - (long long)src) >= (long long)range)
    return nullptr;
  MemBlock block;
  if (thumb) {
    ThumbTurboAssembler assembler_(blk.addr());
    assembler_.t2_ldr(pc, MemOperand(pc, 0));
    assembler_.EmitAddress((uint32_t)dst);
    assembler_.fixed_addr = blk.addr();
    block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&assembler_);
  } else {
    TurboAssembler assembler_(blk.addr());
    CodeGen codegen(&assembler_);
    codegen.LiteralLdrBranch((uint32_t)dst);
    assembler_.fixed_addr = blk.addr();
    block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&assembler_);
  }
  if (!block.addr())
    return nullptr;
  return new Trampoline(TRAMPOLINE_UNKNOWN, block);
}

Trampoline *GenerateSmallTrampolineBuffer(addr_t src, addr_t dst, size_t limit) {
  (void)limit;
  if (src & THUMB_ADDRESS_FLAG) {
    addr_t base = src & ~(addr_t)THUMB_ADDRESS_FLAG;
    const int64_t range = 1 << 24;
    ThumbTurboAssembler assembler_(base);
    Trampoline *forward = nullptr;
    int64_t direct = (int64_t)(dst & ~(addr_t)1) - (int64_t)(base + 4);
    if ((dst & 1) && direct >= -range && direct < range) {
      assembler_.t2_b((uint32_t)direct);
    } else {
      forward = generate_forward_trampoline(base, dst, true, (size_t)range);
      if (!forward)
        return nullptr;
      assembler_.t2_b((uint32_t)((int64_t)forward->addr() - (int64_t)(base + 4)));
    }
    return new Trampoline(TRAMPOLINE_UNKNOWN, assembler_.code_buffer()->dup(), forward);
  }
  const int64_t range = 1 << 25;
  TurboAssembler assembler_(src);
  Trampoline *forward = nullptr;
  int64_t direct = (int64_t)dst - (int64_t)(src + 8);
  if (!(dst & 1) && direct >= -range && direct < range) {
    assembler_.b((int)direct);
  } else {
    forward = generate_forward_trampoline(src, dst, false, (size_t)range);
    if (!forward)
      return nullptr;
    assembler_.b((int)((int64_t)forward->addr() - (int64_t)(src + 8)));
  }
  return new Trampoline(TRAMPOLINE_UNKNOWN, assembler_.code_buffer()->dup(), forward);
}

#endif
