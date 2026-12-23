# Huawei MateBook X Pro 2024（VGHH-XX）红外摄像头（GC1029）Linux 驱动移植与 Howdy 人脸解锁

**简体中文** | [English](README_EN.md)

本项目为 **Huawei MateBook X Pro 2024（`VGHH-XX` / Intel Meteor Lake IPU6）** 上的 **GalaxyCore GC1029 红外（Windows Hello）摄像头**、**INT3472 共享 GPIO 供电** 及 **Awinic AW3644 双路红外补光灯** 提供了完整的 Linux 移植方案，并打通了 **Howdy 2.6.1**（`sudo` 与 GDM 锁屏人脸解锁）。

已在 **Ubuntu（Linux `7.0.0-48-generic`）** 上实机验证通过：
- **可见光摄像头** `gc2607`（`5-0037`，`1920×1080@30fps`）：`gnome-snapshot` 正常；
- **红外摄像头** `gc1029`（`4-0010`，`1280×720@29.54fps`，`ID 0x1029`）：正立、无条纹/花屏，真实出帧；
- **双路红外补光灯** `AW3644`（`i2c-4` `0x63`）：推流后常亮 Torch 模式，零故障，退出自动熄灭；
- **Howdy 人脸解锁**：`sudo howdy add` / `sudo howdy test` / `sudo` / 锁屏界面解锁均正常。

---

## 1. 目录结构

```text
gc1029-v4l2/
├── gc1029.c                       # GC1029 V4L2 subdev 驱动源码（内核 7.0 + v4l2-cci）
├── Makefile                       # 驱动编译（自动识别 GCC / Clang LLVM=1）
├── dkms.conf                      # gc1029/0.1.0 DKMS 配置
├── int3472-discrete/              # 补丁版 intel_skl_int3472_discrete（基于 Linux v7.0）
│   ├── discrete.c                 # 共享 avdd/privacy-led -EBUSY 处理 + 避免自引用重复注册
│   ├── discrete_quirks.c          # 添加 HUAWEI/VGHH-XX avdd_second_sensor quirk
│   ├── clk_and_regulator.c
│   ├── led.c
│   ├── Makefile
│   └── dkms.conf                  # intel-skl-int3472-discrete-vghh/0.1.0
├── ipu-bridge-gcti1029/           # 补丁版 ipu-bridge（基于本地 ipu-bridge-gc2607-0.1.0）
│   ├── ipu-bridge.c               # 在保留 GCTI2607 基础上新增 GCTI1029 (1 lane, 211.2 MHz)
│   ├── Makefile
│   └── dkms.conf                  # ipu-bridge-gc2607/0.2.0
├── ipu-bridge-gcti1029.patch      # ipu-bridge.c 最小补丁
├── howdy/
│   └── gc1029_ir_reader.py        # Howdy 专用录制插件（含 AW3644 联动控制）
├── tools/
│   ├── win_gc1029_regs.txt        # 从 Windows gc1029.sys 提取的完整寄存器表
│   ├── check-acpi-gcti1029.sh     # 导出并反编译本机 DSDT/SSDT
│   ├── dump-gnvs-cameras.py       # 只读解析 GNVS 运行时摄像头与 GPIO 参数
│   ├── test-load-gc1029.sh        # 临时热加载测试脚本（不改系统/DKMS）
│   ├── install-dkms.sh            # DKMS 安装 + depmod + update-initramfs
│   ├── uninstall-dkms.sh          # 一键回滚（恢复 ipu-bridge-gc2607/0.1.0）
│   ├── aw3644-ir-led.py           # AW3644 I2C 探测与 Torch/Flash/IR 模式控制工具
│   ├── test-ir-with-led.sh        # 联动补光灯抓帧并生成 PNG 验证脚本
│   └── install-howdy-gc1029.sh    # 安装 Howdy 插件并更新 config.ini
├── win_driver/                    # 从双系统 Windows 11 分区提取的原始驱动参考文件
│   ├── gc1029.inf
│   ├── gc1029.sys
│   ├── gc1029_gc1029_MTL.aiqb
│   ├── gc1029_gc1029_MTL.cpf
│   └── graph_settings_gc1029_gc1029_MTL.xml
└── acpi/                          # 本机导出的 DSDT/SSDT 与反编译结果
```

---

## 2. 硬件拓扑与 ACPI/GNVS 实测参数

