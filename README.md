# midnight-kvm-otter-lab

Android native in-process hooking library with a frozen public API
(`include/dobby.h`, `include/patch.h`), plus KVM Android emulator CI.

## Features

- Inline hook with origin trampoline (`DobbyHook` / `DobbyDestroy`)
- Instruction instrumentation with register context and leave callbacks
  (`DobbyInstrument`)
- Symbol resolution across loaded modules, including hidden symbols from
  the symbol table (`DobbySymbolResolver`)
- PLT/GOT import replacement and restore, including packed relocations
  (`DobbyImportTableReplace` / `DobbyImportTableRestore`)
- Code patching and typed patch helpers (`DobbyCodePatch`, `patchInt`, ...)
- Module base/size and validated memory read/write helpers

Supported ABIs: `arm64-v8a`, `armeabi-v7a`, `x86_64`. Minimum platform is
android-21; runtime testing focuses on API 30+.

## Build

Requires CMake 3.18+ and an Android NDK.

```sh
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-21 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Targets: `dobby` (shared) and `dobby_static` (static), also available as
`Dobby::dobby` / `Dobby::dobby_static`. Consume from another CMake project
with `add_subdirectory` or `FetchContent`, or install and use
`find_package(Dobby)`. Tagged releases publish per-ABI tarballs with
headers, libraries, and SHA-256 checksums.

## Tests

Host tests (no NDK):

```sh
cmake -S tests/host -B build-host -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
./build-host/host_tests
```

Device/emulator tests are built with `-DDOBBY_BUILD_TESTS=ON`. The
`Android Emulator (KVM)` workflow runs, on x86_64 images:

- tier A native tests (hook, instrument, destroy, code patch, PLT,
  resolver, near trampoline, patch helpers, module/memory, stress, soak)
- a symbol corpus comparing `DobbySymbolResolver` against ground truth
  from system libraries, plus hook/instrument sweeps over exported
  functions
- tier B APK tests in app context, including a dynamic-code-loading probe
- a 16 KB page-size leg (`google_apis_ps16k`) that asserts the reported
  page size

The build workflow also runs a Capstone/Unicorn relocation oracle,
Linux aarch64 native tests, and scoped TSan tests. The emulator workflow
has dispatch modes for 100,000-iteration soak and multi-minute stress.
The `Fuzz` workflow runs libFuzzer targets for the x86 decoder, XZ
decoder, packed-relocation decoder, ELF parser, maps parser, and
arm64/ARM/x86_64 relocation (60 s per target on push, 30 min nightly or
by dispatch). See `docs/PROGRESS.md` for current results and
`docs/LIMITATIONS.md` for known gaps.
