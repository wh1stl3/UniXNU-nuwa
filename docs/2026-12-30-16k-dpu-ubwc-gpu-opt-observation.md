# 2026-12-30 — 原生 16 KiB DPU 9.0 UBWC 4.0 就绪、GPU 主动回收与系统微优化观测

## 1. 摘要与构建产物

- **活动分支**：`UniXNU-nuwa` `main`（基于 `9213b11`）；`UniXNU-sm8550-common` 与 `uefi-nuwa` 保持各自 `feat/ios-18.6.2-22g100` HEAD。
- **Build 1（`ubwc1`）产物**：`.cache/vendor_boot_ios18_16k_ubwc1.img`（`100,663,296 B`，SHA-256 `0cf3fa0934be4c6006873739d57b85362e86b0b7c9dd7d3aa6d073fb0a09e6d3`），全部 9 个 `buildkit` stage `executed`（`partial=false`）。
- **核心落地项**：
  1. **DPU 9.0 UBWC 4.0 显示直扫后端就绪（`#31` / `#43` / `#52` ④）**：
     - 恢复并适配 `package/NuwaDpu9Backend.cpp`（基于 `56b0ae9`，保留 `nuwa` 真实 2-LM `1440×3200` / `720×3200` + `1284×2856` QSEED4 `preservedBoot2Lm` 缩放），默认 `dpu-ubwc=1`（保留 `dpu-ubwc=0` 与 `dpu9=0` 回退）。
     - `package/NuwaStage1Stubs.cpp` 增加 `#ifndef NUWA_DPU9` 保护；`scripts/build-nuwa-legacy-display-27.py` 与 `profiles/nuwa-ios18/profile.json` 接入 `NuwaDpu9Backend.cpp`。
     - 恢复 `package/tests/nuwa_dpu9_backend_host.cpp` 并条件接入 `.github/workflows/ci.yml`。
  2. **GPU `memstat_purge_caches()` 零锁主动回收（`#52` ③）**：
     - `package/common/NuwaGpuLedgerPolicy.h` 新增 `nuwa_gpu_reclaim_should_trigger()`（默认最小间隔 `200 ms`、可用内存阈值 `1024 MiB`），补齐 `tests/test_nuwa_gpu_ledger_host.c` 单测。
     - `patches/components/Adreno740-nuwa-gpu-ledger.patch` 导出零锁 `extern "C" uint32_t nuwa_gpu_jetsam_reclaim(uint32_t reason)` 与 `native_adreno_reclaim_diag[4]`，`pressure` 标志改为原子读写。
     - 新增 `patches/xnu-11417/nuwa-gpu-memstat-purge.patch`（已挂入 `series`），在 `bsd/kern/kern_memorystatus.c` `memstat_purge_caches()` 末尾通过弱符号调用（`nuwa-gpu-reclaim=0` 可关闭）。
  3. **`COM5 prof` 遥测扩展**：`package/nuwa-usb-debug/NuwaUsbDebug.cpp` 新增 `PROF_UBWC` 与 `PROF_RECLAIM` 输出行。

## 2. 实机验证（仅刷 `nuwa` `slot b`）

- **视觉与子系统健康**（`COM5` + Webcam `OsmoAction5pro` 本地核验，零图片入 Git）：
  - 锁屏与负一屏画面清晰锐利、色彩准确、零花屏、零色偏。
  - `DPU9 reg=1 pres=0 fast=0 full=0 latch=0 hbb=16 uerr=0 mix=0x102`
  - `PROF_UBWC mode=1 ready=1 flips=0 err=0 last=0x0 reg=0 hbb=16`
    - 注：硬件 UBWC 4.0 解码器已就绪（`ready=1 hbb=16 uerr=0`），`reg=0 / flips=0` 是因为当前预编译 `NativeAdrenoMetal`（`6e484f52`）尚未启用 UBWC companion 注册与磁盘缓存。
  - `PROF_RECLAIM calls=0 trig=0 throt=0 last=0`、`GPUL=1315/0/0/0`（1315 次图形显存记账全成功、零错误、零拒配）。
  - `ADDN files=40 same=40 fail=0`、`DATA st=2 er=0`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`ACM st=1 kb=1/2 pw=0`、`IOKIT busy=0`、`IFPC fail=0`、`LAST_HANG none`、`crashes=0`。
  - 测后桌面静置：`CPUFREQ d0:307 d1:499 d2:595 L3:307`、`THERM 47.9/47.5/47.7°C`、`BAT 100%/4483mV/ma=550`（正向充电；测试途中瞬时最低 `ma=-39`，全程 `<= 100 mA` 净放电红线）。

## 3. 凉态 4 轨 `NUWABIN1 REPEAT` A/B 对比（`opt2` vs `ubwc1`）

