#include "arch/x86/x86_insn_decode.h"
#include "base/tinystl/unordered_map.h"
#include "base/tinystl/vector.h"
#include "platform/xz_decoder.h"
#include "plt/packed_reloc.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, name)                                                                                              \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      printf("FAIL %s\n", name);                                                                                       \
      failures++;                                                                                                      \
    } else {                                                                                                           \
      printf("PASS %s\n", name);                                                                                       \
    }                                                                                                                  \
  } while (0)

static uint32_t decode_len(const uint8_t *bytes) {
  x86_insn_decode_t insn;
  memset(&insn, 0, sizeof(insn));
  x86_options_t options;
  options.mode = 64;
  x86_insn_decode(&insn, (uint8_t *)bytes, &options);
  return insn.length;
}

static void test_decoder() {
  struct Case {
    uint8_t bytes[16];
    uint32_t length;
    const char *name;
  };
  const Case cases[] = {
      {{0x55}, 1, "push rbp"},
      {{0x48, 0x89, 0xe5}, 3, "mov rbp rsp"},
      {{0x48, 0x8b, 0x05, 0x00, 0x00, 0x00, 0x00}, 7, "mov rip relative"},
      {{0xe8, 0x00, 0x00, 0x00, 0x00}, 5, "call rel32"},
      {{0x74, 0x05}, 2, "jz rel8"},
      {{0x0f, 0x85, 0x00, 0x00, 0x00, 0x00}, 6, "jnz rel32"},
      {{0xf3, 0x0f, 0x1e, 0xfa}, 4, "endbr64"},
      {{0x48, 0xb8, 1, 2, 3, 4, 5, 6, 7, 8}, 10, "mov rax imm64"},
      {{0xc3}, 1, "ret"},
      {{0x90}, 1, "nop"},
      {{0x0f, 0x28, 0xc1}, 3, "movaps xmm"},
      {{0x48, 0x83, 0xec, 0x28}, 4, "sub rsp imm8"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    uint32_t length = decode_len(cases[i].bytes);
    if (length != cases[i].length)
      printf("decoder %s expected %u got %u\n", cases[i].name, cases[i].length, length);
    CHECK(length == cases[i].length, cases[i].name);
  }
  uint32_t state = 0x12345678;
  bool bounded = true;
  for (int i = 0; i < 100000; i++) {
    uint8_t bytes[16];
    for (int j = 0; j < 16; j++) {
      state = state * 1664525u + 1013904223u;
      bytes[j] = (uint8_t)(state >> 24);
    }
    if (decode_len(bytes) > 15)
      bounded = false;
  }
  CHECK(bounded, "decoder fuzz length bound");
  const uint8_t overlong[16] = {0x66, 0x2e, 0x2e, 0x2e, 0x2e, 0x2e, 0x2e, 0x2e,
                                0x2e, 0x2e, 0x2e, 0x2e, 0x2e, 0x6b, 0x66, 0x2e};
  CHECK(decode_len(overlong) == 0, "decoder overlong rejected");
}

static void test_tinystl() {
  tinystl::vector<int> values;
  for (int i = 0; i < 1000; i++)
    values.push_back(i);
  bool ok = values.size() == 1000;
  for (int i = 0; i < 1000 && ok; i++)
    ok = values[i] == i;
  CHECK(ok, "tinystl vector");
  values.erase(values.begin() + 10);
  CHECK(values.size() == 999 && values[10] == 11, "tinystl vector erase");

  tinystl::unordered_map<int, int> map;
  for (int i = 0; i < 1000; i++)
    map.insert(tinystl::pair<int, int>(i, i * 3));
  ok = true;
  for (int i = 0; i < 1000 && ok; i++) {
    auto it = map.find(i);
    ok = it != map.end() && it->second == i * 3;
  }
  CHECK(ok, "tinystl unordered_map");
  CHECK(map.find(100000) == map.end(), "tinystl unordered_map miss");
}

static void test_xz() {
  static const uint8_t blob[] = {253, 55,  122, 88,  90,  0,   0,   1,   105, 34,  222, 54,  2,   0,   33,  1,
                                 22,  0,   0,   0,   116, 47,  229, 163, 224, 0,   239, 0,   18,  93,  0,   52,
                                 25,  73,  238, 141, 233, 18,  89,  228, 72,  207, 158, 77,  125, 238, 220, 64,
                                 0,   0,   0,   0,   171, 230, 56,  184, 0,   1,   42,  240, 1,   0,   0,   0,
                                 181, 197, 234, 149, 62,  48,  13,  139, 2,   0,   0,   0,   0,   1,   89,  90};
  uint8_t *out = nullptr;
  size_t out_size = 0;
  int rc = dobby_xz_decompress(blob, sizeof(blob), &out, &out_size, 1u << 20);
  CHECK(rc == 0 && out_size == 240, "xz decompress size");
  bool ok = rc == 0;
  for (int i = 0; ok && i < 20; i++)
    ok = memcmp(out + i * 12, "hello dobby\n", 12) == 0;
  CHECK(ok, "xz decompress content");
  free(out);

  uint8_t corrupt[sizeof(blob)];
  memcpy(corrupt, blob, sizeof(blob));
  corrupt[40] ^= 0xff;
  out = nullptr;
  out_size = 0;
  rc = dobby_xz_decompress(corrupt, sizeof(corrupt), &out, &out_size, 1u << 20);
  CHECK(rc != 0 || out_size != 240, "xz corrupt rejected or changed");
  free(out);
  out = nullptr;
  rc = dobby_xz_decompress(blob, sizeof(blob), &out, &out_size, 16);
  CHECK(rc != 0, "xz output limit");
  free(out);
}

static void collect_reloc(void *ctx, const plt_packed::Reloc &reloc) {
  auto *out = (plt_packed::Reloc *)ctx;
  out[0] = out[1];
  out[1] = reloc;
}

static void test_packed() {
  const uint8_t blob[] = {'A', 'P', 'S', '2', 2, 0x80, 0x20, 2, 0x0f, 8, 0xa3, 0x02, 0x7c};
  plt_packed::Reloc relocs[2] = {};
  bool ok = plt_packed::decode(blob, sizeof(blob), collect_reloc, relocs);
  CHECK(ok && relocs[0].offset == 0x1008 && relocs[1].offset == 0x1010, "packed offsets");
  CHECK(relocs[0].info == 0x123 && relocs[1].info == 0x123, "packed info");
  CHECK(relocs[0].addend == -4 && relocs[1].addend == -8, "packed addends");
  uint8_t corrupt[sizeof(blob)];
  memcpy(corrupt, blob, sizeof(blob));
  corrupt[0] = 'X';
  CHECK(!plt_packed::decode(corrupt, sizeof(corrupt), collect_reloc, relocs), "packed bad magic");
  CHECK(!plt_packed::decode(blob, 6, collect_reloc, relocs), "packed truncated");
}

int main() {
  test_decoder();
  test_tinystl();
  test_xz();
  test_packed();
  printf("host_tests failures=%d\n", failures);
  return failures ? 1 : 0;
}
