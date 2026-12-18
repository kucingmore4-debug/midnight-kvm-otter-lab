#pragma once

#include <stddef.h>
#include <stdint.h>
#if defined(__aarch64__)
#include <sys/auxv.h>
#endif

namespace features {

template <typename T> inline T arm_thumb_fix_addr(T &addr) {
#if defined(__arm__) || defined(__aarch64__)
  addr = (T)((uintptr_t)addr & ~1);
#endif
  return addr;
}

template <typename T> inline T strip_code_pointer(T &addr) {
#if defined(__aarch64__)
  if (addr) {
    // xpaci is UNDEFINED on CPUs without FEAT_PAuth, so gate on HWCAP_PACA.
    static const bool has_paca = (getauxval(AT_HWCAP) & (1ul << 27)) != 0;
    if (has_paca) {
      uintptr_t value = (uintptr_t)addr;
      __asm__ volatile(".arch_extension pauth\nxpaci %0" : "+r"(value));
      addr = (T)value;
    }
  }
#endif
  return addr;
}

}
