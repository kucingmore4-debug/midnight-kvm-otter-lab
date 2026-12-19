#include "dobby.h"
#include "fixture.h"

#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__x86_64__)
#include <ucontext.h>
#endif

typedef int (*add_fn)(int, int);
typedef int (*mix10_fn)(int, int, int, int, int, int, int, int, int, int);
typedef float (*fadd_fn)(float, float);
typedef double (*dadd_fn)(double, double);
typedef int (*int_fn)(int);
typedef int (*void_int_fn)(void);
typedef long (*long_fn)(void);
typedef float (*float_fn)(void);
typedef double (*double_fn)(void);
typedef void *(*ptr_fn)(void);
typedef void (*void_fn)(void);

static char g_dir[PATH_MAX];
static void *g_fixture;
static void *g_importer_a;
static void *g_importer_b;
static add_fn g_add;
static mix10_fn g_mix10;
static fadd_fn g_fadd;
static dadd_fn g_dadd;
static int_fn g_fib;
static int_fn g_branch;
static void_int_fn g_rip;
static void_int_fn g_call_rel;
static void_int_fn g_endbr;
static void_int_fn g_short;
static int *g_fixture_global;
static int *g_void_counter;
static int_fn g_call_dep_a;
static int_fn g_call_dep_b;
static char g_detail[512];
static int g_next_stub;

static bool failf(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_detail, sizeof(g_detail), fmt, ap);
  va_end(ap);
  return false;
}

#define CHECK(cond, ...)                                                                                               \
  do {                                                                                                                 \
    if (!(cond))                                                                                                       \
      return failf(__VA_ARGS__);                                                                                       \
  } while (0)

static void *sym(void *handle, const char *name) {
  return dlsym(handle, name);
}

static void *patch_stub() {
  char name[64];
  snprintf(name, sizeof(name), "patch_stub_%d", g_next_stub++);
  return sym(g_fixture, name);
}

static void *void_stub() {
  static int next_void;
  char name[64];
  snprintf(name, sizeof(name), "void_stub_%d", next_void++);
  return sym(g_fixture, name);
}

static int fake_add_calls;
static add_fn orig_add;
static int fake_add(int a, int b) {
  __atomic_add_fetch(&fake_add_calls, 1, __ATOMIC_RELAXED);
  return orig_add(a, b) + 100;
}
static int fake_add2_calls;
static add_fn orig_add2;
static int fake_add2(int a, int b) {
  __atomic_add_fetch(&fake_add2_calls, 1, __ATOMIC_RELAXED);
  return orig_add2(a, b) + 200;
}

static bool case_hook_basic() {
  fake_add_calls = 0;
  orig_add = nullptr;
  CHECK(g_add(2, 3) == 5, "baseline add");
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook failed");
  CHECK(orig_add && orig_add != g_add && orig_add != fake_add, "bad origin");
  CHECK(g_add(2, 3) == 105, "fake result");
  CHECK(fake_add_calls == 1, "fake calls %d", fake_add_calls);
  CHECK(orig_add(4, 5) == 9, "origin result");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy failed");
  CHECK(g_add(2, 3) == 5, "restored add");
  return true;
}

static int fake_add_const(int a, int b) {
  __atomic_add_fetch(&fake_add_calls, 1, __ATOMIC_RELAXED);
  return a + b + 100;
}

static bool case_hook_null_origin() {
  fake_add_calls = 0;
  CHECK(DobbyHook((void *)g_add, (void *)fake_add_const, nullptr) == 0, "hook failed");
  CHECK(g_add(1, 2) == 103, "fake result without origin out");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy failed");
  return true;
}

static bool case_hook_null_args() {
  void *origin = nullptr;
  CHECK(DobbyHook(nullptr, (void *)fake_add, &origin) == -1, "null target accepted");
  CHECK(DobbyHook((void *)g_add, nullptr, &origin) == -1, "null fake accepted");
  CHECK(g_add(2, 3) == 5, "add changed");
  return true;
}

static bool case_hook_duplicate() {
  fake_add_calls = 0;
  fake_add2_calls = 0;
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "first hook");
  CHECK(DobbyHook((void *)g_add, (void *)fake_add2, (void **)&orig_add2) == -1, "duplicate accepted");
  CHECK(g_add(2, 3) == 105, "first fake result");
  CHECK(fake_add2_calls == 0, "second fake called");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy");
  return true;
}

static int instrument_enter_calls;
static int instrument_leave_calls;
static void *instrument_seen_addr;
static void counting_callback(void *address, DobbyRegisterContext *ctx) {
  instrument_seen_addr = address;
  if (ctx->is_leave)
    instrument_leave_calls++;
  else
    instrument_enter_calls++;
}

static bool case_hook_instrument_conflict() {
  instrument_enter_calls = instrument_leave_calls = 0;
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook");
  CHECK(DobbyInstrument((void *)g_add, counting_callback) == -1, "instrument over hook accepted");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy hook");
  CHECK(DobbyInstrument((void *)g_add, counting_callback) == 0, "instrument");
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == -1, "hook over instrument accepted");
  CHECK(g_add(2, 3) == 5, "instrumented result");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy instrument");
  return true;
}

static mix10_fn orig_mix10;
static int fake_mix10(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) {
  return orig_mix10(a, b, c, d, e, f, g, h, i + 1, j);
}

static bool case_hook_many_args() {
  int expected = 1 + 4 + 9 + 16 + 25 + 36 + 49 + 64 + 81 + 100;
  CHECK(g_mix10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == expected, "baseline mix10");
  CHECK(DobbyHook((void *)g_mix10, (void *)fake_mix10, (void **)&orig_mix10) == 0, "hook mix10");
  CHECK(g_mix10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) == expected + 9, "fake mix10");
  CHECK(DobbyDestroy((void *)g_mix10) == 0, "destroy mix10");
  return true;
}

static dadd_fn orig_dadd;
static double fake_dadd(double a, double b) {
  return orig_dadd(a, b) * 2.0;
}
static fadd_fn orig_fadd;
static float fake_fadd(float a, float b) {
  return orig_fadd(a, b) * 2.0f;
}

static bool case_hook_float_args() {
  CHECK(DobbyHook((void *)g_dadd, (void *)fake_dadd, (void **)&orig_dadd) == 0, "hook dadd");
  CHECK(g_dadd(1.5, 2.25) == 7.5, "fake dadd");
  CHECK(DobbyDestroy((void *)g_dadd) == 0, "destroy dadd");
  CHECK(DobbyHook((void *)g_fadd, (void *)fake_fadd, (void **)&orig_fadd) == 0, "hook fadd");
  CHECK(g_fadd(1.5f, 2.25f) == 7.5f, "fake fadd");
  CHECK(DobbyDestroy((void *)g_fadd) == 0, "destroy fadd");
  return true;
}

static void_int_fn orig_rip;
static int fake_rip() {
  return orig_rip() + 1000;
}
static int_fn orig_branch;
static int fake_branch(int x) {
  return orig_branch(x) + 1000;
}
static void_int_fn orig_call_rel;
static int fake_call_rel() {
  return orig_call_rel() + 1000;
}
static void_int_fn orig_endbr;
static int fake_endbr() {
  return orig_endbr() + 1000;
}

