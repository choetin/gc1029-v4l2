# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
"""Howdy recording plugin for Huawei MateBook X Pro 2024 GC1029 IR + AW3644 LED."""
import atexit
import fcntl
import os
import subprocess
import time

import cv2
import numpy as np

AW3644_I2C_DEV = "/dev/i2c-4"
AW3644_I2C_ADDR = 0x63
I2C_SLAVE = 0x0703

WIDTH = 1280
HEIGHT = 720
FRAME_BYTES = WIDTH * HEIGHT * 2

MEDIA_DEV = "/dev/media0"
SENSOR_ENT = '"gc1029 4-0010"'
CSI2_ENT = '"Intel IPU6 CSI2 4"'
CAP_ENT = '"Intel IPU6 ISYS Capture 32"'
SUBDEV_NODE = "/dev/v4l-subdev6"

DEFAULT_EXPOSURE = 500
DEFAULT_GAIN = 128
DEFAULT_LED_LEVEL = 40
WARMUP_FRAMES = 6


def _aw3644_write(enable, level=None):
    fd = None
    try:
        fd = os.open(AW3644_I2C_DEV, os.O_RDWR)
        fcntl.ioctl(fd, I2C_SLAVE, AW3644_I2C_ADDR)
        os.write(fd, bytes([0x00]))
        if os.read(fd, 1)[0] != 0x36:
            return
        if level is not None:
            lvl = max(0, min(0x7F, int(level)))
            os.write(fd, bytes([0x05, lvl]))
            os.write(fd, bytes([0x06, lvl]))
        os.write(fd, bytes([0x01, enable & 0xFF]))
    except OSError:
        pass
    finally:
        if fd is not None:
            os.close(fd)


class gc1029_ir_reader:
    def __init__(self, device_path="/dev/video32", device_format="v4l2"):
        self.device_path = device_path
        self.proc = None
        self.led_on = False
        self.warmed = False
        self.released = False

        self._setup_pipeline()
        self._start_stream()
        atexit.register(self.release)

    def _setup_pipeline(self):
        cmds = [
            ["media-ctl", "-d", MEDIA_DEV, "-l", f"{CSI2_ENT}:1 -> {CAP_ENT}:0[1]"],
            ["media-ctl", "-d", MEDIA_DEV, "--set-v4l2", f"{SENSOR_ENT}:0[fmt:SGRBG10_1X10/{WIDTH}x{HEIGHT}]"],
            ["media-ctl", "-d", MEDIA_DEV, "--set-v4l2", f"{CSI2_ENT}:0[fmt:SGRBG10_1X10/{WIDTH}x{HEIGHT}]"],
            ["media-ctl", "-d", MEDIA_DEV, "--set-v4l2", f"{CSI2_ENT}:1[fmt:SGRBG10_1X10/{WIDTH}x{HEIGHT}]"],
            ["v4l2-ctl", "-d", SUBDEV_NODE, f"--set-ctrl=exposure={DEFAULT_EXPOSURE},analogue_gain={DEFAULT_GAIN}"],
            ["v4l2-ctl", "-d", self.device_path, f"--set-fmt-video=width={WIDTH},height={HEIGHT},pixelformat=BA10"],
        ]
        for cmd in cmds:
            subprocess.run(cmd, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def _start_stream(self):
        self.proc = subprocess.Popen(
            ["v4l2-ctl", "-d", self.device_path, "--stream-mmap", "--stream-to=-"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            bufsize=FRAME_BYTES,
        )

    def _read_exact(self):
        if self.proc is None or self.proc.stdout is None:
            return None
        chunks = []
        remaining = FRAME_BYTES
        while remaining > 0:
            chunk = self.proc.stdout.read(remaining)
            if not chunk:
                return None
            chunks.append(chunk)
            remaining -= len(chunk)
        return b"".join(chunks)

    def _to_bgr(self, raw):
        arr = np.frombuffer(raw, dtype=np.uint16).reshape((HEIGHT, WIDTH))
        # Black-level subtract (~64) and auto-stretch 10-bit IR for dlib
        f = arr.astype(np.float32)
        lo = float(np.percentile(f[::4, ::4], 2))
        hi = float(np.percentile(f[::4, ::4], 99.5))
        if hi - lo < 40.0:
            hi = lo + 255.0
        norm = np.clip((f - lo) * (255.0 / (hi - lo)), 0, 255).astype(np.uint8)
        return cv2.cvtColor(norm, cv2.COLOR_GRAY2BGR)

    def grab(self):
        raw = self._read_exact()
        if raw is None:
            return False
        # Turn AW3644 ON only AFTER streaming has started (avoids power-on reset)
        if not self.led_on:
            _aw3644_write(0x0B, DEFAULT_LED_LEVEL)  # Torch mode, LED1+LED2
            self.led_on = True
        return True

    def read(self):
        if not self.warmed:
            for _ in range(WARMUP_FRAMES):
                raw = self._read_exact()
                if raw is None:
                    return False, None
                if not self.led_on:
                    _aw3644_write(0x0B, DEFAULT_LED_LEVEL)
                    self.led_on = True
            self.warmed = True
            time.sleep(0.05)
        raw = self._read_exact()
        if raw is None:
            return False, None
        return True, self._to_bgr(raw)

    def get(self, prop):
        if prop == cv2.CAP_PROP_FRAME_WIDTH:
            return float(WIDTH)
        if prop == cv2.CAP_PROP_FRAME_HEIGHT:
            return float(HEIGHT)
        return 0.0

    def set(self, prop, value):
        return True

    def release(self):
        if self.released:
            return
        self.released = True
        if self.led_on:
            _aw3644_write(0x00)
            self.led_on = False
        if self.proc is not None:
            try:
                self.proc.terminate()
                self.proc.wait(timeout=2)
            except Exception:
                try:
                    self.proc.kill()
                except Exception:
                    pass
            self.proc = None

    def __del__(self):
        self.release()