起始温度：`opt2` `47.5/47.1/47.3°C`，`ubwc1` `47.1/47.1/47.3°C`（同温凉态）。

| 轨道 | `opt2` REPEAT avg / 1x% / p99 | `ubwc1` REPEAT avg / 1x% / p99 / max | 变化 | 慢帧归因 |
| --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` | `114.25 fps` / `95.3%` / `16.60 ms` | **`115.33 fps`** / **`95.5%`** / **`16.53 ms`** / `33.04 ms` | **`+0.95%`** | `gpu_fence_late=47` (100%) |
| `CC_SWIPE` | `114.46 fps` / `96.2%` / `16.56 ms` | `104.85 fps` / **`96.8%`** / `74.33 ms` / `115.71 ms` | `1x +0.6%`（2 尾帧拉低均值） | `gpu_fence_late=19`, `ca_cpu_late=1` |
| `TODAY_VIEW` | `95.54 fps` / `81.7%` | `94.82 fps` / `80.7%` / `33.14 ms` / `90.89 ms` | `-0.75%`（噪声内） | `gpu_fence_late=78` (100%) |
| `APP_LIBRARY` | `92.60 fps` / `71.3%` / `24.80 ms` | **`92.88 fps`** / **`71.7%`** / **`24.77 ms`** / **`24.83 ms`** | **`+0.30%`**, `max` 收敛 | `gpu_fence_late=86` (100%), `ca_cpu_late=0` |

## 4. 审计结论与后续待办

- **`presentNotDue()` 2:2 等距呈现（`#43` / `#52` ④）**：`scripts/build-nuwa-legacy-display-27.py` 生成的 `OriginalLegacyFramebufferABI.h` 未定义 `kRequestSwapInfoA` 且未启用 `NATIVE_LEGACY_MACOS`，严禁盲读错误偏移；待后续从 `22G100` `kernelcache` 逆向实证请求时间戳偏移后再接入。
- **`NativeMetal@7b8620c` 升级（`#43` / `#52` ①）**：`.cache/overlays/gpu-nativemetal/addons/NativeAdrenoMetal.bundle/gpu-build.json` 确认当前 `NativeAdrenoMetal`（`6e484f52`）系 macOS 主机（`/Users/wh1stl3/ios18-rt/`，依赖 Xcode iOS SDK）构建产物；`patches/native-metal/0001..0006` 均针对 macOS 路径。当前 Windows+WSL 环境无 macOS SDK 重编，待切回 macOS 构建机合入 `7b8620c`（并行着色器编译、`nircache`/`pso-v2`/`air-v3` 落盘与 UBWC companion 提交）。
- **Wi-Fi 硬件校验和卸载（`#52` ⑤）**：核查确认 `drivers/Ath12kWifi/src/nw_mainline.c` 已实现 `apply_tx_csum()`（`nw_wifi_tx_packet_ex`），但 `package/WifiNet.cpp` 尚未调用 `ifnet_set_offload` 传递校验和标志，可作为下一轮低风险微优化。
- **Video / 守护进程（`#52` ⑥ / `#57`）**：`package/video/NuwaVideoProbe.cpp` 无热路径多余 `dc civac`；实机 `COM5 stall` 确认 `audiomxd` 与 `logd` 全员睡眠无 CPU 漏电（`nuwa` 无 `logdump`）；`klog` 观察到 `spaceattributiond` 1388 秒重启 439 次，待后续评估隔离。
- **偶发早期 SMP 断言**：本轮切换刷机期间，`opt2` 与 `ubwc1` 各出现过一次 `cpu_common.c:862 Assertion failed: getCpuDatap()->cpu_signal == SIGPdisabled (0 == 2147483648)` 退回 fastboot（重刷/重启即恢复 `21.2s` 上线），非 Build 1 独有，需后续跟踪 `ArmCpu` 早期 `cpu_signal` 初始化时序。
- **BuildKit 代理提示**：`bk build` 会清理子 stage 环境变量，若 `prepare-xnu-source.py` 需经代理访问 GitHub，须通过 `bk build --environment <local-proxy-env.json>` 透传（严禁硬编码代理地址进 Git）。

## 5. 主机门禁结果

- `bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：`PASS`（`244 unique files, 0 failures, 0 historical dependencies`）
- `porting-record.py check --device UniXNU-nuwa`：`PASS`（`14 structured areas checked`）
- `python3 -m unittest scripts/tests/test_nuwa_net_log_objects.py`：`5/5 OK`
- 全量宿主 C/C++ ASan+UBSan+`-Werror` 单测：`40 C + 2 C++ ALL PASS`（含新增 `test_nuwa_gpu_ledger_host` 限频用例与恢复的 `nuwa_dpu9_backend_host`）
