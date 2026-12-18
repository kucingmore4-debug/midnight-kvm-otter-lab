#include "base/common.h"
#include "platform/ProcessRuntime.h"
#include "platform/android_compat.h"
#include "platform/platform.h"

#include <elf.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct MapRange {
  uintptr_t start;
  uintptr_t end;
  int prot;
};

static bool read_maps(MapRange **out, size_t *out_count) {
  *out = nullptr;
  *out_count = 0;
  FILE *fp = fopen("/proc/self/maps", "r");
  if (!fp)
    return false;
  MapRange *ranges = nullptr;
  size_t count = 0;
  size_t capacity = 0;
  char *line = nullptr;
  size_t line_capacity = 0;
  while (getline(&line, &line_capacity, fp) > 0) {
    unsigned long start = 0;
    unsigned long end = 0;
    char perms[5] = {0};
    if (sscanf(line, "%lx-%lx %4s", &start, &end, perms) != 3)
      continue;
    if (count == capacity) {
      size_t grown_capacity = capacity ? capacity * 2 : 256;
      MapRange *grown = (MapRange *)realloc(ranges, grown_capacity * sizeof(MapRange));
      if (!grown) {
        free(ranges);
        free(line);
        fclose(fp);
        return false;
      }
      ranges = grown;
      capacity = grown_capacity;
    }
    int prot = 0;
    if (perms[0] == 'r')
      prot |= PROT_READ;
    if (perms[1] == 'w')
      prot |= PROT_WRITE;
    if (perms[2] == 'x')
      prot |= PROT_EXEC;
    ranges[count].start = (uintptr_t)start;
    ranges[count].end = (uintptr_t)end;
    ranges[count].prot = prot;
    count++;
  }
  free(line);
  fclose(fp);
  *out = ranges;
  *out_count = count;
  return true;
}

// Strip MTE/PAC tag bits for maps/mprotect.
static uintptr_t untag(const void *address) {
#if defined(__aarch64__)
  return (uintptr_t)address & 0x00ffffffffffffffULL;
#else
  return (uintptr_t)address;
#endif
}

static bool range_mapped(const void *address, size_t size, int required_prot) {
  if (!address || size == 0)
    return false;
  uintptr_t begin = untag(address);
  if (size > UINTPTR_MAX - begin)
    return false;
  uintptr_t end = begin + size;
  MapRange *ranges = nullptr;
  size_t count = 0;
  if (!read_maps(&ranges, &count))
    return false;
  bool ok = false;
  uintptr_t cursor = begin;
  for (size_t i = 0; i < count && cursor < end; i++) {
    if (ranges[i].end <= cursor)
      continue;
    if (ranges[i].start > cursor)
      break;
    if (ranges[i].prot == 0 || (ranges[i].prot & required_prot) != required_prot)
      break;
    cursor = ranges[i].end;
  }
  ok = cursor >= end;
  free(ranges);
  return ok;
}

static void put32(uint8_t *buf, uint32_t *pos, uint32_t word) {
  memcpy(buf + *pos, &word, sizeof(word));
  *pos += 4;
}

// imm8: (-1)^s*(1+frac/16)*2^e, e in -3..4; false if inexact.
static bool fp_imm8_from_float(uint32_t bits, uint8_t *out) {
  uint32_t sign = bits >> 31;
  uint32_t exp = (bits >> 23) & 0xff;
  uint32_t mantissa = bits & 0x7fffff;
  int e = (int)exp - 127;
  if (e < -3 || e > 4 || (mantissa & 0x7ffff) != 0)
    return false;
  *out = (uint8_t)((sign << 7) | (((e - 1) & 7) << 4) | (mantissa >> 19));
  return true;
}

static bool fp_imm8_from_double(uint64_t bits, uint8_t *out) {
  uint32_t sign = (uint32_t)(bits >> 63);
  uint32_t exp = (uint32_t)((bits >> 52) & 0x7ff);
  uint64_t mantissa = bits & 0xfffffffffffffULL;
  int e = (int)exp - 1023;
  if (e < -3 || e > 4 || (mantissa & 0xffffffffffffULL) != 0)
    return false;
  *out = (uint8_t)((sign << 7) | (((e - 1) & 7) << 4) | (uint32_t)(mantissa >> 48));
  return true;
}

