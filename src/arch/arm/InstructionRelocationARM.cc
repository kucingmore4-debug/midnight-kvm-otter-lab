#include "base/platform_detect_macro.h"

#if defined(TARGET_ARCH_ARM)

#include "base/common.h"

#include "arch/arm/InstructionRelocationARM.h"

#include "arch/arm/registers-arm.h"
#include "arch/arm/assembler-arm.h"
#include "arch/arm/codegen-arm.h"
#include "memory/AssemblerCodeBuilder.h"
#include "routing/InstructionRelocation.h"

using namespace zz;
using namespace zz::arm;

typedef struct {
  uint8_t *buffer;
  uint8_t *buffer_cursor;
  size_t buffer_size;

  addr_t src_vmaddr;

  ExecuteState start_state;
  ExecuteState curr_state;
  bool error;
  uint32_t patch_size;
  int it_remaining = 0;
  bool suppress_align = false;
  ThumbTurboAssembler *curr_assembler;

  stl::unordered_map<addr_t, ExecuteState> execute_state_map;

  stl::unordered_map<off_t, off_t> relocated_offset_map;
} relo_ctx_t;

addr_t relo_cur_src_vmaddr(relo_ctx_t *ctx) {
  int relocated_len = ctx->buffer_cursor - ctx->buffer;
  if (ctx->curr_state == zz::arm::ARMExecuteState) {
    return ctx->src_vmaddr + relocated_len + ARM_PC_OFFSET;
  } else {
    return ctx->src_vmaddr + relocated_len + Thumb_PC_OFFSET;
  }
}

static bool in_patch_range(relo_ctx_t *ctx, addr_t dst) {
  addr_t base = ctx->src_vmaddr;
  return dst >= base && dst < base + ctx->patch_size;
}

static void arm_load_pc(relo_ctx_t *ctx, uint32_t cond) {
  auto label = new RelocDataLabel((addr32_t)relo_cur_src_vmaddr(ctx));
  ctx->curr_assembler->AppendRelocLabel(label);
  ctx->curr_assembler->Ldr(VOLATILE_REGISTER, label, (Condition)cond);
}

static void thumb_load_pc(relo_ctx_t *ctx, addr_t pc_val) {
  auto label = ThumbRelocLabelEntry::withData((addr32_t)pc_val, false);
  ctx->curr_assembler->AppendRelocLabel(label);
  ctx->curr_assembler->T2_Ldr(VOLATILE_REGISTER, label);
}

static bool is_thumb2(uint32_t insn) {
  uint16_t insn1 = insn & 0x0000ffff;
  uint32_t op0 = bits(insn1, 13, 15);
  uint32_t op1 = bits(insn1, 11, 12);

  if (op0 == 0b111 && op1 != 0b00) {
    return true;
  }
  return false;
}

bool check_execute_state_changed(relo_ctx_t *ctx, addr_t insn_addr) {
  for (auto iter = ctx->execute_state_map.begin(); iter != ctx->execute_state_map.end(); ++iter) {
    addr_t execute_state_changed_pc = iter->first;
    if (execute_state_changed_pc == insn_addr) {
      return true;
    }
  }
  return false;
}

static inline int32_t SignExtend(unsigned x, int M, int N) {
  (void)N;
  char sign_bit = bit(x, M - 1);
  unsigned sign_mask = 0 - sign_bit;
  x |= ((sign_mask >> M) << M);
  return (int32_t)x;
}

enum arm_shift_type { arm_shift_lsl, arm_shift_lsr, arm_shift_asr, arm_shift_ror, arm_shift_rrx };

uint32_t arm_shift_c(uint32_t val, uint32_t shift_type, uint32_t shift_count, uint32_t carry_in, uint32_t *carry_out) {
  if (shift_count == 0)
    return val;
  uint32_t r_val;
  uint32_t carry = carry_in;
  (void)carry;
  (void)carry_out;
  switch (shift_type) {
  case arm_shift_lsl: {
    uint64_t shifted = (uint64_t)val << shift_count;
    carry = (uint32_t)((shifted >> 32) & 0x1);
    val = (uint32_t)shifted;
    break;
  }
  case arm_shift_lsr:
    r_val = val;
    r_val = r_val >> (shift_count - 1);
    carry = r_val & 0x1;
    val = (r_val >> 1);
    break;
  case arm_shift_asr:
    r_val = val;
    if (val & 0x80000000) {
      r_val |= 0xFFFFFFFF00000000ULL;
    }
    r_val = r_val >> (shift_count - 1);
    carry = r_val & 0x1;
    val = (r_val >> 1);
    break;
  case arm_shift_ror:
    val = (val >> (shift_count % 32)) | (val << (32 - (shift_count % 32)));
    carry = (val >> 31);
    break;
  case arm_shift_rrx:
    carry = val & 0x1;
    val = (carry_in << 31) | (val >> 1);
    break;
    break;
  }
  return val;
}

uint32_t arm_expand_imm_c(uint32_t imm12) {
  uint32_t unrotated_value = bits(imm12, 0, 7);
  return arm_shift_c(unrotated_value, arm_shift_ror, 2 * bits(imm12, 8, 11), 0, 0);
}

uint32_t A32ExpandImm(uint32_t imm12) {
  return arm_expand_imm_c(imm12);
}

