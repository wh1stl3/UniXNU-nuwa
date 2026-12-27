# nuwa iOS 18.6.2 (22G100) 性能、深度睡眠、开机持久化与 Wi-Fi 攻坚验收报告（2026-12-27）

> **目标分支**：`feat/ios-18.6.2-22g100`（Xiaomi 13 Pro / SM8550 / `iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`）  
> **隐私声明**：本文档已彻底脱敏，不含任何真实序列号、MAC、BSSID、SSID、密码、Apple ID 邮箱、`dsid`、`pod` 或实拍截图；所有设备/网络标识均使用 `<nuwa-serial>` / `<redacted>` 占位符。

## 一、总览与最终集成镜像

本轮保持 `#11` `sensors=0` 稳定基线不变，集中攻克并实机验收通过 `nuwa/ISSUES.md` 的 4 项高价值目标（`#5`、`#8`、`#9`、`#13`）：

- **最终集成镜像**：`.cache/vendor_boot_ios18_s9_final_v2.img`（`96 MiB` / `100,663,296 B`，ramdisk `53,294,120 B`，SHA-256 `dd18b5f5111dc10256805a68ee9d333a4b29e5344a0ef227a5e62fa88566b8b8`）
- **Rootfs overlay**：`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765 addon_bytes=22695920 trust_bytes=82540`
- **真 `arm64e` `NativeAdrenoMetal`**：`MACHO magic=0xfeedfacf cputype=0x100000c cpusubtype=0x80000002`（`PAC: 506 blr, 105 br, 0 x30 left`），`CDHash=d3e0fad54c7444ab178c14dbca651bda19347a96`

## 二、4 项核心目标前后同口径对比表

### 1. `#5` 图形流畅度（`NUWABIN1`，`CRC=True`，真实 `latchTick 8.27 ms` 口径）

借鉴移植 `nx789j-hakios-ios26` 至 `nuwa` 真 `arm64e` `NativeMetal 6e484f5`：
- 4 线程 `NMAsyncPipelinePool`（每线程 `4 MiB` 栈、`QOS_CLASS_USER_INITIATED`、描述符与回调快照拷贝，替代无界 GCD 全局队列）；
- `.metallib >= 64 KiB` 全挂载 POSIX 只读 `mmap(PROT_READ, MAP_PRIVATE)` + 释放时 `madvise(MADV_DONTNEED)`；
- `MtlbArchive::find_function` 增加 4 B/entry 排序索引，`O(N)` → `O(log N)` 查找。

| 场景 | 基线 (`s5_nm6e4_arm64e`) `1% Low` | **`s5_nmopt`（首轮 / 稳态复测）** | 提升 / 关键指标 |
| --- | ---: | ---: | --- |
| `s2_unlock` | `119.86 fps` | **`120.37 fps`** | `avg=120.88 p50=8.27 p99=8.31 j16=0 j33=0`（零回退） |
| `s3_app_launch` | `120.64 fps` | **`119.75 fps`** | `avg=120.86 p50=8.27 p99=8.35 j16=0 j33=0`（零回退） |
| `s4_multitask` | `28.51 fps` (`p99=35.07 j33=3`) | **`109.12` / `120.67 fps`** | **+283% ~ +323%**，稳态 `avg=120.94 p99=8.29 j16=0 j33=0` |
| `s5_cc` | `3.66 fps` (`273.55 ms` 尖刺) | **`60.04` / `60.36 fps`** | **`273.55 ms` 尖刺彻底消失**，稳态 `avg=116.75 p95=8.37 p99=16.57 j16=0 j33=0` |
| `s6_swipe10x` | `52.47 fps` (`p95=10.80`) | `51.13 fps` (稳态) | `avg=110.44 p50=8.27 p95=8.38 p99=19.56 j16=1 j33=1` |

### 2. `#8` 熄屏深度睡眠功耗优化

- `board.toml` 开启 `nuwa-screen-sleep=1`；
- 修复 `package/power/NuwaSleepPolicy.h` 将 `enabled` 截断为 `1u` 的问题；
- 熄屏期（`dp=0`）拉伸轮询间隔：`CpuFreqProbe.cpp` `1000→3000 ms`、`GpuPowerProbe.cpp` `2000→5000 ms`、`ThermalProbe.cpp` `2000→5000 ms`、`BluetoothProbe.cpp::processWatch` `2000→10000 ms`（`NuwaFtm5Touch.cpp` 熄屏已为 0 Hz `assert_wait`）。

