# 2026-12-30 — 16K Wi-Fi 硬件校验和卸载、`spaceattributiond` 止损、SIGP 断言修复与 `dpu-ubwc=2` / `#58` 实证观测

## 1. 摘要与最终产物

- **活动分支**：`UniXNU-nuwa` `main`（基于 `74a45f2`）；`UniXNU-sm8550-common` 与 `uefi-nuwa` 保持各自 `feat/ios-18.6.2-22g100` HEAD。
- **最终产物（`ubwc5`）**：`.cache/vendor_boot_ios18_16k_ubwc5.img`（`100,663,296 B`，SHA-256 `ac5adbe32fb696e4db707ca60d8d4b93881ce419dfaf60cf73847fccadbbb760`），复用 `xnu-objects`、`upstream-archives`、`board-storage`、`board-bootprogress` 增量重编（`partial=false`）。
- **本轮落地项**：
  1. **`#52` 项 ⑤ — `WifiNet` 硬件校验和卸载**：
     - 新增纯 C11 策略头文件 `package/NuwaWifiOffloadPolicy.h` 与宿主单测 `tests/test_nuwa_wifi_offload_host.c`（已注册进 `profiles/nuwa-ios18/profile.json` 与 `.github/workflows/ci.yml`）。
     - `package/WifiNet.cpp` 默认 `wifi-hw-csum=1`，调用 `ifnet_set_offload(ifp, IFNET_CSUM_TCP | IFNET_CSUM_UDP | IFNET_CSUM_TCPIPV6 | IFNET_CSUM_UDPIPV6)` 并对接 `nw_wifi_tx_packet_ex()` / `rx_packet_ex`。
     - `scripts/build-ath12k-wifi.py` 导出 `'_nw_wifi_tx_packet_ex'`。
  2. **`#57` — `spaceattributiond` 崩溃循环止损**：
     - `package/BootWatchdogPolicy.c` `lite_jobs[]` 新增 `com.apple.spaceattributiond`（精确匹配 `.cache/overlays/system/xpc/launchd.plist` 标签）。
     - 实机 `klog` 复核：`SPACEATTRIBUTION_KLOG_HITS=0`（原 1388 秒重启 439 次已清零）。
  3. **早期 SMP `cpu_common.c:862` (`SIGPdisabled`) 断言修复**：
     - 更新 `patches/xnu-11417/zzzzzzzzzz-sheng-sigp-reinit-assert.patch`，在 `sheng_sigp_recovered == 0` 时允许 `sig == SIGPdisabled || sig == 0`（覆盖冷启 `ArmCpu::initCPU()` 自 IPI 早于 `processor_cpu_reinit()` 清零 `SIGPdisabled` 的竞态）。
     - 实机连续 2 次冷启通过（`ubwc5` Boot 1 `21.3s` 上线、Boot 2 `COM5` 正常掉线后 `6.3s` 重连上线，`LAST_HANG none`，`crashes=0`）。
  4. **`NuwaDpu9Backend.cpp` `mapLayersToPanel()` 双重缩放修复（回归用例 F）**：
     - 定位并修复 `ubwc2` 黑屏根因：`flipScaled()` 已传入面板坐标 `{0, 0, 1284, 2856, 0, 0, 1440, 3200}`，而 `mapLayersToPanel()` 将 `1440×3200` 二次缩放成 `1614×3585` 导致 `rm::allocate()` / `dpu9CanScanout()` 拒帧（`DPU9 pres=0`）。修复后补齐 `package/tests/nuwa_dpu9_backend_host.cpp` 用例 F。
     - 安全默认保持 `dpu-ubwc=1`（`dpu-ubwc=2` 保留 boot-arg 供后续 bring-up）。

## 2. `ubwc5` 实机验证（仅刷 `nuwa` `slot b`）

- **视觉验收**：Webcam `OsmoAction5pro` 实拍（仅存本地临时目录，零图片入 Git）确认 `ubwc5` iOS 18.6.2 桌面图标清晰锐利、色彩准确、零黑屏、零花屏。
- **连续 2 次冷启与子系统状态**：
  - Boot 1（`21.3s` 上线 `COM5`）与 Boot 2（`COM5 reboot` 正常掉线 `t=2.2s` → 重连 `t=6.3s`）均零 panic。
  - `ADDN files=40 wr=0 same=40 fail=0 err=0`
  - `DATA st=2 er=0`
  - `WIFI st=17 mhi=21 pwr=1 sta=6 bss=13 sc=4 bcn=0 err=0`
  - `BT st=2 rc=0`、`AUDIO st=60 rc=0`、`ACM st=1 kb=1/2 pw=0`、`IOKIT busy=0`
  - `DPU9 reg=1 pres=0 fast=0 full=0 latch=0 hbb=16 uerr=0 mix=0x102`、`fsr=00000400`
  - `PROF_UBWC mode=1 ready=1 flips=0 err=0 last=0x0 reg=0 hbb=16`
  - `SPACEATTRIBUTION_KLOG_HITS=0`、`LAST_HANG none`、`crashes=0 failed=7 total=210`