通过导出 `DSDT.dat`（反编译为 `DSDT.dsl`）并用 `tools/dump-gnvs-cameras.py` 只读读取 BIOS 填充的内存区域 `GNVS`（`0x63b27018`, size `0xd8e`），确认了双摄与补光灯的完整硬件映射：

| 项目 | 可见光摄像头 (`LNK0` / `DSC0`) | 红外摄像头 (`LNK1` / `DSC1`) |
| --- | --- | --- |
| **ACPI 传感器节点** | `GCTI2607:00`（`\_SB_.PC00.LNK0`, `uid=0`） | `GCTI1029:00`（`\_SB_.PC00.LNK1`, `uid=1`） |
| **配对 INT3472** | `INT3472:01`（`\_SB_.PC00.DSC0`） | `INT3472:02`（`\_SB_.PC00.DSC1`） |
| **I2C 总线 / 地址** | `i2c-5` / `0x37`（`L0BS=5, L0A0=0x37`） | **`i2c-4` / `0x10`**（`L1BS=4, L1A0=0x10`） |
| **MIPI CSI-2 端口** | `Intel IPU6 CSI2 0` → `Capture 0` (`/dev/video0`) | `Intel IPU6 CSI2 4` → `Capture 32` (`/dev/video32`) |
| **MIPI Lane 数** | `2` lanes（`L0NL=2`） | **`1` lane**（`L1NL=1`） |
| **`reset` GPIO** | `grp=2 pad=12 func=0` (`gpio-76`) | **`grp=1 pad=23 func=0`**（独有，`gpio-215`） |
| **`avdd` GPIO** | `grp=1 pad=22 func=11` (`gpio-214`) | **`grp=1 pad=22 func=11` (`gpio-214`) ← 共享** |
| **`privacy-led` GPIO** | `grp=1 pad=6 func=13` (`gpio-198`) | **`grp=1 pad=6 func=13` (`gpio-198`) ← 共享** |

同时在 `i2c-4` 上枚举出的红外补光灯：
- **ACPI 节点**：`AWDZ3644:00`（`\_SB_.PC00.FLM1`, `uid=1`, `status=15`）
- **芯片型号**：Awinic **AW3644** 双通道 1.5A LED 闪光/补光灯驱动（7-bit I2C 地址 **`0x63`**）

> 注：ACPI 中还有 `OVTI01AS:00`、`OVTI13B1:00` 两个节点，其 `status=0`（BIOS 禁用的模板占位），并非本机实际焊接器件。

---

## 3. Windows 驱动逆向与参数提取

### 3.1 文件提取与避坑
原始驱动位于 Windows 11 分区：
`Windows/System32/DriverStore/FileRepository/gc1029.inf_amd64_951f06a029266583/`
包含 `gc1029.inf`（UTF-16LE，版本 `64.22000.0.6`）、`gc1029.sys`、`graph_settings_gc1029_gc1029_MTL.xml`、`gc1029_gc1029_MTL.aiqb`、`gc1029_gc1029_MTL.cpf`。

> **避坑记录（`ntfs3`）**：Linux `7.0` 下的 `ntfs3` 挂载使用 `cp` 拷贝部分文件时曾读出全零，改用 Python `open().read()` / `write()` 拷贝并校验 SHA256 与魔数（`MZ` / `CPFF` / `<?xml`）后正常。

