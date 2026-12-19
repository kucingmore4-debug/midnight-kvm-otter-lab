# Decisions

## Owner override (2026-12-19)

- Context: the execution plan contained provenance and attribution-file gates.
- Decision: the supplied archive is the only source. No attribution files are added.
- Reason: explicit owner instruction; it overrides those plan sections.
- Impact: no comparison against any external implementation; research is limited to
  primary Android, ISA, ELF, and CI documentation.

## Layout and branch

- Library sources live at the repository root; tests in `tests/`, docs in `docs/`.
- Work happens on `improve-dobby`; merge to `main` only after the P0 gate passes.
- Existing emulator workflow is extended, not deleted.

## API freeze

- `include/dobby.h` SHA-256:
  `fb344be2eba595e70e06f29f1096806871f8416d5182b3e47ea08e82ebea01f1`
- `include/patch.h` SHA-256:
  `5787139a95e1149b2109430c404d10154ef77881e53f19c1514f6fd4f1d5692f`
- CI verifies both hashes. No new public API and no exported-symbol change.

## Platform defaults

- Compile with minSdk 21; runtime testing focuses on API 30 and newer.
- ABIs: `arm64-v8a`, `armeabi-v7a`, `x86_64`. The 32-bit x86 ABI is out of scope
  because the frozen header has no register context for it.
- Use case: in-process native hooking in Android apps; arm64 first, then x86_64
  and armeabi-v7a.
- Consumption: CMake subdirectory/FetchContent plus release artifacts per ABI.

## CI defaults

- Pull-request emulator matrix: API 30, 34, 36 (x86_64, KVM).
- Full matrix: API 30, 31, 33, 34, 35, 36, 37, plus 32 when an image is available.
- Toolchain is pinned in workflows; local iteration uses NDK r28c.
