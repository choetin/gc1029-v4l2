#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LED="$ROOT/tools/aw3644-ir-led.py"
RAW="$ROOT/tools/test_frame_lit.raw"
PNG="$ROOT/tools/test_frame_lit.png"
LEVEL="${1:-27}"
CH="${2:-both}"
MODE="${3:-torch}"

sudo -v
cleanup() {
    sudo python3 "$LED" off || true
}
trap cleanup EXIT

echo "=== [1/4] Probe AW3644 ==="
sudo python3 "$LED" probe

echo "=== [2/4] Ensure media pipeline & exposure/gain ==="
media-ctl -d /dev/media0 -l '"Intel IPU6 CSI2 4":1 -> "Intel IPU6 ISYS Capture 32":0[1]'
media-ctl -d /dev/media0 --set-v4l2 '"gc1029 4-0010":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":1[fmt:SGRBG10_1X10/1280x720]'
v4l2-ctl -d /dev/v4l-subdev6 --set-ctrl=exposure=500,analogue_gain=128
v4l2-ctl -d /dev/video32 --set-fmt-video=width=1280,height=720,pixelformat=BA10

echo "=== [3/4] Start stream FIRST, then turn $MODE ON (level=$LEVEL, ch=$CH) ==="
v4l2-ctl -d /dev/video32 --stream-mmap --stream-skip=50 --stream-count=5 --stream-to="$RAW" &
CAP_PID=$!
sleep 0.5
sudo python3 "$LED" "$MODE" "$LEVEL" "$CH"
wait "$CAP_PID"
sudo python3 -c "import fcntl, os; fd=os.open('/dev/i2c-4', os.O_RDWR); fcntl.ioctl(fd, 0x0703, 0x63); print('  after stream:', ' '.join(f'0x{r:02x}=0x{(os.write(fd,bytes([r])),os.read(fd,1)[0])[1]:02x}' for r in (0x01,0x0a,0x0b))); os.close(fd)"
sudo python3 "$LED" off

echo "=== [4/4] Convert last frame to PNG ==="
python3 - <<PY
import struct, zlib
w, h = 1280, 720
data = open("$RAW", "rb").read()
vals = struct.unpack_from(f"<{w*h}H", data, len(data) - w * h * 2)
sv = sorted(vals[::16])
lo, hi = sv[int(len(sv) * 0.02)], sv[int(len(sv) * 0.995)]
if hi <= lo: hi = lo + 1
print(f"LIT stats: min={min(vals)} max={max(vals)} mean={sum(vals)/len(vals):.2f} p2={lo} p99.5={hi}")
px = [max(0, min(255, int((v - lo) * 255 / (hi - lo)))) for v in vals]
def chunk(tag, body):
    c = tag + body
    return struct.pack(">I", len(body)) + c + struct.pack(">I", zlib.crc32(c) & 0xffffffff)
rows = b"".join(b"\x00" + bytes(px[y*w:(y+1)*w]) for y in range(h))
ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b"")
open("$PNG", "wb").write(png)
print("Saved $PNG")
PY
