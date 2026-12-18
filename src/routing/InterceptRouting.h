#pragma once

#include "routing/Interceptor.h"
#include "memory/AssemblerCodeBuilder.h"
#include "routing/InstructionRelocation.h"
#include "routing/Trampoline.h"
#include "routing/NearBranchTrampoline.h"

Trampoline *GenerateNearTrampolineBuffer(addr_t src, addr_t dst);
Trampoline *GenerateNormalTrampolineBuffer(addr_t from, addr_t to);
// Early unconditional terminator caps the safe patch size.
size_t ShortFunctionLimit(addr_t addr);
size_t SmallPatchSize();
Trampoline *GenerateSmallTrampolineBuffer(addr_t src, addr_t dst, size_t limit);

struct InterceptRouting {
  Interceptor::Entry *entry = 0;
  Trampoline *trampoline = 0;
  Trampoline *near_trampoline = 0;
  int error = 0;

  explicit InterceptRouting(Interceptor::Entry *entry) : entry(entry) {
  }

  virtual ~InterceptRouting() {
    ReleaseResources();
  }

  virtual void ReleaseResources() {
    if (trampoline) {
      trampoline->release();
      delete trampoline;
      trampoline = nullptr;
    }
    if (near_trampoline) {
      near_trampoline->release();
      delete near_trampoline;
      near_trampoline = nullptr;
    }
  }

  virtual void Prepare() {
  }
  virtual void DispatchRouting() {
  }
  void Commit() {
  }

  virtual addr_t TrampolineTarget() {
    UNREACHABLE();
    return -1;
  }

  addr_t trampoline_addr() {
    if (near_trampoline)
      return near_trampoline->addr();
    if (trampoline)
      return trampoline->addr();
    return 0;
  }

  size_t trampoline_size() {
    if (near_trampoline)
      return near_trampoline->size();
    if (trampoline)
      return trampoline->size();
    return 0;
  }

  virtual void Active() {
    __FUNC_CALL_TRACE__();
    addr_t target = entry->addr;
    features::arm_thumb_fix_addr(target);
    auto ret = dobby_patch_live_code((void *)target, (uint8_t *)trampoline_addr(), (uint32_t)trampoline_size(),
                                     (entry->addr & 1) != 0);
    error |= (ret == -1);
  }

  bool GenerateTrampoline() {
    __FUNC_CALL_TRACE__();
    addr_t from = entry->addr;

    addr_t to = TrampolineTarget();

    size_t limit = ShortFunctionLimit(from);
    if (limit) {
      if (limit < SmallPatchSize()) {
        ERROR_LOG("function too short for patch: %zu bytes", limit);
        error = 1;
        return false;
      }
      trampoline = GenerateSmallTrampolineBuffer(from, to, limit);
      if (!trampoline) {
        ERROR_LOG("small trampoline failed for short function");
        error = 1;
        return false;
      }
      return true;
    }

    if (g_enable_near_trampoline) {
      near_trampoline = GenerateNearTrampolineBuffer(from, to);
    }

    if (!near_trampoline) {
      trampoline = GenerateNormalTrampolineBuffer(from, to);
    }
    if (!near_trampoline && !trampoline) {
      error = 1;
      return false;
    }
    return true;
  }

  void GenerateRelocatedCode() {
    __FUNC_CALL_TRACE__();
    if (error || trampoline_addr() == 0 || trampoline_size() == 0) {
      ERROR_LOG("GenerateTrampoline must be called first");
      error = 1;
      return;
    }

    auto code_addr = entry->addr;
    auto preferred_size = trampoline_size();
    auto origin = CodeMemBlock(code_addr, preferred_size);
    auto relocated = CodeMemBlock(0, 0);
    dobby_set_relocation_owner(entry);
    GenRelocateCodeAndBranch((void *)code_addr, &origin, &relocated);
    dobby_set_relocation_owner(nullptr);
    if (relocated.size == 0) {
      error = 1;
      return;
    }
    DEBUG_LOG("origin: %p, size: %zu", (void *)origin.addr(), origin.size);
    debug_hex_log_buffer((uint8_t *)origin.addr(), origin.size);
    DEBUG_LOG("relocated: %p, size: %zu", (void *)relocated.addr(), relocated.size);
    debug_hex_log_buffer((uint8_t *)relocated.addr(), relocated.size);

    entry->patched = origin;
    entry->relocated = relocated;
  }

  void BackupOriginCode() {
    __FUNC_CALL_TRACE__();
    if (error)
      return;
    entry->backup_orig_code();
  }
};