static bool case_hook_prologues() {
  *g_fixture_global = 35;
  CHECK(g_rip() == 42, "baseline rip %d", g_rip());
  CHECK(DobbyHook((void *)g_rip, (void *)fake_rip, (void **)&orig_rip) == 0, "hook rip");
  CHECK(g_rip() == 1042, "fake rip");
  *g_fixture_global = 40;
  CHECK(orig_rip() == 47, "origin rip after global change");
  CHECK(DobbyDestroy((void *)g_rip) == 0, "destroy rip");
  *g_fixture_global = 35;

  CHECK(DobbyHook((void *)g_branch, (void *)fake_branch, (void **)&orig_branch) == 0, "hook branch");
  CHECK(g_branch(1) == 1011 && g_branch(0) == 1022, "branch results");
  CHECK(DobbyDestroy((void *)g_branch) == 0, "destroy branch");

  CHECK(DobbyHook((void *)g_call_rel, (void *)fake_call_rel, (void **)&orig_call_rel) == 0, "hook call");
  CHECK(g_call_rel() == 1042, "call result");
  CHECK(DobbyDestroy((void *)g_call_rel) == 0, "destroy call");

  CHECK(DobbyHook((void *)g_endbr, (void *)fake_endbr, (void **)&orig_endbr) == 0, "hook endbr");
  CHECK(g_endbr() == 1055, "endbr result");
  CHECK(DobbyDestroy((void *)g_endbr) == 0, "destroy endbr");
  return true;
}

static void_int_fn orig_short;
static int fake_short() {
  return orig_short() + 77;
}

static bool case_hook_short() {
  uint8_t before[32];
  memcpy(before, (void *)g_short, sizeof(before));
  int rc = DobbyHook((void *)g_short, (void *)fake_short, (void **)&orig_short);
  if (rc == -1) {
    CHECK(memcmp(before, (void *)g_short, sizeof(before)) == 0, "short bytes changed on failure");
    CHECK(g_short() == 0, "short result on failure");
    snprintf(g_detail, sizeof(g_detail), "clean failure");
    return true;
  }
  CHECK(rc == 0, "short hook rc %d", rc);
  CHECK(g_short() == 77, "short fake result");
  CHECK(orig_short() == 0, "short origin result");
  CHECK(DobbyDestroy((void *)g_short) == 0, "short destroy");
  CHECK(g_short() == 0, "short restored");
  return true;
}

static bool case_hook_self() {
  void *origin = nullptr;
  int rc = DobbyHook((void *)g_add, (void *)g_add, &origin);
  if (rc == 0) {
    CHECK(g_add(2, 3) == 5, "self hook result");
    CHECK(DobbyDestroy((void *)g_add) == 0, "self destroy");
  } else {
    CHECK(rc == -1 && g_add(2, 3) == 5, "self hook clean failure");
  }
  return true;
}

static bool case_hook_data_address() {
  static uint8_t buffer[64];
  memset(buffer, 0x90, sizeof(buffer));
  void *origin = nullptr;
  int rc = DobbyHook(buffer, (void *)fake_add, &origin);
  if (rc == 0)
    CHECK(DobbyDestroy(buffer) == 0, "data destroy");
  else
    CHECK(rc == -1, "data hook rc %d", rc);
  return true;
}

static bool case_instrument_counts() {
  instrument_enter_calls = instrument_leave_calls = 0;
  instrument_seen_addr = nullptr;
  CHECK(DobbyInstrument((void *)g_add, counting_callback) == 0, "instrument");
  for (int i = 0; i < 3; i++)
    CHECK(g_add(i, 1) == i + 1, "instrumented add");
  CHECK(instrument_enter_calls == 3, "enter %d", instrument_enter_calls);
  CHECK(instrument_leave_calls == 3, "leave %d", instrument_leave_calls);
  CHECK(instrument_seen_addr == (void *)g_add, "seen address");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy");
  CHECK(g_add(2, 3) == 5 && instrument_enter_calls == 3, "callback after destroy");
  return true;
}

static int instrument_mode;
static void modifying_callback(void *address, DobbyRegisterContext *ctx) {
  (void)address;
  if (!ctx->is_leave) {
    instrument_enter_calls++;
#if defined(__x86_64__)
    if (instrument_mode == 1)
      ctx->general.regs.rdi += 10;
    if (instrument_mode == 3)
      ctx->want_leave = 0;
#elif defined(__aarch64__)
    if (instrument_mode == 1)
      ctx->general.regs.x0 += 10;
    if (instrument_mode == 3)
      ctx->want_leave = 0;
#elif defined(__arm__)
    if (instrument_mode == 1)
      ctx->general.regs.r0 += 10;
    if (instrument_mode == 3)
      ctx->want_leave = 0;
#endif
  } else {
    instrument_leave_calls++;
#if defined(__x86_64__)
    if (instrument_mode == 2)
      ctx->general.regs.rax = 999;
#elif defined(__aarch64__)
    if (instrument_mode == 2)
      ctx->general.regs.x0 = 999;
#elif defined(__arm__)
    if (instrument_mode == 2)
      ctx->general.regs.r0 = 999;
#endif
  }
}

static bool case_instrument_modify() {
  instrument_mode = 1;
  instrument_enter_calls = instrument_leave_calls = 0;
  CHECK(DobbyInstrument((void *)g_add, modifying_callback) == 0, "instrument arg");
  CHECK(g_add(2, 3) == 15, "modified arg result");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy arg");

  instrument_mode = 2;
  CHECK(DobbyInstrument((void *)g_add, modifying_callback) == 0, "instrument ret");
  CHECK(g_add(2, 3) == 999, "modified return result");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy ret");

  instrument_mode = 3;
  instrument_enter_calls = instrument_leave_calls = 0;
  CHECK(DobbyInstrument((void *)g_add, modifying_callback) == 0, "instrument want_leave");
  CHECK(g_add(2, 3) == 5, "want_leave result");
  CHECK(instrument_enter_calls == 1 && instrument_leave_calls == 0, "want_leave counts %d/%d",
        instrument_enter_calls, instrument_leave_calls);
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy want_leave");
  instrument_mode = 0;
  return true;
}

static double instrument_seen_double;
static void float_callback(void *address, DobbyRegisterContext *ctx) {
  (void)address;
  if (ctx->is_leave)
    return;
#if defined(__x86_64__)
  memcpy(&instrument_seen_double, &ctx->floating.regs.xmm0, sizeof(double));
  double replacement = 10.0;
  memcpy(&ctx->floating.regs.xmm1, &replacement, sizeof(double));
#elif defined(__aarch64__)
  memcpy(&instrument_seen_double, &ctx->floating.regs.q0, sizeof(double));
  double replacement = 10.0;
  memcpy(&ctx->floating.regs.q1, &replacement, sizeof(double));
#elif defined(__arm__)
  // armeabi-v7a softfp: double args travel in core register pairs.
  uint64_t bits = ((uint64_t)ctx->general.regs.r1 << 32) | ctx->general.regs.r0;
  memcpy(&instrument_seen_double, &bits, sizeof(double));
  double replacement = 10.0;
  memcpy(&bits, &replacement, sizeof(double));
  ctx->general.regs.r2 = (uint32_t)bits;
  ctx->general.regs.r3 = (uint32_t)(bits >> 32);
#endif
}

static bool case_instrument_float() {
  instrument_seen_double = 0;
  CHECK(DobbyInstrument((void *)g_dadd, float_callback) == 0, "instrument dadd");
  double result = g_dadd(1.5, 2.25);
  CHECK(DobbyDestroy((void *)g_dadd) == 0, "destroy dadd");
  CHECK(instrument_seen_double == 1.5, "seen double %f", instrument_seen_double);
  CHECK(result == 11.5, "modified double result %f", result);
  return true;
}

