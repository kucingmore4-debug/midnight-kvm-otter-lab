#include "base/common.h"
#include "platform/ProcessRuntime.h"
#include "platform/android_compat.h"
#include "plt/packed_reloc.h"

#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>

#ifndef PT_LOAD
#define PT_LOAD 1
#endif
#ifndef PT_DYNAMIC
#define PT_DYNAMIC 2
#endif
#ifndef STB_WEAK
#define STB_WEAK 2
#endif
#ifndef DT_PLTRELSZ
#define DT_PLTRELSZ 2
#endif
#ifndef DT_PLTGOT
#define DT_PLTGOT 3
#endif
#ifndef DT_HASH
#define DT_HASH 4
#endif
#ifndef DT_STRTAB
#define DT_STRTAB 5
#endif
#ifndef DT_SYMTAB
#define DT_SYMTAB 6
#endif
#ifndef DT_RELA
#define DT_RELA 7
#endif
#ifndef DT_RELASZ
#define DT_RELASZ 8
#endif
#ifndef DT_RELAENT
#define DT_RELAENT 9
#endif
#ifndef DT_STRSZ
#define DT_STRSZ 10
#endif
#ifndef DT_SYMENT
#define DT_SYMENT 11
#endif
#ifndef DT_REL
#define DT_REL 17
#endif
#ifndef DT_RELSZ
#define DT_RELSZ 18
#endif
#ifndef DT_RELENT
#define DT_RELENT 19
#endif
#ifndef DT_PLTREL
#define DT_PLTREL 20
#endif
#ifndef DT_JMPREL
#define DT_JMPREL 23
#endif
#ifndef DT_GNU_HASH
#define DT_GNU_HASH 0x6ffffef5
#endif
#ifndef DT_VERSYM
#define DT_VERSYM 0x6ffffff0
#endif
#ifndef DT_VERNEED
#define DT_VERNEED 0x6ffffffe
#endif
#ifndef DT_VERNEEDNUM
#define DT_VERNEEDNUM 0x6fffffff
#endif
#ifndef DT_ANDROID_REL
#define DT_ANDROID_REL 0x6000000f
#endif
#ifndef DT_ANDROID_RELSZ
#define DT_ANDROID_RELSZ 0x60000010
#endif
#ifndef DT_ANDROID_RELA
#define DT_ANDROID_RELA 0x60000011
#endif
#ifndef DT_ANDROID_RELASZ
#define DT_ANDROID_RELASZ 0x60000012
#endif

#if defined(__aarch64__)
#define R_JUMP_SLOT 1026
#define R_GLOB_DAT 1025
#define PLTREL_DEFAULT DT_RELA
#elif defined(__arm__)
#define R_JUMP_SLOT 22
#define R_GLOB_DAT 21
#define PLTREL_DEFAULT DT_REL
#elif defined(__x86_64__)
#define R_JUMP_SLOT 7
#define R_GLOB_DAT 6
#define PLTREL_DEFAULT DT_RELA
#else
#error unsupported target architecture
#endif

extern "C" __attribute__((weak)) void *dlvsym(void *, const char *, const char *);

static const size_t kMaxSymbol = 512;
static const size_t kMaxEntries = 512;
static const size_t kMaxCandidates = 512;

struct Entry {
  bool used;
  uintptr_t load_bias;
  uintptr_t slot;
  uintptr_t saved;
  char symbol[kMaxSymbol];
};

struct Candidate {
  uintptr_t load_bias;
  uintptr_t slot;
  uintptr_t current;
  void *original;
};

static Entry g_entries[kMaxEntries];
static pthread_mutex_t g_mutex;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void init_mutex() {
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&g_mutex, &attr);
  pthread_mutexattr_destroy(&attr);
}

struct Lock {
  Lock() {
    pthread_once(&g_once, init_mutex);
    pthread_mutex_lock(&g_mutex);
  }
  ~Lock() {
    pthread_mutex_unlock(&g_mutex);
  }
};

static size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n])
    n++;
  return n;
}

static bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] && a[i] == b[i])
    i++;
  return a[i] == b[i];
}

