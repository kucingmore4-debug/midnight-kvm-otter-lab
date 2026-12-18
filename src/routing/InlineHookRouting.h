#pragma once

#include "base/common.h"
#include "routing/InterceptRouting.h"
#include "routing/ClosureTrampoline.h"

struct InlineHookRouting : InterceptRouting {
  addr_t fake_func;

  InlineHookRouting(Interceptor::Entry *entry, addr_t fake_func) : InterceptRouting(entry), fake_func(fake_func) {
  }

  ~InlineHookRouting() override = default;

  addr_t TrampolineTarget() override {
    return fake_func;
  }

  void BuildRouting() {
    __FUNC_CALL_TRACE__();

    GenerateTrampoline();
    if (error)
      return;

    GenerateRelocatedCode();
    if (error)
      return;

    BackupOriginCode();
  }
};

