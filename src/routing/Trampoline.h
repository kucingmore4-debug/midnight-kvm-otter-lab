#pragma once

#include "memory/CodeMemBuffer.h"
#include "memory/NearMemoryAllocator.h"

enum trampoline_type_t {
  TRAMPOLINE_UNKNOWN = 0,
  TRAMPOLINE_ARM64_B_XXX,
  TRAMPOLINE_ARM64_B_XXX_AND_FORWARD_TRAMP,
  TRAMPOLINE_ARM64_ADRP_ADD_BR,
  TRAMPOLINE_ARM64_LDR_BR,

  CLOSURE_TRAMPOLINE_ARM64,
  FORWARD_TRAMPOLINE_ARM64,

  TRAMPOLINE_X64_JMP,
  CLOSEURE_TRAMPOLINE_X64,
};

struct Trampoline {
  int type;
  CodeMemBlock buffer;

  Trampoline *forward_trampoline = nullptr;
  MemBlock stub_block;

  Trampoline() : type(0), buffer() {
  }

  Trampoline(int type, CodeMemBlock buffer) : type(type), buffer(buffer) {
  }

  Trampoline(int type, CodeMemBlock buffer, Trampoline *forward)
      : type(type), buffer(buffer), forward_trampoline(forward) {
  }

  addr_t addr() {
    return buffer.addr();
  }

  addr_t size() {
    return buffer.size;
  }

  addr_t forward_addr() {
    return forward_trampoline->addr();
  }

  addr_t forward_size() {
    return forward_trampoline->size();
  }

  // closure buffers are exec-allocator blocks; patch buffers are heap copies.
  void release(bool closure = false) {
    if (forward_trampoline) {
      gNearMemoryAllocator.freeNearBlock(forward_trampoline->buffer, true);
      delete forward_trampoline;
      forward_trampoline = nullptr;
    }
    if (stub_block.addr()) {
      gNearMemoryAllocator.freeNearBlock(stub_block, false);
      stub_block.reset(0, 0);
    }
    if (buffer.addr()) {
      if (closure)
        gMemoryAllocator.freeMemBlock(buffer, true);
      else
        operator delete((void *)buffer.addr());
      buffer.reset(0, 0);
    }
  }
};