static bool case_instrument_null() {
  CHECK(DobbyInstrument(nullptr, counting_callback) == -1, "null address accepted");
  int rc = DobbyInstrument((void *)g_add, nullptr);
  if (rc == 0) {
    CHECK(g_add(2, 3) == 5, "null callback result");
    CHECK(DobbyDestroy((void *)g_add) == 0, "null callback destroy");
  } else {
    CHECK(rc == -1 && g_add(2, 3) == 5, "null callback clean failure");
  }
  return true;
}

static bool case_instrument_recursion() {
  instrument_enter_calls = instrument_leave_calls = 0;
  CHECK(DobbyInstrument((void *)g_fib, counting_callback) == 0, "instrument fib");
  int result = g_fib(5);
  CHECK(DobbyDestroy((void *)g_fib) == 0, "destroy fib");
  CHECK(result == 5, "fib result %d", result);
  snprintf(g_detail, sizeof(g_detail), "enter=%d leave=%d", instrument_enter_calls, instrument_leave_calls);
  CHECK(instrument_enter_calls == 15, "fib enter count enter=%d leave=%d", instrument_enter_calls,
        instrument_leave_calls);
  CHECK(instrument_leave_calls == 15, "fib leave count enter=%d leave=%d", instrument_enter_calls,
        instrument_leave_calls);
  return true;
}

static bool case_destroy_restores() {
  uint8_t before[32];
  memcpy(before, (void *)g_add, sizeof(before));
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy");
  CHECK(memcmp(before, (void *)g_add, sizeof(before)) == 0, "bytes not restored");
  CHECK(g_add(2, 3) == 5, "behavior not restored");
  return true;
}

static bool case_destroy_unknown() {
  CHECK(DobbyDestroy(nullptr) == -1, "destroy null accepted");
  CHECK(DobbyDestroy((void *)g_add) == -1, "destroy unknown accepted");
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook");
  CHECK(DobbyDestroy((void *)g_add) == 0, "first destroy");
  CHECK(DobbyDestroy((void *)g_add) == -1, "second destroy accepted");
  return true;
}

static bool case_destroy_rehook() {
  fake_add_calls = fake_add2_calls = 0;
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook1");
  CHECK(g_add(2, 3) == 105, "fake1");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy1");
  CHECK(DobbyHook((void *)g_add, (void *)fake_add2, (void **)&orig_add2) == 0, "hook2");
  CHECK(g_add(2, 3) == 205, "fake2");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy2");
  return true;
}

static size_t page_size() {
  long value = sysconf(_SC_PAGESIZE);
  return value > 0 ? (size_t)value : 4096;
}

static void *code_bytes(void *fn) {
#if defined(__arm__)
  return (void *)((uintptr_t)fn & ~(uintptr_t)1);
#else
  return fn;
#endif
}

static bool case_codepatch_write_restore() {
  void *stub = patch_stub();
  CHECK(stub != nullptr, "stub missing");
  uint8_t before[16];
  memcpy(before, code_bytes(stub), sizeof(before));
  long_fn fn = (long_fn)stub;
  long baseline = fn();
#if defined(__x86_64__)
  uint8_t code[] = {0xb8, 42, 0, 0, 0, 0xc3};
#elif defined(__aarch64__)
  uint32_t words[] = {0x52800540u, 0xd65f03c0u};
  uint8_t *code = (uint8_t *)words;
  size_t code_size = sizeof(words);
#elif defined(__arm__)
  uint16_t halfwords[] = {0x202a, 0x4770};
  uint8_t *code = (uint8_t *)halfwords;
  size_t code_size = sizeof(halfwords);
#endif
#if defined(__x86_64__)
  size_t code_size = sizeof(code);
#endif
  CHECK(DobbyCodePatch(stub, code, (uint32_t)code_size) == 0, "code patch");
  CHECK(memcmp(code_bytes(stub), code, code_size) == 0, "patched bytes");
  CHECK(fn() == 42, "patched result");
  CHECK(DobbyCodePatch(stub, before, (uint32_t)code_size) == 0, "restore patch");
  CHECK(fn() == baseline, "restored result");
  return true;
}

static bool case_codepatch_invalid() {
  void *stub = patch_stub();
  uint8_t before[16];
  memcpy(before, code_bytes(stub), sizeof(before));
  uint8_t code[4] = {0x90, 0x90, 0x90, 0xc3};
  CHECK(DobbyCodePatch(nullptr, code, 4) == -1, "null target accepted");
  CHECK(DobbyCodePatch(stub, nullptr, 4) == -1, "null buffer accepted");
  CHECK(DobbyCodePatch(stub, code, 0) == -1, "zero size accepted");
  CHECK(memcmp(before, code_bytes(stub), sizeof(before)) == 0, "bytes changed");
  size_t page = page_size();
  void *none = mmap(nullptr, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(none != MAP_FAILED, "mmap none");
  CHECK(DobbyCodePatch(none, code, 4) == -1, "prot none accepted");
  munmap(none, page);
  return true;
}

static bool case_codepatch_cross_page() {
  size_t page = page_size();
  uint8_t *region = (uint8_t *)mmap(nullptr, page * 2, PROT_READ | PROT_WRITE | PROT_EXEC,
                                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (region == MAP_FAILED) {
    snprintf(g_detail, sizeof(g_detail), "rwx mmap denied errno=%d", errno);
    return true;
  }
  memset(region, 0x90, page * 2);
  uint8_t code[8];
  memset(code, 0xcc, sizeof(code));
  CHECK(DobbyCodePatch(region + page - 4, code, sizeof(code)) == 0, "cross page patch");
  CHECK(memcmp(region + page - 4, code, sizeof(code)) == 0, "cross page bytes");
  CHECK(mprotect(region + page, page, PROT_NONE) == 0, "mprotect none");
  uint8_t before[8];
  memcpy(before, region + page - 8, sizeof(before));
  uint8_t other[16];
  memset(other, 0x41, sizeof(other));
  CHECK(DobbyCodePatch(region + page - 8, other, sizeof(other)) == -1, "cross into none accepted");
  CHECK(memcmp(before, region + page - 8, sizeof(before)) == 0, "partial write into none");
  munmap(region, page * 2);
  return true;
}

static int_fn orig_dep;
static int fake_dep(int x) {
  return x + 1000;
}

static bool case_plt_single() {
  CHECK(g_call_dep_a(10) == 21 && g_call_dep_b(10) == 21, "baseline dep");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "fixture_dep_compute", (void *)fake_dep,
                                (void **)&orig_dep) == 0,
        "plt replace");
  CHECK(g_call_dep_a(10) == 1010, "plt fake a");
  CHECK(g_call_dep_b(10) == 21, "plt b unchanged");
  CHECK(orig_dep && orig_dep(10) == 21, "plt origin");
  CHECK(DobbyImportTableRestore("libfixture_importer_a.so", "fixture_dep_compute") == 0, "plt restore");
  CHECK(g_call_dep_a(10) == 21, "plt restored");
  return true;
}

static bool case_plt_all_modules() {
  CHECK(DobbyImportTableReplace(nullptr, "fixture_dep_compute", (void *)fake_dep, (void **)&orig_dep) == 0,
        "plt all replace");
  CHECK(g_call_dep_a(10) == 1010 && g_call_dep_b(10) == 1010, "plt all fake");
  CHECK(DobbyImportTableRestore(nullptr, "fixture_dep_compute") == 0, "plt all restore");
  CHECK(g_call_dep_a(10) == 21 && g_call_dep_b(10) == 21, "plt all restored");
  return true;
}

