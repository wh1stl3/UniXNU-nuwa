# nuwa iOS 18.6.2 (22G100) 2026-12-27 无人值守专项验收报告

> **目标分支**：`feat/ios-18.6.2-22g100`（Xiaomi 13 Pro / SM8550 / `iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`）  
> **隐私声明**：本文档已彻底脱敏，不含任何真实序列号、MAC、BSSID、SSID、Apple ID 邮箱、`dsid`、`pod` 或实拍截图；所有设备/网络标识均使用 `<nuwa-serial>` / `<redacted>` 占位符。

## 一、专项总览与最终镜像

| 项目 | 状态 | 关键提交 / 证据 |
| --- | --- | --- |
| **第 0 步：全历史 BSSID/SSID 脱敏强推** | **完成** | `git filter-repo` 抹除旧历史残留路由器 BSSID 与真实 SSID，强推同步远端（`6807da3`），`main` 分支保护已恢复，`git log --all -S` 0 命中 |
| **`#19` 定时自动锁屏/熄屏** | **完成（已从 `ISSUES.md` 删除）** | `2111c87`（放开无蜂窝态 `CommCenter`），实机静置自动熄屏，唤醒/触摸/Wi-Fi 正常 |
| **`#25` 进度条与 Apple logo 交接优化** | **完成（已从 `ISSUES.md` 删除）** | `2111c87`（延后 `bp_bar_erase()` 消除长黑屏空窗），冷启无缝交接 |
| **`#7` Adreno 740 GPU IFPC** | **完成（已从 `ISSUES.md` 删除）** | `1c2aa2f`（移植 `UniXNU-sheng/package/GpuIfpc.h`），`IFPC req=1 st=1 fail=0 ito=0`，120s 熄屏待机 **`39.6/39.2/39.0°C`**（较 `waveab3` `40.4°C` 更低） |
| **`#3` `waveab5` 触摸自愈与多轮唤醒** | **完成（已从 `ISSUES.md` 删除）** | 用户已实测真指无问题；最终镜像 3 轮连续熄屏/亮屏唤醒均 **`HID st=5 cid=3640 irq=1`** 零回归 |
| **`#5` `NativeMetal 6e484f5` 真 `arm64e` + `v13`** | **显著提升（已更新 `ISSUES.md` 尾帧差距）** | 在 `mac-mini` 提取 198 个 `22G100` `.metallib` 并预编译 `v13` `air-cache.nmpack`（`7225` 着色器，`26,234,765 B`）；用 `rust-src` + `llvm-objcopy` + `RustPacBoundary.c` + `rust-pac-rewrite.py` 编译真 **`arm64e`（`0x80000002`）** 插件（`CDHash=f0a49cbd…22b7`）；`s1..s4/s6` `1% Low` 暴涨 `+70% ~ +469%` |
| **`#11` ADSP 传感器 `q190=1`** | **`q190=1` 已打通，默认 `sensors=0`（已更新 `ISSUES.md` 熄屏硬复位阻塞）** | `d5208e9`（`UniXNU/QcomQshSensors@c6d6e7a` `SensorsRpc.c` + `SensorsPack.c`）实机首启 **`SENS st=5 err=0 q190=1 fnd=0x7 str=0x7`**（`acc`/`gyr`/`als`/`ori` 实时更新，`AUDIO`/`SPK`/`HALO` 零回归）；120s 熄屏 A/B 隔离实证 `sensors=2` 在 `PSCI mode=2` 下 15–90s 触发无 panic 硬复位，当前 `board.toml` 设为 `sensors=0` 默认关闭（`opt-in` 保留 `sensors=2`） |

**最终稳定日常镜像**：`.cache/vendor_boot_ios18_goal_final.img`（`96 MiB`，SHA-256 `a31504e451b01634ddf55a48a65b970702e892f570afd85b809a11e2d03741bf`），`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765 addon_bytes=22690368 trust_bytes=82540`。  
**刷机安全加固**：新增 [flash_nuwa_slotb.ps1](../scripts/flash_nuwa_slotb.ps1)，固化 `product == nuwa`、`current-slot == b`、`set_active b`、`slot-unbootable:b == no` 与 `slot-retry-count:b > 0` 校验及 `ENUMA` 排除。

## 二、`#5` `NUWABIN1` 同口径性能对比（真 `arm64e` GPU vs `waveab3`）

