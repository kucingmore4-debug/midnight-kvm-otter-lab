#!/usr/bin/env python3
import random
import struct
import subprocess
import sys
from pathlib import Path

from capstone import CS_ARCH_ARM, CS_ARCH_ARM64, CS_ARCH_X86, CS_MODE_64, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN, CS_MODE_THUMB, Cs
from unicorn import UC_ARCH_ARM, UC_ARCH_ARM64, UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_64, UC_MODE_ARM, UC_MODE_LITTLE_ENDIAN, UC_MODE_THUMB, Uc, UcError
from unicorn.arm64_const import *
from unicorn.arm_const import *
from unicorn.x86_const import *

ORIGIN = 0x10000000
TARGET = ORIGIN + 0x4000
DATA = 0x30000000
STACK = 0x40000000
PAGE = 0x10000


def u32(value):
    return struct.pack("<I", value & 0xFFFFFFFF)


def u16(value):
    return struct.pack("<H", value & 0xFFFF)


def relocate(build, arch, origin, code, patch_size=None):
    tool = Path(build) / f"relocate_{arch}"
    result = subprocess.run(
        [str(tool), hex(origin), str(patch_size or len(code)), "1", code.hex()],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=10,
    )
    if result.returncode == 3:
        return None
    if result.returncode != 0:
        raise AssertionError(f"{arch} tool rc={result.returncode} stderr={result.stderr}")
    addr, size, origin_size, hex_bytes = result.stdout.split()
    data = bytes.fromhex(hex_bytes)
    assert len(data) == int(size)
    return int(addr, 16), data, int(origin_size)


def map_all(mu, relocated_addr):
    for addr in {ORIGIN, relocated_addr & ~0xFFF, DATA, STACK}:
        mu.mem_map(addr, PAGE)
    pattern = bytes((i * 37 + 11) & 0xFF for i in range(PAGE))
    mu.mem_write(DATA, pattern)
    mu.mem_write(STACK, pattern)


def run_until(mu, begin, stops):
    outcome = {}

    def hook(uc, address, size, _):
        if address in stops:
            outcome["pc"] = address
            uc.emu_stop()

    mu.hook_add(UC_HOOK_CODE, hook)
    try:
        mu.emu_start(begin, 0, count=10000)
    except UcError as error:
        outcome["error"] = str(error)
        outcome["pc"] = mu.reg_read(UC_ARM64_REG_PC if mu._arch == UC_ARCH_ARM64 else UC_ARM_REG_PC if mu._arch == UC_ARCH_ARM else UC_X86_REG_RIP)
    return outcome


def capstone_check(arch, code, origin):
    if arch == "arm64":
        md = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
    elif arch == "arm":
        md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    elif arch == "thumb":
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    else:
        md = Cs(CS_ARCH_X86, CS_MODE_64)
    decoded = list(md.disasm(code, origin))
    assert decoded, f"capstone decoded nothing for {arch} {code.hex()}"
    return [(item.mnemonic, item.op_str) for item in decoded]