static bool case_plt_cycles_and_errors() {
  CHECK(DobbyImportTableRestore("libfixture_importer_a.so", "fixture_dep_compute") == -1,
        "restore without replace accepted");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "fixture_dep_compute", (void *)fake_dep, nullptr) == 0,
        "replace null origin");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "fixture_dep_compute", (void *)fake_dep, nullptr) == -1,
        "double replace accepted");
  CHECK(g_call_dep_a(10) == 1010, "double replace fake changed");
  CHECK(DobbyImportTableRestore("libfixture_importer_a.so", "fixture_dep_compute") == 0, "restore");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "fixture_dep_compute", (void *)fake_dep,
                                (void **)&orig_dep) == 0,
        "replace again");
  CHECK(DobbyImportTableRestore("libfixture_importer_a.so", "fixture_dep_compute") == 0, "restore again");
  CHECK(g_call_dep_a(10) == 21, "cycle restored");
  return true;
}

static bool case_plt_invalid() {
  char long_name[160];
  memset(long_name, 'a', sizeof(long_name) - 1);
  long_name[sizeof(long_name) - 1] = '\0';
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", nullptr, (void *)fake_dep, nullptr) == -1, "null symbol");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "", (void *)fake_dep, nullptr) == -1, "empty symbol");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", long_name, (void *)fake_dep, nullptr) == -1, "long symbol");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "fixture_dep_compute", nullptr, nullptr) == -1, "null fake");
  CHECK(DobbyImportTableReplace("", "fixture_dep_compute", (void *)fake_dep, nullptr) == -1, "empty image");
  CHECK(DobbyImportTableReplace("libmissing.so", "fixture_dep_compute", (void *)fake_dep, nullptr) == -1,
        "missing image");
  CHECK(DobbyImportTableReplace("libfixture_importer_a.so", "missing_symbol_xyz", (void *)fake_dep, nullptr) == -1,
        "missing symbol");
  CHECK(g_call_dep_a(10) == 21, "invalid changed behavior");
  return true;
}

static bool case_resolver_exported() {
  void *resolved = DobbySymbolResolver("libfixture.so", "fixture_add");
  CHECK(resolved == (void *)g_add, "resolver exported mismatch %p vs %p", resolved, (void *)g_add);
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "%s/libfixture.so", g_dir);
  CHECK(DobbySymbolResolver(path, "fixture_add") == (void *)g_add, "resolver full path");
  CHECK(DobbySymbolResolver(nullptr, "fixture_add") == (void *)g_add, "resolver global");
  return true;
}

static bool case_resolver_hidden() {
  typedef void *(*addr_fn)(void);
  addr_fn getter = (addr_fn)sym(g_fixture, "fixture_hidden_address");
  CHECK(getter != nullptr, "hidden getter missing");
  void *expected = getter();
  void *resolved = DobbySymbolResolver("libfixture.so", "fixture_hidden");
  CHECK(resolved == expected, "hidden resolver %p vs %p", resolved, expected);
  return true;
}

static bool case_resolver_not_found() {
  CHECK(DobbySymbolResolver("libfixture.so", "missing_symbol_xyz") == nullptr, "missing symbol found");
  CHECK(DobbySymbolResolver("libmissing.so", "fixture_add") == nullptr, "missing module found");
  CHECK(DobbySymbolResolver("libfixture.so", nullptr) == nullptr, "null symbol found");
  CHECK(DobbySymbolResolver("libfixture.so", "") == nullptr, "empty symbol found");
  CHECK(DobbySymbolResolver("libfixture_importer_a.so", "fixture_dep_compute") == nullptr,
        "undefined import returned");
  return true;
}

static bool case_resolver_libc() {
#if defined(__ANDROID__)
  void *resolved = DobbySymbolResolver("libc.so", "malloc");
#else
  void *resolved = DobbySymbolResolver("libc.so.6", "malloc");
#endif

  void *expected = dlsym(RTLD_DEFAULT, "malloc");
  CHECK(resolved != nullptr, "libc malloc not resolved");
  snprintf(g_detail, sizeof(g_detail), "resolved=%p dlsym=%p", resolved, expected);
  return true;
}

static int near_callback_calls;
static addr_t garbage_near_callback(uint32_t size, addr_t pos, size_t range) {
  (void)size;
  (void)pos;
  (void)range;
  near_callback_calls++;
  return 0;
}

static bool case_near_options() {
  near_callback_calls = 0;
  dobby_set_near_trampoline(true);
  dobby_register_alloc_near_code_callback(garbage_near_callback);
  int rc = DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add);
  if (rc == 0) {
    CHECK(g_add(2, 3) == 105, "near hook result");
    CHECK(DobbyDestroy((void *)g_add) == 0, "near destroy");
  } else {
    CHECK(rc == -1 && g_add(2, 3) == 5, "near clean failure");
  }
  snprintf(g_detail, sizeof(g_detail), "callback_calls=%d rc=%d", near_callback_calls, rc);
  dobby_set_options(false, nullptr);
  CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "hook after reset");
  CHECK(g_add(2, 3) == 105, "result after reset");
  CHECK(DobbyDestroy((void *)g_add) == 0, "destroy after reset");
  return true;
}

static bool case_patch_bool_int() {
  void *stub = patch_stub();
  CHECK(patchBool(stub, true) == 0 && ((int_fn)stub)(0) == 1, "patch bool true");
  stub = patch_stub();
  CHECK(patchBool(stub, false) == 0 && ((int_fn)stub)(0) == 0, "patch bool false");
  const int values[] = {0, 1, -1, 127, 128, -129, 0x12345678, INT_MIN, INT_MAX};
  for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
    stub = patch_stub();
    CHECK(patchInt(stub, values[i]) == 0, "patch int %d", values[i]);
    CHECK(((int_fn)stub)(0) == values[i], "patch int result %d", values[i]);
  }
  return true;
}

static bool case_patch_long_ptr() {
  const long values[] = {0, -1, 123456789L, -987654321L};
  for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
    void *stub = patch_stub();
    CHECK(patchLong(stub, values[i]) == 0, "patch long");
    CHECK(((long_fn)stub)() == values[i], "patch long result");
  }
  void *stub = patch_stub();
#if defined(__LP64__)
  CHECK(patchLong(stub, (long)0x1122334455667788LL) == 0, "patch long64");
  CHECK(((long_fn)stub)() == (long)0x1122334455667788LL, "patch long64 result");
#endif
  stub = patch_stub();
  CHECK(patchPtr(stub, nullptr) == 0 && ((ptr_fn)stub)() == nullptr, "patch ptr null");
  stub = patch_stub();
  CHECK(patchPtr(stub, (void *)g_fixture_global) == 0 && ((ptr_fn)stub)() == (void *)g_fixture_global,
        "patch ptr sentinel");
  return true;
}

