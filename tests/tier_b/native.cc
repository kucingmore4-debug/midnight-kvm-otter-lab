#include "dobby.h"

#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

__attribute__((noinline)) static int tierb_add(int a, int b) {
  return a + b;
}

static int (*orig_add)(int, int);
static int fake_add(int a, int b) {
  return orig_add(a, b) + 100;
}

__attribute__((noinline)) static int tierb_stub(int) {
  return 7;
}

static int enter_calls;
static int leave_calls;
static void counting(void *, DobbyRegisterContext *ctx) {
  if (ctx->is_leave)
    leave_calls++;
  else
    enter_calls++;
}

extern "C" JNIEXPORT jstring JNICALL Java_lab_dobby_tierb_MainActivity_nativeRun(JNIEnv *env, jobject,
                                                                                 jstring files_dir) {
  (void)files_dir;
  char result[1024];
  int pos = 0;
  bool ok = true;
  auto check = [&](bool cond, const char *name) {
    pos += snprintf(result + pos, sizeof(result) - pos, "%s=%s\n", name, cond ? "pass" : "fail");
    ok = ok && cond;
  };

  // Volatile pointer/args prevent constant folding of the local functions.
  int (*volatile add_ptr)(int, int) = tierb_add;
  volatile int two = 2;
  volatile int three = 3;
  check(add_ptr(two, three) == 5, "baseline");
  check(DobbyHook((void *)tierb_add, (void *)fake_add, (void **)&orig_add) == 0, "hook");
  check(add_ptr(two, three) == 105, "hook_result");
  check(orig_add && orig_add(4, 5) == 9, "origin_result");
  check(DobbyDestroy((void *)tierb_add) == 0, "destroy");
  check(add_ptr(two, three) == 5, "restored");

  enter_calls = leave_calls = 0;
  check(DobbyInstrument((void *)tierb_add, counting) == 0, "instrument");
  check(add_ptr(1, 1) == 2 && add_ptr(two, two) == 4, "instrument_result");
  check(enter_calls == 2 && leave_calls == 2, "instrument_counts");
  check(DobbyDestroy((void *)tierb_add) == 0, "instrument_destroy");

  int (*volatile stub_ptr)(int) = tierb_stub;
  check(patchInt((void *)tierb_stub, 42) == 0, "patch_int");
  check(stub_ptr(0) == 42, "patch_result");

  check(DobbySymbolResolver("libc.so", "malloc") != nullptr, "resolver_libc");
  check(moduleBase("libc.so") != nullptr && moduleSize("libc.so") > 0, "module_libc");
  pos += snprintf(result + pos, sizeof(result) - pos, "page_size=%ld\n", sysconf(_SC_PAGESIZE));
  pos += snprintf(result + pos, sizeof(result) - pos, "RESULT %s\n", ok ? "PASS" : "FAIL");
  return env->NewStringUTF(result);
}