### 3.2 核心硬件参数（来自 `gc1029.sys` 与 XML）
| 参数 | 数值 / 寄存器 | 来源 |
| --- | --- | --- |
| 芯片 ID | `0x1029`（`0x03f0 << 8 \| 0x03f1`） | `gc1029.sys` `VA 0x09763..0x09802` |
| 分辨率 / 帧率 | `1280×720 @ 30 fps` | `graph_settings` XML + `VA 0x26fd0` |
| 格式 / Bayer 序 | `SGRBG10_1X10`（`GRBG`, `bpp=10`, `sensor_type="IR"`） | `graph_settings` XML |
| HTS / VTS | `2346` (`0x092a`, `0x0605/0x0606=0x0495 × 2`) / `750` (`0x02ee`, `0x0641/0x0642`) | `VA 0x26fd0` & 初始化表 |
| 像素时钟 | `52,800,000 Hz`（`52.8M / (2346×750) = 30.0085 fps`） | `VA 0x26fd0` |
| MIPI 数据率 / `link_freq` | `422.4 Mbps/lane` → **`211,200,000 Hz`**（DDR） | `VA 0x26fd0` |
| 软复位 | `0x03fe = 0x80` + `1 ms` 延时 | `VA 0x23670` |
| 关流 / 开流 | `0x0203 = 0xca` / `0x0203 = 0xce` | `VA 0x23630` / `VA 0x23650` |
| VTS 控制 | `0x0641`（高）, `0x0642`（低），约束 `VTS >= exp + 16` | `VA 0x0b1b5..0x0b20a` |
| 曝光控制 | `0x0603`（高）, `0x0604`（低），上限 `0x3fef` | `VA 0x0b1b0..0x0b257` |
| 模拟增益（17 档 LUT） | `0x40..0x400`（`1/64` 单位），写 `0x00d0`, `0x0d02`, `0x0d03` | `VA 0x27000` / `0x27040` / `0x0b260..0x0b32e` |
| 精细数字增益 | `fine = (gain << 6) / lut.code`，写 `0x00b1` `(fine>>6)&0xf`, `0x00b2` `(fine&0x3f)<<2` | `VA 0x0b33c..0x0b379` |
| 默认 IR 补光强度 | `IRFlashLedIntensity = 27` | `gc1029.inf` |

> **寄存器笔误修正**：`gc1029.sys` 初始化表 `VA 0x237d0` 中有一条 `0xd013 = 0x00`，其前后分别是 `0x0d12` 与 `0x0d14`，明显是 Intel 参考表的笔误，`gc1029.c` 中已修正为 `0x0d13 = 0x00`。

---

## 4. 驱动设计与内核补丁

### 4.1 `gc1029.c`（V4L2 Subdev 传感器驱动）
仿照本机已工作的 `gc2607` 驱动架构，适配 Linux `7.0`：
- 使用 `devm_cci_regmap_init_i2c(client, 16)`（16-bit 寄存器地址、8-bit 值）与 `cci_multi_reg_write()` 批量写入初始化表（在 `0x0a5a=0x80` 后按原表保留 `10 ms` 延时）。
- `gc1029_power_on()` / `gc1029_power_off()` 通过 `regulator_bulk_*`、`clk_prepare_enable()` 与可选 `reset`/`powerdown` GPIO 管理上电时序；采用 `pm_runtime` 按需上下电。
- `gc1029_init_controls()` 暴露 `V4L2_CID_PIXEL_RATE`（`52.8 MHz`）、`V4L2_CID_LINK_FREQ`（`211.2 MHz`）、`V4L2_CID_HBLANK`（只读 `1066`）、`V4L2_CID_VBLANK`（动态调整 `VTS`）、`V4L2_CID_EXPOSURE`（范围随 `VBLANK` 联动，保持 `exp <= VTS - 16`）、`V4L2_CID_ANALOGUE_GAIN`（`64..1024`，`1/64` 单位）。
- `gc1029_write_gain()` 完整复刻 Windows 驱动的 17 档模拟增益 LUT（`0x00d0`/`0x0d02`/`0x0d03`）+ 精细数字增益（`0x00b1`/`0x00b2`）。
- 导出 `MODULE_DEVICE_TABLE(acpi, gc1029_acpi_ids)` 匹配 `GCTI1029`。

### 4.2 `int3472-discrete` 补丁（解决双摄共享 GPIO `-EBUSY`）
本机未打补丁前，开机报错：
```text
int3472-discrete INT3472:02: error -EBUSY: Failed to get GPIO
```
根因是 `INT3472:02`（`GCTI1029:00`）与 `INT3472:01`（`GCTI2607:00`）共用了 `avdd` (`gpio-214`) 和 `privacy-led` (`gpio-198`)，且因为 `LNK1` 的 `_DEP` 依赖 `DSC1`，`INT3472:02` probe 失败导致 Linux 根本没有把 `GCTI1029:00` 和 `AWDZ3644:00` 枚举到 `i2c-4`。

基于 Linux `v7.0` 原生源码做了两处最小改动：
1. **`discrete_quirks.c`**：使用主线已有的 `avdd_second_sensor` 机制，为 `HUAWEI` / `VGHH-XX` 添加：
   ```c
   static const struct int3472_discrete_quirks huawei_vghh_xx_quirks = {
       .avdd_second_sensor = "i2c-GCTI1029:00",
   };
   ```
   使 `INT3472:01` 的 `avdd` regulator 同时合法地供给两路传感器（带内核引用计数）。
