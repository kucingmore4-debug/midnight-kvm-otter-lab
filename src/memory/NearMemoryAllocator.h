#pragma once

#include "base/common.h"
#include "memory/MemoryAllocator.h"
#include "platform/ProcessRuntime.h"
#include "platform/android_compat.h"
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>

#define KB (1024uLL)
#define MB (1024uLL * KB)
#define GB (1024uLL * MB)

inline void *memmem_impl(const void *haystack, size_t haystacklen, const void *needle, size_t needlelen) {
  if (!haystack || !needle) {
    return (void *)haystack;
  } else {
    const char *h = (const char *)haystack;
    const char *n = (const char *)needle;
    size_t l = needlelen;
    const char *r = h;
    while (l && (l <= haystacklen)) {
      if (*n++ != *h++) {
        r = h;
        n = (const char *)needle;
        l = needlelen;
      } else {
        --l;
      }
      --haystacklen;
    }
    return l ? nullptr : (void *)r;
  }
}

extern dobby_alloc_near_code_callback_t custom_alloc_near_code_handler;

struct NearMemoryAllocator {
  stl::vector<simple_linear_allocator_t*> code_page_allocators;
  stl::vector<simple_linear_allocator_t*> data_page_allocators;
  stl::vector<simple_linear_allocator_t*> hint_page_allocators;

  static NearMemoryAllocator *Shared();

