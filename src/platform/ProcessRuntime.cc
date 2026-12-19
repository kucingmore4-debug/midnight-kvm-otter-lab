#include "base/common.h"

#include "platform/ProcessRuntime.h"
#include "platform/xz_decoder.h"
#include "platform/elf_parser.h"
#include "platform/maps_parser.h"
#include "memory/MemoryAllocator.h"
#undef min
#undef max

#include <android/api-level.h>
#include <ctype.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

extern "C" {
__attribute__((weak)) int dl_iterate_phdr(int (*)(struct dl_phdr_info *, size_t, void *), void *);
__attribute__((weak)) unsigned long getauxval(unsigned long);
}


static uintptr_t dynamic_ptr(uintptr_t load_bias, const ElfW(Phdr) *phdr, uint32_t phnum, uintptr_t value) {
  if (phdr) {
    for (uint32_t i = 0; i < phnum; i++) {
      if (phdr[i].p_type != PT_LOAD)
        continue;
      uintptr_t start = load_bias + phdr[i].p_vaddr;
      uintptr_t end = start + phdr[i].p_memsz;
      if (value >= start && value < end)
        return value;
    }
  }
  return load_bias + value;
}

struct runtime_elf_ctx_t {
  char pathname[1024];
  uintptr_t load_bias;
  uintptr_t base;
  const ElfW(Phdr) * phdr;
  uint32_t phnum;
  void *force_handle;
  bool dyn_ready;
  ElfW(Sym) * dynsym;
  const char *dynstr;
  size_t dynstr_len;
  struct {
    const uint32_t *buckets;
    uint32_t buckets_cnt;
    const uint32_t *chains;
    uint32_t chains_cnt;
  } sysv_hash;
  struct {
    const uint32_t *buckets;
    uint32_t buckets_cnt;
    const uint32_t *chains;
    uint32_t symoffset;
    const ElfW(Addr) * bloom;
    uint32_t bloom_cnt;
    uint32_t bloom_shift;
  } gnu_hash;
  bool sym_ready;
  bool sym_loading;
  pthread_t sym_owner;
  pthread_mutex_t sym_mutex;
  ElfW(Sym) * symtab;
  size_t symtab_num;
  char *strtab;
  size_t strtab_len;
  runtime_elf_ctx_t *next;
};

struct runtime_match_rule_t {
  int type;
  const char *value;
};

struct runtime_module_state_t;
using runtime_module_cb_t = int (*)(RuntimeModule *, void *);

struct runtime_module_state_t {
  int api_level_cache = -1;
  size_t page_size_cache = 0;
  pthread_mutex_t api_mutex = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_t *linker_mutex = nullptr;
  void *linker_dlopen = nullptr;
  bool linker_inited = false;
  bool linker_initializing = false;
  pthread_t linker_owner = {};
  pthread_mutex_t linker_init_mutex = PTHREAD_MUTEX_INITIALIZER;
  void *caller_addr[4] = {};
  size_t caller_cursor[4] = {1, 1, 4, 3};
  bool caller_inited = false;
  bool caller_initializing = false;
  pthread_t caller_owner = {};
  pthread_mutex_t caller_init_mutex = PTHREAD_MUTEX_INITIALIZER;
  runtime_elf_ctx_t *cache_head = nullptr;
  pthread_mutex_t cache_mutex = PTHREAD_MUTEX_INITIALIZER;

  bool (*init_begin)(bool *, bool *, pthread_t *, pthread_mutex_t *) =
      [](bool *inited, bool *initializing, pthread_t *owner, pthread_mutex_t *mutex) -> bool {
    if (__atomic_load_n(inited, __ATOMIC_ACQUIRE))
      return false;
    if (__atomic_load_n(initializing, __ATOMIC_ACQUIRE) && pthread_equal(*owner, pthread_self()))
      return false;
    pthread_mutex_lock(mutex);
    if (__atomic_load_n(inited, __ATOMIC_RELAXED)) {
      pthread_mutex_unlock(mutex);
      return false;
    }
    __atomic_store_n(initializing, true, __ATOMIC_RELEASE);
    *owner = pthread_self();
    return true;
  };

