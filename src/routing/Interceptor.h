#pragma once

#include "base/common.h"
#include "memory/MemoryAllocator.h"
#include "platform/platform.h"
#include "routing/Trampoline.h"

void dobby_routing_lock();
void dobby_routing_unlock();
void dobby_track_near_block(MemBlock block);

struct RoutingLock {
  RoutingLock() {
    dobby_routing_lock();
  }
  ~RoutingLock() {
    dobby_routing_unlock();
  }
  RoutingLock(const RoutingLock &) = delete;
  RoutingLock &operator=(const RoutingLock &) = delete;
};

typedef enum { kFunctionInlineHook, kInstructionInstrument } InterceptRoutingType;

struct InterceptRouting;
struct Interceptor {
  struct Entry {
    uint32_t id = 0;

    struct {
      bool arm_thumb_mode = false;
    } features;

    addr_t fake_func_addr = 0;
    dobby_instrument_callback_t pre_handler = nullptr;
    dobby_instrument_callback_t post_handler = nullptr;

    addr_t addr;

    MemBlock patched;
    MemBlock relocated;

    InterceptRouting *routing = nullptr;
    addr_t leave_addr = 0;
    stl::vector<MemBlock> extra_near_blocks;

    uint8_t *origin_code_ = 0;

    Entry(addr_t addr) {
      this->addr = addr;
    }

    ~Entry() {
    }

    void backup_orig_code() {
      __FUNC_CALL_TRACE__();
      auto orig = (uint8_t *)this->patched.addr();
      uint32_t tramp_size = (uint32_t)this->patched.size;
      origin_code_ = (uint8_t *)operator new(tramp_size);
      memcpy(origin_code_, orig, tramp_size);
    }

    int restore_orig_code() {
      __FUNC_CALL_TRACE__();
      if (!origin_code_)
        return -1;
      addr_t target = patched.addr();
#if defined(__arm__)
      target &= ~(addr_t)1;
#endif
      int ret = dobby_patch_live_code((void *)target, origin_code_, (uint32_t)patched.size, (addr & 1) != 0);
      if (ret == 0 || ret == -2) {
        operator delete(origin_code_);
        origin_code_ = nullptr;
        return 0;
      }
      return ret;
    }

    void feature_set_arm_thumb(bool thumb) {
      features.arm_thumb_mode = thumb;
    }
  };

  stl::vector<Entry *> entries;

  static Interceptor *Shared();

  static addr_t normalize(addr_t addr) {
#if defined(__arm__)
    return addr & ~(addr_t)1;
#else
    return addr;
#endif
  }

  Entry *find(addr_t addr) {
    for (auto *entry : entries) {
      if (normalize(entry->patched.addr()) == normalize(addr))
        return entry;
    }
    return nullptr;
  }

  bool overlaps(addr_t addr, size_t size = 32) {
    addr_t start = normalize(addr);
    for (auto *entry : entries) {
      addr_t entry_start = normalize(entry->patched.addr());
      addr_t entry_end = entry_start + entry->patched.size;
      if (start < entry_end && entry_start < start + size)
        return true;
    }
    return false;
  }

  Entry *remove(addr_t addr) {
    for (auto iter = entries.begin(); iter != entries.end(); iter++) {
      Entry *entry = *iter;
      if (normalize(entry->patched.addr()) == normalize(addr)) {
        entries.erase(iter);
        return entry;
      }
    }
    return nullptr;
  }

  void add(Entry *entry) {
    entries.push_back(entry);
  }

  const Entry *get(int i) {
    return entries[i];
  }

  int count() const {
    return entries.size();
  }
};

inline Interceptor gInterceptor;

inline Interceptor *Interceptor::Shared() {
  return &gInterceptor;
}

void dobby_set_relocation_owner(Interceptor::Entry *entry);
void dobby_release_entry(Interceptor::Entry *entry);
void dobby_retire_entry(Interceptor::Entry *entry);
