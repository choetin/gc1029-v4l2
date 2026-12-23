# Huawei MateBook X Pro 2024 (VGHH-XX) IR Camera (GC1029) Linux Driver Port & Howdy Face Unlock

[简体中文](README.md) | **English**

This project provides a complete Linux porting solution for the **GalaxyCore GC1029 IR (Windows Hello) camera**, **INT3472 shared GPIO power/LED rails**, and **Awinic AW3644 dual-channel IR illuminator** on the **Huawei MateBook X Pro 2024 (`VGHH-XX` / Intel Meteor Lake IPU6)**, along with end-to-end integration for **Howdy 2.6.1** (`sudo` and GDM lock-screen facial authentication).

Verified on real hardware running **Ubuntu (Linux `7.0.0-48-generic`)**:
- **RGB camera** `gc2607` (`5-0037`, `1920×1080@30fps`): working normally in `gnome-snapshot`;
- **IR camera** `gc1029` (`4-0010`, `1280×720@29.54fps`, `ID 0x1029`): upright image, no banding/corruption, real frame capture;
- **Dual-channel IR LED driver** `AW3644` (`i2c-4` `0x63`): steady Torch mode enabled after stream start, zero faults, automatic turn-off on exit;
- **Howdy face unlock**: `sudo howdy add` / `sudo howdy test` / `sudo` / GDM lock-screen authentication all working.

---

## 1. Directory Structure

```text
gc1029-v4l2/
├── gc1029.c                       # GC1029 V4L2 subdev driver source (Linux 7.0 + v4l2-cci)
├── Makefile                       # Kernel module build (auto-detects GCC / Clang LLVM=1)
├── dkms.conf                      # gc1029/0.1.0 DKMS config
├── int3472-discrete/              # Patched intel_skl_int3472_discrete (based on Linux v7.0)
│   ├── discrete.c                 # Handle shared avdd/privacy-led -EBUSY + prevent self-duplicate supply
│   ├── discrete_quirks.c          # Add HUAWEI/VGHH-XX avdd_second_sensor quirk
│   ├── clk_and_regulator.c
│   ├── led.c
│   ├── Makefile
│   └── dkms.conf                  # intel-skl-int3472-discrete-vghh/0.1.0
├── ipu-bridge-gcti1029/           # Patched ipu-bridge (based on local ipu-bridge-gc2607-0.1.0)
│   ├── ipu-bridge.c               # Keep GCTI2607 and add GCTI1029 (1 lane, 211.2 MHz)
│   ├── Makefile
│   └── dkms.conf                  # ipu-bridge-gc2607/0.2.0
├── ipu-bridge-gcti1029.patch      # Minimal patch for ipu-bridge.c
├── howdy/
│   └── gc1029_ir_reader.py        # Custom Howdy recorder plugin (with AW3644 LED control)
├── tools/
│   ├── win_gc1029_regs.txt        # Full register table extracted from Windows gc1029.sys
│   ├── check-acpi-gcti1029.sh     # Dump and disassemble local DSDT/SSDT tables
│   ├── dump-gnvs-cameras.py       # Read-only parser for runtime GNVS camera & GPIO parameters
│   ├── test-load-gc1029.sh        # Temporary live hot-load test script (no DKMS/system changes)
│   ├── install-dkms.sh            # DKMS install + depmod + update-initramfs
│   ├── uninstall-dkms.sh          # One-click rollback (restores ipu-bridge-gc2607/0.1.0)
│   ├── aw3644-ir-led.py           # AW3644 I2C probe & Torch/Flash/IR mode control utility
│   ├── test-ir-with-led.sh        # Capture IR frames with LED on and save PNG preview
│   └── install-howdy-gc1029.sh    # Install Howdy plugin and update config.ini
├── win_driver/                    # Original Windows 11 driver reference files (untracked)
│   ├── gc1029.inf
│   ├── gc1029.sys
│   ├── gc1029_gc1029_MTL.aiqb
│   ├── gc1029_gc1029_MTL.cpf
│   └── graph_settings_gc1029_gc1029_MTL.xml
└── acpi/                          # Dumped & disassembled local DSDT/SSDT tables (untracked)
```

---