static bool str_eq_bounded(const char *a, size_t a_len, const char *b) {
  size_t i = 0;
  while (i < a_len && a[i] && a[i] == b[i])
    i++;
  return i < a_len && a[i] == '\0' && b[i] == '\0';
}

static bool str_ends_with(const char *s, const char *suffix) {
  size_t n = str_len(s), m = str_len(suffix);
  if (m > n)
    return false;
  return str_eq(s + n - m, suffix);
}

static const char *base_name(const char *path) {
  const char *base = path;
  for (const char *p = path; *p; p++) {
    if (*p == '/')
      base = p + 1;
  }
  return base;
}

struct DynInfo {
  uintptr_t load_bias;
  const ElfW(Phdr) * phdr;
  uint32_t phnum;
  const ElfW(Sym) * symtab;
  const char *strtab;
  size_t strsz;
  size_t sym_count;
  const ElfW(Rela) * rela;
  size_t rela_count;
  const ElfW(Rel) * rel;
  size_t rel_count;
  const void *jmprel;
  size_t jmprel_count;
  bool jmprel_is_rela;
  const uint8_t *packed_rel;
  size_t packed_rel_size;
  bool packed_rel_present;
  const uint8_t *packed_rela;
  size_t packed_rela_size;
  bool packed_rela_present;
  const uint16_t *versym;
  const ElfW(Verneed) * verneed;
  size_t verneed_count;
};

static bool range_in_module(const DynInfo &info, uintptr_t addr, size_t size) {
  if (addr == 0 || size == 0 || addr + size < addr)
    return false;
  for (uint32_t i = 0; i < info.phnum; i++) {
    const ElfW(Phdr) &ph = info.phdr[i];
    if (ph.p_type != PT_LOAD)
      continue;
    if (ph.p_vaddr > UINTPTR_MAX - info.load_bias)
      continue;
    uintptr_t start = info.load_bias + ph.p_vaddr;
    if (ph.p_memsz > UINTPTR_MAX - start)
      continue;
    uintptr_t end = start + ph.p_memsz;
    if (addr >= start && addr + size <= end && addr + size >= addr)
      return true;
  }
  return false;
}

static bool addr_in_module(const DynInfo &info, uintptr_t addr) {
  return range_in_module(info, addr, 1);
}

static size_t gnu_hash_sym_count(const DynInfo &info, uintptr_t hash_addr) {
  if (!range_in_module(info, hash_addr, 16))
    return 0;
  const uint32_t *header = (const uint32_t *)hash_addr;
  uint32_t buckets_cnt = header[0];
  uint32_t symoffset = header[1];
  uint32_t bloom_cnt = header[2];
  if (buckets_cnt == 0 || buckets_cnt > (1u << 24) || bloom_cnt > (1u << 24))
    return 0;
  uintptr_t buckets_addr = hash_addr + 16 + (uintptr_t)bloom_cnt * sizeof(ElfW(Addr));
  if (!range_in_module(info, buckets_addr, (size_t)buckets_cnt * 4))
    return 0;
  const uint32_t *buckets = (const uint32_t *)buckets_addr;
  const uint32_t *chains = buckets + buckets_cnt;
  size_t count = symoffset;
  for (uint32_t i = 0; i < buckets_cnt; i++) {
    uint32_t v = buckets[i];
    if (v < symoffset)
      continue;
    uint32_t idx = v;
    for (uint32_t guard = 0; guard < (1u << 24); guard++) {
      if (!range_in_module(info, (uintptr_t)(chains + (idx - symoffset)), 4))
        return 0;
      uint32_t chain = chains[idx - symoffset];
      idx++;
      if (idx > count)
        count = idx;
      if (chain & 1u)
        break;
    }
  }
  return count;
}

