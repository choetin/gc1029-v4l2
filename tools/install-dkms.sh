#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
KVER="$(uname -r)"

echo "=== Installing GC1029 + INT3472 + ipu-bridge DKMS modules for $KVER ==="
sudo -v

# 1. Backup existing ipu-bridge-gc2607-0.1.0 if present (don't destroy it)
if [ -d /usr/src/ipu-bridge-gc2607-0.1.0 ]; then
    echo "Removing old ipu-bridge-gc2607/0.1.0 from DKMS (source kept in /usr/src/ipu-bridge-gc2607-0.1.0)"
    sudo dkms remove ipu-bridge-gc2607/0.1.0 --all || true
fi

# 2. Stage sources into /usr/src
sudo rm -rf /usr/src/intel-skl-int3472-discrete-vghh-0.1.0 \
            /usr/src/ipu-bridge-gc2607-0.2.0 \
            /usr/src/gc1029-0.1.0

sudo cp -r "$ROOT/int3472-discrete" /usr/src/intel-skl-int3472-discrete-vghh-0.1.0
sudo cp -r "$ROOT/ipu-bridge-gcti1029" /usr/src/ipu-bridge-gc2607-0.2.0
sudo mkdir -p /usr/src/gc1029-0.1.0
sudo cp "$ROOT/gc1029.c" "$ROOT/Makefile" "$ROOT/dkms.conf" /usr/src/gc1029-0.1.0/

# 3. Clean stale build artifacts in /usr/src
sudo rm -f /usr/src/intel-skl-int3472-discrete-vghh-0.1.0/*.o \
           /usr/src/intel-skl-int3472-discrete-vghh-0.1.0/*.ko \
           /usr/src/ipu-bridge-gc2607-0.2.0/*.o \
           /usr/src/ipu-bridge-gc2607-0.2.0/*.ko \
           /usr/src/gc1029-0.1.0/*.o \
           /usr/src/gc1029-0.1.0/*.ko

# 4. Build & install via DKMS
for pkg in \
    intel-skl-int3472-discrete-vghh/0.1.0 \
    ipu-bridge-gc2607/0.2.0 \
    gc1029/0.1.0; do
    echo "--- DKMS: $pkg ---"
    sudo dkms add "$pkg" || true
    sudo dkms build "$pkg" -k "$KVER"
    sudo dkms install "$pkg" -k "$KVER" --force
done

sudo depmod -a "$KVER"
sudo update-initramfs -u -k "$KVER"

echo ""
echo "=== DONE! ==="
echo "Run 'sudo reboot', then check:"
echo "  sudo dmesg | grep -iE 'int3472|ipu6|gc2607|gc1029|GCTI'"
echo "  ls -la /sys/bus/i2c/devices/i2c-4/ /sys/bus/i2c/devices/i2c-5/"
echo "  for sd in /sys/class/video4linux/v4l-subdev*; do echo \$(basename \$sd): \$(cat \$sd/name); done"
