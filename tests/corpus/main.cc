#include "dobby.h"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long fake_target() {
  return 0;
}

static void empty_callback(void *, DobbyRegisterContext *) {
}

static bool read_symbols(const char *path, char ***out_symbols, size_t *out_count) {
  FILE *fp = fopen(path, "r");
  if (!fp)
    return false;
  char **symbols = nullptr;
  size_t count = 0;
  size_t capacity = 0;
  char *line = nullptr;
  size_t line_capacity = 0;
  ssize_t length;
  while ((length = getline(&line, &line_capacity, fp)) > 0) {
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
      line[--length] = '\0';
    if (length == 0)
      continue;
    if (count == capacity) {
      capacity = capacity ? capacity * 2 : 256;
      symbols = (char **)realloc(symbols, capacity * sizeof(char *));
      if (!symbols) {
        fclose(fp);
        free(line);
        return false;
      }
    }
    symbols[count++] = strdup(line);
  }
  free(line);
  fclose(fp);
  *out_symbols = symbols;
  *out_count = count;
  return true;
}

static int run_resolve(const char *image, const char *symbol_path) {
  char **symbols = nullptr;
  size_t count = 0;
  if (!read_symbols(symbol_path, &symbols, &count))
    return 2;
  void *base = moduleBase(image);
  if (!base) {
    fprintf(stderr, "module base not found: %s\n", image);
    return 2;
  }
  printf("#base\t%llx\n", (unsigned long long)(uintptr_t)base);
  for (size_t i = 0; i < count; i++) {
    void *resolved = DobbySymbolResolver(image, symbols[i]);
    if (resolved)
      printf("%s\t%llx\n", symbols[i], (unsigned long long)((uintptr_t)resolved - (uintptr_t)base));
    else
      printf("%s\tNULL\n", symbols[i]);
  }
  return 0;
}

static int wait_child(pid_t pid) {
  for (int i = 0; i < 500; i++) {
    int status = 0;
    pid_t result = waitpid(pid, &status, WNOHANG);
    if (result == pid) {
      if (WIFEXITED(status))
        return WEXITSTATUS(status);
      if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
      return 3;
    }
    struct timespec ts = {0, 10000000};
    nanosleep(&ts, nullptr);
  }
  kill(pid, SIGKILL);
  int status = 0;
  waitpid(pid, &status, 0);
  return 124;
}

// Functions the hooking machinery itself calls while installing or
// removing a hook/instrument. Replacing or instrumenting them breaks the
// operation in progress (allocator, memory/string, file/maps parsing, and
// pthread primitives), so the sweep records them as skipped.
static bool sweep_denied(const char *name) {
  static const char *denied[] = {
      "__read_chk", "__strlen_chk", "aligned_alloc", "android_fdsan_exchange_owner_tag",
      "call_once", "calloc", "fopen", "fopen64", "free", "getdelim", "getline", "gettid", "malloc", "memalign",
      "memchr", "memcpy", "memmove", "memset", "open", "open64", "opendir", "posix_memalign",
      "pthread_mutex_destroy", "pthread_mutex_init", "pthread_mutex_lock",
      "pthread_mutex_trylock", "pthread_mutex_unlock", "pthread_once", "pvalloc",
      "read", "realloc", "sscanf", "strlen", "strtoumax", "valloc", "vsscanf",
  };
  for (const char *entry : denied) {
    if (strcmp(name, entry) == 0)
      return true;
  }
  return false;
}

static int run_sweep(const char *image, const char *symbol_path, const char *mode) {
  char **symbols = nullptr;
  size_t count = 0;
  if (!read_symbols(symbol_path, &symbols, &count))
    return 2;
  bool instrument = strcmp(mode, "instrument") == 0;
  if (!instrument && strcmp(mode, "hook") != 0)
    return 2;

  uintptr_t *seen = (uintptr_t *)calloc(count ? count : 1, sizeof(uintptr_t));
  size_t seen_count = 0;
  size_t resolved = 0;
  size_t ok = 0;
  size_t clean_fail = 0;
  size_t crash = 0;
  size_t duplicate = 0;
  size_t skipped = 0;
  for (size_t i = 0; i < count; i++) {
    if (sweep_denied(symbols[i])) {
      skipped++;
      continue;
    }
    void *address = DobbySymbolResolver(image, symbols[i]);
    if (!address)
      continue;
    resolved++;
    bool dup = false;
    for (size_t j = 0; j < seen_count; j++) {
      if (seen[j] == (uintptr_t)address) {
        dup = true;
        break;
      }
    }
    if (dup) {
      duplicate++;
      continue;
    }
    seen[seen_count++] = (uintptr_t)address;
    pid_t pid = fork();
    if (pid == 0) {
      int rc;
      if (instrument)
        rc = DobbyInstrument(address, empty_callback);
      else
        rc = DobbyHook(address, (void *)fake_target, nullptr);
      if (rc != 0)
        _exit(10);
      rc = DobbyDestroy(address);
      _exit(rc == 0 ? 0 : 11);
    }
    int rc = wait_child(pid);
    if (rc == 0)
      ok++;
    else if (rc == 10)
      clean_fail++;
    else {
      crash++;
      printf("FAIL\t%s\t%p\trc=%d\n", symbols[i], address, rc);
      fflush(stdout);
    }
  }
  printf("{\"mode\":\"%s\",\"image\":\"%s\",\"symbols\":%zu,\"resolved\":%zu,\"unique\":%zu,"
         "\"ok\":%zu,\"clean_fail\":%zu,\"crash\":%zu,\"duplicate\":%zu,\"skipped\":%zu}\n",
         mode, image, count, resolved, seen_count, ok, clean_fail, crash, duplicate, skipped);
  return crash ? 1 : 0;
}

int main(int argc, char **argv) {
  if (argc == 4 && strcmp(argv[1], "resolve") == 0)
    return run_resolve(argv[2], argv[3]);
  if (argc == 5 && strcmp(argv[1], "sweep") == 0)
    return run_sweep(argv[2], argv[3], argv[4]);
  fprintf(stderr, "usage: %s resolve <image> <symbols> | sweep <image> <symbols> <hook|instrument>\n", argv[0]);
  return 2;
}
