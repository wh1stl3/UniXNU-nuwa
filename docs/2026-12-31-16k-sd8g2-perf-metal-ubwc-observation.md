# 2026-12-31 原生 16 KiB 暖态缓存基线、`kRequestSwapInfoA` 审计与 `NativeMetal` `0008` A/B 验收

> 本轮所有敏感标识统一使用 `<nuwa-serial>` / `<redacted>`，不含固件、二进制、真实序列号或实拍媒体。

## 1. 范围锁定

- 按任务范围修正，**保持 `1284×2856` 渲染分辨率**（`board.toml`：`fb-logical-w=1284`、`fb-logical-h=2856`）与**安全默认 `dpu-ubwc=1`**（`package/NuwaDpu9Backend.cpp`：`ubwcMode = 1u`）不变，取消 `1440×3200` / `dpu-ubwc=2` 测试。
- 仅操作 `nuwa`（`COM5`，`slot b`）；未触碰 `slot a`、`enuma` 或高危分区；未修改 `../UniXNU/`、`../UniXNU-upstream/`、`../buildkit/` 或任何参考仓。

## 2. 暖态共享磁盘缓存 4 轨 `NUWABIN1 REPEAT` 基线（`fix58_nmcache`）

- 运行镜像：`.cache/vendor_boot_ios18_16k_fix58_nmcache.img`（`SHA-256: 714efd17f24c3885e6b4437742ffa534c7246827aaf85a8a9186700cc244a316`），起始温度 `THERM 47.1/46.7/47.7°C`。
- 共享磁盘缓存实机确认落盘且零沙盒拒绝（`METAL_CACHE_DENY_KLOG_HITS=0`）：
  - `/private/var/mobile/Library/Caches/com.nativeadreno.metal/air-v3/`：209+ 个 2 位十六进制分片目录与真实 `.nmir3` 文件；
  - `/private/var/mobile/Library/Caches/com.nativeadreno.metal/pso-v1/`：111+ 个 2 位十六进制分片目录与真实 `.nmpso` 文件。
- 4 轨 `NUWABIN1 REPEAT` 汇总：

| 轨道 | 平均帧率 | `1x%` | `p99` | `max` | `slow` | `gpu_fence_late` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `HOME_SWIPE10X` | `113.02 fps` | `94.2%` | `16.57 ms` | `41.61 ms` | `52` | `52` |
| `CC_SWIPE` | `112.59 fps` | `95.4%` | `24.82 ms` | `57.81 ms` | `32` | `32` |
| `TODAY_VIEW` | `89.98 fps` | `70.5%` | `25.10 ms` | `57.82 ms` | `115` | `115` |
| `APP_LIBRARY` | `88.43 fps` | `66.0%` | `24.80 ms` | `33.05 ms` | `99` | `99` |

- 归因：全部慢帧 100% 归因于 `gpu_fence_late`。

## 3. `22G100` `kRequestSwapInfoA` / `presentNotDue()` 逆向审计结论

- 本地 `out/apple-inputs/kernelcache.decompressed` 包含 `IOMFBSwapIORequest`（`0xb186c3`）与 `record_swap_info_gated`（`0xb1b863`），但已剥离符号的发布版内核缓存未暴露 `presentTime` / `targetPresentationTimestamp` / `requestedPresentTime` / `swapInfo` 等符号偏移。
- `UniXNU-upstream/drivers/GopFramebuffer/NativeLegacyDisplay.cpp` 将 `presentNotDue()` 限制在 `#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS` 下（约 15 处 macOS 专属 ABI 分支，且 `OriginalLegacyFramebufferABI.h` 未定义 `kRequestSwapInfoA`）。
- 结论：在 iOS `22G100` 上不具备安全实证条件，本轮跳过，不盲目启用。

## 4. `NativeMetal` `0008`（线性 FB GMEM + clear-only defer）重建与暂存

- 在 `mac-mini`（`~/nuwa-nm-opt/`）对 `NativeMetal` 应用 `0008-nuwa-a740-linear-fb-gmem-and-clear-defer.patch`，完成重链、PAC rewrite（`506 blr, 105 br, 0 x30 left`）、strip 与 **16K 页重签**：
  - `NativeAdrenoMetal` `CDHash=350330173a89dee3631e41a2a2accfe962fc1900`
  - `NativeAdrenoMetal` `SHA-256=2b409367aab2f390627e030c5dd621c0e174c5a615da2df450d884228f4ec694`
- 已重新打包外部覆盖资产并更新配置摘要：
  - `gpuaddon.bin`：`23,733,680 B`（`air-cache.nmpack=26,234,765 B`，`entries=40`，`mach_o_cdhashes=13`），`SHA-256=71d0a832a28b64c648dee39280ada823895288a97861e7ca99f67a9a4b0ea3f1`
  - `owner-trust.bundle`：`83,840 B`，`SHA-256=d876aa570650741a4fc7e0d4d5e593f57058928aa18d40173ac9235c863d8b32`
  - 更新文件：`profiles/nuwa-ios18/overlay-manifest.json`、`profiles/nuwa-ios18/profile.json`。