## 2. Hardware Topology & Measured ACPI/GNVS Parameters

By dumping `DSDT.dat` (disassembled to `DSDT.dsl`) and reading the BIOS-populated `GNVS` memory region (`0x63b27018`, size `0xd8e`) in read-only mode via `tools/dump-gnvs-cameras.py`, the complete mapping of both cameras and the IR LED driver was confirmed:

| Item | RGB Camera (`LNK0` / `DSC0`) | IR Camera (`LNK1` / `DSC1`) |
| --- | --- | --- |
| **ACPI Sensor Node** | `GCTI2607:00` (`\_SB_.PC00.LNK0`, `uid=0`) | `GCTI1029:00` (`\_SB_.PC00.LNK1`, `uid=1`) |
| **Paired INT3472** | `INT3472:01` (`\_SB_.PC00.DSC0`) | `INT3472:02` (`\_SB_.PC00.DSC1`) |
| **I2C Bus / Address** | `i2c-5` / `0x37` (`L0BS=5, L0A0=0x37`) | **`i2c-4` / `0x10`** (`L1BS=4, L1A0=0x10`) |
| **MIPI CSI-2 Port** | `Intel IPU6 CSI2 0` → `Capture 0` (`/dev/video0`) | `Intel IPU6 CSI2 4` → `Capture 32` (`/dev/video32`) |
| **MIPI Lanes** | `2` lanes (`L0NL=2`) | **`1` lane** (`L1NL=1`) |
| **`reset` GPIO** | `grp=2 pad=12 func=0` (`gpio-76`) | **`grp=1 pad=23 func=0`** (dedicated, `gpio-215`) |
| **`avdd` GPIO** | `grp=1 pad=22 func=11` (`gpio-214`) | **`grp=1 pad=22 func=11` (`gpio-214`) ← shared** |
| **`privacy-led` GPIO** | `grp=1 pad=6 func=13` (`gpio-198`) | **`grp=1 pad=6 func=13` (`gpio-198`) ← shared** |

IR LED illuminator enumerated on the same `i2c-4` bus:
- **ACPI Node**: `AWDZ3644:00` (`\_SB_.PC00.FLM1`, `uid=1`, `status=15`)
- **Chip**: Awinic **AW3644** dual-channel 1.5A LED flash/torch driver (7-bit I2C address **`0x63`**)

> Note: ACPI also declares `OVTI01AS:00` and `OVTI13B1:00` with `status=0` (disabled BIOS template placeholders), which are not physically populated on this laptop.

---

## 3. Windows Driver Reverse Engineering & Parameter Extraction

### 3.1 File Extraction & `ntfs3` Pitfall
The original Windows driver resides on the Windows 11 partition at:
`Windows/System32/DriverStore/FileRepository/gc1029.inf_amd64_951f06a029266583/`
containing `gc1029.inf` (UTF-16LE, version `64.22000.0.6`), `gc1029.sys`, `graph_settings_gc1029_gc1029_MTL.xml`, `gc1029_gc1029_MTL.aiqb`, and `gc1029_gc1029_MTL.cpf`.

> **`ntfs3` Pitfall Note**: Copying some files from a Linux `7.0` `ntfs3` mount using `cp` yielded all-zero bytes. Reading and writing via Python `open().read()` / `write()` and verifying SHA256 hashes and magic headers (`MZ` / `CPFF` / `<?xml`) resolved the issue cleanly.

