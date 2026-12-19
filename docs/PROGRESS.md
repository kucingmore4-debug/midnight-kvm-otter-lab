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

- Emulator run 50409633243 still failed on API 30/34/36 after the first fix
  batch. Artifacts showed instrument cases crashing (the x86_64 leave
  trampoline lacked a caller return slot, corrupting the stack by 8 bytes),
  self-hook recursing instead of failing cleanly, and hook/prologue/soak/
  stress crashes consistent with allocator free-list overlap from rounding a
  skipped prefix up into a live block. Fixes: dummy return slot on the leave
  trampoline, self-hook rejection, and recycling only whole 16-byte chunks
  of a skipped prefix. Symbol corpus + hook/instrument sweep tooling and a
  16 KB page-size emulator leg (API 36 `google_apis_ps16k`, API 37 in the
  full matrix) were added; re-verification pending CI.

- Emulator run 50410173862 (commit d45bc54) failed on all four legs
  (API 30/34/36 and API 36 16 KB); build run 50410173935 passed. Tier A
  artifacts for API 30/34 showed the same nine crashes: hook
  instrument-conflict and prologues, five instrument cases, soak, and
  stress. A local Linux x86_64 build of the same sources reproduced the
  instrument and soak crashes and isolated three root causes:
  - The x86_64 closure bridge passed the caller return address instead of
    the closure trampoline pointer to the common handler, and its frame
    offsets ignored the `pushfq` slot. It also used the `is_leave` field
    as MXCSR scratch, which made the enter bridge jump straight to the
    leave trampoline and skip the relocated code, and the leave exit left
    the dummy return slot on the stack (rsp off by 8).
  - Allocator free-list metadata was stored inside the freed block, but
    code pages are read-only executable, so freeing a trampoline or
    relocated block segfaulted once quarantine recycling started. Free
    ranges are now tracked in heap metadata with coalescing.
  - The arm64 closure bridge returned through `lr` instead of branching
    to the next hop, so instrumented code could not run correctly; the
    trampoline now branches to the bridge and the bridge branches to the
    next hop with the original stack pointer restored.
  After these fixes the local x86_64 harness passes hook, instrument
  enter/leave, RIP-relative hook, and 20,000 hook/destroy cycles.
  Emulator re-verification is pending the next CI run; corpus/sweep and
  16 KB results from run 50410173862 are not valid evidence because tier A
  failed first.

- Runs at commit 85ffea7: build 50411213962 failed only in the new host
  coverage step (`llvm-profdata` not on PATH; the workflow now locates the
  versioned LLVM tools), fuzz 50411213958 passed xz and packed targets for
  60 s each and found an x86 decoder input with more than 15 prefix bytes
  producing length > 15 (decoder now returns length 0; crash input added
  as a corpus seed), and emulator 50411214005 still failed all four legs
  but with fewer crashes: prologues passed, instrument mostly passed on
  API 30 and the 16 KB leg, and soak completed 10,000 cycles without
  crashing but grew maps beyond the bound. Remaining instrument crashes
  were SIGBUS from the x86_64 bridge loading flags from the wrong stack
  slot (garbage flags, including AC), fixed locally. Live x86_64 patching
  now uses an int3 trap gate whose handler yields, drains only when other
  threads exist, and unpublished code buffers are initialized without the
  live-patch drain. Concurrent hook/destroy while other threads execute
  the target remains best-effort: a thread preempted inside the patch
  window for longer than the drain can still fall into the overwritten
  tail, which the local constrained-CPU stress harness reproduces.

- Runs at commit 69b3109: build 50411917616 passed including host
  coverage (x86 decoder + XZ decoder: 70.92% lines, 59.06% branches),
  fuzz 50411917581 passed all three targets for 60 s each, and emulator
  50411917953 failed all four legs with only two tier A failures per leg:
  instrument recursion enter count (the fixture compiler had applied
  tail-recursion optimization, so fewer calls entered; fixture now builds
  with `-fno-optimize-sibling-calls`) and soak maps growth of about +34
  over 10,000 cycles measured from a cold start (soak now warms up 300
  cycles before measuring allocator/malloc growth). Stress, prologues,
  instrument enter/leave, and the 16 KB leg page-size assertion passed.
  Corpus, sweep, and tier B did not run because tier A failed first.