  void (*init_end)(bool *, bool *, pthread_mutex_t *) =
      [](bool *inited, bool *initializing, pthread_mutex_t *mutex) {
    __atomic_store_n(inited, true, __ATOMIC_RELEASE);
    __atomic_store_n(initializing, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(mutex);
  };

  bool (*starts_with)(const char *, const char *) = [](const char *str, const char *start) -> bool {
    while (*str && *str == *start) {
      str++;
      start++;
    }
    return '\0' == *start;
  };

  bool (*ends_with)(const char *, const char *) = [](const char *str, const char *ending) -> bool {
    size_t str_len = strlen(str);
    size_t ending_len = strlen(ending);
    if (ending_len > str_len)
      return false;
    return 0 == strcmp(str + (str_len - ending_len), ending);
  };

  size_t (*trim_ending)(char *) = [](char *start) -> size_t {
    char *end = start + strlen(start);
    while (start < end && isspace((int)(*(end - 1)))) {
      end--;
      *end = '\0';
    }
    return (size_t)(end - start);
  };

  int (*api_level)(runtime_module_state_t *) = [](runtime_module_state_t *self) -> int {
    int val = __atomic_load_n(&self->api_level_cache, __ATOMIC_ACQUIRE);
    if (val >= 0)
      return val;
    pthread_mutex_lock(&self->api_mutex);
    val = __atomic_load_n(&self->api_level_cache, __ATOMIC_RELAXED);
    if (val < 0) {
      val = android_get_device_api_level();
      if (val < 0) {
        char buf[128];
        FILE *fp = fopen("/system/build.prop", "r");
        if (fp) {
          while (fgets(buf, sizeof(buf), fp)) {
            if (self->starts_with(buf, "ro.build.version.sdk=")) {
              val = atoi(buf + 21);
              break;
            }
          }
          fclose(fp);
        }
        if (val <= 0)
          val = -1;
      }
      if (val < 16)
        val = 16;
      __atomic_store_n(&self->api_level_cache, val, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&self->api_mutex);
    return val;
  };

  size_t (*page_size)(runtime_module_state_t *) = [](runtime_module_state_t *self) -> size_t {
    size_t val = __atomic_load_n(&self->page_size_cache, __ATOMIC_ACQUIRE);
    if (val != 0)
      return val;
    pthread_mutex_lock(&self->api_mutex);
    val = __atomic_load_n(&self->page_size_cache, __ATOMIC_RELAXED);
    if (val == 0) {
      long ps = sysconf(_SC_PAGESIZE);
      val = ps > 0 ? (size_t)ps : 4096;
      __atomic_store_n(&self->page_size_cache, val, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&self->api_mutex);
    return val;
  };

  unsigned long (*auxval)(unsigned long) = [](unsigned long type) -> unsigned long {
    return getauxval ? getauxval(type) : 0;
  };

  uintptr_t (*min_vaddr)(const ElfW(Phdr) *, uint32_t) =
      [](const ElfW(Phdr) * phdr, uint32_t phnum) -> uintptr_t {
    uintptr_t result = UINTPTR_MAX;
    if (!phdr)
      return result;
    for (uint32_t i = 0; i < phnum; i++) {
      if (PT_LOAD == phdr[i].p_type && result > phdr[i].p_vaddr)
        result = phdr[i].p_vaddr;
    }
    return result;
  };

  int (*pathname_from_maps)(runtime_module_state_t *, uintptr_t, char *, size_t, FILE **) =
      [](runtime_module_state_t *self, uintptr_t base, char *buf, size_t buf_len, FILE **maps) -> int {
    if (!*maps) {
      *maps = fopen("/proc/self/maps", "r");
      if (!*maps)
        return -1;
    } else {
      rewind(*maps);
    }
    char line[1024];
    while (fgets(line, sizeof(line), *maps)) {
      uintptr_t start = 0, end = 0;
      if (2 != sscanf(line, "%" SCNxPTR "-%" SCNxPTR " r", &start, &end))
        continue;
      if (base < start)
        break;
      if (base >= end)
        continue;
      char *pathname = strchr(line, '/');
      if (!pathname)
        break;
      self->trim_ending(pathname);
      snprintf(buf, buf_len, "%s", pathname);
      return 0;
    }
    return -1;
  };

  int (*iterate_maps)(runtime_module_state_t *, runtime_module_cb_t, void *) =
      [](runtime_module_state_t *self, runtime_module_cb_t cb, void *arg) -> int {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
      return 0;
    int r = 0;
    char buf1[1024], buf2[1024];
    char *line = buf1;
    uintptr_t prev_base = 0;
    bool try_next_line = false;
    while (fgets(line, sizeof(buf1), maps)) {
      uintptr_t base = 0, offset = 0;
      char exec = 0;
      uintptr_t end_addr = 0;
      if (4 != sscanf(line, "%" SCNxPTR "-%" SCNxPTR " r%*c%cp %" SCNxPTR " ", &base, &end_addr, &exec, &offset)) {
        try_next_line = false;
        continue;
      }
      if ('-' == exec && 0 == offset) {
        prev_base = base;
        line = (line == buf1 ? buf2 : buf1);
        try_next_line = true;
        continue;
      }
      if ('x' == exec) {
        char *pathname = nullptr;
        bool bad = false;
        if (try_next_line && 0 != offset) {
          char *prev = (line == buf1 ? buf2 : buf1);
          char *prev_pathname = strchr(prev, '/');
          pathname = strchr(line, '/');
          if (!prev_pathname || !pathname) {
            bad = true;
          } else {
            self->trim_ending(prev_pathname);
            self->trim_ending(pathname);
            if (0 != strcmp(prev_pathname, pathname)) {
              bad = true;
            } else {
              base = prev_base;
              offset = 0;
            }
          }
        }
        if (!bad && 0 != offset)
          bad = true;
        if (!bad && !pathname) {
          pathname = strchr(line, '/');
          if (!pathname)
            bad = true;
          else
            self->trim_ending(pathname);
        }
        if (!bad && 0 != memcmp((void *)base, ELFMAG, SELFMAG))
          bad = true;
        if (!bad) {
          ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)base;
          const ElfW(Phdr) *phdr = (const ElfW(Phdr) *)(base + ehdr->e_phoff);
          uintptr_t min_vaddr = self->min_vaddr(phdr, ehdr->e_phnum);
          if (UINTPTR_MAX != min_vaddr && base >= min_vaddr) {
            RuntimeModule module = {};
            module.load_address = (void *)base;
            module.load_bias = (void *)(base - min_vaddr);
            module.phdr = phdr;
            module.phnum = ehdr->e_phnum;
            snprintf(module.path, sizeof(module.path), "%s", pathname);
            snprintf(module.name, sizeof(module.name), "%s", pathname);
            r = cb(&module, arg);
            if (r != 0)
              break;
          }
        }
      }
      try_next_line = false;
    }
    fclose(maps);
    return r;
  };

  int (*iterate_linker)(runtime_module_state_t *, runtime_module_cb_t, void *, int) =
      [](runtime_module_state_t *self, runtime_module_cb_t cb, void *arg, int full_pathname) -> int {
    if (!dl_iterate_phdr)
      return 0;
    int api = self->api_level(self);
    uintptr_t linker_load_bias = 0;
    uintptr_t linker_base = (uintptr_t)self->auxval(AT_BASE);
    if (linker_base != 0 && 0 == memcmp((void *)linker_base, ELFMAG, SELFMAG)) {
      ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)linker_base;
      const ElfW(Phdr) *phdr = (const ElfW(Phdr) *)(linker_base + ehdr->e_phoff);
      uintptr_t min_vaddr = self->min_vaddr(phdr, ehdr->e_phnum);
      if (UINTPTR_MAX != min_vaddr && linker_base >= min_vaddr) {
        RuntimeModule module = {};
        module.load_address = (void *)linker_base;
        module.load_bias = (void *)(linker_base - min_vaddr);
        module.phdr = phdr;
        module.phnum = ehdr->e_phnum;
#if defined(__LP64__)
        snprintf(module.path, sizeof(module.path), "%s", "/system/bin/linker64");
        snprintf(module.name, sizeof(module.name), "%s", "/system/bin/linker64");
#else
        snprintf(module.path, sizeof(module.path), "%s", "/system/bin/linker");
        snprintf(module.name, sizeof(module.name), "%s", "/system/bin/linker");
#endif
        linker_load_bias = linker_base - min_vaddr;
        int r = cb(&module, arg);
        if (r != 0)
          return r;
      }
    }
    struct iter_pkg_t {
      runtime_module_state_t *self;
      runtime_module_cb_t cb;
      void *arg;
      int full_pathname;
      FILE *maps;
      uintptr_t linker_load_bias;
      int api;
    };
    iter_pkg_t pkg = {self, cb, arg, full_pathname, nullptr, linker_load_bias, api};
    auto iter_cb = [](struct dl_phdr_info *info, size_t size, void *data) -> int {
      (void)size;
      iter_pkg_t *pkg = (iter_pkg_t *)data;
      runtime_module_state_t *self = pkg->self;
      if (0 == info->dlpi_addr || !info->dlpi_name || '\0' == info->dlpi_name[0])
        return 0;
      if (pkg->linker_load_bias == (uintptr_t)info->dlpi_addr)
        return 0;
      uintptr_t load_bias = (uintptr_t)info->dlpi_addr;
      const ElfW(Phdr) *phdr = info->dlpi_phdr;
      uint32_t phnum = (uint32_t)info->dlpi_phnum;
      const char *name = info->dlpi_name;
      if (!phdr || 0 == phnum) {
        ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)load_bias;
        phdr = (const ElfW(Phdr) *)(load_bias + ehdr->e_phoff);
        phnum = ehdr->e_phnum;
      }
      char name_fixed[PATH_MAX];
      if (pkg->api == 23 && self->ends_with(name, ".apk")) {
        ElfW(Dyn) *dynamic = nullptr;
        for (uint32_t i = 0; i < phnum; i++) {
          if (PT_DYNAMIC == phdr[i].p_type) {
            dynamic = (ElfW(Dyn) *)(load_bias + phdr[i].p_vaddr);
            break;
          }
        }
        if (dynamic) {
          const char *dynstr = nullptr;
          ssize_t soname_off = -1;
          for (ElfW(Dyn) * entry = dynamic; entry && entry->d_tag != DT_NULL; entry++) {
            if (DT_STRTAB == entry->d_tag)
              dynstr = (const char *)dynamic_ptr(load_bias, phdr, phnum, (uintptr_t)entry->d_un.d_ptr);
            else if (DT_SONAME == entry->d_tag)
              soname_off = (ssize_t)entry->d_un.d_val;
          }
          if (dynstr && soname_off >= 0) {
#if defined(__arm__)
            const char *abi = "armeabi-v7a";
#elif defined(__aarch64__)
            const char *abi = "arm64-v8a";
#elif defined(__i386__)
            const char *abi = "x86";
#elif defined(__x86_64__)
            const char *abi = "x86_64";
#else
            const char *abi = "";
#endif
            snprintf(name_fixed, sizeof(name_fixed), "%s!/lib/%s/%s", name, abi, dynstr + (size_t)soname_off);
            name = name_fixed;
          }
        }
      }
      uintptr_t min_vaddr = self->min_vaddr(phdr, phnum);
      RuntimeModule module = {};
      module.load_address = UINTPTR_MAX == min_vaddr ? nullptr : (void *)(load_bias + min_vaddr);
      module.load_bias = (void *)load_bias;
      module.phdr = phdr;
      module.phnum = phnum;
      snprintf(module.name, sizeof(module.name), "%s", name);
      snprintf(module.path, sizeof(module.path), "%s", name);
      if (pkg->full_pathname && '/' != name[0] && '[' != name[0]) {
        if (UINTPTR_MAX == min_vaddr)
          return 0;
        char buf[1024];
        if (0 != self->pathname_from_maps(self, load_bias + min_vaddr, buf, sizeof(buf), &pkg->maps))
          return 0;
        snprintf(module.path, sizeof(module.path), "%s", buf);
      }
      return pkg->cb(&module, pkg->arg);
    };
    if (21 == api || 22 == api)
      self->linker_lock(self);
    int r = dl_iterate_phdr(iter_cb, &pkg);
    if (21 == api || 22 == api)
      self->linker_unlock(self);
    if (pkg.maps)
      fclose(pkg.maps);
    return r;
  };

