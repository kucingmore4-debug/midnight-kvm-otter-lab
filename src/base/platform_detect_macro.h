#pragma once

#if defined(__arm__)
#define TARGET_ARCH_ARM 1
#elif defined(__arm64__) || defined(__aarch64__)
#define TARGET_ARCH_ARM64 1
#elif defined(__x86_64__)
#define TARGET_ARCH_X64 1
#else
#error unsupported target architecture
#endif
