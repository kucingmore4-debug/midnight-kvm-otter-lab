#!/usr/bin/env python3
"""List defined dynamic symbols as name<TAB>value<TAB>size<TAB>type."""
import struct
import sys


def cstr(data, offset):
    end = data.find(b"\0", offset)
    if end < 0:
        return ""
    return data[offset:end].decode("utf-8", "replace")


def symbols(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"{path}: not ELF")
    is64 = data[4] == 2
    endian = "<" if data[5] == 1 else ">"
    if is64:
        e_shoff = struct.unpack_from(endian + "Q", data, 40)[0]
        e_shentsize, e_shnum = struct.unpack_from(endian + "HH", data, 58)
    else:
        e_shoff = struct.unpack_from(endian + "I", data, 32)[0]
        e_shentsize, e_shnum = struct.unpack_from(endian + "HH", data, 46)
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

    result = {}
    for _, sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
        if sh_type != 11 or sh_entsize == 0:
            continue
        str_off = sections[sh_link][2]
        for pos in range(sh_offset, sh_offset + sh_size, sh_entsize):
            if is64:
                st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from(
                    endian + "IBBHQQ", data, pos
                )
            else:
                st_name, st_value, st_size = struct.unpack_from(endian + "III", data, pos)
                st_info = data[pos + 12]
                st_other = data[pos + 13]
                st_shndx = struct.unpack_from(endian + "H", data, pos + 14)[0]
            if st_name == 0 or st_shndx == 0 or st_shndx >= 0xff00:
                continue
            bind = st_info >> 4
            sym_type = st_info & 0xf
            visibility = st_other & 0x3
            if bind not in (1, 2) or visibility not in (0, 3):
                continue
            name = cstr(data, str_off + st_name)
            if not name or "\t" in name:
                continue
            # Keep the largest definition when aliases/versions repeat a name.
            old = result.get(name)
            if old is None or st_size > old[1]:
                result[name] = (st_value, st_size, sym_type)
    return result


def load_start(path):
    data = open(path, "rb").read()
    is64 = data[4] == 2
    endian = "<" if data[5] == 1 else ">"
    if is64:
        e_phoff = struct.unpack_from(endian + "Q", data, 32)[0]
        e_phentsize, e_phnum = struct.unpack_from(endian + "HH", data, 54)
    else:
        e_phoff = struct.unpack_from(endian + "I", data, 28)[0]
        e_phentsize, e_phnum = struct.unpack_from(endian + "HH", data, 42)
    starts = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type = struct.unpack_from(endian + "I", data, off)[0]
        if p_type != 1:
            continue
        if is64:
            p_vaddr = struct.unpack_from(endian + "Q", data, off + 16)[0]
        else:
            p_vaddr = struct.unpack_from(endian + "I", data, off + 8)[0]
        starts.append(p_vaddr)
    return min(starts) & ~0x3fff if starts else 0


if len(sys.argv) == 3 and sys.argv[1] == "--load-start":
    print(f"{load_start(sys.argv[2]):x}")
    raise SystemExit(0)

for path in sys.argv[1:]:
    for name, (value, size, sym_type) in sorted(symbols(path).items()):
        print(f"{name}\t{value:x}\t{size}\t{sym_type}")
