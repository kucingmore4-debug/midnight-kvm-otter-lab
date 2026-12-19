#include "arch/x86/x86_insn_decode.h"
#include "base/tinystl/unordered_map.h"
#include "base/tinystl/vector.h"
#include "platform/xz_decoder.h"
#include "plt/packed_reloc.h"
#include "platform/elf_parser.h"
#include "platform/maps_parser.h"
#include "base/tinystl/tinystl.h"
#include "base/linear_allocator.h"
#include "memory/CodeMemBuffer.h"
#include "xz_vectors.h"
#undef CHECK

#include <initializer_list>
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

static uint64_t fnv1a(const uint8_t *data, size_t size) {
  uint64_t hash = 1469598103934665603ULL;
  for (size_t i = 0; i < size; i++)
    hash = (hash ^ data[i]) * 1099511628211ULL;
  return hash;
}

static void test_decoder_systematic() {
  bool bounded = true;
  for (int mode : {32, 64}) {
    for (int prefix = 0; prefix < 256; prefix++) {
      for (int opcode = 0; opcode < 256; opcode++) {
        uint8_t bytes[16] = {(uint8_t)prefix, (uint8_t)opcode, 0xc0, 0x24, 0x01, 0x02, 0x03, 0x04,
                             0x05,          0x06,          0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c};
        x86_insn_decode_t insn;
        memset(&insn, 0, sizeof(insn));
        x86_options_t options;
        options.mode = (int8_t)mode;
        x86_insn_decode(&insn, bytes, &options);
        if (insn.length > 15)
          bounded = false;
      }
    }
    for (int second = 0; second < 256; second++) {
      for (int modrm = 0; modrm < 256; modrm += 17) {
        uint8_t bytes[16] = {0x48, 0x0f, (uint8_t)second, (uint8_t)modrm, 0x24, 0x01, 0x02, 0x03,
                             0x04, 0x05, 0x06,          0x07,          0x08, 0x09, 0x0a, 0x0b};
        x86_insn_decode_t insn;
        memset(&insn, 0, sizeof(insn));
        x86_options_t options;
        options.mode = (int8_t)mode;
        x86_insn_decode(&insn, bytes, &options);
        if (insn.length > 15)
          bounded = false;
      }
    }
  }
  CHECK(bounded, "decoder systematic bound");
  uint8_t invalid_mode[16] = {0x90};
  x86_insn_decode_t insn;
  memset(&insn, 0, sizeof(insn));
  x86_options_t options;
  options.mode = 16;
  x86_insn_decode(&insn, (uint8_t *)invalid_mode, &options);
  CHECK(insn.length == 0, "decoder invalid mode");
}

static void test_xz_vectors() {
  for (const auto &vector : kXzVectors) {
    uint8_t *out = nullptr;
    size_t out_size = 0;
    int rc = dobby_xz_decompress(vector.blob, vector.blob_size, &out, &out_size, 1u << 20);
    bool ok = vector.supported ? (rc == 0 && out_size == vector.plain_size &&
                                  (!vector.check_content || fnv1a(out, out_size) == vector.plain_hash))
                               : rc != 0;
    if (!ok)
      printf("xz vector %s rc=%d size=%zu expected=%zu\n", vector.name, rc, out_size, vector.plain_size);
    CHECK(ok, vector.name);
    free(out);
    if (vector.supported && vector.plain_size > 0) {
      out = nullptr;
      rc = dobby_xz_decompress(vector.blob, vector.blob_size, &out, &out_size, vector.plain_size - 1);
      CHECK(rc != 0, "xz vector limit");
      free(out);
    }
    for (size_t cut = 0; cut < vector.blob_size; cut += 13) {
      out = nullptr;
      out_size = 0;
      rc = dobby_xz_decompress(vector.blob, cut, &out, &out_size, 1u << 20);
      if (rc == 0 && out_size == vector.plain_size && vector.check_content &&
          fnv1a(out, out_size) == vector.plain_hash) {
        printf("xz truncation accepted %s cut=%zu\n", vector.name, cut);
        CHECK(false, "xz truncation rejected");
      }
      free(out);
    }
  }
  uint8_t *out = nullptr;
  size_t out_size = 0;
  CHECK(dobby_xz_decompress(nullptr, 1, &out, &out_size, 16) != 0, "xz null src");
  CHECK(dobby_xz_decompress(kXzVectors[0].blob, kXzVectors[0].blob_size, nullptr, &out_size, 16) != 0,
        "xz null dst");
  CHECK(dobby_xz_decompress(kXzVectors[0].blob, kXzVectors[0].blob_size, &out, nullptr, 16) != 0,
        "xz null size");
  CHECK(dobby_xz_decompress(kXzVectors[0].blob, kXzVectors[0].blob_size, &out, &out_size, 0) != 0,
        "xz zero limit");
  for (size_t i = 0; i < sizeof(kXzVectors) / sizeof(kXzVectors[0]); i++) {
    const auto &vector = kXzVectors[i];
    if (vector.blob_size > 300)
      continue;
    uint8_t corrupt[300];
    for (size_t pos = 0; pos < vector.blob_size; pos++) {
      memcpy(corrupt, vector.blob, vector.blob_size);
      corrupt[pos] ^= 0x5a;
      out = nullptr;
      out_size = 0;
      dobby_xz_decompress(corrupt, vector.blob_size, &out, &out_size, 1u << 20);
      free(out);
    }
  }
  CHECK(true, "xz corrupt sweep survived");
}