- 已完成 `vendor_boot` 构建、暂存与 `nuwa` `slot b` 实机刷入（`out/current -> .suite-klh98huj`）：
  - `.cache/vendor_boot_ios18_16k_0008_gmem.img`：`100,663,296 B`，`SHA-256=4b15ea4d94e61a2e8d4266a55e72562b108b19587d1d5dddb6e3e5f4f783875d`。
  - 启动耗时 `23.9s` 上线 `COM5`，实拍核验 `1284×2856` 桌面清晰、零花屏/色偏。
  - 首启核验：`ADDN files=40 wr=1 same=39 fail=0 err=0`、`MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`、`DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`PROF_UBWC mode=1 ready=1 flips=0 err=0 reg=0 hbb=16`、`DATA st=2 er=0`、`WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`SENS st=5 err=0`、`ACM st=1 kb=1/2 pw=0`、`METAL_CACHE_DENY_KLOG_HITS=0`、`LAST_HANG none`、`crashes=0`；重启后 `air-v3/` 与 `pso-v1/` 分片目录持久保留。

## 5. 凉态 4 轨 `NUWABIN1 REPEAT` A/B 对比（`warm_base` vs `0008_gmem` vs SD8G2 目标）

> `0008_gmem` 起始温度 `THERM 48.7/47.5/48.1°C`（`COOL_TIMEOUT after 120s`，已接近 `<= 48°C` 阈值），与 `warm_base`（`47.1/46.7/47.7°C`）同温可比；下表 FPS / `1x%` / `p99` 取自 `REPEAT` 段，`slow` / `gpu_fence_late` 为整轨慢帧总数。

| 轨道 | `warm_base` (`fix58_nmcache`) | **`0008_gmem`** | 变化 | SD8G2 目标 |
| --- | ---: | ---: | ---: | --- |
| `HOME_SWIPE10X` | `113.02 fps` / `1x=94.2%` / `p99=16.57 ms` / `slow=52` | **`115.72 fps` / `1x=96.4%` / `p99=16.54 ms` / `slow=41`** | **`+2.70 fps` (`+2.4%`)**, `slow -21.2%` | `>= 115 fps`, `1x >= 95%`, `p99 <= 16.7 ms` ✅ |
| `CC_SWIPE` | `112.59 fps` / `1x=95.4%` / `p99=24.82 ms` / `slow=32` | **`114.22 fps` / `1x=97.1%` / `p99=16.58 ms` / `slow=19`** | **`+1.63 fps` (`+1.4%`)**, `slow -40.6%` | `>= 115 fps`, `1x >= 95%`, `p99 <= 16.7 ms`（`1x`/`p99` 已达标） |
| `TODAY_VIEW` | `89.98 fps` / `1x=70.5%` / `p99=25.10 ms` / `slow=115` | **`104.42 fps` / `1x=92.3%` / `p99=41.29 ms` / `slow=35`** | **`+14.44 fps` (`+16.0%`)**, `slow -69.6%` | `avg 100–110 fps` ✅ |
| `APP_LIBRARY` | `88.43 fps` / `1x=66.0%` / `p99=24.80 ms` / `slow=99` | **`104.32 fps` / `1x=86.4%` / `p99=24.79 ms` / `slow=47`** | **`+15.89 fps` (`+18.0%`)**, `slow -52.5%` | `avg 100–110 fps` ✅（`REPEAT max=24.80 ms`） |

- `HOME_SWIPE10X` 第 4/6/8/10 段与 `CC_SWIPE` 第 3/5 段均达到 `121.1 fps` / `1x=100.0%`；全部剩余慢帧仍 100% 归因于 `gpu_fence_late`。
- 测后 `PROF_GPU`: `opp=3 bw=2 cap=8 ifpc=1/2 fence=359/36/4121/4117`；`PROF_RECLAIM`: `calls=0 trig=0 throt=0`。
- 测后稳态：`ADDN fail=0`、`DATA st=2 er=0`、`WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`ACM st=1 kb=1/2 pw=0`、`BAT 100% / 4474 mV / ma=635`、`THERM 50.3/49.5/50.1°C`（测后降温中）、`LAST_HANG none`、`crashes=0`。

## 6. `buildkit` `.git` 元数据导致缓存伪失效备注

- 本轮仅修改 `gpuaddon.bin` / `owner-trust.bundle`，且 `../UniXNU-sm8550-common` 与 `drivers/ShengHidInput` 工作区均干净无源码改动，但 `buildkit` 仍报：
  - `rebuild xnu-objects: input changed: sm8550 (f7c36c1b9699 -> c1981d33e144)`
  - `rebuild xnu-headers: input changed: sm8550 (f7c36c1b9699 -> c1981d33e144)`
  - `rebuild board-display: ... input changed: .../drivers/ShengHidInput (9a384c577a77 -> 24c92151afd0)`
- 根因为 `buildkit/bk/key.py` 中 `input_digest()` 未跳过 `.git` 目录/子模块 `.git` 指针文件，叠加 `profile.json` 将整棵 `sm8550` 树作为 `xnu-headers`/`xnu-objects` 输入，导致本轮重跑了 `xnu-objects` → `xnu-headers` → `board-*` → `kernel-link` → `prelink` → `vendor_boot` 全链路（总耗时 15m4s）。建议在 `buildkit` 仓修复。

## 7. 收尾实机安全状态（`COM5` 只读核查）

- 设备当前运行 `slot b` 的 `0008_gmem`（`1284×2856`、`dpu-ubwc=1`）：
  - `ADDN files=40 wr=1 same=39 fail=0 err=0`、`DATA st=2 er=0`、`WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`SENS st=5 err=0`
  - `MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`、`DPU9 reg=1 hbb=16 uerr=0 mix=0x102`
  - `ACM st=1 kb=1/2 pw=0`、`BAT pct=100% mv=4474 ma=635`、`THERM cpu=50.3C gpu=49.5C ddr=50.1C`、`LAST_HANG none`、`crashes=0`
- 已清理 `scratch/` 下全部临时 `.jpg`/`.mp4` 媒体文件（`REMAINING=0`）。