static uint32_t float_bits(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}
static uint64_t double_bits(double value) {
  uint64_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

static bool case_patch_float_double() {
  const float floats[] = {0.0f, -0.0f, 1.5f, -2.25f, INFINITY, -INFINITY};
  for (size_t i = 0; i < sizeof(floats) / sizeof(floats[0]); i++) {
    void *stub = patch_stub();
    CHECK(patchFloat(stub, floats[i]) == 0, "patch float");
    CHECK(float_bits(((float_fn)stub)()) == float_bits(floats[i]), "patch float bits");
  }
  uint32_t nan_bits = 0x7fc00001u;
  float nan_value;
  memcpy(&nan_value, &nan_bits, sizeof(nan_value));
  void *stub = patch_stub();
  CHECK(patchFloat(stub, nan_value) == 0, "patch float nan");
  CHECK(float_bits(((float_fn)stub)()) == nan_bits, "patch float nan bits");

  const double doubles[] = {0.0, -0.0, 1.5, -2.25, 1e300, INFINITY, -INFINITY};
  for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
    stub = patch_stub();
    CHECK(patchDouble(stub, doubles[i]) == 0, "patch double");
    CHECK(double_bits(((double_fn)stub)()) == double_bits(doubles[i]), "patch double bits");
  }
  uint64_t dnan_bits = 0x7ff8000000000001ULL;
  double dnan_value;
  memcpy(&dnan_value, &dnan_bits, sizeof(dnan_value));
  stub = patch_stub();
  CHECK(patchDouble(stub, dnan_value) == 0, "patch double nan");
  CHECK(double_bits(((double_fn)stub)()) == dnan_bits, "patch double nan bits");
  return true;
}

static bool case_patch_void_repatch() {
  void *stub = void_stub();
  int before = *g_void_counter;
  ((void_fn)stub)();
  CHECK(*g_void_counter == before + 1, "void stub baseline");
  CHECK(patchVoid(stub) == 0, "patch void");
  ((void_fn)stub)();
  CHECK(*g_void_counter == before + 1, "void stub still ran");

  stub = patch_stub();
  CHECK(patchInt(stub, 1) == 0 && ((int_fn)stub)(0) == 1, "repatch 1");
  CHECK(patchInt(stub, 2) == 0 && ((int_fn)stub)(0) == 2, "repatch 2");
  CHECK(patchVoid(stub) == 0, "repatch void");
  return true;
}