def check_arm64(build, name, code, regs=None, nzcv=0):
    capstone_check("arm64", code, ORIGIN)
    relocated = relocate(build, "arm64", ORIGIN, code)
    assert relocated, f"arm64 {name} relocation failed"
    relocated_addr, relocated_code, _ = relocated
    states = []
    for is_relocated in (False, True):
        mu = Uc(UC_ARCH_ARM64, UC_MODE_LITTLE_ENDIAN)
        map_all(mu, relocated_addr)
        mu.mem_write(ORIGIN, code)
        mu.mem_write(ORIGIN + 0x1000, struct.pack("<QQ", 0x1122334455667788, 0x99AABBCCDDEEFF00))
        mu.mem_write(TARGET, u32(0xD65F03C0))
        if is_relocated:
            mu.mem_write(relocated_addr, relocated_code)
        rng = random.Random(42)
        for index in range(31):
            mu.reg_write(UC_ARM64_REG_X0 + index, rng.getrandbits(64))
        mu.reg_write(UC_ARM64_REG_X0, DATA)
        mu.reg_write(UC_ARM64_REG_X1, 123)
        mu.reg_write(UC_ARM64_REG_X2, 7)
        mu.reg_write(UC_ARM64_REG_SP, STACK + 0x8000)
        mu.reg_write(UC_ARM64_REG_X29, STACK + 0x7F00)
        mu.reg_write(UC_ARM64_REG_X30, TARGET)
        mu.reg_write(UC_ARM64_REG_NZCV, nzcv)
        if regs:
            for reg, value in regs.items():
                mu.reg_write(reg, value)
        begin = relocated_addr if is_relocated else ORIGIN
        outcome = run_until(mu, begin, {ORIGIN + len(code), TARGET})
        state = {"outcome": outcome.get("pc"), "error": outcome.get("error")}
        for index in range(31):
            if index == 17:
                continue
            value = mu.reg_read(UC_ARM64_REG_X0 + index)
            if index == 30 and (ORIGIN <= value < ORIGIN + len(code) or relocated_addr <= value < relocated_addr + len(relocated_code)):
                value = "return"
            state[index] = value
        state["sp"] = mu.reg_read(UC_ARM64_REG_SP)
        state["nzcv"] = mu.reg_read(UC_ARM64_REG_NZCV)
        state["data"] = bytes(mu.mem_read(DATA, 256))
        state["stack"] = bytes(mu.mem_read(STACK + 0x7E00, 512))
        states.append(state)
    assert states[0] == states[1], f"arm64 {name} mismatch\n{states[0]}\n{states[1]}"
    return 1


def arm64_cases(build):
    cases = []
    def add(name, words, regs=None, nzcv=0):
        cases.append((name, b"".join(u32(word) for word in words), regs, nzcv))

    add("prologue", [0xA9BF7BFD, 0x910003FD, 0xD2800A00, 0x91000400])
    add("stack", [0xD10083FF, 0xF90003E0, 0xF94003E1, 0x910083FF])
    add("adr", [0x10080000])
    add("adrp_add", [0x90000000, 0x91002000])
    add("ldr_literal", [0x58008000])
    add("ldrsw_literal", [0x98008000])
    add("ldr_s_literal", [0x1C008000])
    add("b_external", [0x14001000])
    add("bl_external", [0x94001000])
    add("b_in_patch", [0x14000002, 0xD2800020, 0x91000400])
    add("bcond_taken", [0x54010000, 0xD2800020], nzcv=0x40000000)
    add("bcond_not_taken", [0x54010001, 0xD2800020], nzcv=0x40000000)
    add("cbz_taken", [0xB4008001, 0xD2800020], {UC_ARM64_REG_X1: 0})
    add("cbnz_taken", [0xB5008001, 0xD2800020], {UC_ARM64_REG_X1: 9})
    add("tbz_taken", [0x36008041, 0xD2800020], {UC_ARM64_REG_X1: 0})
    add("tbnz_taken", [0x37008041, 0xD2800020], {UC_ARM64_REG_X1: 1})
    add("bcond_in_patch", [0x54000040, 0xD2800020, 0x91000400], nzcv=0x40000000)
    add("ret", [0xD65F03C0])
    add("bti_pac", [0xD503233F, 0xD503245F, 0x91000400])
    count = sum(check_arm64(build, name, code, regs, nzcv) for name, code, regs, nzcv in cases)
    rng = random.Random(1234)
    for trial in range(80):
        words = []
        for _ in range(6):
            rd = rng.randrange(0, 16)
            rn = rng.randrange(0, 16)
            imm = rng.randrange(0, 256)
            kind = rng.randrange(4)
            if kind == 0:
                words.append(0x91000000 | (imm << 10) | (rn << 5) | rd)
            elif kind == 1:
                words.append(0xD1000000 | (imm << 10) | (rn << 5) | rd)
            elif kind == 2:
                words.append(0xD2800000 | (imm << 5) | rd)
            else:
                words.append(0xAA0003E0 | (rn << 16) | rd)
        count += check_arm64(build, f"random{trial}", b"".join(u32(word) for word in words))
    assert relocate(build, "arm64", ORIGIN, u32(0x04E00000)) is None
    assert relocate(build, "arm64", ORIGIN, u32(0x10000000)) is None
    return count


