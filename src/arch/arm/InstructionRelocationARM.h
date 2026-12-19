#pragma once

#include "base/common.h"

#include "arch/arm/assembler-arm.h"

namespace zz {
namespace arm {

enum ref_label_type_t { kThumb1Ldr, kThumb2LiteralLdr };

class ThumbPseudoLabel : public PseudoLabel {
public:
  ThumbPseudoLabel(addr_t addr) : PseudoLabel(addr) {
  }

  void link_confused_instructions(CodeMemBuffer *buffer) {
    for (auto &ref_inst : ref_insts) {
      thumb1_inst_t insn1 = buffer->LoadThumb1Inst(ref_inst.offset());
      thumb1_inst_t insn2 = buffer->LoadThumb1Inst(ref_inst.offset() + sizeof(thumb1_inst_t));

      switch (ref_inst.link_type) {
      case kThumb1Ldr: {
        UNREACHABLE();
      } break;
      case kThumb2LiteralLdr: {
        int64_t pc = (int64_t)ref_inst.offset() + Thumb_PC_OFFSET;
        assert(pc % 4 == 0);
        int32_t imm12 = (int32_t)pos - (int32_t)pc;

        if (imm12 >= 0) {
          set_bit(insn1, 7, 1);
        } else {
          set_bit(insn1, 7, 0);
          imm12 = -imm12;
        }
        set_bits(insn2, 0, 11, imm12);
        buffer->RewriteThumb1Inst(ref_inst.offset(), insn1);
        buffer->RewriteThumb1Inst(ref_inst.offset() + Thumb1_INST_LEN, insn2);

        DEBUG_LOG("[thumb label link] insn offset %d link offset %d", (int)ref_inst.offset(), imm12);
      } break;
      default:
        UNREACHABLE();
        break;
      }
    }
  }
};

class ThumbRelocLabelEntry : public ThumbPseudoLabel {
public:
  uint8_t data_[8];
  uint8_t data_size_;

  ThumbRelocLabelEntry(bool is_pc_register) : ThumbPseudoLabel(0), data_size_(0), is_pc_register_(is_pc_register) {
  }

  template <typename T> static ThumbRelocLabelEntry *withData(T value, bool is_pc_register) {
    auto label = new ThumbRelocLabelEntry(is_pc_register);
    label->fixupData<uint32_t>((uint32_t)value);
    label->data_size_ = sizeof(uint32_t);
    return label;
  }

  template <typename T> T data() {
    return *(T *)data_;
  }

  template <typename T> void fixupData(T value) {
    *(T *)data_ = value;
  }

  bool is_pc_register() {
    return is_pc_register_;
  }

private:
  bool is_pc_register_;
};

class ThumbAssembler : public TurboAssembler {
public:
  ThumbAssembler(addr_t fixed_addr) : TurboAssembler(fixed_addr) {
    this->SetExecuteState(ThumbExecuteState);
  }

  void EmitInt16(int16_t val) {
    code_buffer()->Emit<int16_t>(val);
  }

  void Emit2Int16(int16_t val1, int16_t val2) {
    EmitInt16(val1);
    EmitInt16(val2);
  }

  void EmitAddress(uint32_t value) {
    code_buffer()->Emit<uint32_t>(value);
  }

  void t1_nop() {
    EmitInt16(0xbf00);
  }
  void t1_b(int32_t imm) {
    int32_t imm11 = bits(imm >> 1, 0, 10);
    EmitInt16(0xe000 | imm11);
  }

  void t2_b(uint32_t imm) {
    EmitThumb2Branch(AL, imm, false);
  }
  void t2_bl(uint32_t imm) {
    EmitThumb2Branch(AL, imm, true);
  }
  void t2_blx(uint32_t imm) {
    UNIMPLEMENTED();
  }