static bool case_patch_invalid() {
  CHECK(patchInt(nullptr, 1) == -1, "patch null accepted");
  size_t page = page_size();
  void *none = mmap(nullptr, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(none != MAP_FAILED, "mmap none");
  CHECK(patchInt(none, 1) == -1, "patch none accepted");
  munmap(none, page);
  uint8_t *data = (uint8_t *)malloc(64);
  memset(data, 0x5a, 64);
  CHECK(patchInt(data, 1) == -1, "patch data accepted");
  CHECK(data[0] == 0x5a && data[63] == 0x5a, "patch data changed bytes");
  free(data);
  return true;
}


static uint64_t prng_state = 0x9e3779b97f4a7c15ULL;
static uint64_t prng_next() {
  prng_state ^= prng_state << 13;
  prng_state ^= prng_state >> 7;
  prng_state ^= prng_state << 17;
  return prng_state;
}

static bool case_patch_random_values() {
  void *stub = patch_stub();
  for (int i = 0; i < 200; i++) {
    int value = (int)(uint32_t)prng_next();
    CHECK(patchInt(stub, value) == 0, "random patch int %d", i);
    CHECK(((int_fn)stub)(0) == value, "random patch int result %d", i);
  }
  for (int i = 0; i < 200; i++) {
    uint32_t bits = (uint32_t)prng_next();
    float value;
    memcpy(&value, &bits, sizeof(value));
    CHECK(patchFloat(stub, value) == 0, "random patch float %d", i);
    CHECK(float_bits(((float_fn)stub)()) == bits, "random patch float bits %d", i);
  }
  for (int i = 0; i < 200; i++) {
    uint64_t bits = prng_next();
    double value;
    memcpy(&value, &bits, sizeof(value));
    CHECK(patchDouble(stub, value) == 0, "random patch double %d", i);
    CHECK(double_bits(((double_fn)stub)()) == bits, "random patch double bits %d", i);
  }
#if defined(__LP64__)
  for (int i = 0; i < 200; i++) {
    long value = (long)prng_next();
    CHECK(patchLong(stub, value) == 0, "random patch long %d", i);
    CHECK(((long_fn)stub)() == value, "random patch long result %d", i);
  }
#endif
  return true;
}

static bool case_memory_random_roundtrip() {
  size_t page = page_size();
  uint8_t *region = (uint8_t *)mmap(nullptr, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(region != MAP_FAILED, "mmap random region");
  uint8_t pattern[256];
  uint8_t out[256];
  for (int i = 0; i < 200; i++) {
    size_t size = 1 + (size_t)(prng_next() % sizeof(pattern));
    size_t offset = (size_t)(prng_next() % (page * 2 - size));
    for (size_t j = 0; j < size; j++)
      pattern[j] = (uint8_t)prng_next();
    CHECK(writeMemory(region + offset, pattern, size) == 0, "random write %d", i);
    memset(out, 0, sizeof(out));
    CHECK(readMemory(region + offset, out, size) == 0, "random read %d", i);
    CHECK(memcmp(pattern, out, size) == 0, "random roundtrip %d", i);
  }
  munmap(region, page * 2);
  return true;
}

static bool case_instrument_many_simultaneous() {
  instrument_enter_calls = instrument_leave_calls = 0;
  void *stubs[16];
  for (int i = 0; i < 16; i++) {
    stubs[i] = patch_stub();
    CHECK(stubs[i] != nullptr, "many stub %d", i);
    CHECK(DobbyInstrument(stubs[i], counting_callback) == 0, "many instrument %d", i);
  }
  for (int i = 0; i < 16; i++)
    ((void_fn)stubs[i])();
  CHECK(instrument_enter_calls == 16, "many enter %d", instrument_enter_calls);
  CHECK(instrument_leave_calls == 16, "many leave %d", instrument_leave_calls);
  for (int i = 0; i < 16; i++)
    CHECK(DobbyDestroy(stubs[i]) == 0, "many destroy %d", i);
  return true;
}

static bool case_module_base_size() {
  void *base = moduleBase("libfixture.so");
  size_t size = moduleSize("libfixture.so");
  CHECK(base != nullptr, "fixture base null");
  CHECK(size > 0 && size % page_size() == 0, "fixture size %zu", size);
  CHECK((uintptr_t)g_add >= (uintptr_t)base && (uintptr_t)g_add < (uintptr_t)base + size, "add outside module");
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "%s/libfixture.so", g_dir);
  CHECK(moduleBase(path) == base, "full path base");
  CHECK(moduleSize(path) == size, "full path size");
#if defined(__ANDROID__)
  void *libc_base = moduleBase("libc.so");
  size_t libc_size = moduleSize("libc.so");
#else
  void *libc_base = moduleBase("libc.so.6");
  size_t libc_size = moduleSize("libc.so.6");
#endif
  CHECK(libc_base != nullptr && libc_size > 0, "libc base/size");
  void *malloc_addr = dlsym(RTLD_DEFAULT, "malloc");
  CHECK((uintptr_t)malloc_addr >= (uintptr_t)libc_base &&
            (uintptr_t)malloc_addr < (uintptr_t)libc_base + libc_size,
        "malloc outside libc span");
  CHECK(moduleBase("libmissing.so") == nullptr && moduleSize("libmissing.so") == 0, "missing module");
  CHECK(moduleBase(nullptr) == nullptr && moduleSize(nullptr) == 0, "null module");
  CHECK(moduleBase("") == nullptr && moduleSize("") == 0, "empty module");
  return true;
}

static bool case_memory_roundtrip() {
  uint8_t pattern[64];
  uint8_t out[64];
  for (int i = 0; i < 64; i++)
    pattern[i] = (uint8_t)(i * 7 + 3);
  uint8_t *buffer = (uint8_t *)malloc(64);
  CHECK(writeMemory(buffer, pattern, sizeof(pattern)) == 0, "write heap");
  memset(out, 0, sizeof(out));
  CHECK(readMemory(buffer, out, sizeof(out)) == 0, "read heap");
  CHECK(memcmp(pattern, out, sizeof(pattern)) == 0, "roundtrip bytes");
  free(buffer);

  uint8_t code[16];
  uint8_t direct[16];
  memcpy(direct, (void *)g_add, sizeof(direct));
  CHECK(readMemory((void *)g_add, code, sizeof(code)) == 0, "read code");
  CHECK(memcmp(code, direct, sizeof(code)) == 0, "code bytes");

  void *stub = patch_stub();
  uint8_t stub_bytes[16];
  memcpy(stub_bytes, stub, sizeof(stub_bytes));
  CHECK(writeMemory(stub, stub_bytes, sizeof(stub_bytes)) == 0, "write code same bytes");
  CHECK(((long_fn)stub)() >= 1000, "stub callable after write");
  return true;
}

static bool case_memory_invalid() {
  uint8_t buffer[32];
  memset(buffer, 0x33, sizeof(buffer));
  CHECK(readMemory((void *)g_add, nullptr, 4) == -1, "read null buffer");
  CHECK(writeMemory(buffer, nullptr, 4) == -1, "write null buffer");
  int rc_read_zero = readMemory(nullptr, buffer, 0);
  int rc_write_zero = writeMemory(nullptr, buffer, 0);
  snprintf(g_detail, sizeof(g_detail), "read_zero=%d write_zero=%d", rc_read_zero, rc_write_zero);
  CHECK(rc_read_zero == 0 || rc_read_zero == -1, "read zero rc");
  CHECK(rc_write_zero == 0 || rc_write_zero == -1, "write zero rc");

  size_t page = page_size();
  uint8_t *region = (uint8_t *)mmap(nullptr, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(region != MAP_FAILED, "mmap region");
  memset(region, 0x44, page);
  CHECK(mprotect(region + page, page, PROT_NONE) == 0, "mprotect none");
  CHECK(readMemory(region + page, buffer, 4) == -1, "read none accepted");
  CHECK(writeMemory(region + page, buffer, 4) == -1, "write none accepted");
  uint8_t before[8];
  memcpy(before, region + page - 8, sizeof(before));
  CHECK(readMemory(region + page - 8, buffer, 16) == -1, "read cross none accepted");
  CHECK(writeMemory(region + page - 8, buffer, 16) == -1, "write cross none accepted");
  CHECK(memcmp(before, region + page - 8, sizeof(before)) == 0, "partial write cross none");
  munmap(region, page * 2);

  void *gone = mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(gone != MAP_FAILED, "mmap gone");
  munmap(gone, page);
  CHECK(readMemory(gone, buffer, 4) == -1, "read unmapped accepted");
  return true;
}

static bool case_memory_cross_page() {
  size_t page = page_size();
  uint8_t *region = (uint8_t *)mmap(nullptr, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(region != MAP_FAILED, "mmap cross");
  uint8_t pattern[64];
  uint8_t out[64];
  for (int i = 0; i < 64; i++)
    pattern[i] = (uint8_t)(255 - i);
  CHECK(writeMemory(region + page - 32, pattern, sizeof(pattern)) == 0, "write cross");
  CHECK(readMemory(region + page - 32, out, sizeof(out)) == 0, "read cross");
  CHECK(memcmp(pattern, out, sizeof(pattern)) == 0, "cross bytes");
  munmap(region, page * 2);
  return true;
}

static bool case_is_valid_pointer() {
  int stack_value = 0;
  void *heap = malloc(16);
  CHECK(!isValidPointer(nullptr), "null valid");
  CHECK(isValidPointer(&stack_value), "stack invalid");
  CHECK(isValidPointer(heap), "heap invalid");
  CHECK(isValidPointer((void *)g_add), "function invalid");
  CHECK(isValidPointer((void *)"literal"), "literal invalid");
  size_t page = page_size();
  void *none = mmap(nullptr, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(none != MAP_FAILED, "mmap none");
  CHECK(!isValidPointer(none), "none valid");
  munmap(none, page);
  CHECK(!isValidPointer((void *)(uintptr_t)1), "address 1 valid");
  free(heap);
  return true;
}

#if defined(__x86_64__)
static void stress_crash_handler(int sig, siginfo_t *info, void *uc) {
  ucontext_t *ctx = (ucontext_t *)uc;
  char buf[256];
  int n = snprintf(buf, sizeof(buf), "stress crash sig=%d addr=%p rip=%llx rsp=%llx add=%p fake=%p orig=%p\n", sig,
                   info->si_addr, (unsigned long long)ctx->uc_mcontext.gregs[REG_RIP],
                   (unsigned long long)ctx->uc_mcontext.gregs[REG_RSP], (void *)g_add, (void *)fake_add,
                   (void *)orig_add);
  write(2, buf, n);
  _exit(128 + sig);
}
#endif
static volatile int stress_stop;
static volatile int stress_bad;
static long long stress_now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void *stress_worker(void *arg) {
  long long *calls = (long long *)arg;
  long long local_calls = 0;
  while (!__atomic_load_n(&stress_stop, __ATOMIC_RELAXED)) {
    for (int i = 0; i < 256; i++) {
      int result = g_add(20, 22);
      if (result != 42 && result != 142)
        __atomic_store_n(&stress_bad, 1, __ATOMIC_RELAXED);
      local_calls++;
    }
    sched_yield();
  }
  *calls = local_calls;
  return nullptr;
}

static bool case_stress_hook_destroy() {
#if defined(__x86_64__)
  struct sigaction action = {};
  action.sa_sigaction = stress_crash_handler;
  action.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &action, nullptr);
  sigaction(SIGILL, &action, nullptr);
  sigaction(SIGBUS, &action, nullptr);
#endif
  const char *env = getenv("DOBBY_STRESS_SECONDS");
  int seconds = env ? atoi(env) : 0;
  stress_stop = 0;
  stress_bad = 0;
  pthread_t threads[4];
  long long calls[4] = {};
  for (int i = 0; i < 4; i++)
    CHECK(pthread_create(&threads[i], nullptr, stress_worker, &calls[i]) == 0, "thread create");
  long long start = stress_now_ms();
  long long deadline = start + (seconds > 0 ? (long long)seconds * 1000 : 0);
  long long cycles = 0;
  long long next_heartbeat = start + 30000;
  while (seconds > 0 ? stress_now_ms() < deadline : cycles < 200) {
    if (DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0) {
      struct timespec ts = {0, (long)(100000 + (cycles % 10) * 100000)};
      nanosleep(&ts, nullptr);
      DobbyDestroy((void *)g_add);
      cycles++;
    } else {
      struct timespec ts = {0, 1000000};
      nanosleep(&ts, nullptr);
    }
    if (seconds >= 30 && stress_now_ms() >= next_heartbeat) {
      fprintf(stderr, "stress heartbeat elapsed_ms=%lld cycles=%lld\n", stress_now_ms() - start, cycles);
      fflush(stderr);
      next_heartbeat += 30000;
    }
  }
  __atomic_store_n(&stress_stop, 1, __ATOMIC_RELAXED);
  long long total_calls = 0;
  for (int i = 0; i < 4; i++) {
    pthread_join(threads[i], nullptr);
    total_calls += calls[i];
  }
  long long elapsed = stress_now_ms() - start;
  snprintf(g_detail, sizeof(g_detail), "seconds=%d elapsed_ms=%lld cycles=%lld calls=%lld", seconds, elapsed, cycles,
           total_calls);
  CHECK(!stress_bad, "stress observed bad result");
  CHECK(g_add(20, 22) == 42, "stress restored");
  if (seconds > 0)
    CHECK(elapsed >= (long long)seconds * 1000, "stress elapsed %lld", elapsed);
  return true;
}

static int count_maps() {
  FILE *fp = fopen("/proc/self/maps", "r");
  if (!fp)
    return -1;
  int count = 0;
  char buffer[512];
  while (fgets(buffer, sizeof(buffer), fp))
    count++;
  fclose(fp);
  return count;
}

static int count_fds() {
  DIR *dir = opendir("/proc/self/fd");
  if (!dir)
    return -1;
  int count = 0;
  struct dirent *entry;
  while ((entry = readdir(dir)) != nullptr) {
    if (entry->d_name[0] != '.')
      count++;
  }
  closedir(dir);
  return count;
}

static bool case_soak_hook_destroy() {
  const char *env = getenv("DOBBY_SOAK_ITERS");
  int iterations = env ? atoi(env) : 10000;
  if (iterations <= 0)
    iterations = 10000;
  int warmup = iterations >= 100000 ? 5000 : 1200;
  for (int i = 0; i < warmup; i++) {
    CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "soak warmup hook %d", i);
    CHECK(DobbyDestroy((void *)g_add) == 0, "soak warmup destroy %d", i);
  }
  int maps_before = count_maps();
  int fds_before = count_fds();
  int maps_mid = maps_before;
  for (int i = 0; i < iterations; i++) {
    CHECK(DobbyHook((void *)g_add, (void *)fake_add, (void **)&orig_add) == 0, "soak hook %d", i);
    CHECK(g_add(1, 2) == 103, "soak result %d", i);
    CHECK(DobbyDestroy((void *)g_add) == 0, "soak destroy %d", i);
    if (i + 1 == iterations / 2)
      maps_mid = count_maps();
    if (iterations >= 100000 && (i + 1) % 10000 == 0) {
      fprintf(stderr, "soak heartbeat iters=%d maps=%d fds=%d\n", i + 1, count_maps(), count_fds());
      fflush(stderr);
    }
  }
  int maps_after = count_maps();
  int fds_after = count_fds();
  snprintf(g_detail, sizeof(g_detail), "iters=%d maps=%d->%d->%d fds=%d->%d", iterations, maps_before, maps_mid, maps_after,
           fds_before, fds_after);
  CHECK(g_add(1, 2) == 3, "soak restored");
  if (fds_after > fds_before || maps_after > maps_before + 16 || maps_after > maps_mid + 16)
    return false;
  return true;
}

#if defined(__x86_64__)
static_assert(__builtin_offsetof(DobbyRegisterContext, general) == 0, "x64 general offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, flags) == 136, "x64 flags offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, ret) == 144, "x64 ret offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, floating) == 160, "x64 floating offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, mxcsr) == 416, "x64 mxcsr offset");
#elif defined(__aarch64__)
static_assert(__builtin_offsetof(DobbyRegisterContext, fp) == 256, "arm64 fp offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, lr) == 264, "arm64 lr offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, floating) == 272, "arm64 floating offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, nzcv) == 784, "arm64 nzcv offset");
#elif defined(__arm__)
static_assert(__builtin_offsetof(DobbyRegisterContext, general) == 16, "arm general offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, lr) == 68, "arm lr offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, cpsr) == 72, "arm cpsr offset");
static_assert(__builtin_offsetof(DobbyRegisterContext, floating) == 88, "arm floating offset");
#endif

