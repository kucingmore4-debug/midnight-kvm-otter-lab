#pragma once

#include "base/common.h"
#include "routing/Interceptor.h"
#include "routing/Trampoline.h"

extern "C" void instrument_routing_dispatch(Interceptor::Entry *entry, DobbyRegisterContext *ctx);
extern "C" void instrument_leave_dispatch(Interceptor::Entry *entry, DobbyRegisterContext *ctx);

struct ClosureTrampoline : Trampoline {
  void *carry_data;
  void *carry_handler;

  ClosureTrampoline(int type, CodeMemBlock buffer, void *carry_data, void *carry_handler) : Trampoline(type, buffer) {
    this->carry_data = carry_data;
    this->carry_handler = carry_handler;
  }
};

ClosureTrampoline *GenerateClosureTrampoline(void *carry_data, void *carry_handler, bool leave = false);

inline ClosureTrampoline *GenerateLeaveClosureTrampoline(Interceptor::Entry *entry) {
  auto handler = (void *)instrument_leave_dispatch;
  features::strip_code_pointer(handler);
  return GenerateClosureTrampoline(entry, handler, true);
}

inline ClosureTrampoline *GenerateInstrumentClosureTrampoline(Interceptor::Entry *entry) {
  auto handler = (void *)instrument_routing_dispatch;
  features::strip_code_pointer(handler);
  return GenerateClosureTrampoline(entry, handler);
}