#if defined(__aarch64__)

static void encode_arm64_int(uint8_t *buf, uint32_t *pos, uint64_t value, bool sf) {
  int chunks = sf ? 4 : 2;
  int nonzero = 0;
  int nonzero_inv = 0;
  for (int i = 0; i < chunks; i++) {
    if (((value >> (16 * i)) & 0xffff) != 0)
      nonzero++;
    if (((~value >> (16 * i)) & 0xffff) != 0)
      nonzero_inv++;
  }
  bool use_movn = nonzero_inv < nonzero;
  bool first = true;
  for (int i = 0; i < chunks; i++) {
    uint32_t chunk = (uint32_t)((value >> (16 * i)) & 0xffff);
    bool needed = use_movn ? chunk != 0xffff : chunk != 0;
    if (!needed && !(first && (nonzero == 0 || nonzero_inv == 0)))
      continue;
    uint32_t base;
    uint32_t imm = chunk;
    if (first) {
      base = use_movn ? 0x12800000u : 0x52800000u;
      if (use_movn)
        imm = (~chunk) & 0xffff;
    } else {
      base = 0x72800000u;
    }
    if (sf)
      base |= 0x80000000u;
    put32(buf, pos, base | ((uint32_t)i << 21) | (imm << 5));
    first = false;
    if (nonzero == 0 || nonzero_inv == 0)
      break;
  }
}

static uint32_t encode_patch(uint8_t *buf, int kind, uint64_t bits) {
  uint32_t pos = 0;
  uint8_t imm8;
  switch (kind) {
  case 0: // bool/int: w0
    encode_arm64_int(buf, &pos, (uint32_t)bits, false);
    break;
  case 1: // long/ptr: x0
    encode_arm64_int(buf, &pos, bits, true);
    break;
  case 2: // float: s0
    if (fp_imm8_from_float((uint32_t)bits, &imm8)) {
      put32(buf, &pos, 0x1e201000u | ((uint32_t)imm8 << 13)); // fmov s0, #imm
    } else {
      encode_arm64_int(buf, &pos, (uint32_t)bits, false);
      put32(buf, &pos, 0x1e270000u); // fmov s0, w0
    }
    break;
  case 3: // double: d0
    if (fp_imm8_from_double(bits, &imm8)) {
      put32(buf, &pos, 0x1e601000u | ((uint32_t)imm8 << 13)); // fmov d0, #imm
    } else {
      encode_arm64_int(buf, &pos, bits, true);
      put32(buf, &pos, 0x9e670000u); // fmov d0, x0
    }
    break;
  default: // void
    break;
  }
  put32(buf, &pos, 0xd65f03c0u); // ret
  return pos;
}

#elif defined(__arm__)

static bool arm_modified_imm(uint32_t value, uint32_t *out) {
  for (int rot = 0; rot < 16; rot++) {
    uint32_t unrotated = rot == 0 ? value : (value << (2 * rot)) | (value >> (32 - 2 * rot));
    if (unrotated <= 0xff) {
      *out = ((uint32_t)rot << 8) | unrotated;
      return true;
    }
  }
  return false;
}

static bool thumb_modified_imm(uint32_t value, uint32_t *out) {
  uint32_t byte = value & 0xff;
  if (value == byte) {
    *out = byte;
    return true;
  }
  if (value == (byte | (byte << 16))) {
    *out = 0x100 | byte;
    return true;
  }
  if (value == ((byte << 8) | (byte << 24))) {
    *out = 0x200 | byte;
    return true;
  }
  if (value == (byte | (byte << 8) | (byte << 16) | (byte << 24))) {
    *out = 0x300 | byte;
    return true;
  }
  for (int rot = 8; rot < 32; rot++) {
    uint32_t unrotated = (value << rot) | (value >> (32 - rot));
    if (unrotated >= 0x80 && unrotated <= 0xff) {
      *out = ((uint32_t)rot << 7) | (unrotated & 0x7f);
      return true;
    }
  }
  return false;
}

