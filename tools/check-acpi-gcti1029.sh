#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
set -euo pipefail

OUT_DIR="$(cd "$(dirname "$0")/.." && pwd)/acpi"
mkdir -p "$OUT_DIR"

echo "Dumping DSDT/SSDT to $OUT_DIR (requires sudo)..."
sudo cp /sys/firmware/acpi/tables/DSDT "$OUT_DIR/DSDT.dat"
for f in /sys/firmware/acpi/tables/SSDT*; do
    [ -e "$f" ] && sudo cp "$f" "$OUT_DIR/$(basename "$f").dat"
done
sudo chown "$USER":"$USER" "$OUT_DIR"/*.dat

if command -v iasl >/dev/null 2>&1; then
    iasl -d "$OUT_DIR/DSDT.dat"
    echo "=== LNK1 / GCTI1029 / DSC1 ==="
    grep -n -C 25 -E 'Device \(LNK1\)|Device \(DSC1\)|"GCTI1029"' "$OUT_DIR/DSDT.dsl" || true
else
    echo "iasl not installed. Install with: sudo apt install acpica-tools"
    echo "Then run: iasl -d $OUT_DIR/DSDT.dat"
fi