static bool parse_dynamic(const RuntimeModule &module, DynInfo *out) {
  *out = DynInfo{};
  out->load_bias = (uintptr_t)module.load_bias;
  out->phdr = (const ElfW(Phdr) *)module.phdr;
  out->phnum = module.phnum;
  if (out->load_bias == 0 || !out->phdr || out->phnum == 0 || out->phnum > 1024)
    return false;

  uintptr_t dynamic_addr = 0;
  size_t dynamic_size = 0;
  for (uint32_t i = 0; i < out->phnum; i++) {
    if (out->phdr[i].p_type == PT_DYNAMIC) {
      dynamic_addr = out->load_bias + out->phdr[i].p_vaddr;
      dynamic_size = (size_t)out->phdr[i].p_memsz;
      break;
    }
  }
  if (dynamic_addr == 0 || !range_in_module(*out, dynamic_addr, sizeof(ElfW(Dyn))))
    return false;

  uintptr_t symtab = 0, strtab = 0, hash = 0, gnu_hash = 0;
  uintptr_t rela = 0, rel = 0, jmprel = 0, versym = 0, verneed = 0;
  uintptr_t packed_rel = 0, packed_rela = 0;
  size_t packed_rel_size = 0, packed_rela_size = 0;
  bool packed_rel_present = false, packed_rela_present = false;
  size_t relasz = 0, relaent = sizeof(ElfW(Rela));
  size_t relsz = 0, relent = sizeof(ElfW(Rel));
  size_t pltrelsz = 0, syment = sizeof(ElfW(Sym));
  int64_t pltrel = -1;

  size_t max_dyn = dynamic_size / sizeof(ElfW(Dyn));
  if (max_dyn == 0 || max_dyn > 4096)
    max_dyn = 4096;
  const ElfW(Dyn) *dynamic = (const ElfW(Dyn) *)dynamic_addr;
  for (size_t i = 0; i < max_dyn; i++) {
    if (!range_in_module(*out, (uintptr_t)(dynamic + i), sizeof(ElfW(Dyn))))
      return false;
    int64_t tag = (int64_t)dynamic[i].d_tag;
    uintptr_t val = (uintptr_t)dynamic[i].d_un.d_val;
    uintptr_t raw_ptr = (uintptr_t)dynamic[i].d_un.d_ptr;
    uintptr_t ptr = range_in_module(*out, raw_ptr, 1) ? raw_ptr : out->load_bias + raw_ptr;
    if (tag == DT_NULL)
      break;
    switch (tag) {
      case DT_SYMTAB: symtab = ptr; break;
      case DT_STRTAB: strtab = ptr; break;
      case DT_STRSZ: out->strsz = (size_t)val; break;
      case DT_SYMENT: syment = (size_t)val; break;
      case DT_HASH: hash = ptr; break;
      case DT_GNU_HASH: gnu_hash = ptr; break;
      case DT_RELA: rela = ptr; break;
      case DT_RELASZ: relasz = (size_t)val; break;
      case DT_RELAENT: relaent = (size_t)val; break;
      case DT_REL: rel = ptr; break;
      case DT_RELSZ: relsz = (size_t)val; break;
      case DT_RELENT: relent = (size_t)val; break;
      case DT_JMPREL: jmprel = ptr; break;
      case DT_PLTRELSZ: pltrelsz = (size_t)val; break;
      case DT_PLTREL: pltrel = (int64_t)val; break;
      case DT_VERSYM: versym = ptr; break;
      case DT_VERNEED: verneed = ptr; break;
      case DT_VERNEEDNUM: out->verneed_count = (size_t)val; break;
      case DT_ANDROID_REL: packed_rel = ptr; packed_rel_present = true; break;
      case DT_ANDROID_RELSZ: packed_rel_size = (size_t)val; packed_rel_present = true; break;
      case DT_ANDROID_RELA: packed_rela = ptr; packed_rela_present = true; break;
      case DT_ANDROID_RELASZ: packed_rela_size = (size_t)val; packed_rela_present = true; break;
      default: break;
    }
  }

  if (symtab == 0 || strtab == 0 || out->strsz == 0 || syment != sizeof(ElfW(Sym)))
    return false;
  if (!range_in_module(*out, strtab, out->strsz))
    return false;
  out->symtab = (const ElfW(Sym) *)symtab;
  out->strtab = (const char *)strtab;

  if (hash != 0 && range_in_module(*out, hash, 8))
    out->sym_count = ((const uint32_t *)hash)[1];
  if (out->sym_count == 0 && gnu_hash != 0)
    out->sym_count = gnu_hash_sym_count(*out, gnu_hash);
  if (out->sym_count == 0 || out->sym_count > (1u << 24))
    return false;
  if (!range_in_module(*out, symtab, out->sym_count * sizeof(ElfW(Sym))))
    return false;

  if (rela != 0 && relasz != 0) {
    if (relaent != sizeof(ElfW(Rela)) || relasz % relaent != 0)
      return false;
    if (!range_in_module(*out, rela, relasz))
      return false;
    out->rela = (const ElfW(Rela) *)rela;
    out->rela_count = relasz / relaent;
  }
  if (rel != 0 && relsz != 0) {
    if (relent != sizeof(ElfW(Rel)) || relsz % relent != 0)
      return false;
    if (!range_in_module(*out, rel, relsz))
      return false;
    out->rel = (const ElfW(Rel) *)rel;
    out->rel_count = relsz / relent;
  }
  if (jmprel != 0 && pltrelsz != 0) {
    int64_t kind = pltrel >= 0 ? pltrel : (int64_t)PLTREL_DEFAULT;
    size_t ent = kind == DT_RELA ? sizeof(ElfW(Rela)) : sizeof(ElfW(Rel));
    if (kind != DT_RELA && kind != DT_REL)
      return false;
    if (pltrelsz % ent != 0 || !range_in_module(*out, jmprel, pltrelsz))
      return false;
    out->jmprel = (const void *)jmprel;
    out->jmprel_count = pltrelsz / ent;
    out->jmprel_is_rela = kind == DT_RELA;
  }
  if (packed_rel_present) {
    if (packed_rel_size != 0 && !range_in_module(*out, packed_rel, packed_rel_size))
      return false;
    out->packed_rel = (const uint8_t *)packed_rel;
    out->packed_rel_size = packed_rel_size;
    out->packed_rel_present = true;
  }
  if (packed_rela_present) {
    if (packed_rela_size != 0 && !range_in_module(*out, packed_rela, packed_rela_size))
      return false;
    out->packed_rela = (const uint8_t *)packed_rela;
    out->packed_rela_size = packed_rela_size;
    out->packed_rela_present = true;
  }
  if (versym != 0 && range_in_module(*out, versym, out->sym_count * 2))
    out->versym = (const uint16_t *)versym;
  if (verneed != 0 && out->verneed_count != 0 && out->verneed_count <= 1024 &&
      range_in_module(*out, verneed, sizeof(ElfW(Verneed))))
    out->verneed = (const ElfW(Verneed) *)verneed;
  return true;
}