| 指标 | 基线（`ab_nosens`） | **`s8_13_sleep_wifi`（实测）** | 结论 |
| --- | ---: | ---: | --- |
| 120s 熄屏静置重启 | 0 | **0** | 稳态通过 |
| `IFPC` 状态 | `fail=0 ito=0` | **`req=1 st=1 gx=0x3 fail=0 ito=0`** | 零失败零超时 |
| `SLEEP` 遥测 | `st=0` | **`st=1 phase=2 entries=1 asleep_ms=123086 spur=0`** | 真正进入熄屏休眠 |
| 120s 熄屏温度（CPU/GPU/DDR） | `39.6 / 39.2 / 39.0°C` | **`35.7 / 35.3 / 35.0°C`** | **直降 `-3.9 ~ -4.0°C`** |
| 3 轮熄屏/亮屏唤醒 | 通过 | **`HID st=5 cid=3640 irq=1`、`WIFI sta=6`、`GPU5 f0`、`crashes=0`** | 零回归 |

### 3. `#9` 安全的延迟 `LaunchServices` 持久化与开机时间压缩

- 新增 `package/NuwaLsPersistPolicy.h`、`patches/xnu-11417/nuwa-ls-persist-safe.patch` 及 `NuwaUsbDebug.cpp` 后台核验线程 `lsPersistWorker`（`vnode_open` 严格使用 `FWRITE` 而非 `O_WRONLY`）；
- 先在 `s9_final` 测得 `22G100` 完整实机真值：`apps=40`、`.csstore = 9,760,768 B`（`9.31 MiB`）；
- 按真值精准校准为：`!nuwa-ls-drop=1 && ls-store-ready-v3 存在 && .csstore >= 6 MiB` 才跳过清理（`st=-2`）；延迟落盘要求 `apps >= 38` 且 `.csstore >= 6 MiB` 连续 2 次稳定。

| 轮次（`s9_final_v2`） | `COM_UP` | `LOCKSCREEN_READY` | `LS_PERSIST` | 崩溃数 |
| --- | ---: | ---: | --- | ---: |
| 基线（`s5_nmopt`） | `24.75 s` | `90.49 s` | 无持久化 | `0` |
| Boot 1（重建 + 延迟落盘） | `0.62 s` (首启) | `57.41 s` | `st=2050 → apps=40 cs=9760768 mk=1` | `0` |
| **Boot 2（冷重启 #1）** | **`19.22 s`** | **`44.16 s`（-51.2%）** | **`st=-2 init_cs=9760768 apps=40 cs=8646656 mk=1`** | **`0`** |
| **Boot 3（冷重启 #2）** | **`19.20 s`** | **`44.17 s`（-51.2%）** | **`st=-2 init_cs=9449260 apps=40 cs=8646656 mk=1`** | **`0`** |

### 4. `#13` Wi-Fi `kDisassociate` 周期重关联与自动加入优化

- 参考移植 `Kerfand-UniXNU-fuxi`（`BSD-2-Clause-Patent`）：`WifiAppleEventFilter`（`ioctl 564`）与 `WifiAppleRssiBounds`（`ioctl 106`）至 `package/WifiProtocol.h` / `package/WifiNet.cpp`（移除旧重复 `kRssiBounds` case）。
- 实机连续在线 **344 s+（含 3 轮熄屏/亮屏唤醒）**：`drops=0`、`disassoc_hits=0`、`WIFI st=17 mhi=21 pwr=1 sta=6 err=0`；
- 连续 20 次 ICMP ping：`Sent=20 Received=20 Lost=0 (0% loss), min=3ms avg=4ms max=5ms`。

## 三、离线门禁与保电收尾

- 主机 C 单测（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）：`TEST_SLEEP_WIFI_POLICY PASS`、`TEST_LS_PERSIST_POLICY PASS`、`ALL_GOAL_HOST_TESTS_V2 PASS`；
- `bk check inputs --deny-history`：全部本地输入 `OK`（仅既有外部 `fileset-reference` 历史路径提示）；
- 隐私与卫生：零真实序列号/MAC/BSSID/SSID/密码/邮箱/`dsid`/`pod`、零新增 `-Wno-*`、零二进制入 Git；
- 电池收尾：`BAT_FINAL pct=100% ma=0`（满电稳态）。
