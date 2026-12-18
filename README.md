# midnight-kvm-otter-lab

Android native in-process hooking library with a frozen public API
(`include/dobby.h`, `include/patch.h`), plus KVM Android emulator CI.

## Build

Requires CMake 3.18+ and an Android NDK. Minimum platform is android-21.

```sh
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-21 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Supported ABIs: `arm64-v8a`, `armeabi-v7a`, `x86_64`.
Targets: `dobby` (shared) and `dobby_static` (static). Consume from another
CMake project with `add_subdirectory` or `FetchContent` and link `dobby`.

## Tests

Host tests (no NDK):

```sh
cmake -S tests/host -B build-host -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
./build-host/host_tests
```

Device/emulator tests are built with `-DDOBBY_BUILD_TESTS=ON` and run by the
`Android Emulator (KVM)` workflow on x86_64 images. See `docs/PROGRESS.md`
for current results and `docs/LIMITATIONS.md` for known gaps.
