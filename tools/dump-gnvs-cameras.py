#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
"""Read-only dump of camera/INT3472 GNVS fields from DSDT.dsl + /dev/mem."""
import mmap
import os
import re
import struct
import sys

DSL_PATH = os.path.join(os.path.dirname(__file__), "..", "acpi", "DSDT.dsl")


def parse_gnvs(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.readlines()

    gnvs_addr = None
    gnvs_size = None
    in_field = False
    bit_off = 0
    fields = {}

    for line in lines:
        m = re.search(r"OperationRegion \(GNVS, SystemMemory, (0x[0-9A-Fa-f]+), (0x[0-9A-Fa-f]+)\)", line)
        if m:
            gnvs_addr = int(m.group(1), 16)
            gnvs_size = int(m.group(2), 16)
            continue
        if gnvs_addr is not None and "Field (GNVS," in line:
            in_field = True
            continue
        if in_field:
            if line.strip() == "}":
                break
            m_off = re.search(r"Offset \((0x[0-9A-Fa-f]+|\d+)\)", line)
            if m_off:
                bit_off = int(m_off.group(1), 0) * 8
                continue
            m_f = re.match(r"\s*([A-Z0-9_]+)?\s*,\s*(\d+)\s*,?", line)
            if m_f:
                name, bits = m_f.group(1), int(m_f.group(2))
                if name:
                    fields[name] = (bit_off, bits)
                bit_off += bits
    return gnvs_addr, gnvs_size, fields


def read_field(buf, bit_off, bits):
    byte_off = bit_off // 8
    nbytes = (bits + 7) // 8
    val = int.from_bytes(buf[byte_off : byte_off + nbytes], "little")
    val >>= (bit_off % 8)
    val &= (1 << bits) - 1
    return val


def main():
    addr, size, fields = parse_gnvs(DSL_PATH)
    if addr is None:
        print("Failed to locate GNVS in DSDT.dsl", file=sys.stderr)
        sys.exit(1)
    print(f"GNVS @ 0x{addr:x}, size=0x{size:x} ({len(fields)} fields)")

    page = mmap.PAGESIZE
    base = addr & ~(page - 1)
    off = addr - base
    map_len = ((off + size) + page - 1) & ~(page - 1)

    with open("/dev/mem", "rb") as f:
        with mmap.mmap(f.fileno(), map_len, mmap.MAP_SHARED, mmap.PROT_READ, offset=base) as mm:
            buf = mm[off : off + size]

    def g(name):
        if name not in fields:
            return None
        return read_field(buf, *fields[name])

    for i in (0, 1):
        print(f"\n=== LINK {i} (LNK{i}) ===")
        print(f"  L{i}EN={g(f'L{i}EN')}  L{i}DI={g(f'L{i}DI')}  L{i}BS(i2c_bus)={g(f'L{i}BS')}  L{i}NL(lanes)={g(f'L{i}NL')}  L{i}CL={g(f'L{i}CL')}")
        print(f"  L{i}A0={hex(g(f'L{i}A0')) if g(f'L{i}A0') is not None else None}  L{i}A1={hex(g(f'L{i}A1')) if g(f'L{i}A1') is not None else None}")
        print(f"  L{i}DB={g(f'L{i}DB')}  L{i}AB={hex(g(f'L{i}AB')) if g(f'L{i}AB') is not None else None}")
        print(f"  C{i}GP={g(f'C{i}GP')}  CL0{i}={g(f'CL0{i}')}")
        # Print any C{i}G*, C{i}P*, C{i}C*, C{i}F*, C{i}I*, C{i}A*
        cnt = g(f"C{i}GP") or 0
        for p in range(max(cnt, 4)):
            vals = {k: g(f"C{i}{k}{p}") for k in ("G", "P", "C", "F", "I", "A")}
            if any(v is not None for v in vals.values()):
                print(f"  DSC{i} pin{p}: grp={vals['G']} pad={vals['P']} ctrl={vals['C']} func={vals['F']} active={vals['I']} init={vals['A']}")

    print(f"\n=== EXTRA ===")
    for k in ("CVFS", "CR01", "C0CK", "C1CK"):
        if k in fields:
            print(f"  {k}={g(k)}")


if __name__ == "__main__":
    main()
