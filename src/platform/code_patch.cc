#include "base/common.h"
#include "memory/NearMemoryAllocator.h"
#include "platform/android_compat.h"
#include "platform/platform.h"

#include <dirent.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#if defined(__x86_64__)
#include <pthread.h>
#include <signal.h>
#include <ucontext.h>
#include <errno.h>
#include <sys/ptrace.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif

static int patch_common(void *address, const uint8_t *buffer, uint32_t buffer_size, bool live, bool thumb);

// Let threads in patch window exit; not a guarantee. 2 ms balances
// stress robustness against hook latency; unpublished buffers skip this.
static void drain_window() {
  // Single-threaded patching needs no drain; this keeps soak/corpus fast.
  DIR *dir = opendir("/proc/self/task");
  if (dir) {
    int threads = 0;
    while (readdir(dir)) {
      if (++threads > 3)
        break;
    }
    closedir(dir);
    if (threads <= 3)
      return;
  }
  struct timespec start;
  clock_gettime(CLOCK_MONOTONIC, &start);
  for (;;) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t elapsed_us = (int64_t)(now.tv_sec - start.tv_sec) * 1000000 + (now.tv_nsec - start.tv_nsec) / 1000;
    if (elapsed_us >= 2000)
      break;
    struct timespec pause_ts = {0, 100000};
    nanosleep(&pause_ts, nullptr);
  }
}


#if defined(__x86_64__)
// Entrants trap on an int3 gate and yield instead of spinning in place, so
// threads already inside the patch window can run and exit during drain.
static volatile uintptr_t g_trap_gate_addr = 0;
static volatile int g_trap_gate_done = 1;
static struct sigaction g_prev_trap_action;
static pthread_once_t g_trap_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_live_patch_mutex = PTHREAD_MUTEX_INITIALIZER;

static void trap_gate_handler(int sig, siginfo_t *info, void *uc) {
  ucontext_t *ctx = (ucontext_t *)uc;
  uintptr_t trap = (uintptr_t)ctx->uc_mcontext.gregs[REG_RIP] - 1;
  if (__atomic_load_n(&g_trap_gate_addr, __ATOMIC_SEQ_CST) == trap) {
    while (!__atomic_load_n(&g_trap_gate_done, __ATOMIC_SEQ_CST))
      sched_yield();
    ctx->uc_mcontext.gregs[REG_RIP] = (greg_t)trap;
    return;
  }
  if (g_prev_trap_action.sa_flags & SA_SIGINFO) {
    if (g_prev_trap_action.sa_sigaction)
      g_prev_trap_action.sa_sigaction(sig, info, uc);
    return;
  }
  if (g_prev_trap_action.sa_handler == SIG_IGN)
    return;
  if (g_prev_trap_action.sa_handler && g_prev_trap_action.sa_handler != SIG_DFL) {
    g_prev_trap_action.sa_handler(sig);
    return;
  }
  struct sigaction action = {};
  action.sa_handler = SIG_DFL;
  sigaction(SIGTRAP, &action, nullptr);
  raise(SIGTRAP);
}


// Suspend every other thread and patch only when none is inside the patch
// window. Retrying avoids restarting a thread mid-prologue, which would
// duplicate prefix side effects. Returns false to fall back to trap gate.
static bool patch_with_threads_suspended(uint8_t *addr, const uint8_t *buf, uint32_t size) {
  for (int attempt = 0; attempt < 200; attempt++) {
    int tids[1024];
    int count = 0;
    bool stable = false;
    while (!stable) {
      DIR *dir = opendir("/proc/self/task");
      if (!dir)
        return false;
      stable = true;
      struct dirent *entry;
      while ((entry = readdir(dir)) != nullptr) {
        int tid = atoi(entry->d_name);
        if (tid <= 0 || tid == (int)gettid())
          continue;
        bool known = false;
        for (int i = 0; i < count; i++)
          known = known || tids[i] == tid;
        if (known)
          continue;
        if (count >= 1024) {
          closedir(dir);
          for (int i = 0; i < count; i++)
            ptrace(PTRACE_DETACH, tids[i], nullptr, nullptr);
          return false;
        }
        if (ptrace(PTRACE_ATTACH, tid, nullptr, nullptr) != 0) {
          if (errno == ESRCH)
            continue;
          closedir(dir);
          for (int i = 0; i < count; i++)
            ptrace(PTRACE_DETACH, tids[i], nullptr, nullptr);
          return false;
        }
        int status = 0;
        while (waitpid(tid, &status, __WALL) < 0 && errno == EINTR) {
        }
        tids[count++] = tid;
        stable = false;
      }
      closedir(dir);
    }
    bool inside = false;
    for (int i = 0; i < count && !inside; i++) {
      struct user_regs_struct regs;
      if (ptrace(PTRACE_GETREGS, tids[i], nullptr, &regs) != 0)
        continue;
      uintptr_t rip = (uintptr_t)regs.rip;
      inside = rip >= (uintptr_t)addr && rip < (uintptr_t)addr + size;
    }
    if (!inside) {
      memcpy(addr, buf, size);
      __sync_synchronize();
    }
    for (int i = 0; i < count; i++)
      ptrace(PTRACE_DETACH, tids[i], nullptr, nullptr);
    if (!inside)
      return true;
    struct timespec pause_ts = {0, 1000000};
    nanosleep(&pause_ts, nullptr);
  }
  return false;
}