  MemBlock allocNearCodeBlockHint(uint32_t in_size, addr_t pos, size_t range) {
    AllocatorLock lock;
    size_t page = (size_t)OSMemory::PageSize();
    if (in_size > page)
      return {};
    for (auto allocator : hint_page_allocators) {
      auto cursor = (addr_t)allocator->cursor();
      if (llabs((long long)cursor - (long long)pos) >= (long long)range &&
          llabs((long long)(addr_t)allocator->buffer - (long long)pos) >= (long long)range)
        continue;
      auto result = allocator->alloc(in_size, 8);
      if (result) {
        if (llabs((long long)(addr_t)result - (long long)pos) < (long long)range)
          return {(addr_t)result, (size_t)in_size};
        allocator->free(result, in_size);
      }
    }
    addr_t base = ALIGN_FLOOR(pos, page);
    const int64_t steps[] = {1, -1, 16, -16, 256, -256, 4096, -4096};
    for (int64_t step : steps) {
      int64_t hint = (int64_t)base + step * (int64_t)page;
      if (hint <= 0)
        continue;
      void *addr = mmap((void *)(addr_t)hint, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (addr == MAP_FAILED)
        continue;
      if (llabs((long long)(addr_t)addr - (long long)pos) >= (long long)range ||
          mprotect(addr, page, PROT_READ | PROT_EXEC) != 0) {
        munmap(addr, page);
        continue;
      }
      auto allocator = new simple_linear_allocator_t((uint8_t *)addr, (uint32_t)page, 8);
      hint_page_allocators.push_back(allocator);
      auto result = allocator->alloc(in_size, 8);
      return {(addr_t)result, (size_t)in_size};
    }
    return {};
  }

  MemBlock allocNearCodeBlock(uint32_t in_size, addr_t pos, size_t range) {
    if (custom_alloc_near_code_handler) {
      auto addr = custom_alloc_near_code_handler(in_size, pos, range);
      if (addr) {
        addr_t start = pos > range ? pos - range : 0;
        addr_t end = pos + range;
        if (end < pos)
          end = ~(addr_t)0;
        bool in_range = addr >= start && addr <= end && in_size <= end - addr;
        int first_prot = in_range ? compat::query_prot((void *)addr) : -1;
        int last_prot = in_range ? compat::query_prot((void *)(addr + in_size - 1)) : -1;
        bool mapped = in_range && (first_prot & PROT_EXEC) && (last_prot & PROT_EXEC);
        if (mapped && addr % 4 == 0)
          return {addr, in_size};
        ERROR_LOG("alloc near code callback returned invalid address %p", (void *)addr);
      }
    } else {
      addr_t start = pos > range ? pos - range : 0;
      addr_t end = pos + range;
      if (end < pos)
        end = ~(addr_t)0;
      auto search_range = MemRange(start, (size_t)(end - start));
      return allocNearBlock(in_size, search_range, true);
    }
    return {};
  }

  MemBlock allocNearDataBlock(uint32_t in_size, addr_t pos, size_t range) {
    addr_t start = pos > range ? pos - range : 0;
    addr_t end = pos + range;
    if (end < pos)
      end = ~(addr_t)0;
    auto search_range = MemRange(start, (size_t)(end - start));
    return allocNearBlock(in_size, search_range, false);
  }

  void freeNearBlock(MemBlock block, bool is_exec = true) {
    if (!block.addr() || block.size == 0)
      return;
    AllocatorLock lock;
    stl::vector<simple_linear_allocator_t *> *lists[] = {&code_page_allocators, &data_page_allocators,
                                                         &hint_page_allocators};
    for (auto *list : lists) {
      for (auto allocator : *list) {
        if (allocator->contains((void *)block.addr())) {
          allocator->free((uint8_t *)block.addr(), (uint32_t)block.size);
          return;
        }
      }
    }
    (void)is_exec;
  }

  MemBlock allocNearBlock(uint32_t in_size, MemRange search_range, bool is_exec = true) {
    AllocatorLock lock;

    auto &allocators = is_exec ? code_page_allocators : data_page_allocators;
    for (auto allocator : allocators) {
      auto page_range = MemRange((addr_t)allocator->buffer, allocator->capacity);
      if (search_range.intersect(page_range).size == page_range.size) {
        auto result = allocator->alloc(in_size);
        if (result)
          return {(addr_t)result, (size_t)in_size};
        continue;
      }
      auto cursor = allocator->cursor();
      auto unused_size = allocator->capacity - allocator->size;
      auto unused_range = MemRange((addr_t)cursor, unused_size);
      auto intersect = search_range.intersect(unused_range);
      if (intersect.size < in_size)
        continue;
      allocator->skip_to((uint8_t *)intersect.addr());
      auto result = allocator->alloc(in_size);
      if (result && (addr_t)result + in_size <= intersect.end())
        return {(addr_t)result, (size_t)in_size};
      if (result)
        allocator->free(result, in_size);
    }

    auto regions = ProcessRuntime::getMemoryLayout();
    for (int i = 0; i < regions.size(); ++i) {
      auto *region = &regions[i];
      auto *prev_region = i > 0 ? &regions[i - 1] : nullptr;
      auto *next_region = i < regions.size() - 1 ? &regions[i + 1] : nullptr;
      if (!next_region)
        break;

      auto unused_region_start = region->end();
      auto unused_region_size = next_region->addr() - region->end();
      MemRegion unused_region(unused_region_start, unused_region_size, kNoAccess);
      auto intersect = search_range.intersect(unused_region);
      if (intersect.size < in_size)
        continue;

      auto unused_page = (void *)ALIGN_CEIL(intersect.addr(), OSMemory::PageSize());
      if ((addr_t)unused_page + (size_t)OSMemory::PageSize() > intersect.end() ||
          (addr_t)unused_page < intersect.addr())
        continue;
      {
        auto page = OSMemory::Allocate(OSMemory::PageSize(), kNoAccess, unused_page);
        if (page != unused_page) {
          ERROR_LOG("allocate unused page failed");
          continue;
        }
        if (!OSMemory::SetPermission(unused_page, OSMemory::PageSize(), is_exec ? kReadExecute : kReadWrite)) {
          OSMemory::Free(unused_page, OSMemory::PageSize());
          continue;
        }
        DEBUG_LOG("step-2 unused page: %p", unused_page);
        auto page_allocator = new simple_linear_allocator_t((uint8_t *)unused_page, OSMemory::PageSize());
        if (is_exec)
          code_page_allocators.push_back(page_allocator);
        else
          data_page_allocators.push_back(page_allocator);
      }

      return allocNearBlock(in_size, search_range, is_exec);
    }

    return {};
  }
};

inline NearMemoryAllocator gNearMemoryAllocator;
inline NearMemoryAllocator *NearMemoryAllocator::Shared() {
  return &gNearMemoryAllocator;
}
