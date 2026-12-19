#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_X64)

#include "base/common.h"
#include "platform/platform.h"

#include "arch/x86/InstructionRelocationX86Shared.h"
#include "arch/x86/x86_insn_decode.h"
#include "memory/NearMemoryAllocator.h"
#include "routing/Interceptor.h"

inline void codegen_x64_jmp_absolute_addr(CodeMemBuffer *buffer, addr_t target) {
  buffer->Emit<int8_t>(0xFF);
  buffer->Emit<int8_t>(0x25);
  buffer->Emit<int32_t>(0x00);
  buffer->Emit<int64_t>(target);
}

static bool in_patch_range(addr_t dst, addr_t origin_start, uint32_t patch_size) {
  return dst >= origin_start && dst < origin_start + patch_size;
}

static bool rip_fallback(CodeMemBuffer *code_buffer, uint8_t *buffer_cursor, x86_insn_decode_t &insn, addr_t dst) {
#define __ code_buffer->
  if (insn.prefix & (INSN_PREFIX_FS | INSN_PREFIX_GS | INSN_PREFIX_ES | INSN_PREFIX_CS | INSN_PREFIX_SS |
                     INSN_PREFIX_DS))
    return false;
  if (!insn.two_byte && insn.primary_opcode == 0x8f)
    return false;
  if (!insn.two_byte && insn.primary_opcode == 0xff && insn.modrm.reg >= 2)
    return false;
  // reg field is a GPR only for G[bvdz]; Gx/Gm are xmm/mm, else extension
  bool reg_is_gpr = false;
  for (int i = 0; i < 2; i++) {
    char code = insn.insn_spec.operands[i].code;
    char type = insn.insn_spec.operands[i].type;
    if (code == 'G' && (type == 'b' || type == 'v' || type == 'd' || type == 'z'))
      reg_is_gpr = true;
  }
  if (reg_is_gpr && insn.operands[0].reg == 4)
    return false;
  if (insn.displacement_offset == 0)
    return false;
  uint32_t tail_off = insn.displacement_offset + 4;
  if (insn.immediate_offset) {
    if (insn.immediate_offset < tail_off)
      return false;
    tail_off = insn.immediate_offset;
  } else if (insn.length != tail_off) {
    return false;
  }
  int scratch = (reg_is_gpr && insn.operands[0].reg == 11) ? 10 : 11;
  __ Emit<int8_t>(0x41);
  __ Emit<int8_t>(scratch == 11 ? 0x53 : 0x52);
  __ Emit<int8_t>(0x49);
  __ Emit<int8_t>(scratch == 11 ? 0xbb : 0xba);
  __ Emit<int64_t>(dst);
  uint32_t opcode_len = insn.two_byte ? ((insn.primary_opcode == 0x38 || insn.primary_opcode == 0x3a) ? 3 : 2) : 1;
  uint32_t modrm_off = insn.displacement_offset - 1;
  uint32_t opcode_off = modrm_off - opcode_len;
  uint32_t rex_off = opcode_off;
  bool has_rex = rex_off > 0 && buffer_cursor[rex_off - 1] >= 0x40 && buffer_cursor[rex_off - 1] <= 0x4f;
  if (has_rex)
    rex_off--;
  __ EmitBuffer(buffer_cursor, rex_off);
  __ Emit<int8_t>(has_rex ? (buffer_cursor[rex_off] | 0x01) : 0x41);
  __ EmitBuffer(buffer_cursor + opcode_off, opcode_len);
  __ Emit<int8_t>((insn.modrm.byte & 0x38) | (scratch & 7));
  if (insn.immediate_offset)
    __ EmitBuffer(buffer_cursor + insn.immediate_offset, insn.length - insn.immediate_offset);
  __ Emit<int8_t>(0x41);
  __ Emit<int8_t>(scratch == 11 ? 0x5b : 0x5a);
  return true;
#undef __
}