// Cooperative parking: SIGUSR1 handler parks threads outside the patch
// window; threads inside return immediately so the patcher can retry.
// This works where ptrace attach is denied by seccomp/SELinux.
static volatile int g_park_active = 0;
static volatile int g_park_release = 1;
static volatile int g_parked_count = 0;
static volatile uintptr_t g_park_addr = 0;
static volatile uint32_t g_park_size = 0;
static struct sigaction g_prev_usr1_action;

static void park_handler(int sig, siginfo_t *info, void *uc) {
  if (!g_park_active) {
    if (g_prev_usr1_action.sa_flags & SA_SIGINFO) {
      if (g_prev_usr1_action.sa_sigaction)
        g_prev_usr1_action.sa_sigaction(sig, info, uc);
    } else if (g_prev_usr1_action.sa_handler && g_prev_usr1_action.sa_handler != SIG_DFL &&
               g_prev_usr1_action.sa_handler != SIG_IGN) {
      g_prev_usr1_action.sa_handler(sig);
    }
    return;
  }
  ucontext_t *ctx = (ucontext_t *)uc;
  uintptr_t rip = (uintptr_t)ctx->uc_mcontext.gregs[REG_RIP];
  if (rip >= g_park_addr && rip < g_park_addr + g_park_size)
    return;
  __atomic_add_fetch(&g_parked_count, 1, __ATOMIC_SEQ_CST);
  while (!g_park_release)
    sched_yield();
  __atomic_sub_fetch(&g_parked_count, 1, __ATOMIC_SEQ_CST);
}

static bool park_other_threads(uint8_t *addr, uint32_t size) {
  int zero_park_attempts = 0;
  for (int attempt = 0; attempt < 100; attempt++) {
    int tids[1024];
    int count = 0;
    DIR *dir = opendir("/proc/self/task");
    if (!dir)
      return false;
    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
      int tid = atoi(entry->d_name);
      if (tid > 0 && tid != (int)gettid() && count < 1024)
        tids[count++] = tid;
    }
    closedir(dir);
    if (count == 0)
      return true;
    g_park_addr = (uintptr_t)addr;
    g_park_size = size;
    g_park_release = 0;
    g_parked_count = 0;
    g_park_active = 1;
    int expected = 0;
    for (int i = 0; i < count; i++) {
      if (syscall(SYS_tgkill, getpid(), tids[i], SIGUSR1) == 0)
        expected++;
    }
    bool parked = false;
    for (int i = 0; i < 200; i++) {
      if (__atomic_load_n(&g_parked_count, __ATOMIC_SEQ_CST) >= expected) {
        parked = true;
        break;
      }
      // App processes may block SIGUSR1 in every thread (inherited signal
      // mask) and deny ptrace, so nobody can ever park. Signal delivery to
      // a runnable thread is immediate; if nobody parked after 2 ms a few
      // times in a row, give up quickly and let the trap gate handle it
      // instead of stalling every live patch for seconds.
      if (i == 20 && __atomic_load_n(&g_parked_count, __ATOMIC_SEQ_CST) == 0)
        break;
      struct timespec pause_ts = {0, 100000};
      nanosleep(&pause_ts, nullptr);
    }
    if (parked)
      return true; // Caller patches, then calls release_parked_threads().
    if (__atomic_load_n(&g_parked_count, __ATOMIC_SEQ_CST) == 0 && ++zero_park_attempts >= 3) {
      g_park_release = 1;
      g_park_active = 0;
      return false;
    }
    g_park_release = 1;
    for (int i = 0; i < 200 && __atomic_load_n(&g_parked_count, __ATOMIC_SEQ_CST) > 0; i++) {
      struct timespec pause_ts = {0, 100000};
      nanosleep(&pause_ts, nullptr);
    }
    g_park_active = 0;
    struct timespec pause_ts = {0, 1000000};
    nanosleep(&pause_ts, nullptr);
  }
  return false;
}

