# Limitations

- GitHub-hosted KVM runners execute x86_64 emulator images. They do not prove
  arm64 or armeabi-v7a runtime behavior, PAC/BTI/MTE hardware behavior, or
  16 KB arm64 behavior. ARM results are compile and analysis results until a
  device or ARM runner run exists.
- Android 18 is not released at the time of writing, so it is not tested.
  Support is pursued through runtime feature detection.
- The 32-bit x86 ABI is unsupported because the frozen public header defines
  no register context for it.
- Shell-context emulator tests do not prove app-context SELinux, linker
  namespace, or dynamic-code-loading behavior; that needs the APK tier.