static void ARMRelocateSingleInsn(relo_ctx_t *ctx, int32_t insn) {
  auto turbo_assembler_ = ctx->curr_assembler;
#define _ turbo_assembler_->

  bool is_insn_relocated = false;
  if (ctx->error)
    return;

  uint32_t cond, op0;
  cond = bits(insn, 28, 31);
  op0 = bits(insn, 25, 27);
  if (cond != 0b1111 && op0 == 0b010) {
    uint32_t P, U, o2, W, o1, Rn, Rt, imm12;
    P = bit(insn, 24);
    U = bit(insn, 23);
    W = bit(insn, 21);
    imm12 = bits(insn, 0, 11);
    Rn = bits(insn, 16, 19);
    Rt = bits(insn, 12, 15);
    o1 = bit(insn, 20);
    o2 = bit(insn, 22);
    uint32_t P_W = (P << 1) | W;
    do {
      DEBUG_LOG("%d:relo <ldr_literal> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));
      if (o1 == 1 && o2 == 0 && P_W != 0b01 && Rn == 0b1111) {
        goto load_literal_fix_scheme;
      }
      if (o1 == 1 && o2 == 1 && P_W != 0b01 && Rn == 0b1111) {
        goto load_literal_fix_scheme;
      }
      break;
    load_literal_fix_scheme:
      if (P == 0 || W == 1) {
        ctx->error = true;
        return;
      }
      addr32_t dst_vmaddr = 0;
      if (U == 0b1)
        dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm12;
      else
        dst_vmaddr = relo_cur_src_vmaddr(ctx) - imm12;
      if (in_patch_range(ctx, dst_vmaddr)) {
        ctx->error = true;
        return;
      }
      Register regRt = Register::R(Rt);

      auto label = new RelocDataLabel(dst_vmaddr);
      _ AppendRelocLabel(label);

      if (regRt.code() == pc.code()) {
        _ Ldr(VOLATILE_REGISTER, label, (Condition)cond);
        _ ldr((Condition)cond, regRt, MemOperand(VOLATILE_REGISTER));
      } else if (o2 == 1) {
        _ Ldr(regRt, label, (Condition)cond);
        _ ldrb((Condition)cond, regRt, MemOperand(regRt));
      } else {
        _ Ldr(regRt, label, (Condition)cond);
        _ ldr((Condition)cond, regRt, MemOperand(regRt));
      }

      is_insn_relocated = true;
    } while (0);
  }

  if (cond != 0b1111 && (op0 & 0b110) == 0b000) {
    uint32_t op0;
    op0 = bit(insn, 25);
    if (op0 == 1) {
      uint32_t op0;
      op0 = bits(insn, 23, 24);
      if ((op0 & 0b10) == 0b00) {
        DEBUG_LOG("%d:relo <arm: adr/adrp> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

        uint32_t opc, S, Rn;
        opc = bits(insn, 21, 23);
        S = bit(insn, 20);
        Rn = bits(insn, 16, 19);

        uint32_t dst_vmaddr = -1;
        int Rd = bits(insn, 12, 15);
        int imm12 = bits(insn, 0, 11);
        uint32_t imm = arm_expand_imm_c(imm12);
        if (opc == 0b010 && S == 0b0 && Rn == 0b1111) {
          dst_vmaddr = relo_cur_src_vmaddr(ctx) - imm;
        } else if (opc == 0b100 && S == 0b0 && Rn == 0b1111) {
          dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
        }

        if (dst_vmaddr != (uint32_t)-1) {
          if (in_patch_range(ctx, dst_vmaddr)) {
            ctx->error = true;
            return;
          }
          Register regRd = Register::R(Rd);
          auto dst_label = new RelocDataLabel(dst_vmaddr);
          _ AppendRelocLabel(dst_label);

          _ Ldr(regRd, dst_label, (Condition)cond);

          is_insn_relocated = true;
        }
      }
    }
  }

  if ((op0 & 0b110) == 0b100) {
    uint32_t cond, op0;
    cond = bits(insn, 28, 31);
    op0 = bit(insn, 25);
    if (op0 == 1) {
      DEBUG_LOG("%d:relo <arm: b/bl/blx> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

      uint32_t H = 0, imm24 = 0;
      H = bit(insn, 24);
      imm24 = bits(insn, 0, 23);
      int32_t label = SignExtend(imm24 << 2, 2 + 24, 32);
      uint32_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + label;
      bool branch_link;
      if (cond != 0b1111 && H == 0) {
        branch_link = false;
      } else if (cond != 0b1111 && H == 1) {
        branch_link = true;
      } else if (cond == 0b1111) {
        branch_link = true;
        cond = AL;
        dst_vmaddr += (H << 1);
        dst_vmaddr |= 1;
      } else {
        ctx->error = true;
        return;
      }
      if (in_patch_range(ctx, dst_vmaddr & ~(addr_t)1)) {
        ctx->error = true;
        return;
      }

      if (branch_link)
        _ bl((Condition)cond, 0);
      else
        _ b((Condition)cond, 0);
      _ b(4);
      _ ldr(pc, MemOperand(pc, -4));
      _ EmitAddress(dst_vmaddr);
      _ mov(r8, r8);

      is_insn_relocated = true;
    }
  }

  if (!is_insn_relocated && !ctx->error) {
    uint32_t uinsn = (uint32_t)insn;
    uint32_t cond_field = bits(uinsn, 28, 31);
    auto emit_pc_replaced = [&](uint32_t modified) {
      arm_load_pc(ctx, cond_field == 0xf ? AL : cond_field);
      _ EmitARMInst(modified);
      is_insn_relocated = true;
    };
    auto replace_field = [&](uint32_t value, int lo, int hi, uint32_t field) {
      set_bits(value, lo, hi, field);
      return value;
    };

    if (cond_field != 0xf && bits(uinsn, 26, 27) == 0b01 && bits(uinsn, 16, 19) == 15) {
      uint32_t P = bit(uinsn, 24), W = bit(uinsn, 21), L = bit(uinsn, 20), I = bit(uinsn, 25);
      uint32_t Rt = bits(uinsn, 12, 15);
      if (P == 0 || W == 1 || (L == 0 && (Rt == 12 || Rt == 15)) ||
          (I == 1 && (bits(uinsn, 0, 3) == 12 || bits(uinsn, 0, 3) == 15 ||
                      (bit(uinsn, 4) && (bits(uinsn, 8, 11) == 12 || bits(uinsn, 8, 11) == 15))))) {
        ctx->error = true;
        return;
      }
      emit_pc_replaced(replace_field(uinsn, 16, 19, 12));
    } else if (cond_field != 0xf && bits(uinsn, 25, 27) == 0b000 && bit(uinsn, 7) && bit(uinsn, 4) &&
               bits(uinsn, 5, 6) != 0 && bits(uinsn, 16, 19) == 15) {
      uint32_t P = bit(uinsn, 24), I = bit(uinsn, 22), W = bit(uinsn, 21), L = bit(uinsn, 20);
      uint32_t Rt = bits(uinsn, 12, 15), SH = bits(uinsn, 5, 6);
      bool is_store = (L == 0 && SH != 0b10);
      if (P == 0 || W == 1 || (is_store && (Rt == 12 || Rt == 15 || (SH == 0b11 && Rt == 11))) ||
          (I == 0 && (bits(uinsn, 0, 3) == 12 || bits(uinsn, 0, 3) == 15))) {
        ctx->error = true;
        return;
      }
      emit_pc_replaced(replace_field(uinsn, 16, 19, 12));
    } else if (cond_field != 0xf && bits(uinsn, 25, 27) == 0b100 && bits(uinsn, 16, 19) == 15) {
      ctx->error = true;
      return;
    } else if (bits(uinsn, 25, 27) == 0b110 && bits(uinsn, 16, 19) == 15) {
      if (bit(uinsn, 21) == 1) {
        ctx->error = true;
        return;
      }
      emit_pc_replaced(replace_field(uinsn, 16, 19, 12));
    } else if (cond_field == 0xf && bits(uinsn, 24, 27) == 0b0100 && bits(uinsn, 16, 19) == 15) {
      uint32_t Rm = bits(uinsn, 0, 3);
      if (Rm == 12 || Rm == 13) {
        ctx->error = true;
        return;
      }
      emit_pc_replaced(replace_field(uinsn, 16, 19, 12));
    } else if (cond_field == 0xf && bits(uinsn, 26, 27) == 0b01 && bits(uinsn, 16, 19) == 15) {
      if (bits(uinsn, 20, 27) == 0b01010111) {
      } else if (bits(uinsn, 12, 15) == 15 && bit(uinsn, 20) == 1) {
        if (bit(uinsn, 25) == 1 &&
            (bits(uinsn, 0, 3) == 12 || bits(uinsn, 0, 3) == 15 ||
             (bit(uinsn, 4) && (bits(uinsn, 8, 11) == 12 || bits(uinsn, 8, 11) == 15)))) {
          ctx->error = true;
          return;
        }
        emit_pc_replaced(replace_field(uinsn, 16, 19, 12));
      } else {
        ctx->error = true;
        return;
      }
    } else if (cond_field == 0xf && bits(uinsn, 25, 27) == 0b100 && bits(uinsn, 16, 19) == 15) {
      ctx->error = true;
      return;
    } else if (cond_field == 0xf && bits(uinsn, 25, 27) == 0b011) {
      ctx->error = true;
      return;
    } else if (cond_field != 0xf && bits(uinsn, 23, 27) == 0b00010 && bit(uinsn, 20) == 0 && !bit(uinsn, 7)) {
      if ((uinsn & 0x0ffffff0) == 0x012fff10 && bits(uinsn, 0, 3) == 15) {
        auto label = new RelocDataLabel((addr32_t)relo_cur_src_vmaddr(ctx));
        _ AppendRelocLabel(label);
        _ Ldr(pc, label, (Condition)cond_field);
        is_insn_relocated = true;
      } else if ((uinsn & 0x0ffffff0) == 0x012fff30 && bits(uinsn, 0, 3) == 15) {
        _ bl((Condition)cond_field, 0);
        _ b(4);
        _ ldr(pc, MemOperand(pc, -4));
        _ EmitAddress((uint32_t)relo_cur_src_vmaddr(ctx));
        _ mov(r8, r8);
        is_insn_relocated = true;
      } else if ((uinsn & 0x0fff0ff0) == 0x016f0f10 && bits(uinsn, 0, 3) == 15) {
        emit_pc_replaced(replace_field(uinsn, 0, 3, 12));
      } else if ((uinsn & 0x0f9000f0) == 0x01000050 &&
                 (bits(uinsn, 16, 19) == 15 || bits(uinsn, 0, 3) == 15)) {
        if (bits(uinsn, 16, 19) == 12 || bits(uinsn, 0, 3) == 12) {
          ctx->error = true;
          return;
        }
        uint32_t modified = uinsn;
        if (bits(modified, 16, 19) == 15)
          modified = replace_field(modified, 16, 19, 12);
        if (bits(modified, 0, 3) == 15)
          modified = replace_field(modified, 0, 3, 12);
        emit_pc_replaced(modified);
      } else if ((uinsn & 0x0fb00000) == 0x01200000 && bits(uinsn, 0, 3) == 15) {
        ctx->error = true;
        return;
      }
    } else if (cond_field != 0xf && bits(uinsn, 26, 27) == 0b00 &&
               !(bits(uinsn, 25, 27) == 0b000 && bit(uinsn, 7) && bit(uinsn, 4))) {
      if ((uinsn & 0x0ff00000) == 0x03000000 || (uinsn & 0x0ff00000) == 0x03400000) {
      } else {
        uint32_t opc = bits(uinsn, 21, 24);
        bool rn_source = opc != 0b1101 && opc != 0b1111;
        bool rn_pc = rn_source && bits(uinsn, 16, 19) == 15;
        bool rm_pc = bit(uinsn, 25) == 0 && bits(uinsn, 0, 3) == 15;
        bool rs_pc = bit(uinsn, 25) == 0 && bit(uinsn, 4) && bits(uinsn, 8, 11) == 15;
        if (rn_pc || rm_pc || rs_pc) {
          if ((rn_source && bits(uinsn, 16, 19) == 12) ||
              (bit(uinsn, 25) == 0 && bits(uinsn, 0, 3) == 12) ||
              (bit(uinsn, 25) == 0 && bit(uinsn, 4) && bits(uinsn, 8, 11) == 12)) {
            ctx->error = true;
            return;
          }
          uint32_t modified = uinsn;
          if (rn_pc)
            modified = replace_field(modified, 16, 19, 12);
          if (rm_pc)
            modified = replace_field(modified, 0, 3, 12);
          if (rs_pc)
            modified = replace_field(modified, 8, 11, 12);
          emit_pc_replaced(modified);
        }
      }
    } else if (cond_field != 0xf && bits(uinsn, 25, 27) == 0b000 && bit(uinsn, 7) && bit(uinsn, 4) &&
               bits(uinsn, 5, 6) == 0) {
      if (bits(uinsn, 22, 27) == 0b000000 || bits(uinsn, 22, 27) == 0b000001) {
        uint32_t fields[3] = {(uint32_t)bits(uinsn, 12, 15), (uint32_t)bits(uinsn, 8, 11), (uint32_t)bits(uinsn, 0, 3)};
        if (fields[0] == 15 || fields[1] == 15 || fields[2] == 15) {
          if (fields[0] == 12 || fields[1] == 12 || fields[2] == 12) {
            ctx->error = true;
            return;
          }
          uint32_t modified = uinsn;
          if (fields[0] == 15)
            modified = replace_field(modified, 12, 15, 12);
          if (fields[1] == 15)
            modified = replace_field(modified, 8, 11, 12);
          if (fields[2] == 15)
            modified = replace_field(modified, 0, 3, 12);
          emit_pc_replaced(modified);
        }
      } else if (bits(uinsn, 23, 27) == 0b00001) {
        if (bits(uinsn, 8, 11) == 15 || bits(uinsn, 0, 3) == 15) {
          if (bits(uinsn, 8, 11) == 12 || bits(uinsn, 0, 3) == 12) {
            ctx->error = true;
            return;
          }
          uint32_t modified = uinsn;
          if (bits(modified, 8, 11) == 15)
            modified = replace_field(modified, 8, 11, 12);
          if (bits(modified, 0, 3) == 15)
            modified = replace_field(modified, 0, 3, 12);
          emit_pc_replaced(modified);
        }
      } else if ((bits(uinsn, 23, 27) == 0b00010 && bits(uinsn, 20, 21) == 0) ||
                 bits(uinsn, 23, 27) == 0b00011) {
        if (bits(uinsn, 16, 19) == 15) {
          ctx->error = true;
          return;
        }
        bool is_store = bits(uinsn, 23, 27) == 0b00011 && bit(uinsn, 20) == 0;
        if (bits(uinsn, 16, 19) == 15 || bits(uinsn, 0, 3) == 15) {
          if (bits(uinsn, 0, 3) == 12 || (is_store && bits(uinsn, 0, 3) == 15) ||
              (bits(uinsn, 16, 19) == 12 && bits(uinsn, 0, 3) == 15)) {
            ctx->error = true;
            return;
          }
          uint32_t modified = uinsn;
          if (bits(modified, 16, 19) == 15)
            modified = replace_field(modified, 16, 19, 12);
          if (bits(modified, 0, 3) == 15)
            modified = replace_field(modified, 0, 3, 12);
          emit_pc_replaced(modified);
        }
      }
    }
  }

  if (!is_insn_relocated) {
    _ EmitARMInst(insn);
  }
}

static void Thumb1RelocateSingleInsn(relo_ctx_t *ctx, int16_t insn) {
  auto turbo_assembler_ = ctx->curr_assembler;
#define _ turbo_assembler_->

  bool is_insn_relocated = false;
  if (ctx->error)
    return;
  if ((insn & 0xff00) == 0xbf00 && (insn & 0x000f) != 0) {
    // IT block: relocate verbatim and contiguously, but only when the
    // whole block fits in the patch window and every block instruction
    // is a plain Thumb-1 instruction with no PC-relative operand.
    uint32_t mask = insn & 0x000f;
    int lowest = 0;
    while (lowest < 3 && !(mask & (1u << lowest)))
      lowest++;
    int block_len = 4 - lowest;
    const uint8_t *cursor = ctx->buffer_cursor + Thumb1_INST_LEN;
    // Block may extend past the patch window; origin size grows to
    // cover it, like a split Thumb-2 instruction.
    const uint8_t *end = ctx->buffer + ctx->buffer_size + 8;
    for (int i = 0; i < block_len; i++) {
      if (cursor + Thumb1_INST_LEN > end) {
        ctx->error = true;
        return;
      }
      uint16_t block_insn;
      memcpy(&block_insn, cursor, sizeof(block_insn));
      bool thumb2 = (block_insn & 0xf800) == 0xe800 || (block_insn & 0xf800) == 0xf000 ||
                    (block_insn & 0xf800) == 0xf800;
      bool pc_relative = (block_insn & 0xf800) == 0x4800 || (block_insn & 0xf800) == 0xa000 ||
                         (block_insn & 0xf800) == 0xe000 || (block_insn & 0xf000) == 0xd000 ||
                         (block_insn & 0xf500) == 0xb100 || (block_insn & 0xff00) == 0xbf00 ||
                         ((block_insn & 0xfc00) == 0x4400 && ((block_insn >> 3) & 0xf) == 15);
      if (thumb2 || pc_relative) {
        ctx->error = true;
        return;
      }
      cursor += Thumb1_INST_LEN;
    }
    ctx->it_remaining = block_len;
    _ EmitInt16(insn);
    return;
  }

  if (!ctx->suppress_align)
    _ AlignThumbNop();

  uint32_t op = 0, rt = 0, rm = 0, rn = 0, rd = 0, shift = 0, cond = 0;
  int32_t offset = 0;

  int32_t op0 = 0, op1 = 0;
  op0 = bits(insn, 10, 15);
  if (op0 == 0b010001) {
    op0 = bits(insn, 8, 9);
    if (op0 != 0b11) {
      int rs = bits(insn, 3, 6);
      if (rs == 15) {
        DEBUG_LOG("%d:relo <thumb1: add/sub/cmp/mov of pc> at %p", ctx->relocated_offset_map.size(),
                  relo_cur_src_vmaddr(ctx));

        thumb1_inst_t rewrite_inst = insn;
        set_bits(rewrite_inst, 3, 6, VOLATILE_REGISTER.code());

        auto label = ThumbRelocLabelEntry::withData(relo_cur_src_vmaddr(ctx), false);
        _ AppendRelocLabel(label);

        _ T2_Ldr(VOLATILE_REGISTER, label);
        _ EmitInt16(rewrite_inst);

        is_insn_relocated = true;
      }
    }

    if (op0 == 0b11) {
      int32_t L = bit(insn, 7);
      rm = bits(insn, 3, 6);
      if (L == 0b0) {
        if (rm == pc.code()) {
          DEBUG_LOG("%d:relo <thumb1: bx pc> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

          addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx);
          auto label = ThumbRelocLabelEntry::withData(dst_vmaddr, true);
          _ AppendRelocLabel(label);

          _ T2_Ldr(pc, label);

          ctx->execute_state_map[dst_vmaddr] = ARMExecuteState;

          is_insn_relocated = true;
        }
      }
      if (L == 0b1) {
        if (rm == pc.code()) {
          DEBUG_LOG("%d:relo <thumb1: blx pc> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

          addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx);
          auto label = ThumbRelocLabelEntry::withData(dst_vmaddr, true);
          _ AppendRelocLabel(label);

          _ t2_bl(4);
          _ t2_b(4);           _ T2_Ldr(pc, label);

          ctx->execute_state_map[dst_vmaddr] = ARMExecuteState;

          is_insn_relocated = true;
        }
      }
    }
  }
  if ((insn & 0xf800) == 0x4800) {
    DEBUG_LOG("%d:relo <thumb1: ldr literal> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

    uint32_t imm8 = bits(insn, 0, 7);
    uint32_t imm = imm8 << 2;
    addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
    dst_vmaddr = ALIGN_FLOOR(dst_vmaddr, 4);
    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }
    rt = bits(insn, 8, 10);

    auto label = ThumbRelocLabelEntry::withData(dst_vmaddr, false);
    _ AppendRelocLabel(label);

    _ T2_Ldr(Register::R(rt), label);
    _ t2_ldr(Register::R(rt), MemOperand(Register::R(rt), 0));

    is_insn_relocated = true;
  }
  if ((insn & 0xf800) == 0xa000) {
    DEBUG_LOG("%d:relo <thumb1: adr> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

    rd = bits(insn, 8, 10);
    uint32_t imm8 = bits(insn, 0, 7);
    int32_t imm32 = imm8 << 2;
    addr_t dst_vmaddr = ALIGN_FLOOR(relo_cur_src_vmaddr(ctx), 4) + imm32;
    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }

    auto label = ThumbRelocLabelEntry::withData(dst_vmaddr, false);
    _ AppendRelocLabel(label);

    _ T2_Ldr(Register::R(rd), label);

    is_insn_relocated = true;
  }
  if ((insn & 0xf000) == 0xd000 && bits(insn, 8, 11) < 0b1110) {
    DEBUG_LOG("%d:relo <thumb1: b.cond> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

    uint16_t cond = bits(insn, 8, 11);
    uint32_t imm8 = bits(insn, 0, 7);
    int32_t imm = SignExtend(imm8 << 1, 8 + 1, 32);
    addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }
    dst_vmaddr |= 1;

    auto label = ThumbRelocLabelEntry::withData(dst_vmaddr, true);
    _ AppendRelocLabel(label);

    thumb1_inst_t b_cond_insn = 0xd000;
    set_bits(b_cond_insn, 8, 11, cond);
    _ EmitInt16(b_cond_insn | (4 >> 1));
    _ t1_nop();
    _ t2_b(4);
    _ T2_Ldr(pc, label);

    is_insn_relocated = true;
  }
  if ((insn & 0xf500) == 0xb100) {
    DEBUG_LOG("%d:relo <thumb1: cbz/cbnz> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

    uint32_t imm5 = bits(insn, 3, 7);
    uint32_t i = bit(insn, 9);
    uint32_t imm = (i << 6) | (imm5 << 1);
    addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }

    rn = bits(insn, 0, 2);

    auto label = ThumbRelocLabelEntry::withData(dst_vmaddr + 1, true);
    _ AppendRelocLabel(label);

    imm5 = bits(0x4, 1, 5);
    set_bits(insn, 3, 7, imm5);
    i = bit(0x4, 6);
    set_bit(insn, 9, i);
    _ EmitInt16(insn);
    _ t1_nop();
    _ t2_b(4);
    _ T2_Ldr(pc, label);

    is_insn_relocated = true;
  }

  if ((insn & 0xf800) == 0xe000) {
    DEBUG_LOG("%d:relo <thumb1: b> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

    uint32_t imm11 = bits(insn, 0, 10);
    int32_t imm = SignExtend(imm11 << 1, 11 + 1, 32);
    addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }

    auto label = ThumbRelocLabelEntry::withData(dst_vmaddr + 1, true);
    _ AppendRelocLabel(label);

    _ T2_Ldr(pc, label);

    is_insn_relocated = true;
  }

  if (!is_insn_relocated) {
    _ EmitInt16(insn);
  }
}

static void Thumb2RelocateSingleInsn(relo_ctx_t *ctx, thumb1_inst_t insn1, thumb1_inst_t insn2) {
  auto turbo_assembler_ = ctx->curr_assembler;
#define _ turbo_assembler_->

  bool is_insn_relocated = false;
  if (ctx->error)
    return;

  if (!ctx->suppress_align)
    _ AlignThumbNop();
  if ((insn1 & 0xf800) == 0xf000 && (insn2 & 0x8000) == 0x8000) {
    uint32_t op1 = 0, op3 = 0;
    op1 = bits(insn1, 6, 9);
    op3 = bits(insn2, 12, 14);
    if (((op1 & 0b1110) != 0b1110) && ((op3 & 0b101) == 0b000)) {
      DEBUG_LOG("%d:relo <thumb2: b.cond> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

      uint32_t S = bit(insn1, 10);
      uint32_t J1 = bit(insn2, 13);
      uint32_t J2 = bit(insn2, 11);
      uint32_t imm6 = bits(insn1, 0, 5);
      uint32_t imm11 = bits(insn2, 0, 10);

      int32_t imm =
          SignExtend((S << 20) | (J2 << 19) | (J1 << 18) | (imm6 << 12) | (imm11 << 1), 1 + 1 + 1 + 6 + 11 + 1, 32);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
      if (in_patch_range(ctx, dst_vmaddr)) {
        ctx->error = true;
        return;
      }
      dst_vmaddr |= 1;

      uint32_t cond = bits(insn1, 6, 9);
      thumb1_inst_t b_cond_insn = 0xd000;
      set_bits(b_cond_insn, 8, 11, cond);
      _ EmitInt16(b_cond_insn | (4 >> 1));
      _ t1_nop();
      _ t2_b(8);
      _ t2_ldr(pc, MemOperand(pc, 0));
      _ EmitAddress(dst_vmaddr);

      is_insn_relocated = true;
    }
    if ((op3 & 0b101) == 0b001) {
      DEBUG_LOG("%d:relo <thumb2: b> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

      uint32_t S = bit(insn1, 10);
      uint32_t J1 = bit(insn2, 13);
      uint32_t J2 = bit(insn2, 11);
      uint32_t imm10 = bits(insn1, 0, 9);
      uint32_t imm11 = bits(insn2, 0, 10);
      uint32_t i1 = !(J1 ^ S);
      uint32_t i2 = !(J2 ^ S);

      int32_t imm =
          SignExtend((S << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1), 1 + 1 + 1 + 10 + 11 + 1, 32);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
      if (in_patch_range(ctx, dst_vmaddr)) {
        ctx->error = true;
        return;
      }
      dst_vmaddr |= 1;

      _ t2_ldr(pc, MemOperand(pc, 0));
      _ EmitAddress(dst_vmaddr);

      is_insn_relocated = true;
    }
    if ((op3 & 0b101) == 0b101) {
      DEBUG_LOG("%d:relo <thumb2: bl> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

      uint32_t S = bit(insn1, 10);
      uint32_t J1 = bit(insn2, 13);
      uint32_t J2 = bit(insn2, 11);
      uint32_t i1 = !(J1 ^ S);
      uint32_t i2 = !(J2 ^ S);
      uint32_t imm11 = bits(insn2, 0, 10);
      uint32_t imm10 = bits(insn1, 0, 9);
      int32_t imm =
          SignExtend((S << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1), 1 + 1 + 1 + 10 + 11 + 1, 32);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx) + imm;
      if (in_patch_range(ctx, dst_vmaddr)) {
        ctx->error = true;
        return;
      }
      dst_vmaddr |= 1;

      _ t2_bl(4);
      _ t2_b(8);
      _ t2_ldr(pc, MemOperand(pc, 0));
      _ EmitAddress(dst_vmaddr);

      is_insn_relocated = true;
    }
    if ((op3 & 0b101) == 0b100) {
      DEBUG_LOG("%d:relo <thumb2: blx> at %p", ctx->relocated_offset_map.size(), relo_cur_src_vmaddr(ctx));

      uint32_t S = bit(insn1, 10);
      uint32_t J1 = bit(insn2, 13);
      uint32_t J2 = bit(insn2, 11);
      uint32_t i1 = !(J1 ^ S);
      uint32_t i2 = !(J2 ^ S);
      uint32_t imm10h = bits(insn1, 0, 9);
      uint32_t imm10l = bits(insn2, 1, 10);
      int32_t imm =
          SignExtend((S << 24) | (i1 << 23) | (i2 << 22) | (imm10h << 12) | (imm10l << 2), 1 + 1 + 1 + 10 + 10 + 1, 32);
      addr_t dst_vmaddr = relo_cur_src_vmaddr(ctx);
      dst_vmaddr = ALIGN_FLOOR(dst_vmaddr, 4);
      dst_vmaddr += imm;
      if (in_patch_range(ctx, dst_vmaddr)) {
        ctx->error = true;
        return;
      }

      _ t2_bl(4);
      _ t2_b(8);
      _ t2_ldr(pc, MemOperand(pc, 0));
      _ EmitAddress(dst_vmaddr);

      is_insn_relocated = true;
    }
  }
  if ((insn1 & (0xfa10)) == 0xf200 & (insn2 & 0x8000) == 0) {
    uint32_t op0 = 0, op1 = 0;
    op0 = bit(insn1, 8);
    op1 = bits(insn2, 5, 6);

    if (op0 == 0 && (op1 & 0b10) == 0b00) {
      int o1 = bit(insn1, 7);
      int o2 = bit(insn1, 5);
      int rn = bits(insn1, 0, 3);

      if (((o1 == 0 && o2 == 0) || (o1 == 1 && o2 == 1)) && rn == 0b1111) {
        uint32_t i = bit(insn1, 10);
        uint32_t imm3 = bits(insn2, 12, 14);
        uint32_t imm8 = bits(insn2, 0, 7);
        uint32_t rd = bits(insn2, 8, 11);
        uint32_t imm = (i << 11) | (imm3 << 8) | imm8;

        addr_t dst_vmaddr = 0;
        if (o1 == 0 && o2 == 0) {
          dst_vmaddr = ALIGN_FLOOR(relo_cur_src_vmaddr(ctx), 4) + imm;
        } else if (o1 == 1 && o2 == 1) {
          dst_vmaddr = ALIGN_FLOOR(relo_cur_src_vmaddr(ctx), 4) - imm;
        } else {
          ctx->error = true;
          return;
        }
        if (in_patch_range(ctx, dst_vmaddr)) {
          ctx->error = true;
          return;
        }

        _ t2_ldr(Register::R(rd), MemOperand(pc, 4));
        _ t2_b(4);
        _ EmitAddress(dst_vmaddr);

        is_insn_relocated = true;
      }
    }
  }
  if ((insn1 & 0xff7f) == 0xf85f) {
    uint32_t U = bit(insn1, 7);
    uint32_t imm12 = bits(insn2, 0, 11);
    uint16_t rt = bits(insn2, 12, 15);

    uint32_t imm = imm12;

    addr_t dst_vmaddr = 0;
    if (U == 1) {
      dst_vmaddr = ALIGN_FLOOR(relo_cur_src_vmaddr(ctx), 4) + imm;
    } else {
      dst_vmaddr = ALIGN_FLOOR(relo_cur_src_vmaddr(ctx), 4) - imm;
    }

    if (in_patch_range(ctx, dst_vmaddr)) {
      ctx->error = true;
      return;
    }
    Register regRt = Register::R(rt);

    if (rt == 15) {
      _ t2_ldr(VOLATILE_REGISTER, MemOperand(pc, 8));
      _ t2_ldr(pc, MemOperand(VOLATILE_REGISTER, 0));
    } else {
      _ t2_ldr(regRt, MemOperand(pc, 8));
      _ t2_ldr(regRt, MemOperand(regRt, 0));
    }
    _ t2_b(4);
    _ EmitAddress(dst_vmaddr);

    is_insn_relocated = true;
  }

  if (!is_insn_relocated && !ctx->error) {
    addr_t pc_val = relo_cur_src_vmaddr(ctx);
    addr_t pc_align = ALIGN_FLOOR(pc_val, 4);
    uint32_t rn = bits(insn1, 0, 3);
    auto emit_rn_replaced = [&](addr_t base_val) {
      thumb_load_pc(ctx, base_val);
      _ EmitInt16((thumb1_inst_t)((insn1 & 0xfff0) | 12));
      _ EmitInt16(insn2);
      is_insn_relocated = true;
    };

    if ((insn1 & 0xff7f) == 0xf81f || (insn1 & 0xff7f) == 0xf83f || (insn1 & 0xff7f) == 0xf91f ||
        (insn1 & 0xff7f) == 0xf93f) {
      uint32_t U = bit(insn1, 7);
      uint32_t imm12 = bits(insn2, 0, 11);
      uint32_t rt = bits(insn2, 12, 15);
      addr_t dst = U ? pc_align + imm12 : pc_align - imm12;
      if (rt != 15 && in_patch_range(ctx, dst)) {
        ctx->error = true;
        return;
      }
      emit_rn_replaced(pc_align);
    } else if ((insn1 & 0xfe00) == 0xec00 && rn == 15) {
      if (bit(insn1, 5)) {
        ctx->error = true;
        return;
      }
      emit_rn_replaced(pc_align);
    } else if ((insn1 & 0xff00) == 0xf900 &&
               (bits(insn1, 4, 7) == 0 || bits(insn1, 4, 7) == 2 || bits(insn1, 4, 7) == 8 ||
                bits(insn1, 4, 7) == 10) &&
               rn == 15) {
      uint32_t Rm = bits(insn2, 0, 3);
      if (Rm == 12 || Rm == 13) {
        ctx->error = true;
        return;
      }
      emit_rn_replaced(pc_val);
    } else if ((insn1 & 0xfe00) == 0xe800 && rn == 15) {
      if (insn1 == 0xe8df && (insn2 & 0xffe0) == 0xf000) {
        uint32_t rm = bits(insn2, 0, 3);
        if (rm >= 8 || in_patch_range(ctx, pc_val)) {
          ctx->error = true;
          return;
        }
        thumb_load_pc(ctx, pc_val);
        _ EmitInt16((thumb1_inst_t)(0xb400 | (1u << rm)));
        _ EmitInt16((thumb1_inst_t)(bit(insn2, 4) ? 0xf83c : 0xf81c));
        _ EmitInt16((thumb1_inst_t)((rm << 12) | (bit(insn2, 4) ? 0x10 : 0) | rm));
        _ EmitInt16((thumb1_inst_t)0xea4f);
        _ EmitInt16((thumb1_inst_t)((rm << 8) | 0x40 | rm));
        _ EmitInt16((thumb1_inst_t)0xeb0c);
        _ EmitInt16((thumb1_inst_t)(0x0c00 | rm));
        _ EmitInt16((thumb1_inst_t)(0xbc00 | (1u << rm)));
        _ EmitInt16((thumb1_inst_t)0xf04c);
        _ EmitInt16((thumb1_inst_t)0x0c01);
        _ EmitInt16((thumb1_inst_t)0x4760);
        is_insn_relocated = true;
      } else if (!bit(insn1, 6)) {
        ctx->error = true;
        return;
      } else if ((insn1 & 0xfff0) == 0xe850 || (insn1 & 0xfff0) == 0xe840) {
        ctx->error = true;
        return;
      } else if (bit(insn1, 6)) {
        uint32_t rt = bits(insn2, 12, 15);
        uint32_t rt2 = bits(insn2, 8, 11);
        bool is_strd = (insn1 & 0xfff0) == 0xe9c0 || (insn1 & 0xfff0) == 0xe8c0;
        bool is_exclusive = (insn2 & 0x0fff) == 0x0f4f || (insn2 & 0x0fff) == 0x0f5f ||
                            (insn2 & 0x00ff) == 0x007f || (insn2 & 0x0ff0) == 0x0f40 ||
                            (insn2 & 0x0ff0) == 0x0f50 || (insn2 & 0x00f0) == 0x0070;
        if ((!bit(insn1, 8) && !is_exclusive) || bit(insn1, 5) ||
            (is_strd && (rt == 12 || rt == 15 || rt2 == 12 || rt2 == 15))) {
          ctx->error = true;
          return;
        }
        emit_rn_replaced(pc_align);
      } else {
        ctx->error = true;
        return;
      }
    } else if (insn1 == 0xea4f && bits(insn2, 0, 3) == 15) {
      thumb_load_pc(ctx, pc_val);
      _ EmitInt16(insn1);
      _ EmitInt16((thumb1_inst_t)((insn2 & 0xfff0) | 12));
      is_insn_relocated = true;
    } else if ((insn1 & 0xfff0) == 0xf880 || (insn1 & 0xfff0) == 0xf8a0 || (insn1 & 0xfff0) == 0xf8c0) {
      if (rn == 15) {
        ctx->error = true;
        return;
      }
    }
  }

  if (!is_insn_relocated) {
    _ EmitInt16(insn1);
    _ EmitInt16(insn2);
  }
}

void gen_arm_relocate_code(relo_ctx_t *ctx) {
  auto turbo_assembler_ = ctx->curr_assembler;
#undef _
#define _ turbo_assembler_->

  DEBUG_LOG("[arm] ARM relocate %d start >>>>>", (int)ctx->buffer_size);

  while (ctx->buffer_cursor < ctx->buffer + ctx->buffer_size) {
    uint32_t orig_off = ctx->buffer_cursor - ctx->buffer;
    uint32_t relocated_off = turbo_assembler_->code_buffer()->size();
    ctx->relocated_offset_map[orig_off] = relocated_off;

    arm_inst_t insn = 0;
    size_t remaining = (size_t)(ctx->buffer + ctx->buffer_size - ctx->buffer_cursor);
    memcpy(&insn, ctx->buffer_cursor, remaining < sizeof(insn) ? remaining : sizeof(insn));

    ARMRelocateSingleInsn(ctx, insn);
    DEBUG_LOG("[arm] Relocate arm insn: 0x%x", insn);

    ctx->buffer_cursor += ARM_INST_LEN;
    if (ctx->error)
      break;

    addr32_t next_insn_addr = relo_cur_src_vmaddr(ctx) - ARM_PC_OFFSET;
    if (check_execute_state_changed(ctx, next_insn_addr)) {
      break;
    }
  }

  bool is_relocate_interrupted = ctx->buffer_cursor < ctx->buffer + ctx->buffer_size;
  if (is_relocate_interrupted) {
    turbo_assembler_->SetExecuteState(ThumbExecuteState);
  }
}

void gen_thumb_relocate_code(relo_ctx_t *ctx) {
  auto turbo_assembler_ = ctx->curr_assembler;
#undef _
#define _ turbo_assembler_->

  DEBUG_LOG("[arm] Thumb relocate %d start >>>>>", (int)ctx->buffer_size);

  while (ctx->buffer_cursor < ctx->buffer + ctx->buffer_size || ctx->it_remaining > 0) {
    uint32_t orig_off = ctx->buffer_cursor - ctx->buffer;
    uint32_t relocated_off = turbo_assembler_->code_buffer()->size();
    ctx->relocated_offset_map[orig_off] = relocated_off;

    thumb2_inst_t insn = 0;
    // IT blocks and split Thumb-2 instructions extend past the patch
    // window into the function body; read the full instruction, never
    // zero-pad its second halfword.
    size_t remaining = ctx->buffer_cursor < ctx->buffer + ctx->buffer_size
                           ? (size_t)(ctx->buffer + ctx->buffer_size - ctx->buffer_cursor)
                           : sizeof(insn);
    memcpy(&insn, ctx->buffer_cursor, remaining < sizeof(insn) ? remaining : sizeof(insn));
    if (remaining < sizeof(insn) && is_thumb2(insn))
      memcpy(&insn, ctx->buffer_cursor, sizeof(insn));

    bool in_it_block = ctx->it_remaining > 0;
    bool is_it_insn = ((uint16_t)insn & 0xff00) == 0xbf00 && ((uint16_t)insn & 0x000f) != 0;
    ctx->suppress_align = in_it_block || is_it_insn;
    if (!ctx->suppress_align)
      _ t1_nop();

    if (is_thumb2(insn)) {
      Thumb2RelocateSingleInsn(ctx, (uint16_t)insn, (uint16_t)(insn >> 16));
      DEBUG_LOG("[arm] Relocate thumb2 insn: 0x%x", insn);
    } else {
      Thumb1RelocateSingleInsn(ctx, (uint16_t)insn);
      DEBUG_LOG("[arm] Relocate thumb1 insn: 0x%x", (uint16_t)insn);
    }

    if (is_thumb2(insn)) {
      ctx->buffer_cursor += Thumb2_INST_LEN;
    } else {
      ctx->buffer_cursor += Thumb1_INST_LEN;
    }
    if (in_it_block && ctx->it_remaining > 0)
      ctx->it_remaining--;
    ctx->suppress_align = false;
    if (ctx->error)
      break;

    addr32_t next_insn_addr = relo_cur_src_vmaddr(ctx) - Thumb_PC_OFFSET;
    if (check_execute_state_changed(ctx, next_insn_addr)) {
      break;
    }
  }

  bool is_relocate_interrupted = ctx->buffer_cursor < ctx->buffer + ctx->buffer_size;
  if (is_relocate_interrupted) {
    turbo_assembler_->SetExecuteState(ARMExecuteState);
  }
}

void GenRelocateCode(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch) {
  relo_ctx_t ctx;

  if ((addr_t)buffer % 2) {
    ctx.start_state = ThumbExecuteState;
    ctx.curr_state = ThumbExecuteState;
    buffer = (void *)((addr_t)buffer - THUMB_ADDRESS_FLAG);
  } else {
    ctx.start_state = ARMExecuteState;
    ctx.curr_state = ARMExecuteState;
  }

  ctx.buffer = ctx.buffer_cursor = (uint8_t *)buffer;
  ctx.buffer_size = origin->size;
  ctx.patch_size = (uint32_t)origin->size;
  ctx.error = false;

  ctx.src_vmaddr = origin->addr() & ~(addr_t)THUMB_ADDRESS_FLAG;

  ThumbTurboAssembler turbo_assembler_(0);
#undef _
#define _ turbo_assembler_.
  turbo_assembler_.SetExecuteState(ctx.start_state);
  ctx.curr_assembler = &turbo_assembler_;

relocate_remain:
  if (ctx.error) {
    relocated->reset(0, 0);
    return;
  }
  if (ctx.curr_state == ThumbExecuteState) {
    gen_thumb_relocate_code(&ctx);
    if (turbo_assembler_.GetExecuteState() == ARMExecuteState &&
        ctx.buffer_cursor < ctx.buffer + ctx.buffer_size) {
      if (turbo_assembler_.pc_offset() % 4)
        turbo_assembler_.t1_nop();
      ctx.curr_state = ARMExecuteState;
      goto relocate_remain;
    }
  } else {
    gen_arm_relocate_code(&ctx);
    if (turbo_assembler_.GetExecuteState() == ThumbExecuteState &&
        ctx.buffer_cursor < ctx.buffer + ctx.buffer_size) {
      ctx.curr_state = ThumbExecuteState;
      goto relocate_remain;
    }
  }

  if (ctx.error) {
    relocated->reset(0, 0);
    return;
  }
  int new_origin_len = (addr_t)ctx.buffer_cursor - (addr_t)ctx.buffer;
  origin->reset(ctx.src_vmaddr, new_origin_len);

  if (branch) {
    if (ctx.curr_state == ThumbExecuteState) {
      _ AlignThumbNop();
      _ t2_ldr(pc, MemOperand(pc, 0));
      _ EmitAddress(origin->addr() + origin->size + THUMB_ADDRESS_FLAG);
    } else {
      CodeGen codegen(&turbo_assembler_);
      codegen.LiteralLdrBranch(origin->addr() + origin->size);
    }
  }

  turbo_assembler_.RelocLabelFixup(&ctx.relocated_offset_map);

  turbo_assembler_.relocDataLabels();

  auto relocated_block = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
  if (relocated_block.addr() == 0) {
    relocated->reset(0, 0);
    return;
  }
  relocated->reset(relocated_block.addr(), relocated_block.size);

  if (ctx.start_state == ThumbExecuteState) {
    relocated->reset(relocated->addr() + THUMB_ADDRESS_FLAG, relocated->size);
  }
}

void GenRelocateCodeAndBranch(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated) {
  GenRelocateCode(buffer, origin, relocated, true);
}

#endif