  int (*iterate)(runtime_module_state_t *, runtime_module_cb_t, void *, int) =
      [](runtime_module_state_t *self, runtime_module_cb_t cb, void *arg, int full_pathname) -> int {
    if (self->api_level(self) < 21)
      return self->iterate_maps(self, cb, arg);
    return self->iterate_linker(self, cb, arg, full_pathname);
  };

  bool (*find_from_auxv)(runtime_module_state_t *, unsigned long, const char *, RuntimeModule *) =
      [](runtime_module_state_t *self, unsigned long type, const char *pathname, RuntimeModule *out) -> bool {
    uintptr_t val = (uintptr_t)self->auxval(type);
    if (0 == val)
      return false;
    uintptr_t base = val;
    if (AT_PHDR == type) {
      size_t phnum = (size_t)self->auxval(AT_PHNUM);
      const ElfW(Phdr) *ph = (const ElfW(Phdr) *)val;
      size_t pagesize = self->page_size(self);
      base = 0;
      for (size_t i = 0; i < phnum; i++) {
        if (PT_PHDR == ph[i].p_type) {
          base = val - ph[i].p_vaddr;
          break;
        }
      }
      if (0 == base || 0 != (base & (pagesize - 1)))
        base = val - sizeof(ElfW(Ehdr));
      if (0 == base || 0 != (base & (pagesize - 1)))
        base = val & (~(pagesize - 1));
    }
    if (0 != memcmp((void *)base, ELFMAG, SELFMAG))
      return false;
    ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)base;
    const ElfW(Phdr) *phdr = (const ElfW(Phdr) *)(base + ehdr->e_phoff);
    uintptr_t min_vaddr = self->min_vaddr(phdr, ehdr->e_phnum);
    if (UINTPTR_MAX == min_vaddr || base < min_vaddr)
      return false;
    RuntimeModule module = {};
    module.load_address = (void *)base;
    module.load_bias = (void *)(base - min_vaddr);
    module.phdr = phdr;
    module.phnum = ehdr->e_phnum;
    snprintf(module.path, sizeof(module.path), "%s", pathname);
    snprintf(module.name, sizeof(module.name), "%s", pathname);
    *out = module;
    return true;
  };

  bool (*find_module)(runtime_module_state_t *, const char *, RuntimeModule *) =
      [](runtime_module_state_t *self, const char *filename, RuntimeModule *out) -> bool {
#if defined(__LP64__)
    const char *linker_name = "linker64";
    const char *linker_path = "/system/bin/linker64";
    const char *app_name = "app_process64";
    const char *app_path = "/system/bin/app_process64";
#else
    const char *linker_name = "linker";
    const char *linker_path = "/system/bin/linker";
    const char *app_name = self->api_level(self) < 21 ? "app_process" : "app_process32";
    const char *app_path = self->api_level(self) < 21 ? "/system/bin/app_process" : "/system/bin/app_process32";
#endif
    bool found = false;
    if (self->ends_with(filename, linker_name))
      found = self->find_from_auxv(self, AT_BASE, linker_path, out);
    else if (self->ends_with(filename, "[vdso]"))
      found = self->find_from_auxv(self, AT_SYSINFO_EHDR, "[vdso]", out);
    if (self->ends_with(filename, app_name)) {
      RuntimeModule module = {};
      if (self->find_from_auxv(self, AT_PHDR, app_path, &module)) {
        *out = module;
        found = true;
      }
    }
    if (found)
      return true;
    struct find_pkg_t {
      runtime_module_state_t *self;
      const char *filename;
      RuntimeModule *out;
      bool found;
    };
    find_pkg_t pkg = {self, filename, out, false};
    auto find_cb = [](RuntimeModule *module, void *data) -> int {
      find_pkg_t *pkg = (find_pkg_t *)data;
      runtime_module_state_t *self = pkg->self;
      const char *filename = pkg->filename;
      const char *name = module->name;
      if (0 == (uintptr_t)module->load_bias || '\0' == name[0])
        return 0;
      if ('[' == filename[0]) {
        if (0 != strcmp(name, filename))
          return 0;
      } else if ('/' == filename[0]) {
        if ('/' == name[0]) {
          if (0 != strcmp(name, filename))
            return 0;
        } else if (!self->ends_with(filename, name)) {
          return 0;
        }
      } else {
        if ('/' == name[0]) {
          if (!self->ends_with(name, filename))
            return 0;
        } else if (0 != strcmp(name, filename)) {
          return 0;
        }
      }
      *pkg->out = *module;
      pkg->found = true;
      return 1;
    };
    self->iterate(self, find_cb, &pkg, 0);
    return pkg.found;
  };

  void *(*read_file_to_heap)(int, size_t, size_t, size_t) =
      [](int file_fd, size_t file_sz, size_t data_offset, size_t data_len) -> void * {
    if (0 == data_len || data_offset >= file_sz || data_len > file_sz - data_offset)
      return nullptr;
    if (data_offset != (size_t)lseek(file_fd, (off_t)data_offset, SEEK_SET))
      return nullptr;
    void *data = malloc(data_len);
    if (!data)
      return nullptr;
    ssize_t got;
    do {
      errno = 0;
      got = read(file_fd, data, data_len);
    } while (-1 == got && EINTR == errno);
    if ((ssize_t)data_len != got) {
      free(data);
      return nullptr;
    }
    return data;
  };

  void *(*read_memory_to_heap)(void *, size_t, size_t, size_t) =
      [](void *mem, size_t mem_sz, size_t data_offset, size_t data_len) -> void * {
    if (0 == data_len || data_offset >= mem_sz || data_len > mem_sz - data_offset)
      return nullptr;
    void *data = malloc(data_len);
    if (!data)
      return nullptr;
    memcpy(data, (void *)((uintptr_t)mem + data_offset), data_len);
    return data;
  };

  void *(*get_memory)(void *, size_t, size_t, size_t) =
      [](void *mem, size_t mem_sz, size_t data_offset, size_t data_len) -> void * {
    if (0 == data_len || data_offset >= mem_sz || data_len > mem_sz - data_offset)
      return nullptr;
    return (void *)((uintptr_t)mem + data_offset);
  };

  int (*load_debugdata)(runtime_module_state_t *, runtime_elf_ctx_t *, int, size_t, ElfW(Shdr) *) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx, int file_fd, size_t file_sz, ElfW(Shdr) * shdr_debugdata) -> int {
    void *debugdata = nullptr;
    ElfW(Shdr) *shdrs = nullptr;
    int r = -1;
    uint8_t *debugdata_zip =
        (uint8_t *)self->read_file_to_heap(file_fd, file_sz, (size_t)shdr_debugdata->sh_offset,
                                           (size_t)shdr_debugdata->sh_size);
    if (!debugdata_zip)
      return -1;
    size_t debugdata_sz = 0;
    if (0 != self->decompress(self, debugdata_zip, (size_t)shdr_debugdata->sh_size, (uint8_t **)&debugdata,
                              &debugdata_sz))
      goto end;
    elf_parser::Header parsed_elf;
    if (!elf_parser::parse_header((const uint8_t *)debugdata, debugdata_sz, &parsed_elf) ||
        parsed_elf.is64 != (sizeof(void *) == 8))
      goto end;
    {
      ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)debugdata;
      if (0 == ehdr->e_shnum || ehdr->e_shentsize != sizeof(ElfW(Shdr)))
        goto end;
      shdrs = (ElfW(Shdr) *)self->read_memory_to_heap(debugdata, debugdata_sz, (size_t)ehdr->e_shoff,
                                                      (size_t)ehdr->e_shentsize * ehdr->e_shnum);
      if (!shdrs)
        goto end;
      if (SHN_UNDEF == ehdr->e_shstrndx || ehdr->e_shstrndx >= ehdr->e_shnum)
        goto end;
      size_t shstrtab_sz = (size_t)(shdrs + ehdr->e_shstrndx)->sh_size;
      char *shstrtab = (char *)self->get_memory(debugdata, debugdata_sz,
                                                (size_t)(shdrs + ehdr->e_shstrndx)->sh_offset, shstrtab_sz);
      if (!shstrtab)
        goto end;
      for (ElfW(Shdr) * shdr = shdrs; shdr < shdrs + ehdr->e_shnum; shdr++) {
        if (shdr->sh_name >= shstrtab_sz)
          continue;
        if (SHT_SYMTAB != shdr->sh_type || 0 != strcmp(".symtab", shstrtab + shdr->sh_name))
          continue;
        if (shdr->sh_link >= ehdr->e_shnum || 0 == shdr->sh_entsize)
          continue;
        ElfW(Shdr) *shdr_strtab = shdrs + shdr->sh_link;
        if (SHT_STRTAB != shdr_strtab->sh_type)
          continue;
        ElfW(Sym) *symtab =
            (ElfW(Sym) *)self->read_memory_to_heap(debugdata, debugdata_sz, (size_t)shdr->sh_offset,
                                                   (size_t)shdr->sh_size);
        if (!symtab)
          continue;
        char *strtab = (char *)self->read_memory_to_heap(debugdata, debugdata_sz,
                                                         (size_t)shdr_strtab->sh_offset,
                                                         (size_t)shdr_strtab->sh_size);
        if (!strtab) {
          free(symtab);
          continue;
        }
        ctx->symtab = symtab;
        ctx->symtab_num = (size_t)(shdr->sh_size / shdr->sh_entsize);
        ctx->strtab = strtab;
        ctx->strtab_len = (size_t)shdr_strtab->sh_size;
        r = 0;
        break;
      }
    }
  end:
    free(debugdata_zip);
    free(debugdata);
    free(shdrs);
    return r;
  };

  int (*decompress)(runtime_module_state_t *, uint8_t *, size_t, uint8_t **, size_t *) =
      [](runtime_module_state_t *self, uint8_t *src, size_t src_size, uint8_t **dst, size_t *dst_size) -> int {
    (void)self;
    return dobby_xz_decompress(src, src_size, dst, dst_size, 128u << 20);
  };

  int (*init_ctx)(runtime_elf_ctx_t *, RuntimeModule *) = [](runtime_elf_ctx_t *ctx, RuntimeModule *module) -> int {
    if (!ctx || !module)
      return -1;

  memset(ctx, 0, sizeof(runtime_elf_ctx_t));
  snprintf(ctx->pathname, sizeof(ctx->pathname), "%s", module->name[0] ? module->name : module->path);
  ctx->load_bias = (uintptr_t)module->load_bias;
  ctx->base = (uintptr_t)module->load_address;
  ctx->phdr = (const ElfW(Phdr) *)module->phdr;
  ctx->phnum = module->phnum;
  pthread_mutex_init(&ctx->sym_mutex, nullptr);
  ElfW(Dyn) *dynamic = nullptr;
  if (ctx->phdr) {
    for (uint32_t i = 0; i < ctx->phnum; i++) {
      if (PT_DYNAMIC == ctx->phdr[i].p_type) {
        dynamic = (ElfW(Dyn) *)(ctx->load_bias + ctx->phdr[i].p_vaddr);
        break;
      }
    }
  }
  if (dynamic) {
    for (ElfW(Dyn) * entry = dynamic; entry && entry->d_tag != DT_NULL; entry++) {
      switch (entry->d_tag) {
        case DT_SYMTAB:
          ctx->dynsym = (ElfW(Sym) *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr);
          break;
        case DT_STRTAB:
          ctx->dynstr = (const char *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr);
          break;
        case DT_STRSZ:
          ctx->dynstr_len = (size_t)entry->d_un.d_val;
          break;
        case DT_HASH:
          ctx->sysv_hash.buckets_cnt = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[0];
          ctx->sysv_hash.chains_cnt = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[1];
          ctx->sysv_hash.buckets = &(((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[2]);
          ctx->sysv_hash.chains = &(ctx->sysv_hash.buckets[ctx->sysv_hash.buckets_cnt]);
          break;
        case DT_GNU_HASH:
          ctx->gnu_hash.buckets_cnt = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[0];
          ctx->gnu_hash.symoffset = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[1];
          ctx->gnu_hash.bloom_cnt = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[2];
          ctx->gnu_hash.bloom_shift = ((const uint32_t *)dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr))[3];
          ctx->gnu_hash.bloom = (const ElfW(Addr) *)(dynamic_ptr(ctx->load_bias, ctx->phdr, ctx->phnum, (uintptr_t)entry->d_un.d_ptr) + 16);
          ctx->gnu_hash.buckets = (const uint32_t *)(&(ctx->gnu_hash.bloom[ctx->gnu_hash.bloom_cnt]));
          ctx->gnu_hash.chains = (const uint32_t *)(&(ctx->gnu_hash.buckets[ctx->gnu_hash.buckets_cnt]));
          break;
        default:
          break;
      }
    }
    if (!ctx->dynsym || !ctx->dynstr || 0 == ctx->dynstr_len ||
        (0 == ctx->sysv_hash.buckets_cnt && 0 == ctx->gnu_hash.buckets_cnt)) {
      ctx->dynsym = nullptr;
      ctx->dynstr = nullptr;
      ctx->dynstr_len = 0;
      ctx->sysv_hash.buckets_cnt = 0;
      ctx->gnu_hash.buckets_cnt = 0;
    }
  }
  ctx->dyn_ready = true;

    return 0;
  };

  void (*load_symtab)(runtime_module_state_t *, runtime_elf_ctx_t *) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx) {

  if (!self->init_begin(&ctx->sym_ready, &ctx->sym_loading, &ctx->sym_owner, &ctx->sym_mutex))
    return;
  auto load_body = [&]() {
    if ('[' == ctx->pathname[0])
      return;
    uintptr_t min_vaddr = self->min_vaddr(ctx->phdr, ctx->phnum);
    if (UINTPTR_MAX == min_vaddr)
      return;
    ctx->base = ctx->load_bias + min_vaddr;
    int file_fd;
    if ('/' == ctx->pathname[0]) {
      file_fd = open(ctx->pathname, O_RDONLY | O_CLOEXEC);
    } else {
      char full_pathname[1024];
#if defined(__LP64__)
      snprintf(full_pathname, sizeof(full_pathname), "%s/%s", "/system/lib64", ctx->pathname);
#else
      snprintf(full_pathname, sizeof(full_pathname), "%s/%s", "/system/lib", ctx->pathname);
#endif
      file_fd = open(full_pathname, O_RDONLY | O_CLOEXEC);
      if (file_fd < 0) {
        FILE *maps = nullptr;
        int r = self->pathname_from_maps(self, ctx->base, full_pathname, sizeof(full_pathname), &maps);
        if (maps)
          fclose(maps);
        if (0 != r)
          return;
        file_fd = open(full_pathname, O_RDONLY | O_CLOEXEC);
      }
    }
    if (file_fd < 0)
      return;
    ElfW(Shdr) *shdrs = nullptr;
    char *shstrtab = nullptr;
    struct stat st;
    if (0 == fstat(file_fd, &st)) {
      size_t file_sz = (size_t)st.st_size;
      ElfW(Ehdr) *ehdr = (ElfW(Ehdr) *)ctx->base;
      if (0 != ehdr->e_shnum && ehdr->e_shentsize == sizeof(ElfW(Shdr))) {
        shdrs = (ElfW(Shdr) *)self->read_file_to_heap(file_fd, file_sz, (size_t)ehdr->e_shoff,
                                                      (size_t)ehdr->e_shentsize * ehdr->e_shnum);
      }
      if (shdrs && SHN_UNDEF != ehdr->e_shstrndx && ehdr->e_shstrndx < ehdr->e_shnum) {
        size_t shstrtab_sz = (size_t)(shdrs + ehdr->e_shstrndx)->sh_size;
        shstrtab = (char *)self->read_file_to_heap(file_fd, file_sz,
                                                   (size_t)(shdrs + ehdr->e_shstrndx)->sh_offset, shstrtab_sz);
        if (shstrtab) {
          for (ElfW(Shdr) * shdr = shdrs; shdr < shdrs + ehdr->e_shnum; shdr++) {
            if (shdr->sh_name >= shstrtab_sz)
              continue;
            char *shdr_name = shstrtab + shdr->sh_name;
            if (SHT_SYMTAB == shdr->sh_type && 0 == strcmp(".symtab", shdr_name)) {
              if (shdr->sh_link >= ehdr->e_shnum || 0 == shdr->sh_entsize)
                continue;
              ElfW(Shdr) *shdr_strtab = shdrs + shdr->sh_link;
              if (SHT_STRTAB != shdr_strtab->sh_type)
                continue;
              ElfW(Sym) *symtab = (ElfW(Sym) *)self->read_file_to_heap(
                  file_fd, file_sz, (size_t)shdr->sh_offset, (size_t)shdr->sh_size);
              if (!symtab)
                continue;
              char *strtab = (char *)self->read_file_to_heap(file_fd, file_sz,
                                                             (size_t)shdr_strtab->sh_offset,
                                                             (size_t)shdr_strtab->sh_size);
              if (!strtab) {
                free(symtab);
                continue;
              }
              ctx->symtab = symtab;
              ctx->symtab_num = (size_t)(shdr->sh_size / shdr->sh_entsize);
              ctx->strtab = strtab;
              ctx->strtab_len = (size_t)shdr_strtab->sh_size;
              break;
            } else if (SHT_PROGBITS == shdr->sh_type && 0 == strcmp(".gnu_debugdata", shdr_name)) {
              if (0 == self->load_debugdata(self, ctx, file_fd, file_sz, shdr))
                break;
            }
          }
        }
      }
    }
    close(file_fd);
    free(shdrs);
    free(shstrtab);
  };
  load_body();
  self->init_end(&ctx->sym_ready, &ctx->sym_loading, &ctx->sym_mutex);

  };

  runtime_elf_ctx_t *(*get_ctx)(runtime_module_state_t *, RuntimeModule *) =
      [](runtime_module_state_t *self, RuntimeModule *module) -> runtime_elf_ctx_t * {
    const char *key = module->name[0] ? module->name : module->path;
    pthread_mutex_lock(&self->cache_mutex);
    for (runtime_elf_ctx_t *ctx = self->cache_head; ctx; ctx = ctx->next) {
      if (ctx->load_bias == (uintptr_t)module->load_bias && 0 == strcmp(ctx->pathname, key)) {
        pthread_mutex_unlock(&self->cache_mutex);
        return ctx;
      }
    }
    runtime_elf_ctx_t *ctx = (runtime_elf_ctx_t *)calloc(1, sizeof(runtime_elf_ctx_t));
    if (!ctx) {
      pthread_mutex_unlock(&self->cache_mutex);
      return nullptr;
    }
    self->init_ctx(ctx, module);
    ctx->next = self->cache_head;
    self->cache_head = ctx;
    pthread_mutex_unlock(&self->cache_mutex);
    return ctx;
  };

  ElfW(Sym) * (*dynsym_find)(runtime_module_state_t *, runtime_elf_ctx_t *, const char *) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx, const char *symbol_name) -> ElfW(Sym) * {
    (void)self;

    if (!ctx->dynsym)
      return nullptr;
    if (ctx->gnu_hash.buckets_cnt > 0) {
      uint32_t hash = 5381;
      for (const uint8_t *p = (const uint8_t *)symbol_name; *p; p++)
        hash += (hash << 5) + *p;
      bool bloom_ok = true;
      if (ctx->gnu_hash.bloom_cnt > 0) {
        uint32_t bits = sizeof(ElfW(Addr)) * 8;
        ElfW(Addr) word = ctx->gnu_hash.bloom[(hash / bits) % ctx->gnu_hash.bloom_cnt];
        ElfW(Addr) mask = (ElfW(Addr))1 << (hash % bits) |
                          (ElfW(Addr))1 << ((hash >> ctx->gnu_hash.bloom_shift) % bits);
        bloom_ok = (word & mask) == mask;
      }
      if (bloom_ok) {
        uint32_t i = ctx->gnu_hash.buckets[hash % ctx->gnu_hash.buckets_cnt];
        if (i >= ctx->gnu_hash.symoffset) {
          while (true) {
            ElfW(Sym) *sym = ctx->dynsym + i;
            uint32_t sym_hash = ctx->gnu_hash.chains[i - ctx->gnu_hash.symoffset];
            if ((hash | (uint32_t)1) == (sym_hash | (uint32_t)1)) {
              if (sym->st_name < ctx->dynstr_len && 0 == strcmp(ctx->dynstr + sym->st_name, symbol_name))
                return sym;
            }
            if (sym_hash & (uint32_t)1)
              break;
            i++;
          }
        }
      }
    }
    if (ctx->sysv_hash.buckets_cnt > 0) {
      uint32_t hash = 0;
      for (const uint8_t *p = (const uint8_t *)symbol_name; *p; p++) {
        hash = (hash << 4) + *p;
        uint32_t g = hash & 0xf0000000;
        hash ^= g;
        hash ^= g >> 24;
      }
      for (uint32_t i = ctx->sysv_hash.buckets[hash % ctx->sysv_hash.buckets_cnt]; 0 != i;
           i = ctx->sysv_hash.chains[i]) {
        ElfW(Sym) *sym = ctx->dynsym + i;
        if (sym->st_name >= ctx->dynstr_len)
          continue;
        if (0 == strcmp(ctx->dynstr + sym->st_name, symbol_name))
          return sym;
      }
    }
    return nullptr;

  };

  ElfW(Sym) * (*symtab_find)(runtime_module_state_t *, runtime_elf_ctx_t *, const char *) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx, const char *symbol_name) -> ElfW(Sym) * {
    self->load_symtab(self, ctx);

    if (!ctx->symtab)
      return nullptr;
    size_t symbol_len = strlen(symbol_name);
    for (size_t i = 0; i < ctx->symtab_num; i++) {
      ElfW(Sym) *sym = ctx->symtab + i;
      if (SHN_UNDEF == sym->st_shndx ||
          sym->st_shndx >= SHN_LORESERVE)
        continue;
      if (sym->st_name >= ctx->strtab_len)
        continue;
      const char *name = ctx->strtab + sym->st_name;
      size_t name_len = strlen(name);
      if (0 == name_len || name_len < symbol_len)
        continue;
      if (0 != memcmp(name, symbol_name, symbol_len))
        continue;
      if (name_len > symbol_len && '.' != name[symbol_len] && '$' != name[symbol_len])
        continue;
      return sym;
    }
    return nullptr;

  };

  void *(*resolve_addr)(runtime_module_state_t *, runtime_elf_ctx_t *, ElfW(Sym) *) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx, ElfW(Sym) * sym) -> void * {
    if (STT_TLS == (sym->st_info & 0xf))
      return nullptr;
    if (10 == (sym->st_info & 0xf)) {
      void *resolver = (void *)(ctx->load_bias + sym->st_value);
      if (self->api_level(self) < 30) {
        using resolver_t = void *(*)(void);
        return ((resolver_t)resolver)();
      }
#if defined(__aarch64__)
      if (!getauxval)
        return nullptr;
      struct ifunc_arg_t {
        unsigned long size;
        unsigned long hwcap;
        unsigned long hwcap2;
      };
      static ifunc_arg_t arg;
      static bool initialized = false;
      if (!__atomic_load_n(&initialized, __ATOMIC_ACQUIRE)) {
        arg.size = sizeof(ifunc_arg_t);
        arg.hwcap = getauxval(AT_HWCAP);
        arg.hwcap2 = getauxval(AT_HWCAP2);
        __atomic_store_n(&initialized, true, __ATOMIC_RELEASE);
      }
      using resolver_t = void *(*)(uint64_t, ifunc_arg_t *);
      return ((resolver_t)resolver)(arg.hwcap | (1ULL << 62), &arg);
#elif defined(__arm__)
      if (!getauxval)
        return nullptr;
      static unsigned long hwcap = 0;
      static bool initialized = false;
      if (!__atomic_load_n(&initialized, __ATOMIC_ACQUIRE)) {
        hwcap = getauxval(AT_HWCAP);
        __atomic_store_n(&initialized, true, __ATOMIC_RELEASE);
      }
      using resolver_t = void *(*)(unsigned long);
      return ((resolver_t)resolver)(hwcap);
#else
      using resolver_t = void *(*)(void);
      return ((resolver_t)resolver)();
#endif
    }
    return (void *)(ctx->load_bias + sym->st_value);
  };

  void *(*lookup)(runtime_module_state_t *, runtime_elf_ctx_t *, const char *, int) =
      [](runtime_module_state_t *self, runtime_elf_ctx_t *ctx, const char *symbol_name, int mode) -> void * {
    if (1 != mode) {
      ElfW(Sym) *sym = self->dynsym_find(self, ctx, symbol_name);
      if (sym) {
        if (SHN_UNDEF == sym->st_shndx)
          return nullptr;
        return self->resolve_addr(self, ctx, sym);
      }
      if (0 == mode)
        return nullptr;
    }
    ElfW(Sym) *sym = self->symtab_find(self, ctx, symbol_name);
    if (!sym)
      return nullptr;
    return self->resolve_addr(self, ctx, sym);
  };

  void (*init_linker)(runtime_module_state_t *) = [](runtime_module_state_t *self) {
    if (!self->init_begin(&self->linker_inited, &self->linker_initializing, &self->linker_owner,
                          &self->linker_init_mutex))
      return;
    auto init_body = [&]() {
#if defined(__ANDROID__)
#if defined(__LP64__)
      const char *linker_name = "linker64";
#else
      const char *linker_name = "linker";
#endif
      RuntimeModule module = {};
      if (!self->find_module(self, linker_name, &module))
        return;
      runtime_elf_ctx_t *ctx = self->get_ctx(self, &module);
      if (!ctx)
        return;
      int api = self->api_level(self);
      if (21 == api || 22 == api) {
        self->linker_mutex = (pthread_mutex_t *)self->lookup(self, ctx, "__dl__ZL10g_dl_mutex", 1);
      } else if (24 == api || 25 == api) {
        self->linker_dlopen =
            self->lookup(self, ctx, "__dl__ZL10dlopen_extPKciPK17android_dlextinfoPv", 1);
        if (!self->linker_dlopen) {
          self->linker_dlopen = self->lookup(self, ctx, "__dl__Z9do_dlopenPKciPK17android_dlextinfoPv", 1);
          self->linker_mutex = (pthread_mutex_t *)self->lookup(self, ctx, "__dl__ZL10g_dl_mutex", 1);
        }
      } else if (26 == api || 27 == api) {
        self->linker_dlopen = self->lookup(self, ctx, "__dl__Z8__dlopenPKciPKv", 1);
      } else if (api >= 28) {
        self->linker_dlopen = self->lookup(self, ctx, "__loader_dlopen", 0);
      }
#endif
    };
    init_body();
    self->init_end(&self->linker_inited, &self->linker_initializing, &self->linker_init_mutex);
  };

  void (*linker_lock)(runtime_module_state_t *) = [](runtime_module_state_t *self) {
    self->init_linker(self);
    if (self->linker_mutex)
      pthread_mutex_lock(self->linker_mutex);
  };

  void (*linker_unlock)(runtime_module_state_t *) = [](runtime_module_state_t *self) {
    if (self->linker_mutex)
      pthread_mutex_unlock(self->linker_mutex);
  };

  void (*init_callers)(runtime_module_state_t *) = [](runtime_module_state_t *self) {
    if (!self->init_begin(&self->caller_inited, &self->caller_initializing, &self->caller_owner,
                          &self->caller_init_mutex))
      return;
    auto init_body = [&]() {
      static const runtime_match_rule_t match_default[] = {{1, "/libc.so"}};
      static const runtime_match_rule_t match_art[] = {{1, "/libart.so"}};
#if defined(__LP64__)
      static const runtime_match_rule_t match_sphal[] = {{0, "/vendor/lib64/egl/"},
                                                 {0, "/vendor/lib64/hw/"},
                                                 {0, "/vendor/lib64/"},
                                                 {0, "/odm/lib64/"}};
      static const runtime_match_rule_t match_vndk[] = {{0, "/apex/com.android.vndk.v"},
                                                {0, "/vendor/lib64/vndk-sp/"},
                                                {0, "/odm/lib64/vndk-sp/"}};
#else
      static const runtime_match_rule_t match_sphal[] = {{0, "/vendor/lib/egl/"},
                                                 {0, "/vendor/lib/hw/"},
                                                 {0, "/vendor/lib/"},
                                                 {0, "/odm/lib/"}};
      static const runtime_match_rule_t match_vndk[] = {{0, "/apex/com.android.vndk.v"},
                                                {0, "/vendor/lib/vndk-sp/"},
                                                {0, "/odm/lib/vndk-sp/"}};
#endif
      struct caller_pkg_t {
        runtime_module_state_t *self;
        const runtime_match_rule_t *tables[4];
      };
      caller_pkg_t pkg = {self, {match_default, match_art, match_sphal, match_vndk}};
      auto caller_cb = [](RuntimeModule *module, void *data) -> int {
        caller_pkg_t *pkg = (caller_pkg_t *)data;
        runtime_module_state_t *self = pkg->self;
        if (0 == (uintptr_t)module->load_bias || '\0' == module->name[0])
          return 0;
        int ret = 1;
        for (size_t i = 0; i < 4; i++) {
          for (size_t j = 0; j < self->caller_cursor[i]; j++) {
            const runtime_match_rule_t *match = &pkg->tables[i][j];
            bool matched = 0 == match->type ? self->starts_with(module->name, match->value)
                                            : self->ends_with(module->name, match->value);
            if (matched) {
              const ElfW(Phdr) *phdr = (const ElfW(Phdr) *)module->phdr;
              void *addr = nullptr;
              if (phdr) {
                for (uint32_t k = 0; k < module->phnum; k++) {
                  if (PT_LOAD == phdr[k].p_type) {
                    addr = (void *)((uintptr_t)module->load_bias + phdr[k].p_vaddr);
                    break;
                  }
                }
              }
              if (addr) {
                self->caller_addr[i] = addr;
                self->caller_cursor[i] = j;
              }
            }
          }
          if (!self->caller_addr[i] || 0 != self->caller_cursor[i])
            ret = 0;
        }
        return ret;
      };
      self->iterate(self, caller_cb, &pkg, 0);
    };
    init_body();
    self->init_end(&self->caller_inited, &self->caller_initializing, &self->caller_init_mutex);
  };

  void *(*force_load)(runtime_module_state_t *, const char *) =
      [](runtime_module_state_t *self, const char *filename) -> void * {
    int api = self->api_level(self);
    if (api <= 23)
      return dlopen(filename, RTLD_NOW);
    self->init_linker(self);
    if (!self->linker_dlopen)
      return nullptr;
    self->init_callers(self);
    void *handle = nullptr;
    if (24 == api || 25 == api) {
      using dlopen_t = void *(*)(const char *, int, const void *, void *);
      self->linker_lock(self);
      for (size_t i = 0; i < 4; i++) {
        if (self->caller_addr[i]) {
          handle = ((dlopen_t)self->linker_dlopen)(filename, RTLD_NOW, nullptr, self->caller_addr[i]);
          if (handle)
            break;
        }
      }
      self->linker_unlock(self);
    } else {
      using dlopen_t = void *(*)(const char *, int, const void *);
      for (size_t i = 0; i < 4; i++) {
        if (self->caller_addr[i]) {
          handle = ((dlopen_t)self->linker_dlopen)(filename, RTLD_NOW, self->caller_addr[i]);
          if (handle)
            break;
        }
      }
    }
    return handle;
  };
};

