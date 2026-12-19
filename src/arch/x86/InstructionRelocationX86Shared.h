#pragma once

#include "base/common.h"

#include "arch/x86/X86DecodeKit.h"
#include "arch/x86/x86_insn_decode.h"
#include "memory/AssemblerCodeBuilder.h"

int GenRelocateCodeFixed(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch);

void GenRelocateCodeX86Shared(void *buffer, CodeMemBlock *origin, CodeMemBlock *relocated, bool branch);

int GenRelocateSingleX86Insn(addr_t curr_orig_ip, addr_t curr_relo_ip, uint8_t *buffer_cursor,
                             zz::AssemblerBase *assembler, CodeMemBuffer *code_buffer, x86_insn_decode_t &insn,
                             int8_t mode, addr_t origin_start, uint32_t patch_size);