### 3.2 Core Hardware Parameters (from `gc1029.sys` & XML)
| Parameter | Value / Registers | Source |
| --- | --- | --- |
| Chip ID | `0x1029` (`0x03f0 << 8 \| 0x03f1`) | `gc1029.sys` `VA 0x09763..0x09802` |
| Resolution / Frame Rate | `1280×720 @ 30 fps` | `graph_settings` XML + `VA 0x26fd0` |
| Format / Bayer Order | `SGRBG10_1X10` (`GRBG`, `bpp=10`, `sensor_type="IR"`) | `graph_settings` XML |
| HTS / VTS | `2346` (`0x092a`, `0x0605/0x0606=0x0495 × 2`) / `750` (`0x02ee`, `0x0641/0x0642`) | `VA 0x26fd0` & init table |
| Pixel Rate | `52,800,000 Hz` (`52.8M / (2346×750) = 30.0085 fps`) | `VA 0x26fd0` |
| MIPI Data Rate / `link_freq` | `422.4 Mbps/lane` → **`211,200,000 Hz`** (DDR) | `VA 0x26fd0` |
| Soft Reset | `0x03fe = 0x80` + `1 ms` delay | `VA 0x23670` |
| Stream OFF / ON | `0x0203 = 0xca` / `0x0203 = 0xce` | `VA 0x23630` / `VA 0x23650` |
| VTS Control | `0x0641` (high), `0x0642` (low), constraint `VTS >= exp + 16` | `VA 0x0b1b5..0x0b20a` |
| Exposure Control | `0x0603` (high), `0x0604` (low), upper limit `0x3fef` | `VA 0x0b1b0..0x0b257` |
| Analog Gain (17-entry LUT) | `0x40..0x400` (`1/64` units), writes `0x00d0`, `0x0d02`, `0x0d03` | `VA 0x27000` / `0x27040` / `0x0b260..0x0b32e` |
| Fine Digital Gain | `fine = (gain << 6) / lut.code`, writes `0x00b1` `(fine>>6)&0xf`, `0x00b2` `(fine&0x3f)<<2` | `VA 0x0b33c..0x0b379` |
| Default IR LED Intensity | `IRFlashLedIntensity = 27` | `gc1029.inf` |

> **Register Typo Fix**: The initialization table in `gc1029.sys` (`VA 0x237d0`) contains an entry `0xd013 = 0x00` flanked by `0x0d12` and `0x0d14`—an obvious typo in the Intel reference table. In `gc1029.c` this is corrected to `0x0d13 = 0x00`.

---

## 4. Driver Design & Kernel Patches

### 4.1 `gc1029.c` (V4L2 Subdev Sensor Driver)
Modeled after the working `gc2607` driver architecture and adapted for Linux `7.0`:
- Uses `devm_cci_regmap_init_i2c(client, 16)` (16-bit register address, 8-bit value) and `cci_multi_reg_write()` to write the init sequence (preserving the `10 ms` delay after `0x0a5a=0x80`).
- `gc1029_power_on()` / `gc1029_power_off()` manage power sequencing via `regulator_bulk_*`, `clk_prepare_enable()`, and optional `reset`/`powerdown` GPIOs, integrated with `pm_runtime` for on-demand power management.
- `gc1029_init_controls()` exposes `V4L2_CID_PIXEL_RATE` (`52.8 MHz`), `V4L2_CID_LINK_FREQ` (`211.2 MHz`), `V4L2_CID_HBLANK` (read-only `1066`), `V4L2_CID_VBLANK` (dynamic `VTS`), `V4L2_CID_EXPOSURE` (dynamically clamped to `exp <= VTS - 16`), and `V4L2_CID_ANALOGUE_GAIN` (`64..1024`, in `1/64` steps).
- `gc1029_write_gain()` faithfully reproduces the Windows driver's 17-entry analog gain LUT (`0x00d0`/`0x0d02`/`0x0d03`) plus fine digital gain (`0x00b1`/`0x00b2`).
- Exports `MODULE_DEVICE_TABLE(acpi, gc1029_acpi_ids)` matching `GCTI1029`.

### 4.2 `int3472-discrete` Patch (Fixing Shared GPIO `-EBUSY`)
Without this patch, boot fails with:
```text
int3472-discrete INT3472:02: error -EBUSY: Failed to get GPIO
```
The root cause is that `INT3472:02` (`GCTI1029:00`) and `INT3472:01` (`GCTI2607:00`) share both `avdd` (`gpio-214`) and `privacy-led` (`gpio-198`). Because `LNK1`'s `_DEP` depends on `DSC1`, probe failure of `INT3472:02` prevented Linux from even enumerating `GCTI1029:00` and `AWDZ3644:00` on `i2c-4`.