- Emulator run 50413519722 at commit 38f5f0d: tier A passed on API 30, 34,
  and the API 36 16 KB leg; API 36 stress crashed intermittently. Corpus
  resolver matched ground truth for libc/libm/libdl/liblog on the legs
  that reached it (for example API 34 libc: 1414 symbols resolved), and
  hook/instrument sweeps passed libm/libdl/liblog entirely. libc sweep
  crashes were concentrated in allocator, memory/string, file/maps, and
  pthread primitives that the hooking machinery itself calls while
  installing or removing a hook; those are now recorded as skipped with a
  documented deny-list in the sweep. Tier B has not run yet because the
  corpus step failed first.

- Emulator run 50417157240 at commit 51e6781 passed all four PR legs
  (API 30, 34, 36, and API 36 16 KB) after one infrastructure retry of
  the 16 KB leg (device went offline after tier A passed). Each leg ran
  tier A (46 cases), corpus resolver + hook/instrument sweep, and tier B
  APK. Cooperative thread parking during x64 live patching fixed the
  intermittent stress crash. Build run 50417157250 and fuzz run
  50417157319 also passed.

- Full matrix run 50418579938: API 30, 31, 33, 34, 35, 36, and API 36
  16 KB passed tier A + corpus + tier B. API 37.0 passed tier A and
  corpus resolution (libc 1474 symbols, mismatch 0) but instrument sweep
  crashed on `call_once`, another pthread primitive the machinery uses;
  it is now on the sweep deny-list.

- Full matrix run 50419360183 at commit 9cd3805 passed all eight legs:
  API 30, 31, 33, 34, 35, 36, API 36 16 KB, and API 37.0. Each leg ran
  tier A (46 cases), corpus resolver + hook/instrument sweep, and tier B
  APK. Build run 50419338590 and fuzz run 50419338989 also passed.
  P0 gates are considered met for merge to `main`; remaining gaps are
  recorded in `docs/LIMITATIONS.md`.

## 2026-12-19 deep gates

- Branch `deep-gates` added pure ELF/maps parsers, expanded host tests,
  a Capstone/Unicorn relocation equivalence oracle, ELF/maps/relocation
  fuzz targets, Linux native tests, soak/stress workflow modes, and
  fixes for misaligned instruction loads, negative-shift UB, assembler
  label leaks, already-relocated dynamic pointers, and trap-gate atomics.
- Build run 50425346253 passed header freeze, host tests, relocation
  oracle, Android Release/Debug builds for all three ABIs, Linux arm64
  native tests, and scoped TSan tests. Host coverage for the explicit
  denominator in `.github/workflows/build.yml` was 89.25% lines
  (1962 total, 211 missed) and 79.85% branches (1176 total, 237 missed),
  up from 71.73% lines and 58.30% branches before this round. The
  denominator is x86 decode/reader, XZ decoder, maps/ELF parsers, packed
  relocations, linear allocator, code buffer, and tinystl containers;
  relocation implementations are covered by the oracle and fuzzing, not
  this coverage denominator.
- Relocation oracle in build run 50425346253: 313 cases, 0 failures,
  covering arm64, ARM, Thumb, and x86_64 execution equivalence plus
  clean-failure cases.
- Linux arm64 job in build run 50425346253 ran on an aarch64 runner
  (page size 4096; CPU features included `paca`/`pacg`, SVE/SVE2, and
  BTI-related branch-protection compilation) and passed all 46 native
  cases across hook, instrument, destroy, codepatch, PLT, resolver,
  near, patch, module/memory, stress, and soak groups. This proves
  Linux aarch64 runtime behavior, not Android arm64 runtime, PAC/BTI
  enforcement, MTE, or 16 KB arm64 behavior.
