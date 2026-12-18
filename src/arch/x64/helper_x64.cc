#include "base/platform_detect_macro.h"
#if defined(TARGET_ARCH_X64)

#include "base/common.h"

#include "routing/common_bridge_handler.h"

void set_routing_bridge_next_hop(DobbyRegisterContext *ctx, void *address) {
  ctx->ret = (uint64_t)address;
}

void get_routing_bridge_next_hop(DobbyRegisterContext *ctx, void *address) {
}

#endif
