#include <jni.h>

#include <cstdio>
#include <string>
#include <thread>
#include <unistd.h>

extern "C" int dobby_run_tier_a(const char *native_lib_dir);

extern "C" JNIEXPORT jstring JNICALL
Java_lab_dobby_firebase_TierATest_nativeRunTierA(JNIEnv *env, jobject, jstring native_dir) {
  const char *dir = env->GetStringUTFChars(native_dir, nullptr);
  std::string dir_copy = dir ? dir : "";
  if (dir)
    env->ReleaseStringUTFChars(native_dir, dir);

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

  std::string output;
  std::thread reader([&] {
    char buffer[4096];
    ssize_t n;
    while ((n = read(pipefd[0], buffer, sizeof(buffer))) > 0)
      output.append(buffer, static_cast<size_t>(n));
  });

  int rc = dobby_run_tier_a(dir_copy.c_str());
  fflush(stdout);
  fflush(stderr);
  dup2(saved_stdout, STDOUT_FILENO);
  dup2(saved_stderr, STDERR_FILENO);
  close(saved_stdout);
  close(saved_stderr);
  reader.join();
  close(pipefd[0]);

  char tail[64];
  snprintf(tail, sizeof(tail), "rc=%d\n", rc);
  output += tail;
  return env->NewStringUTF(output.c_str());
}
