#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOWDY_DIR="/lib/security/howdy"

sudo -v

if [ ! -f "$HOWDY_DIR/recorders/video_capture.py.bak" ]; then
    sudo cp "$HOWDY_DIR/recorders/video_capture.py" "$HOWDY_DIR/recorders/video_capture.py.bak"
fi
if [ ! -f "$HOWDY_DIR/config.ini.bak" ]; then
    sudo cp "$HOWDY_DIR/config.ini" "$HOWDY_DIR/config.ini.bak"
fi

sudo cp "$ROOT/howdy/gc1029_ir_reader.py" "$HOWDY_DIR/recorders/gc1029_ir_reader.py"

sudo python3 - <<'PY'
# 1. Patch video_capture.py to recognize recording_plugin = gc1029_ir
vc_path = "/lib/security/howdy/recorders/video_capture.py"
vc = open(vc_path, "r", encoding="utf-8").read()
if "gc1029_ir" not in vc:
    needle = '\t\telif self.config.get("video", "recording_plugin") == "pyv4l2":'
    add = (
        '\t\telif self.config.get("video", "recording_plugin") == "gc1029_ir":\n'
        '\t\t\tfrom recorders.gc1029_ir_reader import gc1029_ir_reader\n'
        '\t\t\tself.internal = gc1029_ir_reader(\n'
        '\t\t\t\tself.config.get("video", "device_path"),\n'
        '\t\t\t\tself.config.get("video", "device_format")\n'
        '\t\t\t)\n\n'
    )
    assert needle in vc, "Unexpected video_capture.py layout"
    vc = vc.replace(needle, add + needle, 1)
    open(vc_path, "w", encoding="utf-8").write(vc)
    print("Patched video_capture.py")
else:
    print("video_capture.py already patched")

# 2. Update config.ini
import configparser
cfg_path = "/lib/security/howdy/config.ini"
cfg = configparser.ConfigParser()
cfg.read(cfg_path)
cfg.set("video", "device_path", "/dev/video32")
cfg.set("video", "recording_plugin", "gc1029_ir")
with open(cfg_path, "w", encoding="utf-8") as f:
    cfg.write(f)
print("Updated config.ini -> device_path=/dev/video32, recording_plugin=gc1029_ir")
PY

echo ""
echo "=== DONE! Next steps ==="
echo "1. Add your face:  sudo howdy add"
echo "2. Test recognition: sudo howdy test"
echo "(Backups saved as *.bak in /lib/security/howdy/)"