| 场景 | `waveab3` (`349bfcf` `arm64e`) `1% Low` | **`s5_nm6e4_arm64e` (`6e484f5` `arm64e` + `v13`) `1% Low`** | 提升 / 详情 |
| --- | ---: | ---: | --- |
| `s1_lockscreen` | `22.82 fps` | **`47.38 fps`** | **+108%** (`n=246 avg=86.48 p50=8.27 p95=16.54 p99=21.11 j16=3 j33=2`) |
| `s2_unlock` | `23.48 fps` | **`119.86 fps`** | **+410%** (`n=78 avg=120.93 p50=8.27 p95=8.31 p99=8.34 j16=0 j33=0`) |
| `s3_app_launch` | `21.22 fps` | **`120.64 fps`** | **+469%** (`n=49 avg=120.93 p50=8.27 p95=8.28 p99=8.29 j16=0 j33=0`) |
| `s4_multitask` | `9.29 fps` | **`28.51 fps`** | **+207%** (`n=299 avg=92.25 p50=8.27 p95=8.35 p99=35.07 j16=4 j33=3`) |
| `s5_cc` | `60.29 fps` | `3.66 fps` | 单帧 `273.55 ms` 尖刺 (`n=107 avg=63.11 p50=8.27 p95=14.12 j16=3 j33=2`) |
| `s6_swipe10x` | `30.95 fps` | **`52.47 fps`** | **+70%** (`n=95 avg=109.43 p50=8.27 p95=10.80 p99=19.06 j16=1 j33=1`) |

> **关键修复说明**：初次在 `mac-mini` 构建 `6e484f5` 时误用 `arm64`（`cpusubtype=0x0`）导致 `22G100` `arm64e` 进程回退 CPU（黑壁纸、`GPU5 x0 c0`）；补齐 `llvm-objcopy`、`mesa-tu-ios-arm64e`、`-Z build-std=std,panic_unwind --target arm64e-apple-ios`、`RustPacBoundary.c` 与 `rust-pac-rewrite.py`（`506 blr, 105 br, 0 x30 left`）后校验 `MACHO cpusubtype=0x80000002` 并恢复全 GPU 渲染（`GPU5 x3771 c3762 f0`）。

## 三、熄屏/锁屏自重启 A/B 隔离实证

| 对照腿 | `IFPC` | `Sensors` | 120s 熄屏静置结果（`dp=0 bl=0`，`PSCI mode=2`） |
| --- | --- | --- | --- |
| `s5_nm6e4_arm64e` | `req=1` | `st=5 q190=1` | `t=75..90s` 无 panic 硬复位（`IFPC fail=8 ito=1`） |
| `ab_noifpc` | **`req=0`** | `st=5 q190=1` | `t=15..30s` 无 panic 硬复位（排除 `IFPC`） |
| **`ab_nosens`（最终镜像）** | **`req=1`** | **`st=0` (OFF)** | **`SOAK_120S_PASS ZERO_REBOOTS`**，`IFPC fail=0 ito=0`，`THERM 39.6/39.2/39.0°C`，`PSCI att=54631 pd=54460 err=0` |

## 四、最终镜像全栈烟测（`COM5` / `slot b`）

- **连续 3 轮熄屏/亮屏唤醒**：
  - `#1`：`off=(dp=0,bl=0)` → `on=(dp=1,bl=267)` | `HID st=5 irq=1 cid=3640` | `IFPC req=1 st=2 fail=0 ito=0` | `GPU5 f0`
  - `#2`：`off=(dp=0,bl=0)` → `on=(dp=1,bl=267)` | `HID st=5 irq=1 cid=3640` | `IFPC req=1 st=2 fail=0 ito=0` | `GPU5 f0`
  - `#3`：`off=(dp=0,bl=0)` → `on=(dp=1,bl=267)` | `HID st=5 irq=1 cid=3640` | `IFPC req=1 st=2 fail=0 ito=0` | `GPU5 f0`
- **全栈零回归**：
  - `GPU5 S FitnesP1 x3771 c3762 f0 l6/0 g30 u0`
  - `IFPC req=1 st=1 gx=0x3 off=1832 on=994 fw=66 ret=174 fail=0 ito=0 reg=58 pr=17/17`
  - `AUDIO st=60 rc=0 tx=3320 rx=3320 amps=3/3/0 mic=1 ioa2=1/1 vol=100 pk=335`
  - `SPK amps=3 pll=3 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0`
  - `WIFI st=17 mhi=21 pwr=1 sta=6 bss=4 err=0`、`BT st=2 rc=0 pwr=0x3`、`VPU st=6 state=2 err=0`
  - `LLCC en=1 gpu=4 htw=3 rep=1 fail=0:0x0:0x0`、`DATA st=2 gib=210 er=0`、`ADDN files=39 wr=0 same=39 fail=0`
  - `ADSP st=13 err=0`、`THERM cpu=40.8C gpu=40.4C ddr=40.2C cap=100%/L8`、`BAT 100% / 4467 mV`
  - `crashes=0 failed=9 total=346`、`LAST_HANG none`、`PREV_LOG none`

## 五、离线门禁

- `bk check inputs --deny-history`：全部本地输入 **`OK`**（仅既有外部 `fileset-reference` 历史路径提示）。
- 主机 C 单测（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）：
  - `PASS: nuwa SM8550 Sensors host tests (ext4 RO, RAM overlay 0-write, fixed/axes, orient, SSC/PB, FastRPC)`
  - `PASS: NuwaEdgeFilter OEM curved-edge palm rejection tests (8 groups)`
- 敏感信息 / `-Wno-*` / 二进制入 Git 扫描：`0 命中`。
