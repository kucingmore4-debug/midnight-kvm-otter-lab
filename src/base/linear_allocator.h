#pragma once

#include <stdint.h>
#include <sys/types.h>

#include "base/logging.h"

#if !defined(ALIGN_FLOOR)
#define ALIGN_FLOOR(address, range) ((uintptr_t)address & ~((uintptr_t)range - 1))
#define ALIGN_CEIL(address, range) (((uintptr_t)address + (uintptr_t)range - 1) & ~((uintptr_t)range - 1))
#endif

#define MEM_BLOCK_USED_MAGIC (0xdeadbeef + 1)
#define MEM_BLOCK_FREE_MAGIC (0xdeadbeef + 2)

#define macro_assert(x)                                                                                                \
  if (!(x)) {                                                                                                          \
    *(int *)0x41414141 = 0;                                                                                            \
  }

struct simple_linear_allocator_t {
  uint8_t *buffer = nullptr;
  uint32_t size = 0;
  uint32_t capacity = 0;
  uint32_t builtin_alignment = 8;

private:
  struct FreeNode {
    FreeNode *next;
    uint32_t size;
    uint32_t reserved;
  };
  FreeNode *free_head = nullptr;

  static uint32_t round_size(uint32_t in_size, uint32_t alignment) {
    uint32_t unit = alignment > 16 ? alignment : 16;
    if (in_size > 0xffffffffu - (unit - 1))
      return 0;
    return (in_size + unit - 1) & ~(unit - 1);
  }

public:
  simple_linear_allocator_t() = default;

  explicit simple_linear_allocator_t(uint8_t *buffer, uint32_t capacity, uint32_t alignment = 8) {
    init(buffer, capacity, alignment);
  }

  void init(uint8_t *in_buffer, uint32_t in_capacity, uint32_t in_alignment = 8) {
    buffer = in_buffer;
    capacity = in_capacity;
    builtin_alignment = in_alignment ? in_alignment : 1;
    size = 0;
    free_head = nullptr;
  }

  bool contains(const void *ptr) const {
    uintptr_t value = (uintptr_t)ptr;
    uintptr_t begin = (uintptr_t)buffer;
    return buffer && value >= begin && value < begin + capacity;
  }

  uint8_t *alloc(uint32_t in_size, uint32_t in_alignment = 0) {
    if (!buffer || in_size == 0)
      return nullptr;
    auto alignment = in_alignment ? in_alignment : builtin_alignment;
    if (alignment & (alignment - 1))
      return nullptr;
    uint32_t rounded = round_size(in_size, alignment);
    if (!rounded)
      return nullptr;
    for (FreeNode **link = &free_head; *link; link = &(*link)->next) {
      FreeNode *node = *link;
      if ((uintptr_t)node & (alignment - 1))
        continue;
      if (node->size < rounded)
        continue;
      *link = node->next;
      if (node->size >= rounded + 32) {
        auto *rest = (FreeNode *)((uint8_t *)node + rounded);
        rest->size = node->size - rounded;
        rest->next = free_head;
        free_head = rest;
      }
      return (uint8_t *)node;
    }
    uintptr_t cursor_addr = (uintptr_t)cursor();
    uint32_t gap_size = (uint32_t)(ALIGN_CEIL(cursor_addr, alignment) - cursor_addr);
    if (gap_size > capacity - size || rounded > capacity - size - gap_size)
      return nullptr;
    size += gap_size;
    auto data = cursor();
    size += rounded;
    return data;
  }

  void free(uint8_t *buf, uint32_t in_size = 0) {
    if (!contains(buf))
      return;
    uint32_t rounded = round_size(in_size ? in_size : 16, builtin_alignment);
    if (!rounded || rounded > capacity - (uint32_t)(buf - buffer))
      return;
    auto *node = (FreeNode *)buf;
    node->size = rounded;
    node->next = free_head;
    free_head = node;
  }

  void skip_to(uint8_t *target) {
    if (!contains(target) || target <= cursor())
      return;
    uint8_t *old = cursor();
    size = (uint32_t)(target - buffer);
    uint32_t gap = (uint32_t)(target - old);
    if (gap >= 16)
      free(old, gap);
  }

  uint8_t *cursor() {
    return buffer + size;
  }
};

struct linear_allocator_t {
  struct mem_block_t {
    uint32_t magic;
    uint32_t data_size_;
    uint8_t data[0];

    mem_block_t() = default;

    inline uint32_t data_size() {
      return data_size_;
    }

    inline uint32_t block_size() {
      return sizeof(mem_block_t) + data_size_;
    }

    inline void mark_used() {
      magic = MEM_BLOCK_USED_MAGIC;
    }

    inline void mark_freed() {
      magic = MEM_BLOCK_FREE_MAGIC;
    }

    inline bool is_used() {
      return magic == MEM_BLOCK_USED_MAGIC;
    }