2. **`discrete.c`**：
   - 仅当 `sensor_name != avdd_second_sensor` 时才设置 `second_sensor`（防止 `INT3472:02` 先 probe 时给自己重复注册两次 `avdd` supply 触发 `-EBUSY`）；
   - 当共享的 `avdd` / `privacy-led` GPIO 申请返回 `-EBUSY`（或 `avdd` regulator 注册返回 `-EBUSY`）时，打印 `dev_info` 并优雅跳过，让 `INT3472:02` 继续注册独有的 `reset` GPIO (`gpio-215`) 与 `_DSM` 时钟，并调用 `acpi_dev_clear_dependencies()` 解锁 `i2c-4` 枚举。

### 4.3 `ipu-bridge` 补丁
在本地已有的 `ipu-bridge-gc2607-0.1.0` 基础上追加一行（升级为 `0.2.0`）：
```c
/* GalaxyCore GC1029 (IR / Windows Hello) */
IPU_SENSOR_CONFIG("GCTI1029", 1, 211200000),
```

---

## 5. 编译、验证与 DKMS 部署

### 5.1 单独编译（验证用）
```bash
make                                       # 生成 gc1029.ko
make -C int3472-discrete                   # 生成 intel_skl_int3472_discrete.ko
make -C ipu-bridge-gcti1029                # 生成 ipu-bridge.ko
```

### 5.2 DKMS 正式安装（推荐）
```bash
./tools/install-dkms.sh
sudo reboot
```
脚本会将三个模块以 DKMS 方式安装至 `/lib/modules/$(uname -r)/updates/dkms/`（同时保留原 `/usr/src/ipu-bridge-gc2607-0.1.0` 源码目录），执行 `depmod -a` 与 `update-initramfs -u`。

重启后验证：
```bash
sudo dmesg | grep -iE 'int3472|ipu6|gc2607|gc1029|GCTI'
for sd in /sys/class/video4linux/v4l-subdev*; do echo "$(basename "$sd"): $(cat "$sd/name")"; done
```
期望看到：
- `Connected 2 cameras`（`GCTI2607:00` 与 `GCTI1029:00`）
- `INT3472:02: Shared avdd/privacy-led GPIO ... skipping`
- `Detected GalaxyCore GC1029 IR sensor (ID 0x1029)`
- `v4l-subdev6: gc1029 4-0010`、`v4l-subdev7: gc2607 5-0037`

### 5.3 一键回滚
```bash
./tools/uninstall-dkms.sh
sudo reboot
```

### 5.4 手动验证 GC1029 原始抓帧
```bash
media-ctl -d /dev/media0 -l '"Intel IPU6 CSI2 4":1 -> "Intel IPU6 ISYS Capture 32":0[1]'
media-ctl -d /dev/media0 --set-v4l2 '"gc1029 4-0010":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":0[fmt:SGRBG10_1X10/1280x720]'
media-ctl -d /dev/media0 --set-v4l2 '"Intel IPU6 CSI2 4":1[fmt:SGRBG10_1X10/1280x720]'
v4l2-ctl -d /dev/video32 --set-fmt-video=width=1280,height=720,pixelformat=BA10
v4l2-ctl -d /dev/video32 --stream-mmap --stream-count=90 --stream-to=/dev/null
```
实测稳定 **`29.54 fps`**，10-bit 黑电平约 `61~64`，画面**正立**（无需像 `gc2607` 一样 `rotate-180`）。

---

## 6. AW3644 红外补光灯控制

`AW3644` 挂在 `/dev/i2c-4` 地址 `0x63`，实测寄存器与官方手册完全一致：
- `0x00`：Chip ID = `0x36`
- `0x0c`：Device ID = `0x02`
- `0x01`：Enable（`bits[3:2]`：`00`=Standby, `01`=IR Drive, `10`=Torch, `11`=Flash；`bit1`=LED2, `bit0`=LED1）
- `0x03`/`0x04`：LED1/LED2 Flash 亮度（`0..127`）
- `0x05`/`0x06`：LED1/LED2 Torch 亮度（`0..127`）
- `0x0a`/`0x0b`：故障标志位（正常均为 `0x00`）

