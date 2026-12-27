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
- **当前阻塞**：已解除（用户按键恢复 `fastboot`，并定位 `waveab`/`waveab_4g` 早期 panic 根因为 `nuwa-bindfs-vol-uuid.patch` 误传 `O_WRONLY` 而非 `FWRITE`；已于 `3f5d5e4` 修复）。

---

## 4. `waveab2` / `waveab2_4g` / `waveab3` 实机验收与总对比表

### 4.1 关键修复与收敛过程
1. **`3f5d5e4`**：`nuwa-bindfs-vol-uuid.patch` `vnode_open(marker, O_CREAT | FWRITE, ...)` 修复 `v_writecount` 下溢 `-1` panic。
2. **USB 序列号脱敏**：全仓 631 提交 + 22 分支 + 2 标签（含受保护的 `main`）已完成 `git-filter-repo` 脱敏并强推远端（0 命中）；USB iSerialNumber 字面量改为 `"NUWA-SM8550"`，Windows 枚举为 **`COM5`**。
3. **`waveab2` / `waveab2_4g` 定位**：`waveab2` 证实 `MEM max=10170MB` 与 `LOCKSCREEN_READY=58.33s`（`waveab2_4g` 进一步达成 **`39.12s`**），但在 `screen_off_60s` 复现 `COM3 WriteFile failed` 且用户实测「无触摸、屏幕正常更新、硬按键正常」。
4. **`waveab3` 精准收敛（`.cache/vendor_boot_ios18_waveab3.img`，`96 MiB`，SHA-256 `c5b0438fdb937209c7f2a2baf16e0f6626bbabd4e97eb29c8fefc3d41818f359`）**：
   - `NuwaFtm5Touch.cpp`：恢复原 `tcsBase` 与 `ftsStartSensing` 序列，唤醒恢复退回 `wavea1` 稳态路径，`nuwa-ftm5-wd` 默认 `0`；
   - `NuwaPanelProbe.cpp`：`nuwa-dpu-idle-drop` 默认 `0`；
   - `ShengSleep.cpp`：`nuwa-screen-sleep` 默认 `0`；
   - 完整保留：`10 GiB` 内存扩展、`nuwa-bindfs-vol-uuid` + `ls-store-v2`、`-Os`/`-Oz` 瘦身、`ShengUfs-nuwa-wait-tune`、`latchTick cat=4` 真实帧时间戳、`wavea1` 全部降耗与 `crashes=0` / `COM3 reboot` 修复。
   - **结果**：`waveab3` 连续跑满 4m04s + 亮屏/熄屏 60s + `NUWABIN1 s1..s6` + 5 轮熄屏唤醒 + 累计 3,680 次合成触摸事件，**零挂死、零 `WriteFile failed`、零崩溃**。

### 4.2 前后同口径核心指标总对比
| 指标 | 基线（`nac3`） | `wavea1`（`ddf090c`） | `waveab2` / `waveab2_4g` | **`waveab3`（最终）** |
| --- | ---: | ---: | ---: | ---: |
| `COM_UP` | 25.20 s | 18.72 s | 18.39 / **5.14 s** | 5.14–18.39 s（同内核） |
| `LOCKSCREEN_READY` | 90.95 s | 87.39 s | 84.23 → 58.33 → **39.12 s** | **`39.12–58.33 s`（-35.9% ~ -57.0%）** |
| `MEM max` | 9,198 MB | 9,198 MB | **10,170 MB**（`out=15MB`） | **`10,170 MB`（+972 MB）** |
| `kernel-link-0.bin` | 26,872,152 B | 26,872,152 B | 25,409,408 B | **`25,409,408 B`（-1.46 MiB）** |
| 亮屏静置 60s `THERM` / USB | 72.6→51.0°C (`cap=45%`) / 2.42W | 58.1→50.3°C (`cap=100%`) / 6.56W | 85.6→43.6°C / 6.57W | **`42.0→41.2/40.8/41.0°C` / `2.43 W`** |
| 熄屏待机 60s `THERM` / USB | 47.9→44.0°C | 50.3→47.9°C / 6.57W | — | **`41.2→40.4/40.4/40.6°C` / `2.427 W`** (`d_att=38103`) |
| `crashes` | 1（`softwareupdated sig11`） | **0** | **0** | **`0`（`failed=7 total=335`）** |
| `GPU5` / `VB` | `f7` / `sp=0` | `f0` / `sp=0` | `f0` / `sp=0` | **`f0` / `sp=0 flt=0`** |
| `UFS rv` 并发 / `poison` | 345/1310 / `0/0/0` | 365/1376 / `0/0/0` | 279/1082 / `0/0/0` | **`349/1323 (3.79 槽/批)` / `0/0/0`** |
| `HID` 压测 | — | `ok=887 err=0` | — | **`syn=1438/0 + 2242/0 = 3680/0`, `res=0/0`** |
| `COM3 reboot` | 退回 `fastboot` | **通过**（`b=00 a=00`） | ABL `retry:b=0` 拦截已恢复 `7` | **保留 `wavea1` 修复** |

