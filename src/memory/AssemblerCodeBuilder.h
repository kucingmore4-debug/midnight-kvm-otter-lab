#pragma once

#include "arch/assembler.h"
#include "memory/MemoryAllocator.h"
#include "platform/platform.h"

using namespace zz;

struct AssemblerCodeBuilder {
  static MemBlock FinalizeFromTurboAssembler(AssemblerBase *assembler) {
    auto code_buffer = assembler->code_buffer();
    auto fixed_addr = (addr_t)assembler->fixed_addr;

    if (!fixed_addr) {
      size_t buffer_size = 0;
      buffer_size = code_buffer->size();

#if defined(TARGET_ARCH_ARM)
      buffer_size += 4;
#endif

      auto block = gMemoryAllocator.allocExecBlock(buffer_size);
      if (block.addr() == 0)
        return MemBlock{};

      fixed_addr = block.addr();
      assembler->set_fixed_addr(fixed_addr);
    }

    if (dobby_patch_unpublished_code((void *)fixed_addr, code_buffer->data(), code_buffer->size()) != 0)
      return MemBlock{};

    return MemBlock(fixed_addr, code_buffer->size());
  }
};