static void release_parked_threads() {
  g_park_release = 1;
  for (int i = 0; i < 1000 && __atomic_load_n(&g_parked_count, __ATOMIC_SEQ_CST) > 0; i++) {
    struct timespec pause_ts = {0, 100000};
    nanosleep(&pause_ts, nullptr);
  }
  g_park_active = 0;
}

static void install_trap_gate() {
  struct sigaction action = {};
  action.sa_sigaction = trap_gate_handler;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  sigaction(SIGTRAP, &action, &g_prev_trap_action);
  struct sigaction park_action = {};
  park_action.sa_sigaction = park_handler;
  park_action.sa_flags = SA_SIGINFO;
  sigemptyset(&park_action.sa_mask);
  sigaction(SIGUSR1, &park_action, &g_prev_usr1_action);
}
#endif

static uint16_t load16(const uint8_t *p) {
  uint16_t v;
  memcpy(&v, p, sizeof(v));
  return v;
}

static uint32_t load32(const uint8_t *p) {
  uint32_t v;
  memcpy(&v, p, sizeof(v));
  return v;
}

static void store16(uint8_t *addr, uint16_t v) {
  __asm__ volatile("" ::: "memory");
  *(volatile uint16_t *)addr = v;
  __asm__ volatile("" ::: "memory");
}

static void store32(uint8_t *addr, uint32_t v) {
  __asm__ volatile("" ::: "memory");
  *(volatile uint32_t *)addr = v;
  __asm__ volatile("" ::: "memory");
}

#if defined(__aarch64__) || defined(__arm__)
// Wait stub: entrants spin on flag, then re-enter final head. Never freed.
struct GateStub {
  uint8_t *stub = nullptr;
  volatile uint32_t *flag = nullptr;
};

#if defined(__arm__)
static uint32_t encode_thumb_bw(int32_t imm) {
  uint32_t operand = (uint32_t)(imm >> 1);
  uint32_t sign = (uint32_t)(imm >> 31) & 1;
  uint32_t i1 = (operand >> 22) & 1;
  uint32_t i2 = (operand >> 21) & 1;
  uint32_t imm10 = (operand >> 11) & 0x3ff;
  uint32_t imm11 = operand & 0x7ff;
  uint32_t j1 = !(i1 ^ sign);
  uint32_t j2 = !(i2 ^ sign);
  uint16_t hw1 = (uint16_t)(0xf000 | (sign << 10) | imm10);
  uint16_t hw2 = (uint16_t)(0x9000 | (j1 << 13) | (j2 << 11) | imm11);
  return (uint32_t)hw1 | ((uint32_t)hw2 << 16);
}
#endif

