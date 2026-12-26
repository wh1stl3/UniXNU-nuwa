# nuwa iOS 18.6.2 (22G100) Wave A/B 自动化量化验收报告（2026-12-27）

- 设备：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa`，SM8550 / Adreno 740，`slot b`）
- 分支：`feat/ios-18.6.2-22g100`
- 采集工具：`.cache/wave_ab_bench.py`（`NUWABIN1` CRC32 校验）

## 1. 基线（Baseline，`vendor_boot_ios18_appleid_nac3.img`）

### 1.1 开机时间（连续 2 次 `fastboot reboot` 冷启）
| 轮次 | `COM_UP` | `LOCKSCREEN_READY` |
| --- | ---: | ---: |
| Boot 1 | 25.19 s | 89.95 s |
| Boot 2 | 25.20 s | 91.95 s |
| **均值** | **25.20 s** | **90.95 s** |

### 1.2 功耗与温度（满电 100% 插 USB，`ma≈0`）
| 场景 | `ma` 均值 | `mv` 均值 | `usb_in` 备注 | `THERM` 起 → 止（cpu/gpu/ddr） | `PSCI` mode / Δatt / Δpd |
| --- | ---: | ---: | --- | --- | --- |
| 亮屏静置 60s（`bl=85→8`） | 0.0 mA | 4472.2 mV | 测尾 `4867mV / 497mA`（≈2.42W） | 72.6/64.4/65.7°C (45%/L7) → 51.0/50.3/50.1°C | `mode=1` / 191 / 191 |
| 熄屏待机 60s（`bl=0→0`） | 0.0 mA | 4475.0 mV | 同口径待下轮采样 `usb_in_ma` | 47.9/47.1/47.3°C → 44.0/44.4/43.8°C | `mode=2` / 35698 / 35662 |

### 1.3 `NUWABIN1` 六场景（CRC=True）
| 场景 | 帧数 | `avg` (FPS) | `p50` (ms) | `p95` (ms) | `p99` (ms) | `1% Low` (FPS) | `j16` | `j33` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `s1_lockscreen` | 97 | 76.60 | 9.02 | 9.14 | 230.66 | 4.34 | 2 | 2 |
| `s2_unlock` | 79 | 121.52 | 9.03 | 9.08 | 9.10 | 109.87 | 0 | 0 |
| `s3_app_launch` | 75 | 121.03 | 9.03 | 9.08 | 9.10 | 109.86 | 0 | 0 |
| `s4_multitask` | 341 | 120.51 | 9.01 | 9.21 | 9.63 | 103.81 | 0 | 0 |
| `s5_cc` | 260 | 111.85 | 9.02 | 17.65 | 18.21 | 54.90 | 16 | 0 |
| `s6_swipe10x` | 881 | 104.18 | 9.04 | 17.98 | 18.31 | 54.61 | 71 | 2 |

### 1.4 内存 / UFS / 崩溃 / 外设状态
- `MEM max=9198MB out=5102MB`、`UFS rv=345/1310`、`VB en=1 arm=0 irq=2907 sp=0 flt=0`
- `crashes=1 failed=10 total=330`：**`CRASH[0] p52 softwareupdated sig11`**（`PC=1970c8290 LR=1970cad08`）
- `GPU4 H240 Re50df7`、`GPU5 S MusicP1 x10673 c10662 f7 l6/0 g30 u0`、`SWP2 ok=2822 rej=0`
- `PANEL mode=120 peak=120Hz sw=1 te=16497->8224us dbv=8/328 rc=3`
- `WIFI st=17 mhi=21 sta=6`、`BT st=2`、`AUDIO st=60 rc=0 vol=100`、`SPK amps=3 pll=3 err=0 halo=1/10101/0/0`、`ADSP st=13`、`VPU st=6 state=2`、`HID st=5 ok=466 err=0 tf=217`、`SLEEP st=0`、`IOKIT busy=0 (quiet)`
- `BAT` 测尾：`pct=100% mv=4468 ma=-42 usb=1/4867mV icl=1500/497mA`（已自动停回 `fastboot` 保电）

---

## 2. Wave A Batch 1（`vendor_boot_ios18_wavea1.img`，SHA-256 `6aead0d3b06cbd882f54ed995f679d2cda369eb43f89152f03d22ef5a3a77665`）

### 2.1 A4 `COM3 reboot` & `reboot-fastboot` 验收（**通过**）
- 根因实证：基线 `COM3 reboot-fastboot` 回读 `SDAM find=0 apid=565 own=0 set=0 b=04 a=04`，证实正常开机 `BootLog.c` 预写了 `0x04`。
- 修复后执行 `COM3 reboot`：
  - 返回：`SDAM(norm) find=0 apid=565 own=0 set=0 b=00 a=00 -> PSCI_RESET2`
  - `[A4 FASTBOOT_CHECK_5S] (none)`（未退回 `fastboot`）
  - `[A4 AFTER_COM3_REBOOT] COM_UP=18.72s READY=87.39s`（直接回到 iOS 18.6.2 桌面，较基线 `90.95s` 快 `3.56s`）
- 测尾执行 `COM3 reboot-fastboot`：正常退回 `fastboot` 保电。

### 2.2 A3 崩溃清零压测（**通过**）
- 3 轮控制中心高频拖动亮度条 + 滑屏 + 熄屏/亮屏唤醒 + `NUWABIN1 s1..s6` 全程：
  - 压测后：**`crashes=0 failed=10 total=301`**
  - 全程收尾：**`crashes=0 failed=34 total=388`**（零 `backboardd` / `softwareupdated` 崩溃；基线为 `crashes=1` `softwareupdated sig11`）。

### 2.3 A1 Batch 1 + A2 Step 1 功耗、温度与 `NUWABIN1` 对比
- **亮屏静置 60s（`bl=8→8`）**：`THERM 58.1/56.5/56.5°C → 50.3/50.3/50.5°C`（全程 `cap=100%/L8`，较基线起点 `72.6°C cap=45%/L7` 降低 `14.5°C`），`usb=4696.4mV/1397.0mA`（`6.561W`，`ma=0` 满电），`psci_mode=1 d_att=0 d_pd=0`（待 Batch 2 复核亮屏静态进 `mode=2`）。
- **熄屏待机 60s（`bl=0→0`）**：`THERM 50.3/49.9/50.1°C → 47.9/48.3/48.1°C`，`usb=4701.5mV/1397.0mA`（`6.568W`），`psci_mode=2 d_att=34192 d_pd=34172`。
- **静置频率**：`CPUFREQ d0:1670 d1:499 d2:595`（基线测尾 `2707 / 2956 MHz`），`GPU5 f0`（基线 `f7`）。

| 场景 | 基线 `avg / 1%Low / j16 / j33` | `wavea1` `avg / 1%Low / j16 / j33` | 结论 |
| --- | ---: | ---: | --- |
| `s1_lockscreen` | 76.60 / 4.34 / 2 / 2 | **76.92 / 4.44** / 3 / 2 | 持平 |
| `s2_unlock` | 121.52 / 109.87 / 0 / 0 | 120.91 / 109.56 / 0 / 0 | 零回退 |
| `s3_app_launch` | 121.03 / 109.86 / 0 / 0 | 120.36 / 109.04 / 0 / 0 | 零回退 |
| `s4_multitask` | 120.51 / 103.81 / 0 / 0 | **121.11 / 105.22** / 0 / 0 | 略升 |
| `s5_cc` | 111.85 / 54.90 / 16 / 0 | 109.41 / 54.26 / **10** / 0 | 抖动减少 |
| `s6_swipe10x` | 104.18 / 54.61 / 71 / 2 | **105.42 / 54.70 / 48** / 3 | `j16 -32.4%` |

- **外设与健康零回归**：`VB en=1 arm=1 irq=3518 sp=0 flt=0`、`ADDN files=39 wr=0 same=39 fail=0`、`MEM max=9198MB`、`UFS rv=365/1376`、`PANEL mode=120 peak=120Hz dbv=8/328`、`ADSP st=13`、`SPK amps=3 pll=3 err=0 halo=1/10101/0/0`、`AUDIO st=60 rc=0`、`WIFI st=17 sta=1`、`BT st=2`、`HID st=5 ok=887 err=0 tf=12`、`VPU st=6 state=2`、`IOKIT busy=0 (quiet)`。

---

## 3. Wave A Batch 2 + Wave B 离线构建与单测（待 `<nuwa-serial>` 恢复 `fastboot` 后上机验收）

- **镜像产物**：`.cache/vendor_boot_ios18_waveab.img`（`100,663,296 B` / `96 MiB`，ramdisk `54,084,680 B`，SHA-256 `6d2c4ccf1dfb9969459709b90a94a4071c38ed99653964e1ed44b77ddfd0d200`）
- **内核瘦身（`-Os`/`-Oz`）**：
  - `kernel-link-0.bin`：`26,872,152 B` → **`25,409,408 B`（-1.46 MiB）**
  - `kernel.waveab.macho`：`94,797,824 B` → **`93,339,648 B`（-1.46 MiB）**
- **Prelink 与 overlay**：`mapping_complete=True`、`missing={}`、`gpuaddon air-cache.nmpack: 28107310 B (39 entries)`。
  - 修复 `_nuwa_trace_event` 导出符号（`nuwa_trace_event_export()`，将 `NUWABIN1 cat=4` 直接埋入 `NativeLegacyDisplay::latchTick()`）；
  - 补充 `_gIOPropertyMatchKey`（`0xfffffff00a692ca8`）固定映射至 `scripts/fileset-22G100-d64ap-symbols.json`。
- **关键合入项**：
  - Wave A2（安全版）：`nuwa-panel-sleep` 默认保持 `0u`（规避 `DCS 0x28/0x10` 引发的 TE 停摆），保留 `INTF_TEAR_AUTOREFRESH_CONFIG` `120→60→30Hz` 静帧降刷、`BluetoothProbe` 休眠门控、GPU 熄屏 HFI 30 `bw=0`、`psci_mode=2` 亮屏静置；
  - Wave B #6：`nuwa-bindfs-vol-uuid.patch`（稳定 `f_fsid`/`ATTR_VOL_UUID` + `/private/var/ngpu/ls-store-v2` marker）+ `ShengUfs-nuwa-wait-tune.patch`（`kUfsAdaptiveSpinBusySlots 6→16` + `UTRLDBR 0x58` 复检）；
  - Wave B #7：`window-memory-excluded-ranges.patch` + `memwired-booter-size-accounting.patch` + `nuwa-4k-zone-va-budget.patch` + `board.toml` `owned_memory_size="0x280000000"` / `owned_memory_excluded_ranges=32`；
  - Wave B #8：`NuwaFtm5Core.h` / `NuwaFtm5Touch.cpp` 4 级自愈与看门狗 + `ShengHidInput-nuwa-edge.patch` seqlock 重试 + `NuwaUsbDebug.cpp` `HID` 遥测语义增强。
- **离线门禁**：
  - 4 组主机单测（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）：`TEST_BOOT_RESET_REASON PASS`、`TEST_FTM5_WATCHDOG PASS`、`NuwaEdgeFilter`（8 组）`PASS`、`NuwaAutotestCore.c` 编译通过；
  - `bk check inputs --deny-history`：全部本地输入 `OK`，零新增 `-Wno-*`。
- **当前阻塞**：`<nuwa-serial>`（`COM3` / `USB\VID_1209&PID_316D\<nuwa-serial>`）仍处于上一轮 `wavea2_fix` 导致的挂死状态（`COM3 Open` 报错、`fastboot devices` 为空），需人工长按「电源键 + 音量下」强制进入 `fastboot` 后继续实机验收。
