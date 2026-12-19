#include "base/platform_detect_macro.h"

#if defined(TARGET_ARCH_ARM64)

#include "base/common.h"

#include "arch/arm64/assembler-arm64.h"
#include "arch/arm64/codegen-arm64.h"
#include "arch/arm64/inst_constants.h"
#include "arch/arm64/inst_decode_encode_kit.h"
#include "arch/arm64/registers-arm64.h"
#include "memory/AssemblerCodeBuilder.h"
#include "routing/InstructionRelocation.h"

using namespace zz::arm64;

#define arm64_trunc_page(x) ((x) & (~(0x1000 - 1)))



static inline bool inst_is_b_bl(uint32_t instr) {
  return (instr & UnconditionalBranchFixedMask) == UnconditionalBranchFixed;
}

static inline bool inst_is_ldr_literal(uint32_t instr) {
  return ((instr & LoadRegLiteralFixedMask) == LoadRegLiteralFixed);
}

static inline bool inst_is_adr(uint32_t instr) {
  return (instr & PCRelAddressingFixedMask) == PCRelAddressingFixed && (instr & PCRelAddressingMask) == ADR;
}

static inline bool inst_is_adrp(uint32_t instr) {
  return (instr & PCRelAddressingFixedMask) == PCRelAddressingFixed && (instr & PCRelAddressingMask) == ADRP;
}

static inline bool inst_is_b_cond(uint32_t instr) {
  return (instr & ConditionalBranchFixedMask) == ConditionalBranchFixed;
}

static inline bool inst_is_compare_b(uint32_t instr) {
  return (instr & CompareBranchFixedMask) == CompareBranchFixed;
}

static inline bool inst_is_test_b(uint32_t instr) {
  return (instr & TestBranchFixedMask) == TestBranchFixed;
}

struct relo_ctx_t {
  addr_t cursor;
  uint32_t relocated_insn_count;

  CodeMemBlock *origin;
  CodeMemBlock relocated{};
  CodeMemBuffer *relocated_buffer;

  explicit relo_ctx_t(MemBlock *origin) : origin(origin) {
    cursor = origin->addr();
  }

  uint32_t preferred_relo_size() {
    return origin->size;
  }

  void correct_final_relo_size() {
    origin->resize(relo_size());
  }

  uint32_t relo_size() {
    return (uintptr_t)cursor - origin->addr();
  }

  addr_t origin_start() {
    return origin->addr();
  }

  addr_t origin_cursor() {
    return origin->addr() + relo_size();
  }

  uint32_t origin_off() {
    return (uintptr_t)cursor - origin->addr();
  }

  addr_t relocated_start() {
    return relocated.addr();
  }

  addr_t relocated_cursor() {
    return relocated.addr() + relocated_buffer->size();
  }

  uint32_t relocated_off() {
    return relocated_buffer->size();
  }

  void record_relo_start() {
    DEBUG_LOG("relo: origin_off: %p, relocated_off: %p", origin_off(), relocated_off());
  }

  int relocate(bool branch);
};

#define DEFINE_DATA_LABEL(data, name) auto name##_data_label = _ createDataLabel(data);