static void encode_arm_int(uint8_t *buf, uint32_t *pos, uint32_t reg, uint32_t value, bool thumb) {
  uint32_t imm;
  if (thumb) {
    if (value <= 0xff && reg < 8) {
      uint16_t hw = (uint16_t)(0x2000 | (reg << 8) | value); // movs reg, #imm8
      memcpy(buf + *pos, &hw, sizeof(hw));
      *pos += 2;
      return;
    }
    bool mvn = false;
    if (thumb_modified_imm(value, &imm) || (mvn = thumb_modified_imm(~value, &imm))) {
      uint16_t hw1 = (uint16_t)((mvn ? 0xf06f : 0xf04f) | (((imm >> 11) & 1) << 10));
      uint16_t hw2 = (uint16_t)(((imm >> 8) & 7) << 12 | (reg << 8) | (imm & 0xff));
      memcpy(buf + *pos, &hw1, sizeof(hw1));
      memcpy(buf + *pos + 2, &hw2, sizeof(hw2));
      *pos += 4;
      return;
    }
    // movw reg, #lo16 (+ movt if needed)
    uint32_t lo = value & 0xffff;
    uint16_t hw1 = (uint16_t)(0xf240 | (((lo >> 11) & 1) << 10) | ((lo >> 12) & 0xf));
    uint16_t hw2 = (uint16_t)(((lo >> 8) & 7) << 12 | (reg << 8) | (lo & 0xff));
    memcpy(buf + *pos, &hw1, sizeof(hw1));
    memcpy(buf + *pos + 2, &hw2, sizeof(hw2));
    *pos += 4;
    uint32_t hi = value >> 16;
    if (hi != 0) {
      hw1 = (uint16_t)(0xf2c0 | (((hi >> 11) & 1) << 10) | ((hi >> 12) & 0xf));
      hw2 = (uint16_t)(((hi >> 8) & 7) << 12 | (reg << 8) | (hi & 0xff));
      memcpy(buf + *pos, &hw1, sizeof(hw1));
      memcpy(buf + *pos + 2, &hw2, sizeof(hw2));
      *pos += 4;
    }
    return;
  }
  if (arm_modified_imm(value, &imm)) {
    put32(buf, pos, 0xe3a00000u | (reg << 12) | imm); // mov reg, #imm
    return;
  }
  if (arm_modified_imm(~value, &imm)) {
    put32(buf, pos, 0xe3e00000u | (reg << 12) | imm); // mvn reg, #imm
    return;
  }
  uint32_t lo = value & 0xffff;
  put32(buf, pos, 0xe3000000u | (((lo >> 12) & 0xf) << 16) | (reg << 12) | (lo & 0xfff)); // movw
  uint32_t hi = value >> 16;
  if (hi != 0)
    put32(buf, pos, 0xe3400000u | (((hi >> 12) & 0xf) << 16) | (reg << 12) | (hi & 0xfff)); // movt
}

// Thumb: VFP halfwords swapped vs ARM word.
static void put_vfp(uint8_t *buf, uint32_t *pos, uint32_t word, bool thumb) {
  if (!thumb) {
    put32(buf, pos, word);
    return;
  }
  uint16_t hw1 = (uint16_t)(word >> 16);
  uint16_t hw2 = (uint16_t)(word & 0xffff);
  memcpy(buf + *pos, &hw1, sizeof(hw1));
  memcpy(buf + *pos + 2, &hw2, sizeof(hw2));
  *pos += 4;
}

