#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
# Temporary hot-reload test for GC1029 IR camera (does NOT install/modify DKMS).
# Reverts completely on reboot.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

echo "=== [1/4] Checking built modules ==="
for m in \
  "$ROOT/int3472-discrete/intel_skl_int3472_discrete.ko" \
  "$ROOT/ipu-bridge-gcti1029/ipu-bridge.ko" \
  "$ROOT/gc1029.ko"; do
    test -f "$m" || { echo "Missing $m"; exit 1; }
    echo "  OK: $m"
done

echo "=== [2/4] Unloading camera / int3472 stack ==="
sudo -v
for mod in gc1029 gc2607 intel_ipu6_psys intel_ipu6_isys intel_ipu6 ipu_bridge intel_skl_int3472_discrete; do
    if lsmod | awk '{print $1}' | grep -qx "$mod"; then
        echo "  rmmod $mod"
        sudo rmmod "$mod"
    fi
done

echo "=== [3/4] Loading patched modules (reboot restores defaults) ==="
sudo insmod "$ROOT/int3472-discrete/intel_skl_int3472_discrete.ko"
sudo insmod "$ROOT/ipu-bridge-gcti1029/ipu-bridge.ko"
sudo modprobe -a intel_ipu6 intel_ipu6_isys
sudo modprobe gc2607
sudo insmod "$ROOT/gc1029.ko"

sleep 2

echo "=== [4/4] Status ==="
echo "--- i2c-4 & i2c-5 ---"
ls -la /sys/bus/i2c/devices/i2c-4/ /sys/bus/i2c/devices/i2c-5/ 2>/dev/null | grep -E 'i2c-|GCTI' || true
echo "--- v4l-subdev ---"
for sd in /sys/class/video4linux/v4l-subdev*; do
    [ -e "$sd" ] && echo "$(basename "$sd"): $(cat "$sd/name" 2>/dev/null)"
done
echo "--- recent kernel log ---"
sudo dmesg | grep -iE 'int3472|ipu6|ipu_bridge|gc2607|gc1029|GCTI' | tail -n 35