Two minimal changes were made on top of upstream Linux `v7.0`:
1. **`discrete_quirks.c`**: Uses the existing mainline `avdd_second_sensor` mechanism to add a quirk for `HUAWEI` / `VGHH-XX`:
   ```c
   static const struct int3472_discrete_quirks huawei_vghh_xx_quirks = {
       .avdd_second_sensor = "i2c-GCTI1029:00",
   };
   ```
   allowing `INT3472:01`'s `avdd` regulator to supply both sensors with proper kernel reference counting.
2. **`discrete.c`**:
   - Sets `second_sensor` only when `sensor_name != avdd_second_sensor` (preventing `INT3472:02` from registering duplicate `avdd` supplies for itself and hitting `-EBUSY` if it probes first);
   - When claiming a shared `avdd` / `privacy-led` GPIO (or registering the `avdd` regulator) returns `-EBUSY`, logs `dev_info` and gracefully skips it so `INT3472:02` continues registering its dedicated `reset` GPIO (`gpio-215`) and `_DSM` clock, then calls `acpi_dev_clear_dependencies()` to unblock `i2c-4` enumeration.

### 4.3 `ipu-bridge` Patch
Adds a single entry on top of the local `ipu-bridge-gc2607-0.1.0` (bumped to `0.2.0`):
```c
/* GalaxyCore GC1029 (IR / Windows Hello) */
IPU_SENSOR_CONFIG("GCTI1029", 1, 211200000),
```

---

## 5. Building, Verification & DKMS Deployment

### 5.1 Standalone Build (for Testing)
```bash
make                                       # builds gc1029.ko
make -C int3472-discrete                   # builds intel_skl_int3472_discrete.ko
make -C ipu-bridge-gcti1029                # builds ipu-bridge.ko
```

### 5.2 DKMS Installation (Recommended)
```bash
./tools/install-dkms.sh
sudo reboot
```
This script installs all three modules via DKMS into `/lib/modules/$(uname -r)/updates/dkms/` (while preserving the original `/usr/src/ipu-bridge-gc2607-0.1.0` source directory), then runs `depmod -a` and `update-initramfs -u`.

Verify after reboot:
```bash
sudo dmesg | grep -iE 'int3472|ipu6|gc2607|gc1029|GCTI'
for sd in /sys/class/video4linux/v4l-subdev*; do echo "$(basename "$sd"): $(cat "$sd/name")"; done
```
Expected output:
- `Connected 2 cameras` (`GCTI2607:00` and `GCTI1029:00`)
- `INT3472:02: Shared avdd/privacy-led GPIO ... skipping`
- `Detected GalaxyCore GC1029 IR sensor (ID 0x1029)`
- `v4l-subdev6: gc1029 4-0010` and `v4l-subdev7: gc2607 5-0037`

### 5.3 One-Click Rollback
```bash
./tools/uninstall-dkms.sh
sudo reboot
```

### 5.4 Manual Raw Frame Capture Test
```bash
media-ctl -d /dev/media0 -l '"Intel IPU6 CSI2 4":1 -> "Intel IPU6 ISYS Capture 32":0[1]'
media-ctl -d /dev/media0 --set-v4l2 '"gc1029 4-0010":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":1[fmt:SGRBG10_1X10/1280x720]'
v4l2-ctl -d /dev/video32 --set-fmt-video=width=1280,height=720,pixelformat=BA10
v4l2-ctl -d /dev/video32 --stream-mmap --stream-count=90 --stream-to=/dev/null
```
Streams steadily at **`29.54 fps`**, with a 10-bit black level around `61~64`, and the image is **upright** (no `rotate-180` needed unlike `gc2607`).

---

## 6. AW3644 IR Illuminator Control

The `AW3644` sits on `/dev/i2c-4` at address `0x63`, and its registers match the datasheet:
- `0x00`: Chip ID = `0x36`
- `0x0c`: Device ID = `0x02`
- `0x01`: Enable (`bits[3:2]`: `00`=Standby, `01`=IR Drive, `10`=Torch, `11`=Flash; `bit1`=LED2, `bit0`=LED1)
- `0x03`/`0x04`: LED1/LED2 Flash current (`0..127`)
- `0x05`/`0x06`: LED1/LED2 Torch current (`0..127`)
- `0x0a`/`0x0b`: Fault flags (normally `0x00`)