static bool make_gate_stub(uint8_t *addr, bool thumb, GateStub *out) {
#if defined(__aarch64__)
  (void)thumb;
  const size_t range = (size_t)1 << 27; // b +-128MB
#else
  const size_t range = thumb ? ((size_t)1 << 24) : ((size_t)1 << 25); // b.w +-16MB / b +-32MB
#endif
  uint8_t *stub = nullptr;
  for (int attempt = 0; attempt < 4 && !stub; attempt++) {
    MemBlock blk;
    // One-page margin inside branch range.
    if (!custom_alloc_near_code_handler)
      blk = gNearMemoryAllocator.allocNearCodeBlockHint(64, (addr_t)addr, range - (size_t)OSMemory::PageSize());
    if (!blk.addr())
      blk = gNearMemoryAllocator.allocNearCodeBlock(64, (addr_t)addr, range - (size_t)OSMemory::PageSize());
    if (!blk.addr() || blk.addr() % 4 != 0)
      continue;
    int64_t dist = (int64_t)((uint8_t *)blk.addr() - addr);
    if (dist < -(int64_t)range + 64 || dist >= (int64_t)range - 64)
      continue;
    stub = (uint8_t *)blk.addr();
  }
  if (!stub)
    return false;
  auto *flag = (volatile uint32_t *)malloc(sizeof(uint32_t));
  if (!flag)
    return false;
  *flag = 1;
  uint32_t code[16] = {};
  uint32_t code_size;
#if defined(__aarch64__)
  code[0] = 0xd503245f; // bti c
  code[1] = 0xa9bf47f0; // stp x16, x17, [sp, #-16]!
  code[2] = 0x580000b0; // ldr x16, flag
  code[3] = 0xb9400211; // ldr w17, [x16]
  code[4] = 0x35fffff1; // cbnz w17, .-4
  code[5] = 0xa8c147f0; // ldp x16, x17, [sp], #16
  code[6] = 0x14000000u | (uint32_t)(((int64_t)(addr - (stub + 24)) / 4) & 0x3ffffff); // b addr
  memcpy(&code[7], &flag, sizeof(flag));
  code_size = 36;
#else
  if (thumb) {
    uint16_t *hw = (uint16_t *)code;
    hw[0] = 0xb403; // push {r0, r1}
    hw[1] = 0x4803; // ldr r0, flag
    hw[2] = 0x6801; // ldr r1, [r0]
    hw[3] = 0xb101; // cbz r1, .+4
    hw[4] = 0xe7fc; // b .-8
    hw[5] = 0xbc03; // pop {r0, r1}
    uint32_t bw = encode_thumb_bw((int32_t)(addr - (stub + 16))); // b.w addr
    memcpy(&hw[6], &bw, sizeof(bw));
    memcpy(&code[4], &flag, sizeof(flag));
    code_size = 20;
  } else {
    code[0] = 0xe92d1003; // stmdb sp!, {r0, r1, ip}
    code[1] = 0xe10fc000; // mrs ip, cpsr
    code[2] = 0xe59f0014; // ldr r0, flag
    code[3] = 0xe5901000; // ldr r1, [r0]
    code[4] = 0xe3510000; // cmp r1, #0
    code[5] = 0x1afffffc; // bne .-16
    code[6] = 0xe128f00c; // msr cpsr_f, ip
    code[7] = 0xe8bd1003; // ldmia sp!, {r0, r1, ip}
    code[8] = 0xea000000u | (uint32_t)(((int64_t)(addr - (stub + 40)) / 4) & 0xffffff); // b addr
    memcpy(&code[9], &flag, sizeof(flag));
    code_size = 40;
  }
#endif
  if (patch_common(stub, (uint8_t *)code, code_size, false, false) != 0)
    return false;
  out->stub = stub;
  out->flag = flag;
  return true;
}

static void release_gate(const GateStub &gate) {
  if (gate.flag)
    __atomic_store_n((uint32_t *)gate.flag, 0u, __ATOMIC_RELEASE);
}
#endif