- TSan job in build run 50425346253 passed host tests plus Linux
  destroy, codepatch, PLT, resolver, and near groups. Full native TSan
  hook/instrument/patch/stress/soak remains out of scope because TSan
  instrumentation interacts with self-modifying trampolines and the
  x86_64 trap gate; an earlier full-group attempt exposed failures and
  one trap-gate data race, which was fixed with atomic gate state.
- Soak run 50423204127 passed 100,000 hook/destroy iterations on API 34
  (maps 173->173->173, fds 6->6) and API 36 16 KB
  (maps 156->156->156, fds 6->6).
- Stress run 50423207931 passed on API 34 for 330,002 ms measured,
  50,659 hook/destroy cycles, and 4,466,065,408 worker calls.
- Fuzz run 50422255430 passed 1,800 seconds per target for x86, XZ,
  packed relocation, ELF parser, maps parser, arm64 relocation, ARM
  relocation, and x86_64 relocation. Executed units ranged from
  1,039,667 (x86_64 relocation) to 909,113,141 (x86 decoder), with no
  crash findings in the final round.
- Full emulator matrix run 50423834986 passed all eight legs: API 30,
  31, 33, 34, 35, 36, API 36 16 KB, and API 37.0. Final full-matrix
  run 50426066252 at commit 4befb0c also passed all eight legs.
- Audit round 1 found masked Linux test failures from missing
  `pipefail`, an arm64 fixture return-address bug, and the trap-gate
  race above; all were fixed and rerun. Audit round 2 rechecked the
  final diff, frozen header hashes, 22 exports, 16 KB load alignment,
  library sizes, TODO/FIXME scan, and docs against CI runs; no new
  findings remained before merge.
- Android builds in run 50425346253 reported exactly 22 exports and
  16,384-byte load alignment for every ABI. Release `libdobby.so` sizes
  were about 1.1M (arm64-v8a), 1.1M (armeabi-v7a), and 1016K (x86_64).
- ARM system image experiment (branch `arm-emulator`, 2026-12-19):
  `sdkmanager --list` on the linux-aarch64 runner lists 111 arm64-v8a
  system images (API 21 through 37.2; `google_apis` and `default`
  broadly, `google_apis_playstore` from API 28, `google_apis_ps16k`
  from API 35) and 24 armeabi-v7a images (API 10-25 only, nothing
  modern). The ubuntu-24.04-arm runner (Neoverse-V3, 4 cores, page
  size 4096, PAC/SVE feature flags, no MTE flag) has no `/dev/kvm`,
  and `sdkmanager --install emulator` fails with "Failed to find
  package 'emulator'": there is no Android Emulator build for a
  linux-aarch64 host (diagnostics run 50431243079, job success).
  The macos-15 arm64 runner (Apple M1 Virtual) does install the
  emulator (37.3.10) and arm64-v8a images, and `emulator
  -accel-check` reports Hypervisor.Framework, but actual boot of
  API 34 and API 30 `google_apis;arm64-v8a` dies with
  `HVF error: HV_UNSUPPORTED` / "failed to initialize HVF" because
  nested virtualization is not available; `-accel off` with
  `ANDROID_I_WANT_MY_TCG=yes` still forces HVF for an arm64 guest
  in this emulator build (runs 50428987634, 50431243079,
  50432531760). Boot waits now have hard deadlines (12-minute cap,
  per-step timeouts) after run 50428987634 hung in
  `adb wait-for-device` and was cancelled. The experiment workflow
  `.github/workflows/arm-emulator.yml` is manual-dispatch only.

## 2026-12-19 Firebase Test Lab preparation

- Branch `firebase-test-lab` prepares a physical arm64 proof path:
  app + instrumentation test APKs (arm64-v8a, minSdk 26, targetSdk 35)
  run the same 46 tier A native cases in-process via JNI under
  AndroidJUnitRunner, with per-case JSON lines in logcat tag
  `DobbyFirebase` including device abi/api/page_size. The native test
  runner in `tests/native/main.cc` is now shared between the tier A
  executable and the instrumentation library without changing cases.