static runtime_module_state_t g_state;

static bool memory_region_comparator(MemRange a, MemRange b) {
  return a.start() < b.start();
}

static stl::vector<RuntimeModule> get_process_map_with_proc_maps() {
  stl::vector<RuntimeModule> modules;
  auto collect_cb = [](RuntimeModule *module, void *data) -> int {
    ((stl::vector<RuntimeModule> *)data)->push_back(*module);
    return 0;
  };
  g_state.iterate_maps(&g_state, collect_cb, &modules);
  return modules;
}

static stl::vector<RuntimeModule> get_process_map_with_linker_iterator() {
  if (g_state.api_level(&g_state) < 21)
    return get_process_map_with_proc_maps();
  stl::vector<RuntimeModule> modules;
  auto collect_cb = [](RuntimeModule *module, void *data) -> int {
    if ('[' != module->path[0] && module->load_address)
      ((stl::vector<RuntimeModule> *)data)->push_back(*module);
    return 0;
  };
  g_state.iterate_linker(&g_state, collect_cb, &modules, 1);
  return modules;
}

stl::vector<MemRegion> ProcessRuntime::getMemoryLayout() {
  stl::vector<MemRegion> regions;
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&lock);
  regions.clear();
  FILE *fp = fopen("/proc/self/maps", "r");
  if (!fp) {
    pthread_mutex_unlock(&lock);
    return regions;
  }
  char line_buffer[2049];
  while (fgets(line_buffer, sizeof(line_buffer), fp)) {
    size_t line_len = strlen(line_buffer);
    if (line_len == sizeof(line_buffer) - 1 && line_buffer[line_len - 1] != '\n') {
      int c;
      do {
        c = getc(fp);
      } while (c != EOF && c != '\n');
    }
    maps_parser::Entry entry;
    if (!maps_parser::parse_line(line_buffer, &entry)) {
      ERROR_LOG("/proc/self/maps parse failed!");
      continue;
    }
    addr_t region_start = (addr_t)entry.start;
    addr_t region_end = (addr_t)entry.end;
    int permission = entry.perm;
    regions.push_back(MemRegion(region_start, region_end - region_start, permission));
  }
  for (size_t i = 1; i < regions.size(); i++) {
    MemRegion key = regions[i];
    size_t j = i;
    while (j > 0 && memory_region_comparator(key, regions[j - 1])) {
      regions[j] = regions[j - 1];
      j--;
    }
    regions[j] = key;
  }
  fclose(fp);
  pthread_mutex_unlock(&lock);
  return regions;
}

stl::vector<RuntimeModule> ProcessRuntime::getModuleMap() {
  return get_process_map_with_linker_iterator();
}

RuntimeModule ProcessRuntime::getModule(const char *name) {
  if (!name || '\0' == name[0])
    return RuntimeModule{0};
  RuntimeModule module = {};
  if (!g_state.find_module(&g_state, name, &module))
    return RuntimeModule{0};
  if ('/' != module.path[0] && '[' != module.path[0] && module.load_address) {
    char buf[1024];
    FILE *maps = nullptr;
    int r = g_state.pathname_from_maps(&g_state, (uintptr_t)module.load_address, buf, sizeof(buf), &maps);
    if (maps)
      fclose(maps);
    if (0 == r)
      snprintf(module.path, sizeof(module.path), "%s", buf);
  }
  return module;
}