static const char *version_name(const DynInfo &info, size_t sym_index) {
  if (!info.versym || !info.verneed || sym_index >= info.sym_count)
    return nullptr;
  uint16_t want = info.versym[sym_index] & 0x7fff;
  if (want <= 1)
    return nullptr;
  const ElfW(Verneed) *vn = info.verneed;
  for (size_t i = 0; i < info.verneed_count; i++) {
    if (!range_in_module(info, (uintptr_t)vn, sizeof(ElfW(Verneed))))
      return nullptr;
    const ElfW(Vernaux) *va =
        (const ElfW(Vernaux) *)((uintptr_t)vn + vn->vn_aux);
    for (uint32_t guard = 0; guard < 4096; guard++) {
      if (!range_in_module(info, (uintptr_t)va, sizeof(ElfW(Vernaux))))
        return nullptr;
      if (va->vna_other == want) {
        if (va->vna_name >= info.strsz)
          return nullptr;
        const char *name = info.strtab + va->vna_name;
        size_t remaining = info.strsz - va->vna_name;
        for (size_t k = 0; k < remaining; k++) {
          if (name[k] == '\0')
            return name;
        }
        return nullptr;
      }
      if (va->vna_next == 0)
        break;
      va = (const ElfW(Vernaux) *)((uintptr_t)va + va->vna_next);
    }
    if (vn->vn_next == 0)
      break;
    vn = (const ElfW(Verneed) *)((uintptr_t)vn + vn->vn_next);
  }
  return nullptr;
}

