#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_ARM)

#include "arch/arm/assembler-arm.h"

void PseudoLabel::link_confused_instructions(CodeMemBuffer *buffer) {
  for (auto &ref_inst : ref_insts) {
    arm_inst_t inst = buffer->LoadARMInst(ref_inst.offset());
    if (ref_inst.link_type == kLdrLiteral) {
      int64_t pc = (int64_t)ref_inst.offset() + ARM_PC_OFFSET;
      assert(pc % 4 == 0);
      int32_t imm12 = (int32_t)pos - (int32_t)pc;
      if (imm12 >= 0) {
        set_bit(inst, 23, 1);
      } else {
        set_bit(inst, 23, 0);
        imm12 = -imm12;
      }
      set_bits(inst, 0, 11, imm12);
    }
    buffer->RewriteARMInst(ref_inst.offset(), inst);
  }
}

namespace zz {
namespace arm {

void Assembler::EmitARMInst(arm_inst_t instr) {
  code_buffer()->EmitARMInst(instr);
}

void Assembler::EmitAddress(uint32_t value) {
  code_buffer()->Emit<uint32_t>(value);
}

}
}

#endif