typedef bool (*case_fn)(void);
struct Case {
  const char *group;
  const char *id;
  bool isolated;
  case_fn fn;
};

static const Case kCases[] = {
    {"hook", "hook.basic_replace_and_orig", true, case_hook_basic},
    {"hook", "hook.null_out_origin", true, case_hook_null_origin},
    {"hook", "hook.null_args", true, case_hook_null_args},
    {"hook", "hook.duplicate_rejected", true, case_hook_duplicate},
    {"hook", "hook.instrument_conflict", true, case_hook_instrument_conflict},
    {"hook", "hook.many_args_stack", true, case_hook_many_args},
    {"hook", "hook.float_double_args", true, case_hook_float_args},
    {"hook", "hook.prologues", true, case_hook_prologues},
    {"hook", "hook.short_function", true, case_hook_short},
    {"hook", "hook.self_hook", true, case_hook_self},
    {"hook", "hook.data_address", true, case_hook_data_address},
    {"instrument", "instrument.enter_leave_counts", true, case_instrument_counts},
    {"instrument", "instrument.modify_regs", true, case_instrument_modify},
    {"instrument", "instrument.float_reg", true, case_instrument_float},
    {"instrument", "instrument.null", true, case_instrument_null},
    {"instrument", "instrument.recursion", true, case_instrument_recursion},
    {"instrument", "instrument.many_simultaneous", true, case_instrument_many_simultaneous},
    {"destroy", "destroy.restores_bytes_and_behavior", true, case_destroy_restores},
    {"destroy", "destroy.unknown_and_null", true, case_destroy_unknown},
    {"destroy", "destroy.then_rehook", true, case_destroy_rehook},
    {"codepatch", "codepatch.write_and_restore", true, case_codepatch_write_restore},
    {"codepatch", "codepatch.invalid", true, case_codepatch_invalid},
    {"codepatch", "codepatch.cross_page", true, case_codepatch_cross_page},
    {"plt", "plt.single_module_replace_restore", true, case_plt_single},
    {"plt", "plt.all_modules", true, case_plt_all_modules},
    {"plt", "plt.cycles_and_errors", true, case_plt_cycles_and_errors},
    {"plt", "plt.invalid_args", true, case_plt_invalid},
    {"resolver", "resolver.exported", true, case_resolver_exported},
    {"resolver", "resolver.hidden_via_symtab", true, case_resolver_hidden},
    {"resolver", "resolver.not_found", true, case_resolver_not_found},
    {"resolver", "resolver.libc_symbol", true, case_resolver_libc},
    {"near", "near.options", true, case_near_options},
    {"patch", "patch.bool_int", true, case_patch_bool_int},
    {"patch", "patch.long_ptr", true, case_patch_long_ptr},
    {"patch", "patch.float_double", true, case_patch_float_double},
    {"patch", "patch.void_repatch", true, case_patch_void_repatch},
    {"patch", "patch.invalid_targets", true, case_patch_invalid},
    {"patch", "patch.random_values", true, case_patch_random_values},
    {"module_memory", "module.base_size", true, case_module_base_size},
    {"module_memory", "memory.read_write_roundtrip", true, case_memory_roundtrip},
    {"module_memory", "memory.invalid_ranges", true, case_memory_invalid},
    {"module_memory", "memory.cross_page_ok", true, case_memory_cross_page},
    {"module_memory", "isvalid.basic", true, case_is_valid_pointer},
    {"module_memory", "memory.random_roundtrip", true, case_memory_random_roundtrip},
    {"stress", "stress.hook_destroy_threads", true, case_stress_hook_destroy},
    {"soak", "soak.hook_destroy_loop", true, case_soak_hook_destroy},
};

static long long now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct ChildResult {
  int pass;
  char detail[512];
};