static uint32_t encode_patch(uint8_t *buf, int kind, uint64_t bits, bool thumb) {
  uint32_t pos = 0;
  uint8_t imm8;
  switch (kind) {
  case 0: // bool/int/long/ptr: r0
  case 1:
    encode_arm_int(buf, &pos, 0, (uint32_t)bits, thumb);
    break;
  // Fill both softfp (r0) and hard-float (s0/d0) returns.
  case 2: // float: r0 + s0
    if (fp_imm8_from_float((uint32_t)bits, &imm8)) {
      put_vfp(buf, &pos, 0xeeb00a00u | (((uint32_t)imm8 >> 4) << 16) | (imm8 & 0xf), thumb); // vmov.f32 s0, #imm
      put_vfp(buf, &pos, 0xee100a10u, thumb);                                                // vmov r0, s0
    } else {
      encode_arm_int(buf, &pos, 0, (uint32_t)bits, thumb);
      put_vfp(buf, &pos, 0xee000a10u, thumb); // vmov s0, r0
    }
    break;
  case 3: // double: r0:r1 + d0
    if (fp_imm8_from_double(bits, &imm8)) {
      put_vfp(buf, &pos, 0xeeb00b00u | (((uint32_t)imm8 >> 4) << 16) | (imm8 & 0xf), thumb); // vmov.f64 d0, #imm
      put_vfp(buf, &pos, 0xec510b10u, thumb);                                                // vmov r0, r1, d0
    } else {
      encode_arm_int(buf, &pos, 0, (uint32_t)bits, thumb);
      encode_arm_int(buf, &pos, 1, (uint32_t)(bits >> 32), thumb);
      put_vfp(buf, &pos, 0xec410b10u, thumb); // vmov d0, r0, r1
    }
    break;
  default: // void
    break;
  }
  if (thumb) {
    uint16_t hw = 0x4770; // bx lr
    memcpy(buf + pos, &hw, sizeof(hw));
    pos += 2;
  } else {
    put32(buf, &pos, 0xe12fff1eu); // bx lr
  }
  return pos;
}

#elif defined(__x86_64__)

static void put_bytes(uint8_t *buf, uint32_t *pos, const uint8_t *bytes, uint32_t count) {
  memcpy(buf + *pos, bytes, count);
  *pos += count;
}

static void encode_x64_eax(uint8_t *buf, uint32_t *pos, uint32_t value) {
  if (value == 0) {
    const uint8_t code[] = {0x31, 0xc0}; // xor eax, eax
    put_bytes(buf, pos, code, sizeof(code));
  } else if ((int32_t)value >= -128 && (int32_t)value <= 127) {
    const uint8_t code[] = {0x6a, (uint8_t)value, 0x58}; // push imm8; pop rax
    put_bytes(buf, pos, code, sizeof(code));
  } else {
    buf[(*pos)++] = 0xb8; // mov eax, imm32
    memcpy(buf + *pos, &value, sizeof(value));
    *pos += 4;
  }
}

static void encode_x64_rax(uint8_t *buf, uint32_t *pos, uint64_t value) {
  if (value <= 127 || ((int64_t)value >= -128 && (int64_t)value < 0)) {
    encode_x64_eax(buf, pos, (uint32_t)value);
    return;
  }
  if (value <= 0xffffffffULL) {
    // push/pop sign-extends; wrong here.
    buf[(*pos)++] = 0xb8;
    uint32_t imm = (uint32_t)value;
    memcpy(buf + *pos, &imm, sizeof(imm));
    *pos += 4;
    return;
  }
  if ((int64_t)value >= INT32_MIN && (int64_t)value <= INT32_MAX) {
    const uint8_t prefix[] = {0x48, 0xc7, 0xc0}; // mov rax, imm32 (sign-extend)
    put_bytes(buf, pos, prefix, sizeof(prefix));
    uint32_t imm = (uint32_t)value;
    memcpy(buf + *pos, &imm, sizeof(imm));
    *pos += 4;
    return;
  }
  const uint8_t prefix[] = {0x48, 0xb8}; // movabs rax, imm64
  put_bytes(buf, pos, prefix, sizeof(prefix));
  memcpy(buf + *pos, &value, sizeof(value));
  *pos += 8;
}