static void *resolve_original(const RuntimeModule &module, const DynInfo &info, size_t sym_index,
                       const char *symbol_name, uintptr_t current, bool weak, bool allow_zero, bool *ok) {
  *ok = false;
  if (current == 0 && !allow_zero) {
    *ok = weak;
    return nullptr;
  }
  if (current != 0 && !addr_in_module(info, current)) {
    *ok = true;
    return (void *)current;
  }
  const char *version = version_name(info, sym_index);
  void *handle = nullptr;
  if (module.path[0] != '\0')
    handle = dlopen(module.path, RTLD_NOW | RTLD_NOLOAD);
  if (!handle && module.name[0] != '\0' && !str_eq(module.name, module.path))
    handle = dlopen(module.name, RTLD_NOW | RTLD_NOLOAD);
  if (!handle && module.path[0] != '\0')
    handle = dlopen(base_name(module.path), RTLD_NOW | RTLD_NOLOAD);

  void *resolved = nullptr;
  if (handle) {
    if (version && dlvsym)
      resolved = dlvsym(handle, symbol_name, version);
    if (!resolved)
      resolved = dlsym(handle, symbol_name);
    dlclose(handle);
  }
  if (!resolved) {
    if (version && dlvsym)
      resolved = dlvsym(RTLD_DEFAULT, symbol_name, version);
    if (!resolved)
      resolved = dlsym(RTLD_DEFAULT, symbol_name);
  }
  if (resolved) {
    *ok = true;
    return resolved;
  }
  if (weak) {
    *ok = true;
    return nullptr;
  }
  return nullptr;
}

static uint32_t reloc_sym(uint64_t info) {
#if defined(__LP64__)
  return (uint32_t)(info >> 32);
#else
  return (uint32_t)(info >> 8);
#endif
}

static uint32_t reloc_type(uint64_t info) {
#if defined(__LP64__)
  return (uint32_t)info;
#else
  return (uint32_t)(info & 0xff);
#endif
}

static bool slot_registered(uintptr_t slot) {
  for (size_t i = 0; i < kMaxEntries; i++) {
    if (g_entries[i].used && g_entries[i].slot == slot)
      return true;
  }
  return false;
}

static size_t free_entries() {
  size_t n = 0;
  for (size_t i = 0; i < kMaxEntries; i++) {
    if (!g_entries[i].used)
      n++;
  }
  return n;
}

static int write_slot(uintptr_t slot, uintptr_t value) {
  compat::SavedProts saved;
  if (!compat::save_prots((void *)slot, sizeof(void *), &saved))
    return -1;
  int prot = saved.count > 0 ? saved.items[0].prot : 0;
  if (prot == 0) {
    compat::free_saved(&saved);
    return -1;
  }
  bool need_mprotect = !(prot & PROT_WRITE);
  if (need_mprotect && !compat::set_range_prot((void *)slot, sizeof(void *), prot | PROT_WRITE)) {
    compat::free_saved(&saved);
    return -1;
  }
  __atomic_store_n((uintptr_t *)slot, value, __ATOMIC_RELEASE);
  if (need_mprotect)
    return compat::restore_prots(&saved) ? 0 : -2;
  compat::free_saved(&saved);
  return 0;
}

struct CollectResult {
  size_t added;
  bool found_any;
  bool already_hooked;
  bool unresolvable;
  bool corrupt;
};