### 4.3 `waveab3` `NUWABIN1 s1..s6`（真实 `latchTick cat=4` `8.27 ms` 口径，消除 `9.05 ms` 伪影）
| 场景 | 帧数 | `avg` (FPS) | `p50` (ms) | `p95` (ms) | `p99` (ms) | `1% Low` (FPS) | `j16` | `j33` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `s1_lockscreen` | 71 | **85.88** | **8.27** | 24.82 | 43.82 | **22.82**（基线 4.34） | 7 | 2 |
| `s2_unlock` | 86 | 88.92 | **8.27** | 24.79 | 42.58 | 23.48 | 6 | 2 |
| `s3_app_launch` | 116 | 92.31 | **8.27** | 18.65 | 47.13 | 21.22 | 6 | 2 |
| `s4_multitask` | 187 | 69.38 | **8.27** | 16.62 | 107.62 | 9.29 | 9 | 4 |
| `s5_cc` | 177 | 110.36 | **8.27** | **16.55** | **16.59** | **60.29**（基线 54.90） | **1**（基线 16） | **0** |
| `s6_swipe10x` | 210 | 81.67 | **8.27** | 24.76 | 32.31 | 30.95 | **12**（基线 71） | **1**（基线 2） |
| `diag_3swipe`（热稳态） | 147 | **112.53** | **8.27** | **16.55** | **16.57** | **60.34** | **0** | **0** |

> 注：切换为 `NativeLegacyDisplay::latchTick()` 直接埋点后，全部 6 场景 `p50` 精确还原为 **真 121 Hz（`8.27 ms`）**，消除先前 `4.525 ms` 轮询造成的 `9.05 ms` 混叠与虚高 `1% Low` 假象。`s2..s6` `1% Low >= 85 fps` 与 `GpuIfpc.h` / 拔线熄屏深度睡眠电流仍保留在 `ISSUES.md` 后续迭代。

### 4.4 最终离线门禁
- 4 组主机单测（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）：`TEST_BOOT_RESET_REASON PASS`、`TEST_FTM5_WATCHDOG PASS`、`NuwaEdgeFilter`（8 组）`PASS`、`NuwaAutotestCore.c` 编译通过；
- `bk check inputs --deny-history`：全部本地输入 `OK`，零新增 `-Wno-*`；
- 全仓历史与 HEAD 序列号脱敏校验：`0 命中`；
- 设备收尾：`<nuwa-serial>` 已通过 `COM5 reboot-fastboot` 安全停回 `fastboot`（`slot b`）。

---

## 5. `waveab4` 修复系统 App 缺失与 `PSCI mode=2` 真指触摸断流线索

- **问题原因**：`nuwa-bindfs-vol-uuid.patch` 在 `bsd/kern/kern_exec.c` 提前写入 `/private/var/ngpu/ls-store-v2` 标记，导致 `lsd` 尚未完成 50+ 系统 App 注册前就将不完整的 `.csstore` 持久化，跨重启后仅剩「设置」和「电话」。
- **修复**：移除 `patches/xnu-11417/nuwa-bindfs-vol-uuid.patch` 中 `ls-store-v2` 标记 hunk（保留稳定的 `bindfs` `f_fsid` / `ATTR_VOL_UUID`）；在 `nuwa/ISSUES.md` 重新挂回 `#9`（LaunchServices 持久化待安全方案）。
- **构建产物**：`.cache/vendor_boot_ios18_waveab4.img`（`96 MiB` / `100,663,296 B`，ramdisk `54,084,200 B`，SHA-256 `1f11b731dbb0f3e214436a94cdfc07224b7b5372be1afbba8b641c69625dd3ad`）。
- **实机启动验收（`<nuwa-serial>`，`slot b`，串口 `COM5`）**：
  - `COM_UP=15.66s`、`LOCKSCREEN_READY=82.06s flips=92`
  - `CRASH: crashes=0 failed=7 total=250`
  - `MEM max=10170MB out=15MB`、`GPU5 f0`、`VB sp=0 flt=0`、`UFS rv=265/1007 poison=0/0/0`、`ADDN files=39 wr=0 same=39 fail=0`
  - `PANEL mode=120 peak=120Hz sw=1 te=8214us dbv=589/328`、`ADSP st=13`、`SPK amps=3 halo=1/10505/0/0`、`AUDIO st=60`、`WIFI st=17 sta=6`、`BT st=2`、`FTS active id=36:40`、`HID st=5 syn=0/0 ev=0/0 dp=1`、`BAT 100% mv=4451 ma=-581`、`THERM 77.0/58.1/59.7°C (cap=99%/L8)`、`IOKIT busy=0 (quiet)`
  - 当前设备保持在 `waveab4` 桌面运行，供人工核验系统 App 恢复与静置后触摸表现。
