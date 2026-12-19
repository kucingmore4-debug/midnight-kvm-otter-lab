#include "base/common.h"
#include "routing/InstructionRelocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static int hex_value(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

int main(int argc, char **argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: %s origin_addr patch_size branch hex_bytes\n", argv[0]);
    return 2;
  }
  addr_t origin_addr = (addr_t)strtoull(argv[1], nullptr, 0);
  size_t patch_size = (size_t)strtoull(argv[2], nullptr, 0);
  bool branch = strtol(argv[3], nullptr, 0) != 0;
  const char *hex = argv[4];
  size_t hex_len = strlen(hex);
  if (patch_size == 0 || patch_size > 4096 || hex_len % 2 != 0 || hex_len / 2 < patch_size)
    return 2;
  size_t byte_count = hex_len / 2;
  uint8_t *bytes = (uint8_t *)calloc(byte_count + 16, 1);
  if (!bytes)
    return 2;
  for (size_t i = 0; i < byte_count; i++) {
    int hi = hex_value(hex[i * 2]);
    int lo = hex_value(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0)
      return 2;
    bytes[i] = (uint8_t)((hi << 4) | lo);
  }

  void *buffer = bytes;
#if defined(TARGET_ARCH_ARM64)
  addr_t page = origin_addr & ~(addr_t)0xfff;
  void *mapped = mmap((void *)page, 0x10000, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  if (mapped == MAP_FAILED)
    return 2;
  memcpy((void *)origin_addr, bytes, byte_count);
  buffer = (void *)origin_addr;
#elif defined(TARGET_ARCH_ARM)
  if (origin_addr & 1)
    buffer = bytes + 1;
#endif

  CodeMemBlock origin(origin_addr, patch_size);
  CodeMemBlock relocated(0, 0);
  GenRelocateCode(buffer, &origin, &relocated, branch);
  if (relocated.addr() == 0 || relocated.size == 0) {
    printf("fail\n");
    return 3;
  }
  printf("%llx %zu %zu ", (unsigned long long)relocated.addr(), relocated.size, origin.size);
  const uint8_t *out = (const uint8_t *)(uintptr_t)(relocated.addr() & ~(addr_t)1);
  for (size_t i = 0; i < relocated.size; i++)
    printf("%02x", out[i]);
  printf("\n");
  return 0;
}
