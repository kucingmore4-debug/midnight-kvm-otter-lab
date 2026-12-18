# Progress

## 2026-12-19 baseline

- Branch `improve-dobby` created from `main`.
- Baseline source imported unchanged: 106 files, 16,927 lines.
- Local NDK r28c build (Release, android-21) passed for all three ABIs:
  - `arm64-v8a`: `libdobby.so` 905K, `libdobby.a` 2.0M
  - `armeabi-v7a`: `libdobby.so` 915K, `libdobby.a` 1.6M
  - `x86_64`: `libdobby.so` 854K, `libdobby.a` 1.8M
  - Compiler warnings observed: 0 in each local build log.
- Exported dynamic symbols: exactly the 22 public API symbols on every ABI.
- ELF `PT_LOAD` alignment: `0x4000` (16 KB) on every ABI.
- Frozen header hashes verified against the recorded baseline.

## Next

- CI build matrix, host tests, characterization tests, emulator tier A.