static size_t put_sleb(uint8_t *out, int64_t value) {
  size_t n = 0;
  bool more = true;
  while (more) {
    uint8_t byte = (uint8_t)(value & 0x7f);
    value >>= 7;
    more = !((value == 0 && !(byte & 0x40)) || (value == -1 && (byte & 0x40)));
    if (more)
      byte |= 0x80;
    out[n++] = byte;
  }
  return n;
}

static void count_packed(void *ctx, const plt_packed::Reloc &reloc) {
  auto *state = (uint64_t *)ctx;
  state[0]++;
  state[1] += reloc.offset + reloc.info + (uint64_t)(reloc.addend + 100);
  state[2] += reloc.has_addend ? 1 : 0;
}

static void test_packed_systematic() {
  for (int flags = 0; flags < 16; flags++) {
    uint8_t blob[256];
    memcpy(blob, "APS2", 4);
    size_t pos = 4;
    pos += put_sleb(blob + pos, 3);
    pos += put_sleb(blob + pos, 0x1000);
    pos += put_sleb(blob + pos, 3);
    pos += put_sleb(blob + pos, flags);
    if (flags & 2)
      pos += put_sleb(blob + pos, 8);
    if (flags & 1)
      pos += put_sleb(blob + pos, 0x123);
    if ((flags & 8) && (flags & 4))
      pos += put_sleb(blob + pos, -4);
    for (int i = 0; i < 3; i++) {
      if (!(flags & 2))
        pos += put_sleb(blob + pos, 8);
      if (!(flags & 1))
        pos += put_sleb(blob + pos, 0x123);
      if ((flags & 8) && !(flags & 4))
        pos += put_sleb(blob + pos, -4);
    }
    uint64_t state[3] = {};
    bool ok = plt_packed::decode(blob, pos, count_packed, state);
    CHECK(ok && state[0] == 3 && state[2] == ((flags & 8) ? 3 : 0), "packed flags");
    for (size_t cut = 0; cut < pos; cut++) {
      uint64_t ignored[3] = {};
      plt_packed::decode(blob, cut, count_packed, ignored);
    }
  }
  const int64_t bad_counts[] = {-1, (1 << 24) + 1};
  for (int64_t count : bad_counts) {
    uint8_t blob[32];
    memcpy(blob, "APS2", 4);
    size_t pos = 4 + put_sleb(blob + 4, count);
    pos += put_sleb(blob + pos, 0);
    CHECK(!plt_packed::decode(blob, pos, nullptr, nullptr), "packed bad count");
  }
  uint8_t blob[64];
  memcpy(blob, "APS2", 4);
  size_t pos = 4 + put_sleb(blob + 4, 1);
  pos += put_sleb(blob + pos, -8);
  CHECK(!plt_packed::decode(blob, pos, nullptr, nullptr), "packed negative offset");
  CHECK(!plt_packed::decode(nullptr, 0, nullptr, nullptr), "packed null");
  uint8_t overflow[64];
  memcpy(overflow, "APS2", 4);
  pos = 4 + put_sleb(overflow + 4, 1);
  pos += put_sleb(overflow + pos, INT64_MAX - 1);
  pos += put_sleb(overflow + pos, 1);
  pos += put_sleb(overflow + pos, 0);
  pos += put_sleb(overflow + pos, 8);
  pos += put_sleb(overflow + pos, 1);
  CHECK(!plt_packed::decode(overflow, pos, nullptr, nullptr), "packed offset overflow");
}