- Workflow `.github/workflows/firebase-test-lab.yml` builds and checks
  arm64-v8a and x86_64 APKs (single ABI, ELF machine, stored entries,
  16 KB load alignment), smoke-tests the instrumentation on the x86_64
  KVM emulator, and only runs Test Lab on manual dispatch when the
  dispatched. It authenticates keylessly with Workload Identity
  Federation; no service account key exists and no credentials are in
  the repo.
- Research (`docs/research/firebase-test-lab.md`, accessed
  2026-12-19): Test Lab is deprecated, execution supported until
  2027-09-30, replaced by Developer Device Platform; Spark gives
  5 physical + 10 virtual test runs/day, Blaze 30 physical +
  60 virtual no-cost minutes/day then $5/hour physical and $1/hour
  virtual; the device catalog is dynamic (`models list`/`describe`
  must confirm physical arm64 model/API/ABI before a run, default
  input `shiba`/36 is only a documented example); no 16 KB device is
  documented. Owner steps are in `docs/firebase-test-lab.md`.
- Owner setup on 2026-12-19: Firebase project
  `midnight-kvm-otter-lab` (Spark, Analytics off, no billing);
  testing/toolresults/iamcredentials/sts APIs enabled; service
  account `ftl-ci@midnight-kvm-otter-lab.iam.gserviceaccount.com`
  with `roles/cloudtestservice.testAdmin` and
  `roles/serviceusage.serviceUsageConsumer`; Workload Identity
  provider
  `projects/97800140010/locations/global/workloadIdentityPools/github/providers/github`
  restricted to this repo. Creating results bucket
  `gs://ftl-results-97800140010` failed because billing is absent.
  Owner decision: stay on Spark, try the Test Lab default bucket from
  CI first (no `--results-bucket`), fall back to manual APK upload in
  Firebase Console if the custom service account is denied
  `storage.objects.create`, and treat Blaze only as a last option if
  both Spark paths fail. No Test Lab run has happened
  yet, so physical Android arm64 runtime is still unproven.
- Harness verification run 50440807707 passed: APK builds for
  arm64-v8a and x86_64 (single-ABI/ELF/alignment checks) and the
  x86_64 KVM emulator instrumentation smoke test with all 46 cases
  passing in the app process (`run_start` abi x86_64 api 34
  page_size 4096, `run_end` selected/pass 46, fail/crash 0; stress
  200 cycles, soak 10,000 iterations). This proves the harness, not
  arm64 runtime. Fixes found by the smoke test: bundle the full
  AndroidJUnitRunner dependency set (Kotlin stdlib, tracing, storage,
  test annotation), allow slower stress/soak in the app process, and
  fail fast in x86_64 live-patch parking when SIGUSR1 is blocked in
  every thread so the trap gate takes over instead of stalling.
- First Test Lab dispatch run 50441694028 (2026-12-19): WIF auth
  succeeded and the live catalog confirmed `shiba` is a physical
  Pixel 8, supported ABI arm64-v8a, API 34/35/36 (capacity medium on
  36); virtual ARM models include `MediumPhone.arm` and a 16 KB
  `MediumPhone_ps16k.arm` (API 36/37 preview). The run itself was
  rejected before upload completed: the custom service account was
  denied `storage.objects.create` on the Test Lab default bucket, as
  documented. No device test ran and no physical quota evidence was
  produced. Next Spark step is the manual Firebase Console APK upload
  fallback in `docs/firebase-test-lab.md`; Blaze remains only a last
  option if that also fails.

- Physical Android arm64 proof (2026-12-19): manual Firebase Console
  instrumentation upload on the free Spark plan ran the arm64-v8a
  app + test APKs on a physical Pixel 8 (`shiba`), API 36. Result:
  passed 1/1 in 2m 36s; logcat `DobbyFirebase` shows `run_start`
  abi arm64-v8a, api 36, page_size 4096 and `run_end` selected 46,
  pass 46, fail 0, crash 0, skip 0. Matrix:
  https://console.firebase.google.com/project/midnight-kvm-otter-lab/testlab/histories/bh.bd5d595208e8f52c/matrices/5090446749118378089/details
  An unintended default Robo run created during upload was cancelled
  before running. Still unproven: armeabi-v7a runtime, physical
  arm64 on other API levels, PAC/BTI/MTE enforcement, 16 KB arm64
  hardware, Android 18.