int GenRelocateSingleX86Insn(addr_t curr_orig_ip, addr_t curr_relo_ip, uint8_t *buffer_cursor,
                             zz::AssemblerBase *assembler, CodeMemBuffer *code_buffer, x86_insn_decode_t &insn,
                             int8_t mode, addr_t origin_start, uint32_t patch_size) {
#define __ code_buffer->
  (void)assembler;
  (void)curr_relo_ip;

  uint32_t scan = 0;
  while (scan < 15) {
    uint8_t c = buffer_cursor[scan];
    if (c == 0xf0 || c == 0xf2 || c == 0xf3 || c == 0x2e || c == 0x36 || c == 0x3e || c == 0x26 || c == 0x64 ||
        c == 0x65 || c == 0x66 || c == 0x67 || (c >= 0x40 && c <= 0x4f)) {
      scan++;
      continue;
    }
    break;
  }
  uint8_t first_opcode = buffer_cursor[scan];
  if (scan == 0 && first_opcode == 0xc5 &&
      ((buffer_cursor[1] == 0xf8 && buffer_cursor[2] == 0x77) ||
       (buffer_cursor[1] == 0xfc && buffer_cursor[2] == 0x77))) {
    insn.length = 3;
    __ EmitBuffer(buffer_cursor, 3);
    return 0;
  }
  if (first_opcode == 0xc4 || first_opcode == 0xc5 || first_opcode == 0x62)
    return -1;

  x86_options_t conf = {0};
  conf.mode = mode;
  x86_insn_decode(&insn, buffer_cursor, &conf);
  if (insn.length == 0 || insn.length > 15)
    return -1;
  if (insn.insn_spec.name && strcmp(insn.insn_spec.name, "bad") == 0)
    return -1;

  addr_t next_orig_ip = curr_orig_ip + insn.length;
  uint8_t op = insn.primary_opcode;
  bool control_prefix_bad = (insn.prefix & (INSN_PREFIX_OPERAND_SIZE | INSN_PREFIX_REPNE | INSN_PREFIX_REPE)) != 0;
  bool addr_prefix = (insn.prefix & INSN_PREFIX_ADDRESS_SIZE) != 0;

  if (!insn.two_byte && op >= 0x70 && op <= 0x7f) {
    if (control_prefix_bad || addr_prefix)
      return -1;
    addr_t dst = next_orig_ip + (int8_t)insn.immediate;
    if (in_patch_range(dst, origin_start, patch_size))
      return -1;
    __ Emit<int8_t>(op);
    __ Emit<int8_t>(2);
    __ Emit<int8_t>(0xeb);
    __ Emit<int8_t>(14);
    codegen_x64_jmp_absolute_addr(code_buffer, dst);
  } else if (insn.two_byte && op >= 0x80 && op <= 0x8f) {
    if (control_prefix_bad || addr_prefix)
      return -1;
    addr_t dst = next_orig_ip + (int32_t)insn.immediate;
    if (in_patch_range(dst, origin_start, patch_size))
      return -1;
    __ Emit<int8_t>(0x0f);
    __ Emit<int8_t>(op ^ 1);
    __ Emit<int32_t>(14);
    codegen_x64_jmp_absolute_addr(code_buffer, dst);
  } else if (!insn.two_byte && op >= 0xe0 && op <= 0xe3) {
    if (control_prefix_bad)
      return -1;
    addr_t dst = next_orig_ip + (int8_t)insn.immediate;
    if (in_patch_range(dst, origin_start, patch_size))
      return -1;
    if (op == 0xe3) {
      if (addr_prefix)
        __ Emit<int8_t>(0x67);
      __ Emit<int8_t>(0xe3);
      __ Emit<int8_t>(2);
      __ Emit<int8_t>(0xeb);
      __ Emit<int8_t>(14);
      codegen_x64_jmp_absolute_addr(code_buffer, dst);
    } else {
      if (addr_prefix) {
        __ Emit<int8_t>(0x67);
        __ Emit<int8_t>(0x8d);
      } else {
        __ Emit<int8_t>(0x48);
        __ Emit<int8_t>(0x8d);
      }
      __ Emit<int8_t>(0x49);
      __ Emit<int8_t>(0xff);
      if (addr_prefix)
        __ Emit<int8_t>(0x67);
      __ Emit<int8_t>(0xe3);
      if (op == 0xe2) {
        __ Emit<int8_t>(14);
        codegen_x64_jmp_absolute_addr(code_buffer, dst);
      } else {
        __ Emit<int8_t>(18);
        __ Emit<int8_t>(op == 0xe1 ? 0x74 : 0x75);
        __ Emit<int8_t>(2);
        __ Emit<int8_t>(0xeb);
        __ Emit<int8_t>(14);
        codegen_x64_jmp_absolute_addr(code_buffer, dst);
      }
    }
  } else if (!insn.two_byte && (op == 0xeb || op == 0xe8 || op == 0xe9)) {
    if (control_prefix_bad || addr_prefix)
      return -1;
    int32_t offset = op == 0xeb ? (int8_t)insn.immediate : (int32_t)insn.immediate;
    addr_t dst = next_orig_ip + offset;
    if (in_patch_range(dst, origin_start, patch_size))
      return -1;
    if (op == 0xe8) {
      __ Emit<int8_t>(0xff);
      __ Emit<int8_t>(0x15);
      __ Emit<int32_t>(2);
      __ Emit<int8_t>(0xeb);
      __ Emit<int8_t>(8);
      __ Emit<int64_t>(dst);
    } else {
      codegen_x64_jmp_absolute_addr(code_buffer, dst);
    }
  } else if (mode == 64 && (insn.flags & X86_INSN_DECODE_FLAG_IP_RELATIVE) &&
             (insn.operands[1].mem.base == RIP)) {
    if (addr_prefix)
      return -1;
    int32_t orig_disp = (int32_t)insn.operands[1].mem.disp;
    addr_t dst = next_orig_ip + orig_disp;
    if (in_patch_range(dst, origin_start, patch_size))
      return -1;

    bool stub_done = false;
    uint32_t jmp_near_range = (uint32_t)2 * 1024 * 1024 * 1024;
    auto blk = gNearMemoryAllocator.allocNearCodeBlock(insn.length + 6 + 8, dst, jmp_near_range);
    addr_t stub_addr = blk.addr();
    if (stub_addr) {
      int64_t new_disp = (int64_t)dst - (int64_t)(stub_addr + insn.length);
      if (new_disp >= INT32_MIN && new_disp <= INT32_MAX && insn.displacement_offset &&
          insn.displacement_offset + 4 <= insn.length) {
        auto stub_buffer = CodeMemBuffer();
        stub_buffer.EmitBuffer(buffer_cursor, insn.displacement_offset);
        stub_buffer.Emit<int32_t>((int32_t)new_disp);
        uint32_t tail = insn.displacement_offset + 4;
        if (tail < insn.length)
          stub_buffer.EmitBuffer(buffer_cursor + tail, insn.length - tail);
        addr_t relo_next_ip = curr_relo_ip + 14;
        codegen_x64_jmp_absolute_addr(&stub_buffer, relo_next_ip);
        if (dobby_patch_unpublished_code((void *)stub_addr, stub_buffer.buffer, stub_buffer.buffer_size) == 0) {
          stub_done = true;
          dobby_track_near_block(blk);
        }
      }
      if (!stub_done)
        gNearMemoryAllocator.freeNearBlock(blk, true);
    }
    if (stub_done) {
      codegen_x64_jmp_absolute_addr(code_buffer, stub_addr);
    } else if (!rip_fallback(code_buffer, buffer_cursor, insn, dst)) {
      return -1;
    }
  } else if (!insn.two_byte &&
             (op == 0x06 || op == 0x07 || op == 0x0e || op == 0x16 || op == 0x17 || op == 0x1e || op == 0x27 ||
              op == 0x2f || op == 0x37 || op == 0x3f || op == 0x60 || op == 0x61 || op == 0x82 || op == 0x9a ||
              op == 0xce || op == 0xd4 || op == 0xd5 || op == 0xd6 || op == 0xea)) {
    return -1;
  } else {
    __ EmitBuffer(buffer_cursor, insn.length);
  }
  return 0;
#undef __
}

void GenRelocateCodeX86Shared(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch) {
  int expected_relocated_mem_size = 32;
x86_try_again:
  if (!relocated->addr()) {
    auto blk = gMemoryAllocator.allocExecBlock(expected_relocated_mem_size);
    auto relocated_mem = blk.addr();
    if (relocated_mem == 0) {
      relocated->reset(0, 0);
      return;
    }
    relocated->reset((addr_t)relocated_mem, expected_relocated_mem_size);
  }

  int ret = GenRelocateCodeFixed(buffer, origin, relocated, branch);
  if (ret == -2) {
    gMemoryAllocator.freeMemBlock(*relocated, true);
    relocated->reset(0, 0);
    return;
  }
  if (ret != 0) {
    const int step_size = 16;
    expected_relocated_mem_size += step_size;
    if (expected_relocated_mem_size > 4096) {
      gMemoryAllocator.freeMemBlock(*relocated, true);
      relocated->reset(0, 0);
      return;
    }
    gMemoryAllocator.freeMemBlock(*relocated, true);
    relocated->reset(0, 0);
    goto x86_try_again;
  }
}

#endif