static void consider_reloc(const RuntimeModule &module, const DynInfo &info, const char *symbol_name,
                    uintptr_t r_offset, uint32_t r_type, uint32_t r_sym, Candidate *candidates,
                    size_t *candidate_count, CollectResult *result, bool from_packed = false) {
  if (r_type != R_JUMP_SLOT && r_type != R_GLOB_DAT)
    return;
  if (r_sym == 0 || r_sym >= info.sym_count)
    return;
  const ElfW(Sym) &sym = info.symtab[r_sym];
  if (sym.st_name >= info.strsz)
    return;
  if (!str_eq_bounded(info.strtab + sym.st_name, info.strsz - sym.st_name, symbol_name))
    return;
  if (r_offset > UINTPTR_MAX - info.load_bias)
    return;
  uintptr_t slot = info.load_bias + r_offset;
  if (slot % sizeof(void *) != 0 || !range_in_module(info, slot, sizeof(void *)))
    return;
  result->found_any = true;
  for (size_t i = 0; i < *candidate_count; i++) {
    if (candidates[i].slot == slot)
      return;
  }
  if (slot_registered(slot)) {
    result->already_hooked = true;
    return;
  }
  if (*candidate_count >= kMaxCandidates) {
    result->unresolvable = true;
    return;
  }
  uintptr_t current = __atomic_load_n((uintptr_t *)slot, __ATOMIC_ACQUIRE);
  bool weak = (sym.st_info >> 4) == STB_WEAK;
  bool ok = false;
  void *original = resolve_original(module, info, r_sym, symbol_name, current, weak, from_packed, &ok);
  if (!ok) {
    result->unresolvable = true;
    return;
  }
  Candidate &cand = candidates[*candidate_count];
  cand.load_bias = info.load_bias;
  cand.slot = slot;
  cand.current = current;
  cand.original = original;
  (*candidate_count)++;
  result->added++;
}

struct PackedCtx {
  const RuntimeModule *module;
  const DynInfo *info;
  const char *symbol_name;
  Candidate *candidates;
  size_t *candidate_count;
  CollectResult *result;
};

static void consider_packed(void *ctx, const plt_packed::Reloc &reloc) {
  PackedCtx *packed = (PackedCtx *)ctx;
  consider_reloc(*packed->module, *packed->info, packed->symbol_name, (uintptr_t)reloc.offset,
                 reloc_type(reloc.info), reloc_sym(reloc.info), packed->candidates, packed->candidate_count,
                 packed->result, true);
}

static CollectResult collect_module(const RuntimeModule &module, const char *symbol_name, Candidate *candidates,
                             size_t *candidate_count) {
  CollectResult result{};
  DynInfo info;
  if (!parse_dynamic(module, &info))
    return result;
  if ((info.packed_rel_present && !plt_packed::decode(info.packed_rel, info.packed_rel_size, nullptr, nullptr)) ||
      (info.packed_rela_present &&
       !plt_packed::decode(info.packed_rela, info.packed_rela_size, nullptr, nullptr))) {
    result.corrupt = true;
    return result;
  }
  for (size_t i = 0; i < info.rela_count; i++) {
    consider_reloc(module, info, symbol_name, info.rela[i].r_offset,
                   reloc_type(info.rela[i].r_info), reloc_sym(info.rela[i].r_info),
                   candidates, candidate_count, &result);
  }
  for (size_t i = 0; i < info.rel_count; i++) {
    consider_reloc(module, info, symbol_name, info.rel[i].r_offset, reloc_type(info.rel[i].r_info), reloc_sym(info.rel[i].r_info), candidates, candidate_count, &result);
  }
  if (info.jmprel_is_rela) {
    const ElfW(Rela) *entries = (const ElfW(Rela) *)info.jmprel;
    for (size_t i = 0; i < info.jmprel_count; i++) {
      consider_reloc(module, info, symbol_name, entries[i].r_offset,
                     reloc_type(entries[i].r_info), reloc_sym(entries[i].r_info),
                     candidates, candidate_count, &result);
    }
  } else if (info.jmprel) {
    const ElfW(Rel) *entries = (const ElfW(Rel) *)info.jmprel;
    for (size_t i = 0; i < info.jmprel_count; i++) {
      consider_reloc(module, info, symbol_name, entries[i].r_offset,
                     reloc_type(entries[i].r_info), reloc_sym(entries[i].r_info),
                     candidates, candidate_count, &result);
    }
  }
  PackedCtx packed{&module, &info, symbol_name, candidates, candidate_count, &result};
  if (info.packed_rel_present)
    plt_packed::decode(info.packed_rel, info.packed_rel_size, consider_packed, &packed);
  if (info.packed_rela_present)
    plt_packed::decode(info.packed_rela, info.packed_rela_size, consider_packed, &packed);
  return result;
}

