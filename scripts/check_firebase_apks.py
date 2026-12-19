#!/usr/bin/env python3
import struct
import sys
import zipfile

MACHINES = {"arm64-v8a": 183, "armeabi-v7a": 40, "x86_64": 62}
REQUIRED = {
    "libdobby.so",
    "libfirebase_runner.so",
    "libfixture.so",
    "libfixture_dep.so",
    "libfixture_importer_a.so",
    "libfixture_importer_b.so",
    "libfixture_stripped.so",
}


def elf_info(data):
    if data[:4] != b"\x7fELF":
        raise SystemExit("native library is not ELF")
    is64 = data[4] == 2
    endian = "<" if data[5] == 1 else ">"
    machine = struct.unpack_from(endian + "H", data, 18)[0]
    if is64:
        phoff = struct.unpack_from(endian + "Q", data, 32)[0]
        phentsize, phnum = struct.unpack_from(endian + "HH", data, 54)
    else:
        phoff = struct.unpack_from(endian + "I", data, 28)[0]
        phentsize, phnum = struct.unpack_from(endian + "HH", data, 42)
    aligns = []
    for i in range(phnum):
        off = phoff + i * phentsize
        p_type = struct.unpack_from(endian + "I", data, off)[0]
        if p_type != 1:
            continue
        if is64:
            aligns.append(struct.unpack_from(endian + "Q", data, off + 48)[0])
        else:
            aligns.append(struct.unpack_from(endian + "I", data, off + 28)[0])
    return machine, aligns


def check(path, abi):
    with zipfile.ZipFile(path) as apk:
        names = apk.namelist()
        if "classes.dex" not in names:
            raise SystemExit(f"{path}: classes.dex missing")
        native = [n for n in names if n.startswith("lib/") and n.endswith(".so")]
        found = set()
        for name in native:
            parts = name.split("/")
            if len(parts) != 3 or parts[1] != abi:
                raise SystemExit(f"{path}: unexpected native entry {name}, expected only {abi}")
            found.add(parts[2])
            info = apk.getinfo(name)
            if info.compress_type != zipfile.ZIP_STORED:
                raise SystemExit(f"{path}: {name} is compressed, expected stored")
            data = apk.read(name)
            machine, aligns = elf_info(data)
            if machine != MACHINES[abi]:
                raise SystemExit(f"{path}: {name} ELF machine {machine}, expected {MACHINES[abi]} for {abi}")
            if abi != "armeabi-v7a" and (not aligns or min(aligns) < 16384):
                raise SystemExit(f"{path}: {name} PT_LOAD alignment {aligns} below 16 KB")
            print(f"{path}: {name} machine={machine} load_align={aligns} size={len(data)}")
        missing = REQUIRED - found
        if missing:
            raise SystemExit(f"{path}: missing native libraries {sorted(missing)}")
        extra = found - REQUIRED
        if extra:
            raise SystemExit(f"{path}: unexpected native libraries {sorted(extra)}")
    print(f"{path}: OK abi={abi} native_libs={len(found)}")


if len(sys.argv) < 3:
    raise SystemExit("usage: check_firebase_apks.py <abi> <apk>...")
for apk_path in sys.argv[2:]:
    check(apk_path, sys.argv[1])