> **Critical Sequencing Gotcha**: If `AW3644` is turned on *before* starting the `v4l2-ctl` stream, powering up/resetting `gc1029` resets `AW3644` register `0x01` back to its default `0x80` (off)! **Always start streaming first, then enable `AW3644` Torch mode** (`0x01 = 0x0b`, both channels, recommended level `40`), and write `0x01 = 0x00` to turn it off when done.

Verification script:
```bash
./tools/test-ir-with-led.sh 40 both torch
```

---

## 7. Howdy 2.6.1 Face Recognition & Lock-Screen Unlock

Tested with `howdy 2.6.1` installed under `/lib/security/howdy/`.

### 7.1 Install the `gc1029_ir` Recorder Plugin
[howdy/gc1029_ir_reader.py](howdy/gc1029_ir_reader.py) implements Howdy's `grab()` / `read()` / `release()` interface:
- Automatically configures the `media-ctl` pipeline and `gc1029` controls (`exposure=500, analogue_gain=128`);
- **Starts `v4l2-ctl --stream-mmap --stream-to=-` first, then turns on both `AW3644` LEDs** (Torch, `level=40`);
- Drops 6 warm-up frames and converts 10-bit RAW (`BA10`) via percentile contrast stretching into 8-bit grayscale BGR images for `dlib`;
- Guarantees `AW3644` turn-off (`0x01 = 0x00`) in `release()` / `atexit` / `__del__`.

Install (automatically backs up modified files as `*.bak`):
```bash
./tools/install-howdy-gc1029.sh
```

### 7.2 Four Howdy Compatibility Fixes on Ubuntu 26.04
1. **System Python vs. Conda environment**: `sudo howdy` runs with `/usr/bin/python3` (3.14), so install `dlib` into system Python:
   ```bash
   sudo /usr/bin/python3 -m pip install --break-system-packages dlib
   ```
2. **Compressed model file**: Ensure `/usr/lib/security/howdy/dlib-data/dlib_face_recognition_resnet_model_v1.dat` is decompressed:
   ```bash
   sudo bzip2 -dk /usr/lib/security/howdy/dlib-data/dlib_face_recognition_resnet_model_v1.dat.bz2
   ```
3. **`howdy test` recorder allowlist**: Allow `gc1029_ir`:
   ```bash
   sudo sed -i 's/!= "opencv":/not in ("opencv", "gc1029_ir"):/' /usr/lib/security/howdy/cli/test.py
   ```
4. **PAM Python 3 compatibility**: Ubuntu 26.04's `pam_python.so` uses Python 3, whereas `howdy 2.6.1`'s `pam.py` still imports Python 2's `ConfigParser`:
   ```bash
   sudo cp /lib/security/howdy/pam.py /lib/security/howdy/pam.py.bak
   sudo sed -i 's/import ConfigParser/import configparser/; s/ConfigParser\.ConfigParser()/configparser.ConfigParser()/' /lib/security/howdy/pam.py
   ```

### 7.3 Enroll, Test & Enable PAM
```bash
sudo howdy add          # Enroll a face model
sudo howdy test         # Live IR preview & face lock-on test
sudo pam-auth-update    # Enable Howdy (coexists cleanly with fprintd fingerprint auth)
```
Keep a spare terminal open to verify `sudo -k whoami` before testing lock-screen unlock.

---

## 8. Appendix: Visible Camera Missing in `gnome-snapshot` After Reboot

If `gnome-snapshot` reports "No camera found" for `GC2607 Virtual Camera` after reboot, WirePlumber typically scanned `/dev/video60` before `v4l2-relayd` finished initializing, caching only `:video_output:` without exposing a PipeWire `Video/Source` node. Restarting WirePlumber restores it immediately:
```bash
systemctl --user restart wireplumber
```

---

## 9. License

Copyright (C) 2026 divilis `<choetin@gmail.com>`

This project is licensed under the **GNU General Public License v3.0 (GPLv3)**; see [LICENSE](LICENSE) for details.
Files modified from upstream Linux kernel sources under `int3472-discrete/` and `ipu-bridge-gcti1029/` retain their original `SPDX-License-Identifier` headers (see individual source file headers for GPLv3 compatibility notes).