static int run_case(const Case *test_case, long long *duration_ms) {
  g_detail[0] = '\0';
  long long start = now_ms();
  int status;
  if (!test_case->isolated) {
    bool pass = test_case->fn();
    *duration_ms = now_ms() - start;
    return pass ? 0 : 1;
  }
  int pipefd[2];
  if (pipe(pipefd) != 0)
    return 2;
  pid_t pid = fork();
  if (pid == 0) {
    close(pipefd[0]);
    bool pass = test_case->fn();
    ChildResult result;
    result.pass = pass ? 1 : 0;
    snprintf(result.detail, sizeof(result.detail), "%s", g_detail);
    ssize_t ignored = write(pipefd[1], &result, sizeof(result));
    (void)ignored;
    _exit(pass ? 0 : 1);
  }
  close(pipefd[1]);
  ChildResult result;
  result.pass = 0;
  result.detail[0] = '\0';
  size_t received = 0;
  int flags = fcntl(pipefd[0], F_GETFL, 0);
  fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
  bool timed_out = false;
  while (true) {
    ssize_t n = read(pipefd[0], (char *)&result + received, sizeof(result) - received);
    if (n > 0)
      received += (size_t)n;
    pid_t waited = waitpid(pid, &status, WNOHANG);
    if (waited == pid)
      break;
    const char *timeout_env = getenv("DOBBY_CASE_TIMEOUT_MS");
    long long timeout_ms = timeout_env ? atoll(timeout_env) : 30000;
    if (timeout_ms <= 0)
      timeout_ms = 30000;
    if (now_ms() - start > timeout_ms) {
      timed_out = true;
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      break;
    }
    struct timespec ts = {0, 1000000};
    nanosleep(&ts, nullptr);
  }
  ssize_t n;
  while (received < sizeof(result) &&
         (n = read(pipefd[0], (char *)&result + received, sizeof(result) - received)) > 0)
    received += (size_t)n;
  close(pipefd[0]);
  *duration_ms = now_ms() - start;
  if (timed_out) {
    snprintf(g_detail, sizeof(g_detail), "timeout");
    return 3;
  }
  if (WIFSIGNALED(status)) {
    snprintf(g_detail, sizeof(g_detail), "signal=%d", WTERMSIG(status));
    return 3;
  }
  if (received == sizeof(result))
    snprintf(g_detail, sizeof(g_detail), "%s", result.detail);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
}

static bool load_fixtures_from_dir(const char *dir) {
  if (!dir || !*dir)
    return false;
  snprintf(g_dir, sizeof(g_dir), "%s", dir);
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "%s/libfixture.so", g_dir);
  g_fixture = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  snprintf(path, sizeof(path), "%s/libfixture_importer_a.so", g_dir);
  g_importer_a = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  snprintf(path, sizeof(path), "%s/libfixture_importer_b.so", g_dir);
  g_importer_b = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!g_fixture || !g_importer_a || !g_importer_b) {
    fprintf(stderr, "dlopen failed: %s\n", dlerror());
    return false;
  }
  g_add = (add_fn)sym(g_fixture, "fixture_add");
  g_mix10 = (mix10_fn)sym(g_fixture, "fixture_mix10");
  g_fadd = (fadd_fn)sym(g_fixture, "fixture_fadd");
  g_dadd = (dadd_fn)sym(g_fixture, "fixture_dadd");
  g_fib = (int_fn)sym(g_fixture, "fixture_recursive_fib");
  g_branch = (int_fn)sym(g_fixture, "fixture_branch");
  g_rip = (void_int_fn)sym(g_fixture, "fixture_rip_relative");
  g_call_rel = (void_int_fn)sym(g_fixture, "fixture_call_rel");
  g_endbr = (void_int_fn)sym(g_fixture, "fixture_endbr");
  g_short = (void_int_fn)sym(g_fixture, "fixture_short");
  g_fixture_global = (int *)sym(g_fixture, "fixture_global");
  g_void_counter = (int *)sym(g_fixture, "fixture_void_counter");
  g_call_dep_a = (int_fn)sym(g_importer_a, "fixture_call_dep_a");
  g_call_dep_b = (int_fn)sym(g_importer_b, "fixture_call_dep_b");
  return g_add && g_mix10 && g_fadd && g_dadd && g_fib && g_branch && g_rip && g_call_rel && g_endbr && g_short &&
         g_fixture_global && g_void_counter && g_call_dep_a && g_call_dep_b;
}

static bool load_fixtures() {
  char exe[PATH_MAX];
  ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (len <= 0)
    return false;
  exe[len] = '\0';
  char *slash = strrchr(exe, '/');
  if (!slash)
    return false;
  *slash = '\0';
  return load_fixtures_from_dir(exe);
}

static int run_cases(const char *group) {
  size_t count = sizeof(kCases) / sizeof(kCases[0]);
  char sdk[128] = "0";
#if defined(__ANDROID__)
  __system_property_get("ro.build.version.sdk", sdk);
#endif
#if defined(__x86_64__)
  const char *abi = "x86_64";
#elif defined(__aarch64__)
  const char *abi = "arm64-v8a";
#elif defined(__arm__)
  const char *abi = "armeabi-v7a";
#else
  const char *abi = "unknown";
#endif
  printf("{\"event\":\"run_start\",\"abi\":\"%s\",\"api\":%s,\"page_size\":%zu,\"group\":\"%s\"}\n", abi, sdk,
         page_size(), group ? group : "all");
  fflush(stdout);
  int pass = 0, fail = 0, crash = 0, selected = 0;
  for (size_t i = 0; i < count; i++) {
    if (group && strcmp(group, kCases[i].group) != 0)
      continue;
    selected++;
    printf("{\"event\":\"case_start\",\"id\":\"%s\",\"group\":\"%s\"}\n", kCases[i].id, kCases[i].group);
    fflush(stdout);
    long long duration = 0;
    int rc = run_case(&kCases[i], &duration);
    const char *status = rc == 0 ? "pass" : (rc == 3 ? "crash" : "fail");
    if (rc == 0)
      pass++;
    else if (rc == 3)
      crash++;
    else
      fail++;
    printf("{\"event\":\"case\",\"id\":\"%s\",\"group\":\"%s\",\"status\":\"%s\",\"duration_ms\":%lld,"
           "\"detail\":\"%s\"}\n",
           kCases[i].id, kCases[i].group, status, duration, g_detail);
    fflush(stdout);
  }
  printf("{\"event\":\"run_end\",\"selected\":%d,\"pass\":%d,\"fail\":%d,\"crash\":%d,\"skip\":0,\"xfail\":0}\n",
         selected, pass, fail, crash);
  fflush(stdout);
  if (selected == 0)
    return 2;
  return fail || crash ? 1 : 0;
}

#if defined(DOBBY_TEST_LIBRARY)
extern "C" int dobby_run_tier_a(const char *native_lib_dir) {
  if (!load_fixtures_from_dir(native_lib_dir)) {
    printf("{\"event\":\"run_error\",\"detail\":\"load_fixtures failed\"}\n");
    fflush(stdout);
    return 2;
  }
  return run_cases(nullptr);
}
#else
int main(int argc, char **argv) {
  const char *group = nullptr;
  bool list_only = false;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--list") == 0)
      list_only = true;
    else if (strcmp(argv[i], "--group") == 0 && i + 1 < argc)
      group = argv[++i];
    else {
      fprintf(stderr, "unknown argument: %s\n", argv[i]);
      return 2;
    }
  }
  if (list_only) {
    size_t count = sizeof(kCases) / sizeof(kCases[0]);
    for (size_t i = 0; i < count; i++)
      printf("%s %s\n", kCases[i].group, kCases[i].id);
    return 0;
  }
  if (!load_fixtures())
    return 2;
  return run_cases(group);
}
#endif
