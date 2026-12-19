# Android modern platform notes

Accessed 2026-12-19. Primary sources only; conclusions drive design and
test scope.

## 16 KB page sizes

- Source: https://developer.android.com/guide/practices/page-sizes
- Android 15+ supports 16 KB page devices; apps targeting API 35+ must
  support 16 KB pages on 64-bit devices. Emulator system images with the
  `google_apis_ps16k` target provide a 16 KB environment; verify with
  `adb shell getconf PAGE_SIZE` returning `16384`.
- Design impact: query page size at runtime (`sysconf(_SC_PAGESIZE)`),
  never hard-code 4096; ELF `PT_LOAD` alignment must be at least 16384;
  CI runs a `google_apis_ps16k` leg and asserts the reported page size.

## Dynamic code loading

- Sources:
  https://developer.android.com/about/versions/14/behavior-changes-14
  https://developer.android.com/about/versions/17/behavior-changes-17
- Targeting API 34+, dynamically loaded DEX/JAR/APK files must be read-only.
  Targeting API 37+, the same rule extends to native libraries loaded with
  `System.load()`; violations throw `UnsatisfiedLinkError`.
- Design impact: tier B APK records a `System.load()` probe on a read-only
  copy in the app files dir; the library itself must not require loading
  code from writable files.

## Linker namespaces and APEX

- Source: https://source.android.com/docs/core/architecture/vndk/linker-namespace
- The dynamic linker isolates libraries in namespaces; only exported
  libraries are visible across namespaces, and private dependencies stay
  hidden. APEX modules package system libraries under `/apex/...`.
- Design impact: symbol resolution and module enumeration must not assume
  every loaded library is visible through `dlopen`/`dlsym` from the app
  namespace; enumerate loaded modules and parse their ELF tables, and treat
  force-loading as a fallback that may fail cleanly.

## PAC/BTI, MTE, tagged pointers, shadow call stack

- Sources:
  https://developer.android.com/ndk/guides/memory-debug
  https://developer.android.com/ndk/guides/arm-mte
  https://developer.android.com/ndk/guides/abis.html
- PAC/BTI are controlled by one compiler flag, are no-ops on older
  hardware, and need Android 12+ userspace support. MTE is available on
  select devices from Android 13 and is off by default. Heap pointer
  tagging puts a tag in the most significant byte from Android 11. The
  arm64 `x18` register is reserved for ShadowCallStack.
- Design impact: build arm64 with `-mbranch-protection=standard`, emit
  `bti c` landing pads in generated trampolines, strip pointer tags before
  maps/mprotect arithmetic, and never use `x18` as a scratch register.
  Hardware PAC/BTI/MTE behavior cannot be proven on the x86_64 emulator.

## Emulator CI

- Source: https://raw.githubusercontent.com/ReactiveCircus/android-emulator-runner/main/action.yml
- The runner action accepts `google_apis_ps16k` as a system-image target
  and runs on KVM-enabled hosted runners with x86_64 images.
- Design impact: runtime evidence covers x86_64 only; arm64/armeabi-v7a
  runtime remains a documented gap until a device or ARM runner is used.
