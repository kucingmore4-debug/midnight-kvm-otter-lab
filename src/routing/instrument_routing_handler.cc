#include "base/common.h"
#include "routing/common_bridge_handler.h"
#include "routing/InstrumentRouting.h"
#include "base/logging.h"

struct Invocation {
  Interceptor::Entry *entry;
  uint64_t return_addr;
};
static thread_local Invocation invocations[64];
static thread_local int invocation_count = 0;

static uint64_t get_return(DobbyRegisterContext *ctx) {
#if defined(__x86_64__)
  return ctx->ret;
#else
  return ctx->lr;
#endif
}
static void set_return(DobbyRegisterContext *ctx, uint64_t value) {
#if defined(__x86_64__)
  ctx->ret = value;
#elif defined(__arm__)
  ctx->lr = (uint32_t)value;
#else
  ctx->lr = value;
#endif
}

extern "C" void instrument_routing_dispatch(Interceptor::Entry *entry, DobbyRegisterContext *ctx) {
  static thread_local const void *active[8];
  static thread_local int active_count = 0;
  bool nested = false;
  for (int i = 0; i < active_count; i++)
    nested = nested || active[i] == (const void *)entry;
  auto instrument_callback_fn = (dobby_instrument_callback_t)entry->pre_handler;
  ctx->is_leave = 0;
  ctx->want_leave = 1;
  if (instrument_callback_fn && !nested) {
    if (active_count < 8)
      active[active_count++] = (const void *)entry;
    instrument_callback_fn((void *)entry->addr, ctx);
    if (active_count > 0 && active[active_count - 1] == (const void *)entry)
      active_count--;
  }
  if (ctx->want_leave && entry->leave_addr && invocation_count < 64 && get_return(ctx) && get_return(ctx) != entry->leave_addr) {
    invocations[invocation_count].entry = entry;
    invocations[invocation_count].return_addr = get_return(ctx);
    invocation_count++;
    set_return(ctx, entry->leave_addr);
  }
  set_routing_bridge_next_hop(ctx, (void *)entry->relocated.addr());
}

extern "C" void instrument_leave_dispatch(Interceptor::Entry *entry, DobbyRegisterContext *ctx) {
  uint64_t return_addr = get_return(ctx);
  int i;
  for (i = invocation_count - 1; i >= 0; i--) {
    if (invocations[i].entry == entry) {
      return_addr = invocations[i].return_addr;
      invocation_count = i;
      break;
    }
  }
  if (return_addr == entry->leave_addr || !return_addr) {
#if defined(__aarch64__)
    if (ctx->fp)
      return_addr = *(uint64_t *)(ctx->fp + 8);
#endif
  }
  ctx->is_leave = 1;
  auto instrument_callback_fn = (dobby_instrument_callback_t)entry->pre_handler;
  if (instrument_callback_fn)
    instrument_callback_fn((void *)entry->addr, ctx);
  uint64_t next = get_return(ctx);
  if (!next || next == entry->leave_addr)
    next = return_addr;
  set_return(ctx, next);
  set_routing_bridge_next_hop(ctx, (void *)next);
}

extern "C" void common_closure_bridge_handler(DobbyRegisterContext *ctx, ClosureTrampoline *tramp) {
  typedef void (*routing_handler_t)(Interceptor::Entry *, DobbyRegisterContext *);
  auto handler = tramp->carry_handler;
  features::strip_code_pointer(handler);
  auto routing_handler = (routing_handler_t)handler;
  routing_handler((Interceptor::Entry *)tramp->carry_data, ctx);
}