  void t2_ldr(Register dst, const MemOperand &src) {
    EmitThumb2LoadStore(true, dst, src);
  }

private:
  void EmitThumb2LoadLiteral(Register rt, const MemOperand x) {
    uint32_t U, imm12;
    int32_t offset = x.offset();

    if (offset > 0) {
      U = B7;
      imm12 = offset;
    } else {
      U = 0;
      imm12 = -offset;
    }
    EmitInt16(0xf85f | U);
    EmitInt16(0x0 | (rt.code() << 12) | imm12);
  }
  void EmitThumb2LoadStore(bool load, Register rt, const MemOperand x) {
    if (x.rn().Is(pc)) {
      EmitThumb2LoadLiteral(rt, x);
      return;
    }

    bool index, add, wback;
    if (x.IsRegisterOffset() && x.offset() >= 0) {
      index = true, add = true, wback = false;
      uint32_t imm12 = x.offset();
      EmitInt16(0xf8d0 | (x.rn().code() << 0));
      EmitInt16(0x0 | (rt.code() << 12) | imm12);
    } else {
      uint32_t P = B10, W = 0, U = 0;
      uint32_t imm8 = x.offset() >= 0 ? x.offset() : -x.offset();
      U = x.offset() >= 0 ? B9 : 0;
      if (x.IsPostIndex()) {
        P = 0, W = B8;
      } else if (x.IsPreIndex()) {
        P = B10, W = B8;
      }
      index = (P == B10);
      add = (U == B9);
      wback = (W == B8);
      EmitInt16(0xf850 | (x.rn().code() << 0));
      EmitInt16(0x0800 | (rt.code() << 12) | P | U | W | imm8);
    }
    (void)index;
    (void)add;
    (void)wback;
    (void)load;
  }

  void EmitThumb2Branch(Condition cond, int32_t imm, bool link) {
    uint32_t operand = imm >> 1;

    uint32_t signbit = (imm >> 31) & 0x1;
    uint32_t i1 = (operand >> 22) & 0x1;
    uint32_t i2 = (operand >> 21) & 0x1;
    uint32_t imm10 = (operand >> 11) & 0x03ff;
    uint32_t imm11 = operand & 0x07ff;
    uint32_t j1 = (!(i1 ^ signbit));
    uint32_t j2 = (!(i2 ^ signbit));

    if (cond != AL) {
      UNIMPLEMENTED();
    }

    EmitInt16(0xf000 | LeftShift(signbit, 1, 10) | LeftShift(imm10, 10, 0));
    if (link) {
      EmitInt16(0x9000 | LeftShift(j1, 1, 13) | (LeftShift(j2, 1, 11)) | LeftShift(imm11, 11, 0) | B14);
    } else {
      EmitInt16(0x9000 | LeftShift(j1, 1, 13) | (LeftShift(j2, 1, 11)) | LeftShift(imm11, 11, 0));
    }
  }
};

class ThumbTurboAssembler : public ThumbAssembler {
public:
  ThumbTurboAssembler(addr_t fixed_addr) : ThumbAssembler(fixed_addr) {
  }

  ~ThumbTurboAssembler() {
    for (auto *data_label : thumb_data_labels_)
      delete data_label;
  }

  void T1_Ldr(Register rt, ThumbPseudoLabel *label) {
    UNREACHABLE();
  }

  void T2_Ldr(Register rt, ThumbPseudoLabel *label) {
    label->link_to(kThumb2LiteralLdr, pc_offset());
    t2_ldr(rt, MemOperand(pc, 0));
  }

  void AlignThumbNop() {
    addr_t pc = fixed_addr + pc_offset();
    if (pc % Thumb2_INST_LEN) {
      t1_nop();
    }
  }

  using AssemblerBase::bindLabel;
  void bindLabel(ThumbPseudoLabel *label) {
    label->bind_to(pc_offset());
    if (label->has_confused_instructions()) {
      label->link_confused_instructions(code_buffer());
    }
  }

  void relocDataLabels() {
    for (auto *data_label : thumb_data_labels_) {
      bindLabel(data_label);
      code_buffer()->EmitBuffer(data_label->data_, data_label->data_size_);
    }
    AssemblerBase::relocDataLabels();
  }

  using TurboAssembler::AppendRelocLabel;
  void AppendRelocLabel(ThumbRelocLabelEntry *label) {
    thumb_data_labels_.push_back(label);
  }

  void RelocLabelFixup(stl::unordered_map<off_t, off_t> *relocated_offset_map) {
    TurboAssembler::RelocLabelFixup(relocated_offset_map);
    for (auto *data_label : thumb_data_labels_) {
      auto val = data_label->data<int32_t>();
      auto iter = relocated_offset_map->find(val);
      if (iter != relocated_offset_map->end()) {
        data_label->fixupData<int32_t>(iter->second);
      }
    }
  }

private:
  stl::vector<ThumbRelocLabelEntry *> thumb_data_labels_;
};

}
}