static void test_maps_parser() {
  maps_parser::Entry entry;
  const char *line = "7f0000001000-7f0000002000 r-xp 00001000 08:01 12345 /system/lib64/libc.so\n";
  CHECK(maps_parser::parse_line(line, &entry), "maps valid");
  CHECK(entry.start == 0x7f0000001000ULL && entry.end == 0x7f0000002000ULL && entry.offset == 0x1000 &&
            entry.perm == 5 && entry.dev_major == 8 && entry.dev_minor == 1 && entry.inode == 12345,
        "maps fields");
  CHECK(strcmp(line + entry.path_offset, "/system/lib64/libc.so\n") == 0, "maps path");
  const char *anon = "1000-2000 rw-p 0 00:00 0 \n";
  CHECK(maps_parser::parse_line(anon, &entry) && entry.perm == 3, "maps anon");
  const char *shared = "1000-2000 ---s 0 00:00 0\n";
  CHECK(maps_parser::parse_line(shared, &entry) && entry.perm == 0, "maps shared none");
  const char *bad[] = {"", "1000", "2000-1000 r--p 0 00:00 0", "1000-2000 q--p 0 00:00 0",
                       "1000-2000 r--q 0 00:00 0", "1000-2000 r--p x 00:00 0",
                       "1000-2000 r--p 0 00 0", "1000-2000 r--p 0 00:00 x",
                       "fffffffffffffffff-1000 r--p 0 00:00 0", "1000-2000 r--p 0 100000000:00 0"};
  for (const char *item : bad)
    CHECK(!maps_parser::parse_line(item, &entry), "maps invalid");
  CHECK(!maps_parser::parse_line(nullptr, &entry), "maps null line");
  CHECK(!maps_parser::parse_line(line, nullptr), "maps null out");
}

static void store16(uint8_t *p, uint16_t value, bool little) {
  if (little) { p[0] = value; p[1] = value >> 8; } else { p[0] = value >> 8; p[1] = value; }
}
static void store32(uint8_t *p, uint32_t value, bool little) {
  for (int i = 0; i < 4; i++) p[little ? i : 3 - i] = (uint8_t)(value >> (8 * i));
}
static void store64(uint8_t *p, uint64_t value, bool little) {
  for (int i = 0; i < 8; i++) p[little ? i : 7 - i] = (uint8_t)(value >> (8 * i));
}

static void test_elf_parser() {
  for (bool is64 : {false, true}) {
    for (bool little : {false, true}) {
      uint8_t data[512] = {};
      data[0] = 0x7f; data[1] = 'E'; data[2] = 'L'; data[3] = 'F';
      data[4] = is64 ? 2 : 1; data[5] = little ? 1 : 2; data[6] = 1;
      store16(data + 16, 3, little);
      store16(data + 18, is64 ? 183 : 40, little);
      uint64_t phoff = is64 ? 64 : 52;
      uint64_t shoff = 256;
      if (is64) {
        store64(data + 24, 0x1000, little); store64(data + 32, phoff, little); store64(data + 40, shoff, little);
        store16(data + 52, 64, little); store16(data + 54, 56, little); store16(data + 56, 1, little);
        store16(data + 58, 64, little); store16(data + 60, 2, little); store16(data + 62, 1, little);
      } else {
        store32(data + 24, 0x1000, little); store32(data + 28, (uint32_t)phoff, little);
        store32(data + 32, (uint32_t)shoff, little); store16(data + 40, 52, little);
        store16(data + 42, 32, little); store16(data + 44, 1, little); store16(data + 46, 40, little);
        store16(data + 48, 2, little); store16(data + 50, 1, little);
      }
      uint8_t *phdr = data + phoff;
      store32(phdr, 1, little);
      if (is64) {
        store64(phdr + 8, 0, little); store64(phdr + 16, 0x1000, little);
        store64(phdr + 32, 128, little); store64(phdr + 40, 256, little);
      } else {
        store32(phdr + 4, 0, little); store32(phdr + 8, 0x1000, little);
        store32(phdr + 16, 128, little); store32(phdr + 20, 256, little);
      }
      uint8_t *shdr = data + shoff + (is64 ? 64 : 40);
      store32(shdr, 1, little); store32(shdr + 4, 3, little);
      if (is64) {
        store64(shdr + 24, 400, little); store64(shdr + 32, 8, little);
        store32(shdr + 40, 0, little); store64(shdr + 56, 1, little);
      } else {
        store32(shdr + 16, 400, little); store32(shdr + 20, 8, little);
        store32(shdr + 24, 0, little); store32(shdr + 36, 1, little);
      }
      memcpy(data + 400, "\0.shstrtab\0", 11);
      elf_parser::Header header;
      CHECK(elf_parser::parse_header(data, sizeof(data), &header), "elf valid");
      CHECK(header.is64 == is64 && header.little_endian == little && header.phnum == 1 && header.shnum == 2,
            "elf fields");
      CHECK(elf_parser::program_header(data, sizeof(data), header, 0) == phdr, "elf phdr");
      CHECK(elf_parser::program_header(data, sizeof(data), header, 1) == nullptr, "elf phdr bounds");
      CHECK(elf_parser::program_type(phdr, header) == 1 && elf_parser::program_vaddr(phdr, header) == 0x1000,
            "elf program fields");
      CHECK(elf_parser::program_range_ok(data, sizeof(data), header, 0), "elf program range");
      CHECK(elf_parser::section_header(data, sizeof(data), header, 1) == shdr, "elf shdr");
      CHECK(elf_parser::section_name(shdr, header) == 1 && elf_parser::section_type(shdr, header) == 3,
            "elf section fields");
      CHECK(elf_parser::section_range_ok(data, sizeof(data), header, 1), "elf section range");
      CHECK(elf_parser::section_link(shdr, header) == 0 && elf_parser::section_entsize(shdr, header) == 1,
            "elf section link");
      const char *name = nullptr;
      size_t name_len = 0;
      CHECK(elf_parser::string_at(data + 400, 11, 1, &name, &name_len) && name_len == 9, "elf string");
      CHECK(!elf_parser::string_at(data + 400, 11, 11, &name, &name_len), "elf string bounds");
      uint8_t corrupt[512];
      memcpy(corrupt, data, sizeof(data)); corrupt[0] = 0;
      CHECK(!elf_parser::parse_header(corrupt, sizeof(corrupt), &header), "elf bad magic");
      memcpy(corrupt, data, sizeof(data)); corrupt[4] = 3;
      CHECK(!elf_parser::parse_header(corrupt, sizeof(corrupt), &header), "elf bad class");
      memcpy(corrupt, data, sizeof(data)); corrupt[5] = 3;
      CHECK(!elf_parser::parse_header(corrupt, sizeof(corrupt), &header), "elf bad endian");
      memcpy(corrupt, data, sizeof(data)); corrupt[6] = 2;
      CHECK(!elf_parser::parse_header(corrupt, sizeof(corrupt), &header), "elf bad version");
      CHECK(!elf_parser::parse_header(data, 20, &header), "elf truncated");
    }
  }
  elf_parser::Header header;
  CHECK(!elf_parser::parse_header(nullptr, 0, &header), "elf null");
}

