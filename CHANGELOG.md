# Changelog

## Unreleased

- Added pure ELF/maps parsers and expanded host characterization tests.
- Added Capstone/Unicorn relocation equivalence oracle for arm64, ARM,
  Thumb, and x86_64.
- Added ELF, maps, and relocation fuzz targets; fixed misaligned loads,
  negative-shift UB, and assembler label leaks found by fuzzing.
- Added Linux native tests, including aarch64 runner coverage and scoped
  TSan coverage.
- Added emulator soak/stress dispatch modes and deep-gate CI evidence.
- Fixed dynamic-pointer normalization for already-relocated ELF dynamic
  entries and made x86_64 trap-gate state atomic.

## v0.1.0

- Initial hardened release with per-ABI tarballs and emulator CI.
