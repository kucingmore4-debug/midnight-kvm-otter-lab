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

## 2026-12-19 characterization CI

- Build workflow run 50408857764 passed: header freeze, host tests, and
  Release/Debug Android builds for all three ABIs.
- Emulator workflow run 50408857545 failed on API 30, 34, and 36.
  Tier A artifacts showed:
  - `hook.null_out_origin` crashed the test process. Root cause was in the
    test: its fake called the hooked function through the origin pointer,
    recursing without bound. The fake now returns a constant and every
    native case is fork-isolated.
  - x86_64 instrument leave callbacks never ran, which also left the target
    instrumented and made the following modify-registers case fail. The
    closure bridge conflated the caller return slot with the next hop; they
    are now separate.
  - 10,000 hook/destroy cycles grew the map count beyond the allowed bound
    because relocated/trampoline/stub blocks were never reused. Allocators
    now have free lists and destroyed entries are quarantined (128 entries)
    before their blocks are recycled.
  - API 36 stress crashed with SIGSEGV during concurrent hook/destroy. The
    near allocator could `MAP_FIXED` a page whose floor overlapped an
    existing mapping; it now requires a full free page inside the gap and
    uses `MAP_FIXED_NOREPLACE`. Code-gap scavenging in executable regions
    was removed.
- Local rebuild after these fixes passed for all three ABIs plus host tests;
  ELF checks still report 22 exports and 16 KB load alignment per ABI.
  Emulator re-verification is pending the next CI run.