    inline bool is_freed() {
      return magic == MEM_BLOCK_FREE_MAGIC;
    }

    mem_block_t *next_block() {
      return (mem_block_t *)(data + data_size_);
    }

    void reset() {
      magic = 0;
      data_size_ = 0;
    }

    void try_split(uint32_t truncated_size) {
      if (magic != MEM_BLOCK_FREE_MAGIC)
        return;

      if (truncated_size >= data_size())
        return;

      auto next_block_cursor = data + truncated_size;
      auto next_block_size = data_size() - truncated_size;
      auto next_data_size = next_block_size - (uint32_t)sizeof(mem_block_t);
      macro_assert(next_data_size % sizeof(mem_block_t) == 0);
      mem_block_t::create_free_block(next_block_cursor, next_data_size);

      this->data_size_ = truncated_size;
    }

    void try_merge_next() {
      if (magic != MEM_BLOCK_FREE_MAGIC)
        return;

      auto next_blk = next_block();
      if (!next_blk->is_freed())
        return;

      data_size_ = data_size() + next_blk->block_size();

      next_blk->reset();
    }

    void free() {
      mark_freed();
      try_merge_next();
    }

    static mem_block_t *create(uint32_t magic, uint8_t *cursor, uint32_t in_data_size) {
      auto *block = (mem_block_t *)cursor;
      block->magic = magic;
      block->data_size_ = in_data_size;
      return block;
    }

    static mem_block_t *create_used_block(uint8_t *cursor, uint32_t in_data_size) {
      return create(MEM_BLOCK_USED_MAGIC, cursor, in_data_size);
    }

    static mem_block_t *create_free_block(uint8_t *cursor, uint32_t in_data_size) {
      return create(MEM_BLOCK_FREE_MAGIC, cursor, in_data_size);
    }

    static inline mem_block_t *with_buf(uint8_t *buf) {
      return (mem_block_t *)(buf - sizeof(mem_block_t));
    }
  };

  uint8_t *buffer;
  uint32_t buffer_size;

  bool is_free_blocks_merged;

  linear_allocator_t() = default;

  linear_allocator_t(uint8_t *in_buffer, uint32_t in_buffer_size) {
    init(in_buffer, in_buffer_size);
  }

  void init(uint8_t *in_buffer, uint32_t in_buffer_size) {
    this->buffer = in_buffer;
    this->buffer_size = in_buffer_size;
    this->is_free_blocks_merged = true;

    mem_block_t::create_free_block(buffer, buffer_size - sizeof(mem_block_t));
  }

  void try_merge_free_blocks() {
    for (uint8_t *cursor = buffer; cursor < buffer + buffer_size;) {
      auto *block = (mem_block_t *)cursor;
      block->try_merge_next();
      cursor += block->block_size();
    }
  }

  uint8_t *alloc(uint32_t in_data_size) {
    in_data_size = (uint32_t)ALIGN_CEIL(in_data_size, sizeof(mem_block_t));

    mem_block_t *freed_blk = nullptr;
    for (uint8_t *cursor = buffer; cursor < buffer + buffer_size;) {
      auto *block = (mem_block_t *)cursor;
      if (block->magic == MEM_BLOCK_FREE_MAGIC && block->data_size() >= in_data_size) {
        block->try_split(in_data_size);
        freed_blk = block;
        break;
      }

      cursor += block->block_size();
    }

    if (freed_blk == nullptr) {
      if (!is_free_blocks_merged)
        return nullptr;

      try_merge_free_blocks();
      is_free_blocks_merged = true;

      auto *buf = alloc(in_data_size);
      return buf;
    } else {

      freed_blk->mark_used();
      status();
      return freed_blk->data;
    }
  }

  void free(uint8_t *buf) {
    if (buf == 0)
      return;

    auto *block = mem_block_t::with_buf(buf);
    if (!block->is_used()) {
      DEBUG_LOG("free: invalid magic %u", block->magic);
      return;
    }

    block->free();
    is_free_blocks_merged = false;
    status();
  }

  void status() {
    return;
    uint32_t used_data_size = 0;
    uint32_t used_block_count = 0;
    uint32_t freed_data_size = 0;
    uint32_t freed_block_count = 0;
    for (uint8_t *cursor = buffer; cursor < buffer + buffer_size;) {
      auto *block = (mem_block_t *)cursor;
      if (block->is_used()) {
        used_data_size += block->data_size();
        used_block_count++;
      } else if (block->is_freed()) {
        freed_data_size += block->data_size();
        freed_block_count++;
      }

      cursor += block->block_size();
    }
    DEBUG_LOG("status: used_data_size=%u, used_block_count=%u, freed_data_size=%u, freed_block_count=%u",
              used_data_size, used_block_count, freed_data_size, freed_block_count);
  }
};