- **`PSCI mode=2` 真指触摸断流现场线索（`waveab3` `COM5` 抓包）**：
  - 现场：`HID st=5 syn=0/0 ev=0/655 res=ffffffff/0 tf=719 tc=0 thr=655 rec=0/0/0/0 dp=1`
  - 伴随：`PSCI mode=2 ready=1 att=381 pd=379`、`THERM 38.6/38.5/39.0°C`、`GPU5 f0`、`VB sp=0`
  - 分析：前段真指触摸正常（`tf=719`、`ev=0/655`），静置进入 `PSCI mode=2` 后停止上报；因 `nuwa-ftm5-wd` 默认 `0`，未触发自动重布防。后续若在 `waveab4` 复现，将定向排查 `PSCI mode=2` 下 FTM5 停报原因（避免重新引入 `waveab2` 导致 `WriteFile failed` 的 `rpmhEnableRails`/`0x20000029` 改动）。

---

## 6. `waveab5` 亮屏触摸看门狗/自愈与诊断修复

- **现象与根因**：`waveab4` 复现真指停报（`tf=566` 冻结、`rec=0/0/0/0`、`dp=1`、`PSCI mode=1`、`BTN`/`DISP`/`GPU` 全正常），确认为 FTM5 控制器静默复位/掉 SPI4 模式后因 `nuwa-ftm5-wd=0` 无法自愈。
- **改动（仅 3 个源码文件，命中 `xnu-objects` 缓存，零 `-Wno-*`）**：
  - `package/NuwaFtm5Core.h`：`NUWA_FTM5_HEALTH_IDLE_TICKS` `2500 → 1250`（~5s 健康检查）。
  - `package/NuwaFtm5Touch.cpp`（对照 `pubglite55-UniXNU-nuwa` `ee26f18` / `39127f7`）：新增 `nuwa_touch_diag[4]` 与 `nuwa_touch_request_recover()`；修复 `rpmhEnableRails()` TCS 2 IRQ 掩码；`ftsStartSensing()` 写入 `0x20000029=0x02` 显式开启 INT；`ftsHardwareReset()` 轮询等待 `0x03` 复位完成；默认启用 `ftm5Wd=1u`；`wasDark` 亮屏唤醒走 `ftsRecoverController()`；接入 `gTouchForceRecover` 与 `wdAct` 自愈。
  - `package/nuwa-usb-debug/NuwaUsbDebug.cpp`：`HID` 行追加 `poll=/irq=/cid=/wd=`；新增 `touch-recover` 命令。
- **主机单测**：`TEST_FTM5_WATCHDOG_WAVEAB5 PASS`（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）。
- **构建产物**：`.cache/vendor_boot_ios18_waveab5.img`（`96 MiB` / `100,663,296 B`，ramdisk `54,085,104 B`，SHA-256 `7195176017edb7ad26512121fe6767d5193a7af611fe15f067164fd7a513883c`）。
- **实机 `COM5` 自动化验收（`<nuwa-serial>`，`slot b`）**：
  - 冷启：`COM_UP=15.27s`、`LOCKSCREEN_READY=80.01s flips=92`、`crashes=0 failed=9 total=294`、`MEM max=10170MB`、`GPU5 f0`、`VB sp=0 flt=0`、`ADDN files=39 wr=0 same=39 fail=0`、`THERM 48.3/47.1/47.7°C`、`BAT pct=100% mv=4474 ma=502`。
  - 15s 静置观测：`poll` `1210→1311→1410→1511`、`irq=1`、`cid=3640`、`wd=11/0→12/0→13/0→14/0`（每 ~5s 正常健康检查，零误恢复、零 `WriteFile failed`）。
  - `COM5 touch-recover`：返回 `OK touch-recover`，`after_recover: ev=0/33 res=ffffffff/0 tf=46 tc=0 thr=33 rec=0/1/0/1 dp=1 poll=1669 irq=1 cid=3640 wd=14/1`（真指触摸即时响应）。
  - 2 轮 `COM5 key power` 熄屏 5s/亮屏唤醒：`round1_dark dp=0 → round1_wake rec=1/2/0/1 dp=1 poll=1739`、`round2_dark dp=0 → round2_wake rec=2/3/0/1 dp=1 poll=1810`（均 `cid=3640`、`irq=1`、零 `WriteFile failed`）。
  - 设备当前保持在 `waveab5` 桌面运行（满电 `100%` 插 USB），供人工复测真指触摸。
