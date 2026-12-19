#include <stdarg.h>
#include <stdio.h>
extern "C" int __android_log_print(int, const char *tag, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "%s: ", tag);
  int result = vfprintf(stderr, fmt, ap);
  va_end(ap);
  return result;
}
extern "C" int __android_log_vprint(int, const char *tag, const char *fmt, va_list ap) {
  fprintf(stderr, "%s: ", tag);
  return vfprintf(stderr, fmt, ap);
}
extern "C" int android_get_device_api_level(void) {
  return 34;
}
