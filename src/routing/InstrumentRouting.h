#pragma once

#include "base/common.h"
#include "routing/InterceptRouting.h"
#include "routing/ClosureTrampoline.h"

struct InstrumentRouting : InterceptRouting {
  ClosureTrampoline *instrument_tramp = nullptr;
  ClosureTrampoline *leave_tramp = nullptr;

  InstrumentRouting(Interceptor::Entry *entry, dobby_instrument_callback_t pre_handler) : InterceptRouting(entry) {
  }

  ~InstrumentRouting() {
    if (instrument_tramp)
      delete instrument_tramp;
    if (leave_tramp)
      delete leave_tramp;
  }

  addr_t TrampolineTarget() override {
    return instrument_tramp->addr();
  }

  void GenerateInstrumentClosureTrampoline() {
    __FUNC_CALL_TRACE__();
    instrument_tramp = ::GenerateInstrumentClosureTrampoline(entry);
    leave_tramp = ::GenerateLeaveClosureTrampoline(entry);
    if (!instrument_tramp || !leave_tramp)
      error = 1;
    else
      entry->leave_addr = leave_tramp->addr();
  }

  void BuildRouting() {
    __FUNC_CALL_TRACE__();

    GenerateInstrumentClosureTrampoline();
    if (error)
      return;

    GenerateTrampoline();
    if (error)
      return;

    GenerateRelocatedCode();
    if (error)
      return;

    BackupOriginCode();
  }
};

