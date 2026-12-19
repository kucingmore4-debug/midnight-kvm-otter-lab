#pragma once
#define ANDROID_LOG_INFO 4
#ifdef __cplusplus
extern "C" {
#endif
int __android_log_print(int prio, const char *tag, const char *fmt, ...);
int __android_log_vprint(int prio, const char *tag, const char *fmt, __builtin_va_list ap);
#ifdef __cplusplus
}
#endif
