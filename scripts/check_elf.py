#!/usr/bin/env python3
import struct
import sys

EXPECTED = {
    "DobbyCodePatch", "DobbyDestroy", "DobbyHook", "DobbyImportTableReplace",
    "DobbyImportTableRestore", "DobbyInstrument", "DobbySymbolResolver",
    "dobby_register_alloc_near_code_callback", "dobby_set_near_trampoline",
    "dobby_set_options", "isValidPointer", "moduleBase", "moduleSize",
    "patchBool", "patchDouble", "patchFloat", "patchInt", "patchLong",
    "patchPtr", "patchVoid", "readMemory", "writeMemory",
}


def cstr(data, offset):
    end = data.find(b"\0", offset)
    return data[offset:end].decode("utf-8", "replace")


def check(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"{path}: not ELF")
    is64 = data[4] == 2
    little = data[5] == 1
    endian = "<" if little else ">"
    if is64:
        e_phoff = struct.unpack_from(endian + "Q", data, 32)[0]
        e_shoff = struct.unpack_from(endian + "Q", data, 40)[0]
        e_phentsize, e_phnum = struct.unpack_from(endian + "HH", data, 54)
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", data, 58)
    else:
        e_phoff = struct.unpack_from(endian + "I", data, 28)[0]
        e_shoff = struct.unpack_from(endian + "I", data, 32)[0]
        e_phentsize, e_phnum = struct.unpack_from(endian + "HH", data, 42)
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(endian + "HHH", data, 46)

    aligns = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type = struct.unpack_from(endian + "I", data, off)[0]
        if p_type != 1:
            continue
        if is64:
            p_align = struct.unpack_from(endian + "Q", data, off + 48)[0]
        else:
            p_align = struct.unpack_from(endian + "I", data, off + 28)[0]
        aligns.append(p_align)
    if is64 and (not aligns or min(aligns) < 16384):
        raise SystemExit(f"{path}: PT_LOAD alignment {aligns} below 16 KB")

    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if is64:
            sh_name, sh_type = struct.unpack_from(endian + "II", data, off)
            sh_offset, sh_size = struct.unpack_from(endian + "QQ", data, off + 24)
            sh_link = struct.unpack_from(endian + "I", data, off + 40)[0]
            sh_entsize = struct.unpack_from(endian + "Q", data, off + 56)[0]
        else:
            sh_name, sh_type = struct.unpack_from(endian + "II", data, off)
            sh_offset, sh_size = struct.unpack_from(endian + "II", data, off + 16)
            sh_link = struct.unpack_from(endian + "I", data, off + 24)[0]
            sh_entsize = struct.unpack_from(endian + "I", data, off + 36)[0]
        sections.append((sh_name, sh_type, sh_offset, sh_size, sh_link, sh_entsize))

    exports = set()
    undefined = set()
    for _, sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
        if sh_type != 11 or sh_entsize == 0:  # SHT_DYNSYM
            continue
        str_off = sections[sh_link][2]
        for pos in range(sh_offset, sh_offset + sh_size, sh_entsize):
            if is64:
                st_name, st_info, _, st_shndx = struct.unpack_from(endian + "IBBH", data, pos)
            else:
                st_name = struct.unpack_from(endian + "I", data, pos)[0]
                st_info = data[pos + 12]
                st_shndx = struct.unpack_from(endian + "H", data, pos + 14)[0]
            if st_name == 0:
                continue
            name = cstr(data, str_off + st_name)
            bind = st_info >> 4
            if st_shndx == 0:
                undefined.add(name)
            elif bind in (1, 2):
                exports.add(name)
    if exports != EXPECTED:
        raise SystemExit(
            f"{path}: exports mismatch missing={sorted(EXPECTED - exports)} extra={sorted(exports - EXPECTED)}"
        )
    print(f"{path}: exports={len(exports)} load_align={aligns} undefined={len(undefined)}")
    print("undefined:", " ".join(sorted(undefined)))


for arg in sys.argv[1:]:
    check(arg)