static uint32_t encode_patch(uint8_t *buf, int kind, uint64_t bits) {
  uint32_t pos = 0;
  switch (kind) {
  case 0: // bool/int: eax
    encode_x64_eax(buf, &pos, (uint32_t)bits);
    break;
  case 1: // long/ptr: rax
    encode_x64_rax(buf, &pos, bits);
    break;
  case 2: // float: xmm0
    if ((uint32_t)bits == 0) {
      const uint8_t code[] = {0x0f, 0x57, 0xc0}; // xorps xmm0, xmm0
      put_bytes(buf, &pos, code, sizeof(code));
    } else {
      encode_x64_eax(buf, &pos, (uint32_t)bits);
      const uint8_t code[] = {0x66, 0x0f, 0x6e, 0xc0}; // movd xmm0, eax
      put_bytes(buf, &pos, code, sizeof(code));
    }
    break;
  case 3: // double: xmm0
    if (bits == 0) {
      const uint8_t code[] = {0x66, 0x0f, 0x57, 0xc0}; // xorpd xmm0, xmm0
      put_bytes(buf, &pos, code, sizeof(code));
    } else {
      encode_x64_rax(buf, &pos, bits);
      const uint8_t code[] = {0x66, 0x48, 0x0f, 0x6e, 0xc0}; // movq xmm0, rax
      put_bytes(buf, &pos, code, sizeof(code));
    }
    break;
  default: // void
    break;
  }
  buf[pos++] = 0xc3; // ret
  return pos;
}

#endif

static int apply_patch(void *address, int kind, uint64_t bits) {
  if (!address)
    return -1;
  bool thumb = false;
  uintptr_t target = untag(address);
#if defined(__arm__)
  thumb = (target & 1) != 0;
  target &= ~(uintptr_t)1;
  if (!thumb && (target & 3) != 0)
    return -1;
#elif defined(__aarch64__)
  if ((target & 3) != 0)
    return -1;
#endif
  uint8_t buf[32];
#if defined(__arm__)
  uint32_t size = encode_patch(buf, kind, bits, thumb);
#else
  uint32_t size = encode_patch(buf, kind, bits);
#endif
  if (!range_mapped((void *)target, size, PROT_EXEC))
    return -1;
  int ret = dobby_patch_live_code((void *)target, buf, size, thumb);
  return ret == 0 ? 0 : -1;
}