// Gate head atomically, write tail, final head last; single-store if fits.
static void write_live(uint8_t *addr, const uint8_t *buf, uint32_t size, bool thumb) {
#if defined(__aarch64__)
  (void)thumb;
  if ((uintptr_t)addr % 4 == 0 && size % 4 == 0) {
    if (size == 4) {
      store32(addr, load32(buf));
      return;
    }
    GateStub gate;
    uint32_t gate_word = 0x14000000u; // b .
    if (make_gate_stub(addr, false, &gate))
      gate_word |= (uint32_t)(((int64_t)(gate.stub - addr) / 4) & 0x3ffffff);
    store32(addr, gate_word);
    ClearCache(addr, addr + 4);
    drain_window();
    memcpy(addr + 4, buf + 4, size - 4);
    ClearCache(addr + 4, addr + size);
    store32(addr, load32(buf));
    ClearCache(addr, addr + 4);
    release_gate(gate);
    return;
  }
#elif defined(__arm__)
  if (thumb && (uintptr_t)addr % 4 == 2 && size >= 2) {
    // 2-byte head: spin in place (b .); needs icache invalidation.
    store16(addr, 0xe7fe); // b .
    ClearCache(addr, addr + 2);
    drain_window();
    if (size > 2)
      memcpy(addr + 2, buf + 2, size - 2);
    ClearCache(addr, addr + size);
    store16(addr, load16(buf));
    ClearCache(addr, addr + 2);
    return;
  }
  if ((uintptr_t)addr % 4 == 0 && size >= 4 && (thumb || size % 4 == 0)) {
    if (size == 4) {
      store32(addr, load32(buf));
      return;
    }
    GateStub gate;
    uint32_t gate_word;
    if (make_gate_stub(addr, thumb, &gate)) {
      gate_word = thumb ? encode_thumb_bw((int32_t)(gate.stub - (addr + 4)))
                        : 0xea000000u | (uint32_t)(((int64_t)(gate.stub - (addr + 8)) / 4) & 0xffffff);
    } else {
      gate_word = thumb ? 0xbffef7ffu : 0xeafffffeu; // b.w . / b .
    }
    store32(addr, gate_word);
    ClearCache(addr, addr + 4);
    drain_window();
    memcpy(addr + 4, buf + 4, size - 4);
    ClearCache(addr + 4, addr + size);
    store32(addr, load32(buf));
    ClearCache(addr, addr + 4);
    release_gate(gate);
    return;
  }
#elif defined(__x86_64__)
  (void)thumb;
  if (size == 1) {
    __atomic_store_n(addr, buf[0], __ATOMIC_SEQ_CST);
    __sync_synchronize();
    return;
  }
  if (size >= 2) {
    pthread_mutex_lock(&g_live_patch_mutex);
    if (patch_with_threads_suspended(addr, buf, size)) {
      pthread_mutex_unlock(&g_live_patch_mutex);
      return;
    }
    pthread_once(&g_trap_once, install_trap_gate);
    __atomic_store_n(&g_trap_gate_done, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_trap_gate_addr, (uintptr_t)addr, __ATOMIC_SEQ_CST);
    __atomic_store_n(addr, (uint8_t)0xcc, __ATOMIC_SEQ_CST);
    __sync_synchronize();
    drain_window();
    bool parked = park_other_threads(addr, size);
    memcpy(addr + 1, buf + 1, size - 1);
    __sync_synchronize();
    __atomic_store_n(addr, buf[0], __ATOMIC_SEQ_CST);
    __sync_synchronize();
    if (parked)
      release_parked_threads();
    __atomic_store_n(&g_trap_gate_done, 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_trap_gate_addr, (uintptr_t)0, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&g_live_patch_mutex);
    return;
  }
#endif
  (void)thumb;
  memcpy(addr, buf, size);
}

static int patch_common(void *address, const uint8_t *buffer, uint32_t buffer_size, bool live, bool thumb) {
  if (!address || !buffer || buffer_size == 0)
    return -1;
  compat::SavedProts saved;
  if (!compat::save_prots(address, buffer_size, &saved))
    return -1;
  for (size_t i = 0; i < saved.count; i++) {
    if (saved.items[i].prot == 0) {
      compat::free_saved(&saved);
      return -1;
    }
  }
  if (!compat::set_range_prot(address, buffer_size, PROT_READ | PROT_WRITE | PROT_EXEC)) {
    compat::restore_prots(&saved);
    return -1;
  }
  if (live)
    write_live((uint8_t *)address, buffer, buffer_size, thumb);
  else
    memcpy(address, buffer, buffer_size);
  ClearCache(address, (void *)((uintptr_t)address + buffer_size));
  if (!compat::restore_prots(&saved))
    return -2; // Bytes written; only protection restore failed.
  return 0;
}

PUBLIC int DobbyCodePatch(void *address, uint8_t *buffer, uint32_t buffer_size) {
#if defined(__arm__)
  // Odd address is a Thumb function pointer; patch the real code bytes.
  bool thumb = ((uintptr_t)address & 1) != 0;
  void *target = (void *)((uintptr_t)address & ~(uintptr_t)1);
  int ret = patch_common(target, buffer, buffer_size, false, thumb);
#else
  int ret = patch_common(address, buffer, buffer_size, true, false);
#endif
  return ret == 0 ? 0 : -1;
}

int dobby_patch_live_code(void *address, const uint8_t *buffer, uint32_t buffer_size, bool thumb) {
  return patch_common(address, buffer, buffer_size, true, thumb);
}

int dobby_patch_unpublished_code(void *address, const uint8_t *buffer, uint32_t buffer_size) {
  return patch_common(address, buffer, buffer_size, false, false);
}
