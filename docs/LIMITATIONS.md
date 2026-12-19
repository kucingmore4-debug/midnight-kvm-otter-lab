# Limitations

- GitHub-hosted KVM runners execute x86_64 emulator images. A Linux
  aarch64 runner now proves native arm64 hook/instrument/PLT/resolver/
  patch/stress/soak behavior on Linux, but it does not prove Android
  arm64 or armeabi-v7a runtime behavior, bionic linker namespaces,
  SELinux policy, PAC/BTI enforcement, MTE hardware behavior, or 16 KB
  arm64 behavior. The ARM runner page size was 4096 and its CPU feature
  list included PAC features, but no PAC/BTI/MTE enforcement test ran.
  An ARM system-image experiment (2026-12-19) confirmed the blocker is
  the host tooling, not image availability: arm64-v8a images exist for
  API 21-37.2 (including `google_apis_ps16k` from API 35) and
  armeabi-v7a images only up to API 25, but the linux-aarch64 runner
  has no `/dev/kvm` and no `emulator` SDK package for that host, and
  the macos-15 arm64 runner cannot initialize HVF
  (`HV_UNSUPPORTED`, nested virtualization unavailable) while this
  emulator build forces HVF for arm64 guests even with `-accel off`
  and TCG opt-in. Android arm64 runtime on a physical device is now
  proven for one configuration: Firebase Test Lab instrumentation
  run on 2026-12-19, Pixel 8 (`shiba`), API 34, 35, and 36, arm64-v8a,
  page_size 4096, all 46 tier A cases passing in the app process
  (`run_end` selected/pass 46, fail/crash 0; matrix
  5090446749118378089). That run used the manual Firebase Console
  APK upload fallback on the free Spark plan. armeabi-v7a was run
  on a physical Galaxy S22 (SC-51C), API 36, 32-bit process, on
  2026-12-19 (matrix 5356283631941984184) and FAILED: 41 pass,
  3 fail (`hook.prologues`, `instrument.float_reg`,
  `instrument.recursion`), 2 crash (`hook.float_double_args`
  SIGILL, `codepatch.write_and_restore` SIGSEGV). armeabi-v7a
  runtime is therefore not proven. Fixes for all five failures are
  prepared on branch `fix-armeabi-v7a`; a physical re-run is still
  required. Still unproven:
  physical armeabi-v7a outside Galaxy S22 API 36 (proven there 2026-12-19, 46/46, matrix 5798609097774813823), physical arm64 outside API 34-36,
  PAC/BTI/MTE enforcement, and 16 KB page size on arm64 hardware
  (the Pixel 8 run was 4 KB). WIF auth is configured for CI, but
  creating a results bucket failed without billing and the first CI
  dispatch (run 50441694028) was denied `storage.objects.create` on
  the Test Lab default bucket, so programmatic CI runs remain
  blocked on Spark; console upload is the working Spark path. Test
  Lab itself is deprecated with execution supported until
  2027-09-30.
- Android 18 is not released at the time of writing, so it is not tested.
  Support is pursued through runtime feature detection.
- The 32-bit x86 ABI is unsupported because the frozen public header defines
  no register context for it.
- Hooking or destroying a hook while other threads are executing inside the
  patched prologue is best-effort. Live patching gates new entrants and
  drains briefly, but a thread preempted inside the patch window for longer
  than the drain can fall into the overwritten tail. Quiesce callers when
  possible. Destroyed entries are quarantined (1024) before their blocks are
  recycled, so stale origin pointers remain valid only within that bound.
- On x86_64, live patching installs a temporary int3 gate and SIGTRAP /
  SIGUSR1 handlers that chain to previous handlers for unrelated signals.
  Other threads are parked cooperatively during the patch when possible.
  A debugger or another consumer of those signals can interfere; patching
  code whose final first byte is 0xcc is not supported while other
  threads may enter.
- Instrument leave callbacks rely on the instrumented function returning
  normally. Tail calls, `longjmp`, and exceptions unwinding past the frame
  can skip or misattribute leave events; invocation tracking is bounded
  (64 nested instrumented calls per thread).
- Symbol resolution parses loaded modules and their ELF tables. Libraries
  hidden by linker namespaces that are not yet loaded, or whose files cannot
  be read, may not resolve; force-loading a library by name can fail cleanly
  in restricted namespaces.
- PLT replacement covers REL/RELA and packed (APS2) relocations in loaded
  modules. IFUNC resolvers, symbol versioning edge cases, and AUTH
  relocations on arm64 are not fully proven without device coverage.
- Tier B APK tests run with a debug build in the app sandbox. They do not
  prove behavior under every targetSdk, SELinux policy, or Play-delivered
  split configuration. The dynamic-code-loading probe is recorded, not
  asserted, because policy depends on targetSdk and API level.
- Fuzzing covers the x86 decoder, XZ decoder, packed-relocation decoder,
  ELF parser, maps parser, and arm64/ARM/x86_64 relocation. A 30-minute
  per-target run passed with no final-round findings, but fuzzing is not
  a proof of absence of bugs.
- Host coverage meets the plan targets only for the explicit denominator
  listed in `docs/PROGRESS.md`; relocation implementations are validated
  by the Capstone/Unicorn oracle and fuzzing rather than included in that
  coverage denominator.
- TSan coverage is scoped to host tests and Linux destroy/codepatch/PLT/
  resolver/near groups. Full native TSan hook/instrument/patch/stress/
  soak is not claimed because TSan instrumentation interacts with
  self-modifying trampolines and the x86_64 trap gate.