static const char *base_name(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

static bool module_matches(const RuntimeModule &module, const char *query) {
  if (query[0] == '/')
    return strcmp(module.path, query) == 0 || strcmp(module.name, query) == 0;
  return strcmp(base_name(module.path), query) == 0 || strcmp(base_name(module.name), query) == 0;
}

static bool find_module(const char *module, RuntimeModule *out) {
  if (!module || module[0] == '\0')
    return false;
  auto modules = ProcessRuntime::getModuleMap();
  for (size_t i = 0; i < modules.size(); i++) {
    if (modules[i].load_bias && module_matches(modules[i], module)) {
      *out = modules[i];
      return true;
    }
  }
  // Not in linker enumeration.
  const char *name = base_name(module);
  if (strcmp(name, "linker") == 0 || strcmp(name, "linker64") == 0 || strcmp(name, "[vdso]") == 0 ||
      strcmp(name, "app_process") == 0 || strcmp(name, "app_process32") == 0 ||
      strcmp(name, "app_process64") == 0) {
    RuntimeModule found = ProcessRuntime::getModule(module);
    if (found.load_address) {
      *out = found;
      return true;
    }
  }
  return false;
}

static bool module_range(const RuntimeModule &module, void **out_base, size_t *out_size) {
  if (!module.phdr || module.phnum == 0 || !module.load_bias)
    return false;
  if (module.phnum > 4096 ||
      !range_mapped(module.phdr, (size_t)module.phnum * sizeof(ElfW(Phdr)), PROT_READ))
    return false;
  const ElfW(Phdr) *phdr = (const ElfW(Phdr) *)module.phdr;
  uintptr_t min_vaddr = UINTPTR_MAX;
  uintptr_t max_end = 0;
  for (uint32_t i = 0; i < module.phnum; i++) {
    if (phdr[i].p_type != PT_LOAD)
      continue;
    if ((uintptr_t)phdr[i].p_vaddr < min_vaddr)
      min_vaddr = (uintptr_t)phdr[i].p_vaddr;
    if ((uintptr_t)phdr[i].p_memsz > UINTPTR_MAX - (uintptr_t)phdr[i].p_vaddr)
      return false;
    uintptr_t end = (uintptr_t)phdr[i].p_vaddr + (uintptr_t)phdr[i].p_memsz;
    if (end > max_end)
      max_end = end;
  }
  if (min_vaddr == UINTPTR_MAX || max_end <= min_vaddr)
    return false;
  uintptr_t page = (uintptr_t)compat::page_size();
  uintptr_t start = min_vaddr & ~(page - 1);
  if (max_end > UINTPTR_MAX - (page - 1))
    return false;
  uintptr_t end = (max_end + page - 1) & ~(page - 1);
  if (start > UINTPTR_MAX - (uintptr_t)module.load_bias)
    return false;
  *out_base = (void *)((uintptr_t)module.load_bias + start);
  *out_size = (size_t)(end - start);
  return true;
}

PUBLIC int patchBool(void *address, bool value) {
  return apply_patch(address, 0, value ? 1 : 0);
}

PUBLIC int patchInt(void *address, int value) {
  return apply_patch(address, 0, (uint32_t)value);
}

PUBLIC int patchLong(void *address, long value) {
  return apply_patch(address, 1, (uint64_t)(uintptr_t)value);
}

PUBLIC int patchFloat(void *address, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return apply_patch(address, 2, bits);
}

PUBLIC int patchDouble(void *address, double value) {
  uint64_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return apply_patch(address, 3, bits);
}

PUBLIC int patchPtr(void *address, void *value) {
  return apply_patch(address, 1, (uint64_t)(uintptr_t)value);
}

PUBLIC int patchVoid(void *address) {
  return apply_patch(address, 4, 0);
}

PUBLIC void *moduleBase(const char *module) {
  RuntimeModule found;
  void *base = nullptr;
  size_t size = 0;
  if (!find_module(module, &found) || !module_range(found, &base, &size))
    return nullptr;
  return base;
}

PUBLIC size_t moduleSize(const char *module) {
  RuntimeModule found;
  void *base = nullptr;
  size_t size = 0;
  if (!find_module(module, &found) || !module_range(found, &base, &size))
    return 0;
  return size;
}

PUBLIC int readMemory(void *address, void *buffer, size_t size) {
  if (!buffer)
    return -1;
  if (size == 0)
    return 0;
  if (!range_mapped(address, size, 0))
    return -1;
  compat::SavedProts saved;
  if (!compat::make_target_readable((void *)untag(address), size, &saved))
    return -1;
  memmove(buffer, address, size);
  if (saved.items && !compat::restore_prots(&saved))
    return -1;
  return 0;
}

PUBLIC int writeMemory(void *address, const void *buffer, size_t size) {
  if (!buffer)
    return -1;
  if (size == 0)
    return 0;
  if (!range_mapped(address, size, 0))
    return -1;
  compat::SavedProts saved;
  if (!compat::save_prots((void *)untag(address), size, &saved))
    return -1;
  for (size_t i = 0; i < saved.count; i++) {
    if (saved.items[i].prot == 0) {
      compat::free_saved(&saved);
      return -1;
    }
  }
  // Add PROT_WRITE per page, restore exact prots after.
  uintptr_t page = (uintptr_t)compat::page_size();
  for (size_t i = 0; i < saved.count; i++) {
    if (saved.items[i].prot & PROT_WRITE)
      continue;
    if (!compat::set_range_prot((void *)saved.items[i].page, (size_t)page, saved.items[i].prot | PROT_WRITE)) {
      compat::restore_prots(&saved);
      return -1;
    }
  }
  memmove(address, buffer, size);
  ClearCache((void *)untag(address), (void *)(untag(address) + size));
  if (!compat::restore_prots(&saved))
    return -1;
  return 0;
}

PUBLIC bool isValidPointer(void *address) {
  if (!address)
    return false;
  int prot = compat::query_prot((void *)untag(address));
  return prot > 0;
}