- Physical arm64 API 34/35 (2026-12-19): same Spark console
  instrumentation upload, single matrix 7633583855990349287 with two
  physical Pixel 8 (`shiba`) executions. API 34 passed in 1m 25s and
  API 35 passed in 2m 13s; both logcat `run_start` abi arm64-v8a
  page_size 4096 and `run_end` selected/pass 46, fail/crash/skip 0.
  Physical arm64 tier A is now proven on API 34, 35, and 36.
  Matrix: https://console.firebase.google.com/project/midnight-kvm-otter-lab/testlab/histories/bh.bd5d595208e8f52c/matrices/7633583855990349287/details

- Physical armeabi-v7a run FAILED (2026-12-19): Firebase Test Lab
  Spark console instrumentation upload, Galaxy S22 (SC-51C), API 36,
  32-bit armeabi-v7a process, matrix 5356283631941984184. Result:
  46 cases, pass 41, fail 3, crash 2. Failures:
  `hook.prologues` ("fake rip"), `instrument.float_reg` (seen double
  13422125402789505024.000000), `instrument.recursion`
  ("instrument fib"). Crashes: `hook.float_double_args` SIGILL
  ILL_ILLOPC in an anonymous trampoline at offset 0x34, and
  `codepatch.write_and_restore` SIGSEGV SEGV_MAPERR fault 0x1582 in
  libfixture.so offset 0x1582 (caller offset 0x774f). armeabi-v7a
  runtime is therefore NOT proven; fixes are being prepared on
  branch `fix-armeabi-v7a` and a physical re-run is still required.
  Root causes found and fixed on `fix-armeabi-v7a`: (1) Thumb literal
  trampoline at 2-mod-4 targets encoded `ldr.w pc, [pc, #-0]`, loading
  the literal 2 bytes early (`hook.prologues`); the branch trampoline
  is now preferred at any Thumb alignment and the literal immediate
  is alignment-aware. The same 10-byte patch also split a Thumb-2
  `vmov` in the fadd prologue and relocation zero-padded its second
  halfword (`ee01 0000`, SIGILL at trampoline offset 0x34,
  `hook.float_double_args`); split Thumb-2 instructions are now read
  whole from the function body;
  (2) IT blocks in prologues were rejected by Thumb relocation
  (`instrument.recursion`); IT/ITE blocks now relocate verbatim and
  contiguously, growing the origin window when the block crosses it;
  (3) the ARM closure bridge stored d0-d31 at frame offset 80 instead
  of the frozen context floating offset 88, and the instrument float
  test read d0/d1 although armeabi-v7a softfp passes doubles in core
  register pairs (`instrument.float_reg`); (4) `DobbyCodePatch` wrote
  at the odd Thumb address instead of the code bytes
  (`codepatch.write_and_restore`). Relocation oracle grew to 319
  cases with IT/ITE, ldr+add-pc, and split-Thumb-2 coverage. Physical re-run on the
  Galaxy S22 (SC-51C) API 36 is still required; armeabi-v7a remains
  unproven until it passes.

- Physical armeabi-v7a proof (2026-12-19): after the Thumb/float
  fixes merged at `e6b85ac`, the same Spark console instrumentation
  upload was re-run on the same physical Galaxy S22 (`SC-51C`),
  API 36, with APKs from CI run 50449449957. Result: passed in
  1m 32s; logcat `run_start` abi armeabi-v7a api 36 page_size 4096,
  `run_end` selected/pass 46, fail/crash/skip 0. Matrix:
  https://console.firebase.google.com/project/midnight-kvm-otter-lab/testlab/histories/bh.bd5d595208e8f52c/matrices/5798609097774813823/details
  Tier A is now proven on physical arm64-v8a (Pixel 8 API 34/35/36)
  and physical armeabi-v7a (Galaxy S22 API 36).