- **测后桌面静置稳态**：
  - `CPUFREQ d0:307 d1:1920 d2:595 L3:307`
  - `THERM cpu=48.3C gpu=46.7C ddr=47.7C cap=100%/L8`
  - `BAT pct=100% mv=4480 ma=646`（正向充电，安全合规；`APP_LIBRARY` 瞬时峰值后立即恢复正向充电）

## 3. 凉态 4 轨 `NUWABIN1 REPEAT` A/B 对比（`ubwc1` vs `ubwc5`）

起始温度：`ubwc1` `47.1/47.1/47.3°C`，`ubwc5` `47.5/46.7/47.7°C`（同温凉态）。

| 轨道 | `ubwc1` REPEAT avg / 1x% / p99 / max | `ubwc5` REPEAT avg / 1x% / p99 / max | 变化 / 慢帧归因 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X` | `115.33 fps` / `95.5%` / `16.53 ms` / `33.04 ms` | `114.25 fps` / `95.3%` / `16.60 ms` / `41.39 ms` | `slow 47 → 37`（`gpu_fence_late=37`） |
| `CC_SWIPE` | `104.85 fps` / `96.8%` / `74.33 ms` / `115.71 ms` | **`114.46 fps`** / `96.2%` / **`16.56 ms`** / **`57.91 ms`** | **`+9.61 fps`**（`gpu_fence_late=28, ca_cpu_late=0`） |
| `TODAY_VIEW` | `94.82 fps` / `80.7%` / `33.14 ms` / `90.89 ms` | **`95.54 fps`** / **`81.7%`** / `33.14 ms` / `99.13 ms` | **`+0.72 fps`**（`slow 78 → 76`, `gpu_fence_late=76`） |
| `APP_LIBRARY` | `92.88 fps` / `71.7%` / `24.77 ms` / `24.83 ms` | `92.60 fps` / `71.3%` / `24.80 ms` / `33.05 ms` | `-0.30%`（噪声内，`gpu_fence_late=86, ca_cpu_late=0`） |

## 4. `dpu-ubwc=2` 试验、`#58` 复现与 `mac-mini` 连通性记录

1. **`ubwc2`（`dpu-ubwc=2`，未修 `mapLayersToPanel`）**：`PROF_UBWC mode=2 ready=1 reg=3 flips=0 err=0` —— `mapLayersToPanel()` 将 `1440×3200` 二次缩放为 `1614×3585` 导致 `DPU9 pres=0` 黑屏。
2. **`ubwc3`（`dpu-ubwc=2`，已修 `mapLayersToPanel`）**：成功激活硬件 UBWC 4.0 直扫（`DPU9 reg=1 pres=572 fast=566 full=6 latch=572`、`PROF_UBWC mode=2 ready=1 flips=297 err=3 last=0xff0001 reg=3 hbb=16`、`fmt=800237ff/80000001`），但实拍仍为黑屏且出现 **`fsr=00000402`**（Display SMMU Translation Fault）与 `uerr=3 last=0xff0001`（`v0[1]/v1[1] = 0x00000000`，即 `kSsppSrcImgSize` 未写，且 `1284` 2-LM 对半切分为 `642` px 非 16 px UBWC tile 对齐）。因此 `ubwc5` 将默认 `ubwcMode` 退回安全值 `1u`，保证桌面清晰无故障。
3. **`ubwc4` 实拍抓获 `#58` 复现（已重新打开 `nuwa/ISSUES.md` `#58`）**：
   - 连续 3 次在启动约 `24.7–26.9s` 回退 `fastboot`。
   - 用户现场实拍屏幕确认**非显示代码问题**，而是 `#58` 复现：
     `vm_resident.c:3044 Assertion failed: vm_page_lookup(object, offset) == VM_PAGE_NULL at pc 0xffffffff00bf79ec8, lr 0x5ee217f00bf79eb8`
     `x2 (offset) = 0xfffffffbe939c000`（回绕偏移）、`pages=0x9c3ef`、`free=0x9c36f`（早期启动、用户态前）。
   - 说明 `16K` 默认关闭 `outside memory` 只能降低触发概率，未能根除 `#58`（疑似内存布局敏感的回绕偏移缺陷），须后续专项定位。
4. **`mac-mini` 连通性**：DHCP IP 已由 `.13` 变为 **`192.168.1.12`**（`wh1stl3@192.168.1.12` SSH 免密可达）；只读确认 `~/nuwa-nm-opt/` 完好（含 `native-metal-upstream`、`mesa-tu-ios-arm64e`、`iPhoneOS16.5.sdk`、`air-cache.nmpack`），本轮未改动 `mac-mini` 或任何 `enuma*` 目录，供下轮独立重编 `NativeMetal@7b8620c`。

## 5. 主机门禁结果

- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：`PASS`（`245 unique files, 0 failures, 0 historical dependencies`）
- `python3 /mnt/d/Code/PortingiOS/UniXNU-upstream/scripts/porting-record.py check --device /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa`：`PASS`（`14 structured areas checked`）
- `python3 -m unittest scripts/tests/test_nuwa_net_log_objects.py`：`5/5 OK`
- 全量宿主 C/C++ ASan+UBSan+`-Werror` 单测：**`41 C + 2 C++ ALL PASS`**（含新增 `test_nuwa_wifi_offload_host` 与含回归用例 F 的 `nuwa_dpu9_backend_host`）
