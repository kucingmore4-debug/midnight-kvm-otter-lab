#include <jni.h>

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" int dobby_run_tier_a(const char *native_lib_dir);

struct Reader {
  int fd;
  char *data;
  size_t len;
  size_t cap;
};

static void *read_all(void *arg) {
  Reader *reader = static_cast<Reader *>(arg);
  char buffer[4096];
  ssize_t n;
  while ((n = read(reader->fd, buffer, sizeof(buffer))) > 0) {
    if (reader->len + static_cast<size_t>(n) + 64 > reader->cap) {
      size_t cap = reader->cap ? reader->cap * 2 : 16384;
      while (reader->len + static_cast<size_t>(n) + 64 > cap)
        cap *= 2;
      reader->data = static_cast<char *>(realloc(reader->data, cap));
      reader->cap = cap;
    }
    memcpy(reader->data + reader->len, buffer, static_cast<size_t>(n));
    reader->len += static_cast<size_t>(n);
  }
  return nullptr;
}

extern "C" JNIEXPORT jstring JNICALL Java_lab_dobby_firebase_TierATest_nativeRunTierA(JNIEnv *env, jobject,
                                                                                      jstring native_dir) {
  const char *dir = env->GetStringUTFChars(native_dir, nullptr);
  char dir_copy[1024];
  snprintf(dir_copy, sizeof(dir_copy), "%s", dir ? dir : "");
  if (dir)
    env->ReleaseStringUTFChars(native_dir, dir);

  // The app process has many more threads than the tier A executable, so
  // live-patch parking makes stress/soak slower; assertions are unchanged.
  if (!getenv("DOBBY_CASE_TIMEOUT_MS"))
    setenv("DOBBY_CASE_TIMEOUT_MS", "180000", 1);
  // ART threads may inherit a mask blocking the x86_64 live-patch park
  // signal; unblock it here so forked case children and their worker
  // threads can park cooperatively.
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  sigaddset(&set, SIGTRAP);
  pthread_sigmask(SIG_UNBLOCK, &set, nullptr);

  int pipefd[2];
  if (pipe(pipefd) != 0)
    return env->NewStringUTF("{\"event\":\"run_error\",\"detail\":\"pipe failed\"}\nrc=2\n");

  fflush(stdout);
  fflush(stderr);
  int saved_stdout = dup(STDOUT_FILENO);
  int saved_stderr = dup(STDERR_FILENO);
  dup2(pipefd[1], STDOUT_FILENO);
  dup2(pipefd[1], STDERR_FILENO);
  close(pipefd[1]);

  Reader reader = {pipefd[0], nullptr, 0, 0};
  pthread_t thread;
  pthread_create(&thread, nullptr, read_all, &reader);

  int rc = dobby_run_tier_a(dir_copy);
  fflush(stdout);
  fflush(stderr);
  dup2(saved_stdout, STDOUT_FILENO);
  dup2(saved_stderr, STDERR_FILENO);
  close(saved_stdout);
  close(saved_stderr);
  pthread_join(thread, nullptr);
  close(pipefd[0]);

  if (!reader.data) {
    reader.data = static_cast<char *>(malloc(64));
    reader.len = 0;
  }
  reader.len += static_cast<size_t>(snprintf(reader.data + reader.len, 64, "rc=%d\n", rc));
  reader.data[reader.len] = '\0';
  jstring result = env->NewStringUTF(reader.data);
  free(reader.data);
  return result;
}