def check_arm(build, name, code, thumb=False, regs=None, cpsr=0x10, patch_size=None):
    capstone_check("thumb" if thumb else "arm", code, ORIGIN)
    origin = ORIGIN | (1 if thumb else 0)
    relocated = relocate(build, "arm", origin, code, patch_size)
    assert relocated, f"arm {name} relocation failed"
    relocated_addr, relocated_code, _ = relocated
    states = []
    for is_relocated in (False, True):
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB if thumb else UC_MODE_ARM)
        map_all(mu, relocated_addr)
        mu.mem_write(ORIGIN, code)
        mu.mem_write(ORIGIN + 0x1000, struct.pack("<II", 0x11223344, 0x55667788))
        mu.mem_write(TARGET, u16(0x4770) if thumb else u32(0xE12FFF1E))
        if is_relocated:
            mu.mem_write(relocated_addr & ~1, relocated_code)
        rng = random.Random(99)
        for index in range(13):
            mu.reg_write(UC_ARM_REG_R0 + index, rng.getrandbits(32))
        mu.reg_write(UC_ARM_REG_R0, DATA)
        mu.reg_write(UC_ARM_REG_R1, 123)
        mu.reg_write(UC_ARM_REG_R2, 7)
        mu.reg_write(UC_ARM_REG_CPSR, cpsr | (0x20 if thumb else 0))
        mu.reg_write(UC_ARM_REG_SP, STACK + 0x8000)
        mu.reg_write(UC_ARM_REG_LR, TARGET | (1 if thumb else 0))
        if regs:
            for reg, value in regs.items():
                mu.reg_write(reg, value)
        begin = relocated_addr if is_relocated else origin
        outcome = run_until(mu, begin, {ORIGIN + (patch_size or len(code)), TARGET})
        state = {"outcome": outcome.get("pc"), "error": outcome.get("error")}
        for index in range(12):
            state[index] = mu.reg_read(UC_ARM_REG_R0 + index)
        lr = mu.reg_read(UC_ARM_REG_LR)
        if ORIGIN <= (lr & ~1) <= ORIGIN + len(code) or (relocated_addr & ~1) <= (lr & ~1) <= (relocated_addr & ~1) + len(relocated_code):
            lr = "return"
        state["lr"] = lr
        state["sp"] = mu.reg_read(UC_ARM_REG_SP)
        state["cpsr"] = mu.reg_read(UC_ARM_REG_CPSR) & 0xF0000000
        state["data"] = bytes(mu.mem_read(DATA, 256))
        state["stack"] = bytes(mu.mem_read(STACK + 0x7E00, 512))
        states.append(state)
    assert states[0] == states[1], f"arm {name} mismatch\n{states[0]}\n{states[1]}"
    return 1