int relo_ctx_t::relocate(bool branch) {
  TurboAssembler turbo_assembler_;
#undef _
#define _ turbo_assembler_. // NOLINT

  this->relocated_buffer = turbo_assembler_.code_buffer();
  if (preferred_relo_size() % 4 != 0 || preferred_relo_size() > 1024)
    return -1;
  _ Emit(0xd503245f);

  struct Fixup {
    uint32_t buffer_off;
    uint32_t target_origin_off;
    int kind;
  };
  Fixup fixups[64];
  int fixup_count = 0;
  int32_t relocated_off_map[256];
  for (int i = 0; i < 256; i++)
    relocated_off_map[i] = -1;
  auto in_patch = [&](addr_t dst) {
    return dst >= origin_start() && dst < origin_start() + preferred_relo_size();
  };

  while (relo_size() < preferred_relo_size()) {
    record_relo_start();
    relocated_off_map[origin_off() / 4] = (int32_t)relocated_off();

    uint32_t inst = 0;
    memcpy(&inst, (void *)origin_cursor(), sizeof(inst));
    if ((inst & 0x1e000000) == 0x04000000 || (inst & 0x1e000000) == 0)
      return -1; // SVE/SME: closure has no z/p/za state
    if (inst_is_b_bl(inst)) {
      int64_t offset = decode_imm26_offset(inst);
      addr_t dst = origin_cursor() + offset;
      if (in_patch(dst)) {
        if (fixup_count >= 64)
          return -1;
        fixups[fixup_count++] = {relocated_off(), (uint32_t)(dst - origin_start()), 0};
        _ Emit(inst & 0xfc000000);
      } else {
        DEFINE_DATA_LABEL(dst, dst);
        _ Ldr(TMP_REG_0, dst_data_label);
        if ((inst & UnconditionalBranchMask) == BL)
          _ blr(TMP_REG_0);
        else
          _ br(TMP_REG_0);
      }
    } else if (inst_is_ldr_literal(inst)) {
      int64_t offset = decode_imm19_offset(inst);
      addr_t dst = origin_cursor() + offset;
      if (in_patch(dst))
        return -1;
      int rt = decode_rt(inst);
      char opc = bits(inst, 30, 31);
      char v = bit(inst, 26);
      uint32_t load_op;
      if (!v && opc == 0b00)
        load_op = OP_W(LDR);
      else if (!v && opc == 0b01)
        load_op = OP_X(LDR);
      else if (!v && opc == 0b10)
        load_op = OP(LDRSW);
      else if (!v && opc == 0b11)
        load_op = OP(PRFM);
      else if (v && opc == 0b00)
        load_op = OP_S(LDR);
      else if (v && opc == 0b01)
        load_op = OP_D(LDR);
      else if (v && opc == 0b10)
        load_op = OP_Q(LDR);
      else
        return -1;
      int scratch = (!v && opc != 0b11 && rt != 31) ? rt : TMP_REG_0.code();
      _ Mov(X(scratch), dst);
      _ Emit(LoadStoreUnsignedOffsetFixed | load_op | (scratch << 5) | rt);
    } else if (inst_is_adr(inst) || inst_is_adrp(inst)) {
      bool is_adrp = inst_is_adrp(inst);
      int64_t offset = is_adrp ? decode_immhi_immlo_zero12_offset(inst) : decode_immhi_immlo_offset(inst);
      addr_t dst = origin_cursor() + offset;
      if (is_adrp)
        dst = arm64_trunc_page(dst);
      else if (in_patch(dst))
        return -1;
      int rd = decode_rd(inst);
      _ Mov(X(rd), dst);
    } else if (inst_is_b_cond(inst) || inst_is_compare_b(inst) || inst_is_test_b(inst)) {
      bool is_test = inst_is_test_b(inst);
      if (inst_is_b_cond(inst) && (bits(inst, 0, 3) == 0xf || bit(inst, 4)))
        return -1;
      int64_t offset = is_test ? decode_imm14_offset(inst) : decode_imm19_offset(inst);
      addr_t dst = origin_cursor() + offset;
      if (in_patch(dst)) {
        if (fixup_count >= 64)
          return -1;
        uint32_t branch_inst = inst;
        if (is_test)
          set_bits(branch_inst, 5, 18, 0);
        else
          set_bits(branch_inst, 5, 23, 0);
        fixups[fixup_count++] = {relocated_off(), (uint32_t)(dst - origin_start()), is_test ? 2 : 1};
        _ Emit(branch_inst);
      } else {
        // b.al/BC.al: cond 0xf is always taken, cannot invert
        bool always = inst_is_b_cond(inst) && bits(inst, 0, 3) == 0xe;
        uint32_t branch_inst = inst;
        if (inst_is_b_cond(inst)) {
          uint32_t inv_cond = bits(inst, 0, 3) ^ 1;
          set_bits(branch_inst, 0, 3, inv_cond);
          set_bits(branch_inst, 5, 23, 3);
        } else if (is_test) {
          uint32_t inv_bit = bit(inst, 24) ^ 1;
          set_bit(branch_inst, 24, inv_bit);
          set_bits(branch_inst, 5, 18, 3);
        } else {
          uint32_t inv_bit = bit(inst, 24) ^ 1;
          set_bit(branch_inst, 24, inv_bit);
          set_bits(branch_inst, 5, 23, 3);
        }
        DEFINE_DATA_LABEL(dst, dst);
        if (!always)
          _ Emit(branch_inst);
        _ Ldr(TMP_REG_0, dst_data_label);
        _ br(TMP_REG_0);
      }
    } else {
      _ Emit(inst);
    }

    this->cursor += sizeof(uint32_t);
  }

  for (int i = 0; i < fixup_count; i++) {
    auto &fixup = fixups[i];
    if (fixup.target_origin_off % 4 != 0 || fixup.target_origin_off / 4 >= 256)
      return -1;
    int32_t target_off = relocated_off_map[fixup.target_origin_off / 4];
    if (target_off < 0)
      return -1;
    int32_t rel = (target_off - (int32_t)fixup.buffer_off) / 4;
    uint32_t inst = (uint32_t)turbo_assembler_.code_buffer()->LoadInst(fixup.buffer_off);
    if (fixup.kind == 0) {
      uint32_t imm = (uint32_t)rel & 0x3ffffff;
      set_bits(inst, 0, 25, imm);
    } else if (fixup.kind == 1) {
      uint32_t imm = (uint32_t)rel & 0x7ffff;
      set_bits(inst, 5, 23, imm);
    } else {
      uint32_t imm = (uint32_t)rel & 0x3fff;
      set_bits(inst, 5, 18, imm);
    }
    turbo_assembler_.code_buffer()->RewriteInst(fixup.buffer_off, (int32_t)inst);
  }

  correct_final_relo_size();

  if (branch) {
    CodeGen codegen(&turbo_assembler_);
    codegen.LiteralLdrBranch(origin_cursor());
  }

  turbo_assembler_.relocDataLabels();

  relocated = AssemblerCodeBuilder::FinalizeFromTurboAssembler(&turbo_assembler_);
  if (relocated.addr() == 0 || relocated.size == 0)
    return -1;
  return 0;
}

void GenRelocateCode(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch) {
  relo_ctx_t ctx(origin);
  if (ctx.relocate(branch) != 0) {
    relocated->reset(0, 0);
    return;
  }
  *relocated = ctx.relocated;
}

void GenRelocateCodeAndBranch(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated) {
  GenRelocateCode(buffer, origin, relocated, true);
}

#endif