static void test_allocator_and_buffer() {
  uint8_t storage[4096];
  simple_linear_allocator_t allocator(storage, sizeof(storage), 8);
  uint8_t *a = allocator.alloc(24);
  uint8_t *b = allocator.alloc(40, 64);
  CHECK(a && b && ((uintptr_t)b % 64) == 0, "allocator align");
  CHECK(allocator.contains(a) && !allocator.contains(storage - 1), "allocator contains");
  allocator.free(a, 24);
  uint8_t *c = allocator.alloc(16);
  CHECK(c == a, "allocator reuse");
  allocator.free(b, 40);
  allocator.free(c, 16);
  uint8_t *d = allocator.alloc(128);
  CHECK(d != nullptr, "allocator coalesce reuse");
  CHECK(allocator.alloc(0) == nullptr, "allocator zero");
  CHECK(allocator.alloc(16, 3) == nullptr, "allocator bad align");
  CHECK(allocator.alloc(8192) == nullptr, "allocator too large");
  allocator.skip_to(storage + 2048);
  CHECK(allocator.alloc(64) != nullptr, "allocator after skip");
  allocator.free(nullptr, 16);
  allocator.free(storage + 4000, 16);

  linear_allocator_t blocks(storage, sizeof(storage));
  uint8_t *x = blocks.alloc(64);
  uint8_t *y = blocks.alloc(64);
  CHECK(x && y && x != y, "linear blocks");
  blocks.free(x);
  blocks.free(y);
  uint8_t *z = blocks.alloc(128);
  CHECK(z != nullptr, "linear merged reuse");
  blocks.free(nullptr);
  blocks.free(z);

  CodeMemBuffer buffer;
  buffer.Emit<uint32_t>(0x11223344);
  buffer.Emit<uint16_t>(0x5566);
  CHECK(buffer.size() == 6 && buffer.Load<uint32_t>(0) == 0x11223344, "code buffer emit");
  buffer.Store<uint16_t>(4, 0x7788);
  CHECK(buffer.Load<uint16_t>(4) == 0x7788, "code buffer store");
  uint8_t raw[300];
  memset(raw, 0xa5, sizeof(raw));
  buffer.EmitBuffer(raw, sizeof(raw));
  CHECK(buffer.size() == 306, "code buffer grow");
  MemBlock copy = buffer.dup();
  CHECK(copy.size == buffer.size() && memcmp((void *)copy.addr(), buffer.data(), buffer.size()) == 0,
        "code buffer dup");
  operator delete((void *)copy.addr());
}


int main() {
  test_decoder();
  test_tinystl();
  test_xz();
  test_packed();
  test_decoder_systematic();
  test_xz_vectors();
  test_packed_systematic();
  test_maps_parser();
  test_elf_parser();
  test_allocator_and_buffer();
  printf("host_tests failures=%d\n", failures);
  return failures ? 1 : 0;
}