def arm_cases(build):
    count = 0
    a32 = [
        ("prologue", [0xE92D4800, 0xE28DB004, 0xE2800001]),
        ("ldr_literal", [0xE59F0FF8]),
        ("adr", [0xE28F0F01]),
        ("b_external", [0xEA000FFE]),
        ("bl_external", [0xEB000FFE]),
        ("beq_taken", [0x0A0003FE, 0xE3A00005]),
        ("bne_not_taken", [0x1A0003FE, 0xE3A00005]),
        ("ldr_str", [0xE5901000, 0xE5801004]),
        ("ret", [0xE12FFF1E]),
    ]
    for name, words in a32:
        cpsr = 0x40000010 if name.startswith("beq") or name.startswith("bne") else 0x10
        count += check_arm(build, name, b"".join(u32(word) for word in words), cpsr=cpsr)
    thumb = [
        ("prologue", bytes.fromhex("00b580b400af")),
        ("ldr_literal", bytes.fromhex("dff8f80f")),
        ("adr", bytes.fromhex("01a0")),
        ("b_external", bytes.fromhex("03f0febf")),
        ("bl_external", bytes.fromhex("03f0fcff")),
        ("beq_taken", bytes.fromhex("01d00520")),
        ("cbz_taken", bytes.fromhex("01b10520")),
        ("ldr_str", bytes.fromhex("01680460")),
        ("ret", bytes.fromhex("7047")),
    ]
    # Replace bl encoding with a distinct BL to TARGET-ish; capstone validates it.
    for name, code in thumb:
        regs = {UC_ARM_REG_R1: 0} if name == "cbz_taken" else None
        cpsr = 0x40000010 if name == "beq_taken" else 0x10
        count += check_arm(build, "thumb_" + name, code, thumb=True, regs=regs, cpsr=cpsr)
    # IT block in prologue (recursive fib shape): cmp/it/bxlt/push.
    fib = bytes.fromhex("0228b8bf7047b0b5")
    count += check_arm(build, "thumb_it_bxlt_taken", fib, thumb=True, regs={UC_ARM_REG_R0: 1})
    count += check_arm(build, "thumb_it_bxlt_not_taken", fib, thumb=True, regs={UC_ARM_REG_R0: 5})
    # ITE block extending past the patch window.
    ite = bytes.fromhex("02280cbf01200221")
    count += check_arm(build, "thumb_ite_crossing", ite, thumb=True, regs={UC_ARM_REG_R0: 2}, patch_size=4)
    count += check_arm(build, "thumb_ite_crossing_else", ite, thumb=True, regs={UC_ARM_REG_R0: 3}, patch_size=4)
    # GOT-style prologue: ldr literal + add pc + deref, literal past patch.
    rip = bytes.fromhex("0348784400680146") + b"\x00" * 8 + struct.pack("<I", DATA - ORIGIN - 6)
    count += check_arm(build, "thumb_ldr_add_pc", rip, thumb=True, patch_size=8)
    # Thumb-2 split by the patch window (softfp fadd prologue shape,
    # where patch 10 cut a vmov in half): second halfword must survive.
    split = bytes.fromhex("80b56f464ff001014ff02a007047")
    count += check_arm(build, "thumb2_split", split, thumb=True, patch_size=10)
    rng = random.Random(555)
    for trial in range(50):
        words = []
        for _ in range(5):
            rd = rng.randrange(8)
            rn = rng.randrange(8)
            imm = rng.randrange(256)
            words.append((0xE2800000 if rng.randrange(2) else 0xE2400000) | (rn << 16) | (rd << 12) | imm)
        count += check_arm(build, f"a32_random{trial}", b"".join(u32(word) for word in words))
    for trial in range(50):
        code = b""
        for _ in range(6):
            rd = rng.randrange(8)
            imm = rng.randrange(256)
            code += u16((0x3000 if rng.randrange(2) else 0x3800) | (rd << 8) | imm)
        count += check_arm(build, f"thumb_random{trial}", code, thumb=True)
    return count


