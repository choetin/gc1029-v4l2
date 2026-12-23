#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
"""Minimal AW3644 (ACPI AWDZ3644) IR LED helper over /dev/i2c-4."""
import fcntl
import os
import sys

I2C_DEV = "/dev/i2c-4"
I2C_ADDR = 0x63
I2C_SLAVE = 0x0703

REG_CHIP_ID = 0x00
REG_ENABLE = 0x01
REG_IVFM = 0x02
REG_LED1_FLASH = 0x03
REG_LED2_FLASH = 0x04
REG_LED1_TORCH = 0x05
REG_LED2_TORCH = 0x06
REG_BOOST = 0x07
REG_TIMING = 0x08
REG_DEVICE_ID = 0x0C


def open_i2c():
    fd = os.open(I2C_DEV, os.O_RDWR)
    fcntl.ioctl(fd, I2C_SLAVE, I2C_ADDR)
    return fd


def read_reg(fd, reg):
    os.write(fd, bytes([reg]))
    return os.read(fd, 1)[0]


def write_reg(fd, reg, val):
    os.write(fd, bytes([reg, val & 0xFF]))


def cmd_probe(fd):
    print(f"Probing AW3644 on {I2C_DEV} addr 0x{I2C_ADDR:02x}:")
    for r in range(0x0E):
        try:
            v = read_reg(fd, r)
            print(f"  reg 0x{r:02x} = 0x{v:02x}")
        except OSError as e:
            print(f"  reg 0x{r:02x} = ERROR ({e})")


def cmd_torch(fd, level, ch):
    level = max(0, min(0x7F, level))
    # Safety check: verify chip ID before writing
    cid = read_reg(fd, REG_CHIP_ID)
    if cid != 0x36:
        print(f"Refusing to write: unexpected Chip ID 0x{cid:02x} (expected 0x36)", file=sys.stderr)
        sys.exit(1)
    # Bit 7 = TX_EN (0 for software control), bits[3:2]=10 (Torch), bits[1:0]=channel mask
    en_bits = 0x08  # Torch mode
    if ch in ("1", "both"):
        write_reg(fd, REG_LED1_TORCH, level)
        en_bits |= 0x01
    if ch in ("2", "both"):
        write_reg(fd, REG_LED2_TORCH, level)
        en_bits |= 0x02
    write_reg(fd, REG_ENABLE, en_bits)
    print(f"AW3644 torch ON (level={level}, ch={ch}, enable=0x{en_bits:02x})")


def cmd_flash(fd, level, ch):
    level = max(0, min(0x7F, level))
    cid = read_reg(fd, REG_CHIP_ID)
    if cid != 0x36:
        print(f"Refusing to write: unexpected Chip ID 0x{cid:02x} (expected 0x36)", file=sys.stderr)
        sys.exit(1)
    # Set short hardware timeout (0x08 lower bits = 0x07 -> ~400ms safety limit)
    write_reg(fd, REG_TIMING, 0x17)
    en_bits = 0x0C  # Flash mode (bits[3:2]=11)
    if ch in ("1", "both"):
        write_reg(fd, REG_LED1_FLASH, level)
        en_bits |= 0x01
    if ch in ("2", "both"):
        write_reg(fd, REG_LED2_FLASH, level)
        en_bits |= 0x02
    write_reg(fd, REG_ENABLE, en_bits)
    print(f"AW3644 flash ON (level={level}, ch={ch}, enable=0x{en_bits:02x})")


def cmd_irmode(fd, level, ch):
    level = max(0, min(0x7F, level))
    cid = read_reg(fd, REG_CHIP_ID)
    if cid != 0x36:
        print(f"Refusing to write: unexpected Chip ID 0x{cid:02x} (expected 0x36)", file=sys.stderr)
        sys.exit(1)
    # Set short hardware timeout (0x17 ~= 400ms safety limit)
    write_reg(fd, REG_TIMING, 0x17)
    en_bits = 0x04  # IR Drive mode (bits[3:2]=01)
    if ch in ("1", "both"):
        write_reg(fd, REG_LED1_FLASH, level)
        en_bits |= 0x01
    if ch in ("2", "both"):
        write_reg(fd, REG_LED2_FLASH, level)
        en_bits |= 0x02
    write_reg(fd, REG_ENABLE, en_bits)
    print(f"AW3644 IR mode ON (level={level}, ch={ch}, enable=0x{en_bits:02x})")


def cmd_off(fd):
    write_reg(fd, REG_ENABLE, 0x00)
    print("AW3644 OFF (enable=0x00)")


def main():
    if len(sys.argv) < 2:
        print("Usage: aw3644-ir-led.py probe | torch [level=27] [1|2|both] | off")
        sys.exit(1)
    cmd = sys.argv[1]
    fd = open_i2c()
    try:
        if cmd == "probe":
            cmd_probe(fd)
        elif cmd == "torch":
            level = int(sys.argv[2]) if len(sys.argv) >= 3 else 27
            ch = sys.argv[3] if len(sys.argv) >= 4 else "1"
            cmd_torch(fd, level, ch)
        elif cmd == "flash":
            level = int(sys.argv[2]) if len(sys.argv) >= 3 else 27
            ch = sys.argv[3] if len(sys.argv) >= 4 else "1"
            cmd_flash(fd, level, ch)
        elif cmd == "irmode":
            level = int(sys.argv[2]) if len(sys.argv) >= 3 else 27
            ch = sys.argv[3] if len(sys.argv) >= 4 else "both"
            cmd_irmode(fd, level, ch)
        elif cmd == "off":
            cmd_off(fd)
        else:
            print(f"Unknown command: {cmd}", file=sys.stderr)
            sys.exit(1)
    finally:
        os.close(fd)


if __name__ == "__main__":
    main()