> **关键时序坑**：如果先开 `AW3644` 再启动 `v4l2-ctl` 推流，`gc1029` 上电/复位过程会把 `AW3644` 的 `reg 0x01` 重置回默认值 `0x80`（关闭）！**必须先开始推流，再开启 `AW3644` Torch 模式**（`0x01 = 0x0b`，双通道，亮度建议 `40`），采集结束后写 `0x01 = 0x00` 关闭。

测试脚本：
```bash
./tools/test-ir-with-led.sh 40 both torch
```

---

## 7. Howdy 2.6.1 人脸识别与锁屏解锁部署

本机已安装 `howdy 2.6.1`（`/lib/security/howdy/`）。

### 7.1 安装 `gc1029_ir` 录制插件
[howdy/gc1029_ir_reader.py](howdy/gc1029_ir_reader.py) 实现了 Howdy 所需的 `grab()` / `read()` / `release()` 接口：
- 自动配置 `media-ctl` 管线与 `gc1029` 参数（`exposure=500, analogue_gain=128`）；
- **先启动 `v4l2-ctl --stream-mmap --stream-to=-` 推流，再打开 `AW3644` 双灯（Torch, `level=40`）**；
- 跳过 6 帧预热帧，将 10-bit RAW（`BA10`）做分位数拉伸转为 8-bit 灰度 BGR 图像供 `dlib` 识别；
- 在 `release()` / `atexit` / `__del__` 中强制关闭 `AW3644`（`0x01 = 0x00`）。

安装命令（会自动备份原文件为 `*.bak`）：
```bash
./tools/install-howdy-gc1029.sh
```

### 7.2 解决 Ubuntu 26.04 上的三个 Howdy 兼容性坑
1. **系统 Python 与 Conda 环境不一致**：`sudo howdy` 使用 `/usr/bin/python3`（3.14），需把 `dlib` 装到系统 Python：
   ```bash
   sudo /usr/bin/python3 -m pip install --break-system-packages dlib
   ```
2. **模型文件未解压**：确保 `/usr/lib/security/howdy/dlib-data/dlib_face_recognition_resnet_model_v1.dat` 已解压：
   ```bash
   sudo bzip2 -dk /usr/lib/security/howdy/dlib-data/dlib_face_recognition_resnet_model_v1.dat.bz2
   ```
3. **`howdy test` 插件白名单**：放行 `gc1029_ir`：
   ```bash
   sudo sed -i 's/!= "opencv":/not in ("opencv", "gc1029_ir"):/' /usr/lib/security/howdy/cli/test.py
   ```
4. **PAM Python 3 兼容**：Ubuntu 26.04 的 `pam_python.so` 使用 Python 3，而 `howdy 2.6.1` 的 `pam.py` 仍使用 Python 2 的 `ConfigParser`：
   ```bash
   sudo cp /lib/security/howdy/pam.py /lib/security/howdy/pam.py.bak
   sudo sed -i 's/import ConfigParser/import configparser/; s/ConfigParser\.ConfigParser()/configparser.ConfigParser()/' /lib/security/howdy/pam.py
   ```

### 7.3 录入、测试与启用 PAM
```bash
sudo howdy add          # 录入人脸模型
sudo howdy test         # 实时红外预览与人脸锁定测试
sudo pam-auth-update    # 勾选 Howdy（可与 fprintd 指纹并存）
```
启用后建议先保留一个备用终端测试 `sudo -k whoami`，确认秒过再锁屏测试。

---

## 8. 附：可见光相机 `gnome-snapshot` 提示找不到相机

重启后若 `gnome-snapshot` 找不到 `GC2607 Virtual Camera`，通常是因为 WirePlumber 在 `v4l2-relayd` 就绪前扫描 `/dev/video60`，只看到了 `:video_output:` 能力，未暴露 PipeWire `Video/Source` 节点。重启 WirePlumber 即可立即恢复：
```bash
systemctl --user restart wireplumber
```

---

## 9. 许可证

Copyright (C) 2026 divilis `<choetin@gmail.com>`

本项目以 **GNU General Public License v3.0（GPLv3）** 发布，详见 [LICENSE](LICENSE)。
其中 `int3472-discrete/` 与 `ipu-bridge-gcti1029/` 目录下基于 Linux 内核原始文件修改的文件保留其原有 `SPDX-License-Identifier` 声明（与 GPLv3 兼容性说明请参考对应源码文件头）。