def check_x64(build, name, code, regs=None, rflags=0x202):
    capstone_check("x64", code, ORIGIN)
    relocated = relocate(build, "x64", ORIGIN, code)
    assert relocated, f"x64 {name} relocation failed"
    relocated_addr, relocated_code, _ = relocated
    states = []
    reg_ids = [UC_X86_REG_RAX, UC_X86_REG_RBX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSI, UC_X86_REG_RDI,
               UC_X86_REG_RBP, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R12, UC_X86_REG_R13,
               UC_X86_REG_R14, UC_X86_REG_R15]
    for is_relocated in (False, True):
        mu = Uc(UC_ARCH_X86, UC_MODE_64)
        map_all(mu, relocated_addr)
        mu.mem_write(ORIGIN, code)
        mu.mem_write(ORIGIN + 0x1000, struct.pack("<QQ", 0x1122334455667788, 7))
        mu.mem_write(TARGET, b"\xc3")
        if is_relocated:
            mu.mem_write(relocated_addr, relocated_code)
        rng = random.Random(7)
        for reg in reg_ids:
            mu.reg_write(reg, rng.getrandbits(64))
        mu.reg_write(UC_X86_REG_RAX, 10)
        mu.reg_write(UC_X86_REG_RBX, DATA)
        mu.reg_write(UC_X86_REG_RCX, 3)
        mu.reg_write(UC_X86_REG_RDI, DATA)
        mu.reg_write(UC_X86_REG_RSP, STACK + 0x8000)
        mu.reg_write(UC_X86_REG_RBP, STACK + 0x7F00)
        mu.reg_write(UC_X86_REG_RFLAGS, rflags)
        if regs:
            for reg, value in regs.items():
                mu.reg_write(reg, value)
        begin = relocated_addr if is_relocated else ORIGIN
        outcome = run_until(mu, begin, {ORIGIN + len(code), TARGET, ORIGIN + 0x80, ORIGIN + 0x81})
        state = {"outcome": outcome.get("pc"), "error": outcome.get("error")}
        for reg in reg_ids:
            state[reg] = mu.reg_read(reg)
        state["rsp"] = mu.reg_read(UC_X86_REG_RSP)
        state["flags"] = mu.reg_read(UC_X86_REG_RFLAGS) & 0x8D5
        state["data"] = bytes(mu.mem_read(DATA, 256))
        stack = bytearray(mu.mem_read(STACK + 0x7E00, 512))
        stack[0x1F8:0x200] = bytes(8)
        state["stack"] = bytes(stack)
        states.append(state)
    assert states[0] == states[1], f"x64 {name} mismatch\n{states[0]}\n{states[1]}"
    return 1


def x64_cases(build):
    cases = [
        ("prologue", bytes.fromhex("554889e54883ec20")),
        ("rip_lea", bytes.fromhex("488d05f90f0000")),
        ("rip_load", bytes.fromhex("488b05f90f0000")),
        ("rip_store", bytes.fromhex("488905f90f0000")),
        ("rip_add_imm", bytes.fromhex("480305f90f0000")),
        ("call_rel", bytes.fromhex("e8fb0f0000")),
        ("jmp_rel8", bytes.fromhex("eb7f")),
        ("jmp_rel32", bytes.fromhex("e9fb0f0000")),
        ("je_taken", bytes.fromhex("7405b805000000")),
        ("jne_not_taken", bytes.fromhex("7505b805000000")),
        ("je32_taken", bytes.fromhex("0f84f50f0000")),
        ("loop", bytes.fromhex("e27e")),
        ("jrcxz", bytes.fromhex("e37f")),
        ("endbr", bytes.fromhex("f30f1efa")),
        ("movaps", bytes.fromhex("0f28c1")),
        ("push_pop", bytes.fromhex("53585b")),
    ]
    count = 0
    for name, code in cases:
        regs = {UC_X86_REG_RCX: 2} if name == "loop" else {UC_X86_REG_RCX: 0} if name == "jrcxz" else None
        flags = 0x242 if name.startswith("je") or name.startswith("jne") else 0x202
        count += check_x64(build, name, code, regs, flags)
    rng = random.Random(2024)
    for trial in range(80):
        code = b""
        for _ in range(6):
            kind = rng.randrange(4)
            if kind == 0:
                code += bytes([0x48, 0x83, 0xC0 + rng.randrange(8), rng.randrange(1, 32)])
            elif kind == 1:
                code += bytes([0x48, 0x83, 0xE8 + rng.randrange(8), rng.randrange(1, 32)])
            elif kind == 2:
                code += bytes([0xB8 + rng.randrange(8)]) + struct.pack("<I", rng.getrandbits(31))
            else:
                code += b"\x90"
        count += check_x64(build, f"random{trial}", code)
    assert relocate(build, "x64", ORIGIN, bytes.fromhex("c5f877")) is not None
    assert relocate(build, "x64", ORIGIN, bytes.fromhex("c4e17977")) is None
    assert relocate(build, "x64", ORIGIN, bytes.fromhex("ebfe")) is None
    return count


def main():
    build = sys.argv[1] if len(sys.argv) > 1 else "build-host"
    total = arm64_cases(build) + arm_cases(build) + x64_cases(build)
    print(f"relocation oracle cases={total} failures=0")


if __name__ == "__main__":
    main()
