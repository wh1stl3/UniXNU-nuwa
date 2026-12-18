# 阶段 1 观测报告：完整 `UniXNU/Ath12kWifi`（Linux `v7.0.14`）+ 4 KiB 签名 `unixnu-wpa_supplicant 2.12` — 2026-12-18

- **基线**：`UniXNU-nuwa@ae91485`（`<nuwa-serial>`，`slot b`，iOS 16.7.16 `20H392` / XNU `8796.141.3`）。
- **只读与隔离纪律**：`d:\Code\PortingiOS\UniXNU/` 零脏提交；`enuma` 资产零跨用；上游源码完全隔离在 `nuwa/UniXNU-nuwa/.bk-cache/ath12k-work/`。
- **上游来源登记**：
  - `UniXNU/Ath12kWifi@a1f9737`（BSD-2-Clause-Patent）+ 移植 `pubglite55-UniXNU-nuwa/patches/ath12kwifi/0004-open-wifi-control-port.patch`（Open 网络不设 PAE `control_port`）；
  - Linux `v7.0.14`（`458c6079fc1d41d564c37679c8ace02cd83ee817`，GPL-2.0 / dual BSD）；
  - FreeBSD `releng/15.1`（`95719d8a895bf8170851e9844d9b4092b1d2b6fe`，BSD-2-Clause）；
  - `wpa_supplicant-2.12`（SHA-256 `08e23937e16d0155e55cab2b51f51fbe10d80a1aa91c4e15442645059b737ef6`，BSD-3-Clause）。
- **`BOOT_ARGS` 长度**：**`602 B < 608 B`**（零新增默认参数）。

## 实现要点
1. **内核态 `Ath12kWifi@a1f9737`（128 个对象、2,056 个 `_nwk` 隔离符号）**：
   - 新增 [`scripts/build-nuwa-ath12k-wifi.py`](../scripts/build-nuwa-ath12k-wifi.py) 用 WSL LLVM 24 交叉编译 `arm64-apple-ios16.0` 版 Linux `v7.0.14` `ath12k` + `mac80211`（83 文件）+ `cfg80211`（32 文件）+ `MHI`/`QMI`/`QRTR`/`crypto` 至 `.bk-cache/ath12k-work/out-ios16`。
   - `profiles/nuwa/archives.py` 默认链接新 128 个对象（保留 `NUWA_WIFI_LEGACY=1` 构建回退至旧 `.bk-cache/ath12k-ios16-obj`）。
   - **DMA 零重叠核查**：SM8550 `NuwaWifiMhi.cpp` 经 `ArmSmmu4K` Stage-1 页表将内核普通页映射到 32-bit IOVA `0x80000000`（128 MiB），与 `9214 MB` 动态全内存及 ramoops **0 字节重叠**。
   - [`package/wifi/NuwaWifiNw.cpp`](../package/wifi/NuwaWifiNw.cpp) 接入 `org.unixnu.wifi.control` `kern_control` 通道（`nw_wifi_control_*`）、`pci_mrrs=512`、`ASPM L1`、`ctl=sess/conn/disc` 与 `dma_fail` 遥测及 `COM3 wifi-scan`（含 RSN IE `OPEN/WPA2/WPA3` 识别）。
   - [`package/wifi/NuwaWifiNet.cpp`](../package/wifi/NuwaWifiNet.cpp) 补齐 `kCardCaps` 位 `22`（named scan）、`46`（scan-done event）、**`75`（WPA3-SAE / PMF）**、`key_cipher==10`（8–63 B SAE 口令透传）与 802.11 PS（`kPowerSave=1`）。
2. **用户态 4 KiB 签名 `unixnu-wpa_supplicant 2.12` + `20H392` `launchd.plist` 叠加**：
   - 在 `macos-vm` 用 `iPhoneOS16.5.sdk` 交叉编译 `arm64-apple-ios16.0` 版 `unixnu-wpa_supplicant 2.12`（`CONFIG_SAE=y`、`CONFIG_IEEE80211W=y`、`CONFIG_TLS=internal`、`SET sae_pwe 2`），4 KiB 签名（`Identifier=org.unixnu.wifi.supplicant`，`CDHash=6770de77c0c3a342b3e1d6bd1ec7071df27cdd0a`）。
   - 只读挂载 `20H392` `os-window.raw` 提取原厂 `/System/Library/xpc/launchd.plist`（532 项），合入 `org.unixnu.wifi.supplicant` 并生成 4 KiB 分离签名 `launchd.plist.sig`（`CDHash=8c155a06a8048de527beb1bcbdd3ee5da9a46d6c`）。
   - 新增 [`scripts/stage_nuwa_wifi_addon.py`](../scripts/stage_nuwa_wifi_addon.py) 注入 `kernel.macho.gpuaddon`（SHA-256 `89a27e69…`）与 `kernel.macho.trustcache`（SHA-256 `9b7ed721…`）；[`package/NuwaBootPrefs.c`](../package/NuwaBootPrefs.c) 预建并 `MNT_UNION` 挂载 `/private/var/ngpu/xpc → /System/Library/xpc` 与 `/private/var/ngpu/wifi-bin → /usr/libexec`。

## 实机无值守验收（`<nuwa-serial> slot b`，`t=96s`）
- **控制通道 & AMFI**：`ctl=sess:1/conn:1/disc:0`，`crashes=0`（`unixnu-wpa_supplicant` 4 KiB 签名与叠加 `launchd.plist` 均过 AMFI 校验）
- **驱动 / MSI / ASPM / DMA**：`WIFI st=12 rails=8/8 phy=1 ltssm=11 id=110717cb nw=0/1/0/4/0/0/249/0 mhi=201 ee=2 flt=0 aspm=1/1/a0002 dma_fail=0 net=3/188`
- **双频扫描 (`COM3 wifi-scan`)**：**`WIFI_SCAN_NOW bss=12 scans=1`**（真实 2.4G `2412/2442/2462 MHz` + 5G `5180/5240 MHz` 周边 WPA2 AP：`<redacted-ssid>`、`<redacted-ssid>`、`1307`、`<redacted-ssid>`、`<redacted-ssid>`、`<redacted-ssid>` 等）
- **全栈零回归**：`MEM max=9214MB out=4350MB ref=0`、`PSCI mode=2 att=137 pd=137 err=0`、`VB en=1 irq=58 sp=0 flt=0`、`SPK st=3 pwr=1/1`、`AUD ld=1`、BC 1.2 CDP 净充 `-304 mA`、`CPU 40.4 °C`。
