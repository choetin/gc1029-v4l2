#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
set -euo pipefail

KVER="$(uname -r)"
echo "=== Reverting GC1029 + INT3472 DKMS modules and restoring ipu-bridge-gc2607/0.1.0 ==="
sudo -v

for pkg in \
    gc1029/0.1.0 \
    intel-skl-int3472-discrete-vghh/0.1.0 \
    ipu-bridge-gc2607/0.2.0; do
    sudo dkms remove "$pkg" --all || true
done

if [ -d /usr/src/ipu-bridge-gc2607-0.1.0 ]; then
    sudo dkms add ipu-bridge-gc2607/0.1.0 || true
    sudo dkms build ipu-bridge-gc2607/0.1.0 -k "$KVER"
    sudo dkms install ipu-bridge-gc2607/0.1.0 -k "$KVER" --force
fi

sudo depmod -a "$KVER"
sudo update-initramfs -u -k "$KVER"
echo "Done. Reboot to complete rollback."