static bool is_own_module(const RuntimeModule &module) {
  DynInfo info;
  info.load_bias = (uintptr_t)module.load_bias;
  info.phdr = (const ElfW(Phdr) *)module.phdr;
  info.phnum = module.phnum;
  if (info.load_bias == 0 || !info.phdr)
    return false;
  return addr_in_module(info, (uintptr_t)(void *)&DobbyImportTableReplace);
}

static bool is_linker_module(const RuntimeModule &module) {
  const char *name = base_name(module.name[0] ? module.name : module.path);
  return str_eq(name, "linker") || str_eq(name, "linker64") || str_eq(name, "[vdso]");
}

static void register_candidate(const Candidate &cand, const char *symbol_name) {
  for (size_t i = 0; i < kMaxEntries; i++) {
    if (g_entries[i].used)
      continue;
    g_entries[i].used = true;
    g_entries[i].load_bias = cand.load_bias;
    g_entries[i].slot = cand.slot;
    g_entries[i].saved = cand.current;
    size_t n = str_len(symbol_name);
    for (size_t j = 0; j < n; j++)
      g_entries[i].symbol[j] = symbol_name[j];
    g_entries[i].symbol[n] = '\0';
    return;
  }
}

PUBLIC int DobbyImportTableReplace(const char *image_name, const char *symbol_name, void *fake_func,
                                   void **out_origin_func) {
  if (!symbol_name || symbol_name[0] == '\0' || str_len(symbol_name) >= kMaxSymbol || !fake_func)
    return -1;
  if (image_name && image_name[0] == '\0')
    return -1;

  Lock lock;
  static Candidate candidates[kMaxCandidates];
  size_t candidate_count = 0;
  bool single = image_name != nullptr;

  if (single) {
    RuntimeModule module = ProcessRuntime::getModule(image_name);
    if (module.load_bias == nullptr)
      return -1;
    CollectResult result = collect_module(module, symbol_name, candidates, &candidate_count);
    if (result.corrupt || !result.found_any || result.already_hooked || result.unresolvable || candidate_count == 0)
      return -1;
  } else {
    auto modules = ProcessRuntime::getModuleMap();
    size_t module_count = modules.size();
    for (size_t i = 0; i < module_count; i++) {
      RuntimeModule module = modules[i];
      if (module.load_bias == nullptr || is_linker_module(module) || is_own_module(module))
        continue;
      collect_module(module, symbol_name, candidates, &candidate_count);
    }
    if (candidate_count == 0)
      return -1;
  }

  if (free_entries() < candidate_count)
    return -1;

  size_t written = 0;
  void *first_original = nullptr;
  for (size_t i = 0; i < candidate_count; i++) {
    if (write_slot(candidates[i].slot, (uintptr_t)fake_func) == -1) {
      for (size_t j = 0; j < i; j++) {
        if (candidates[j].slot != 0)
          write_slot(candidates[j].slot, candidates[j].current);
      }
      return -1;
    }
    register_candidate(candidates[i], symbol_name);
    if (written == 0)
      first_original = candidates[i].original;
    written++;
  }
  if (written == 0)
    return -1;
  if (out_origin_func)
    *out_origin_func = first_original;
  return 0;
}

PUBLIC int DobbyImportTableRestore(const char *image_name, const char *symbol_name) {
  if (!symbol_name || symbol_name[0] == '\0')
    return -1;
  if (image_name && image_name[0] == '\0')
    return -1;

  Lock lock;
  uintptr_t want_bias = 0;
  if (image_name) {
    RuntimeModule module = ProcessRuntime::getModule(image_name);
    if (module.load_bias == nullptr)
      return -1;
    want_bias = (uintptr_t)module.load_bias;
  }

  size_t matched = 0;
  size_t restored = 0;
  for (size_t i = 0; i < kMaxEntries; i++) {
    if (!g_entries[i].used || !str_eq(g_entries[i].symbol, symbol_name))
      continue;
    if (image_name && g_entries[i].load_bias != want_bias)
      continue;
    matched++;
    if (write_slot(g_entries[i].slot, g_entries[i].saved) != -1) {
      g_entries[i].used = false;
      restored++;
    }
  }
  if (matched == 0 || restored != matched)
    return -1;
  return 0;
}
