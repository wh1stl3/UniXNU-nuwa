# 2026-12-31 原生 16 KiB `#43`/`#52`/`#60` 跨仓对齐与 `M1` 三方 A/B 验收记录

> 所有敏感标识统一使用 `<nuwa-serial>` / `<redacted>`，不含固件、二进制、真实序列号或实拍媒体。严格保持 **`1284×2856`** 逻辑分辨率与默认 **`dpu-ubwc=1`** 不变。

## 1. 已落地并实机生效的改动（`UniXNU-nuwa` `main`）

### 阶段一：内核与驱动第一梯队加固
1. **`#60 D1` 16K Jetsam 核心守护进程保护 + 750 ms 沉降**
   - `patches/xnu-11417/nuwa-jetsam-4k-guard.patch`：移除 `#if !__ARM_16K_PG__` 限制，16K 内核同样保护 `SpringBoard`/`backboardd`/`amfid`/Band 140+；增加 `jetsam-settle-max-ms=750`（每 `25 ms` 轮询 `nuwa_memorystatus_is_healthy()`，调用点均在释放 `proc_list_lock` 之后）。
   - 纯 C11 策略与单测：`package/NuwaJetsamPolicy.h`、`tests/test_nuwa_jetsam_policy_host.c`。
2. **`#60 D8` `cs_text_fixup_page` / `ml_timebase_user_fixup` 后清除 CS 验证位图**
   - 新增 `patches/xnu-11417/nuwa-text-fixup-clear-bitmap.patch`（置于 `series` 末尾，避免破坏 `nuwa-virtual-timebase-24m.patch` 上下文）：任意页被修补后调用 `vnode_pager_cs_check_validation_bitmap(..., CS_BITMAP_CLEAR)` 并直接 `return`，防止换出/重入后 `board.toml` 补丁失效。
3. **`#60 M2` 禁用 `DEVELOPMENT` 内核后台 `tailspind` `ktrace/kperf` 采样**
   - 新增 `patches/xnu-11417/native-ktrace-bg-policy.patch`（挂入 `series`，保留 `ktrace-bg=1` opt-in 及前台 Instruments）。
4. **`#60 M3` 校准 PE `powergate_latency = 12 µs`**
   - `board.toml` 与 `profiles/nuwa-ios18/boot_args.json` 添加 `armcpu-idle-latency-us=12`；为保证 `BOOT_ARGS < 608 B`，将 `package/NuwaPanelProbe.cpp` 的 `nuwa-panel-sleep` 与 `package/ShengSleep.cpp` 的 `nuwa-screen-sleep` 改为默认开启并移出命令行（最终 `BOOT_ARGS = 593 B`）。
   - 实机 `COM5 status` 验证：**`CPUW ... idle latency us=12`**（原为 `0`）。
5. **`#60 D3` `package/GpuIfpc.h` 对齐**
   - 恢复寄存器列表 `58 → 61`（追加 `UCHE_CMDQ_CONFIG` `0x0e3c`、`CP_AHB_CNTL` `0x098d`、`CP_LPAC_PROTECT_CNTL` `0x0b09`）；`sheng_gpu_ifpc_irq_poll_fence()` 轮询 `100 → 500 µs`；补齐轻载合成器恢复 `sheng_gpu_ifpc_should_pause_ex()` 并接入 `package/GpuPowerProbe.cpp`。
   - 实机 `COM5 status` 验证：**`IFPC req=1 st=2 gx=0x0 ... fail=0 ito=0 reg=61`**。
   - 单测：`tests/test_nuwa_gpu_ifpc_align_host.c`。
6. **`#60 D4` `package/CpuFreqProbe.cpp` `MemBcm` 加固**
   - 在 `initMemBcm()` 与 `applyMemBcmTier()` 清除 `RSC_DRV_IRQ_ENABLE` bit 2；`reclaimMemBcmInFlight()` 增加 `200 ms` 防死锁超时释放 `sm8550_apps_smmu_unlock()`；`applyMemBcmTier()` 在 `IOSleep(1)` 前增加 `50 × IODelay(10)` 快旋。
7. **`#60 D5` + `M4` `package/GpuPowerProbe.cpp` 与 `package/NuwaGpuHurryPolicy.h`**
   - `D5`：跨越 `50 ms` 窗口边界时清空陈旧空闲槽与 `spanActive`，并对 `wakeEnd` 加 `slewThermLevel < 2u` 门控。
   - `M4`：新增 `package/NuwaGpuHurryPolicy.h` 与 `tests/test_nuwa_gpu_hurry_policy_host.c`（32 帧滑窗内 `>= 3` 次 120 Hz 错帧且 GPU fence 晚 `< 2 ms` 时触发 5 s `top` OPP 保持，`slewThermLevel < 2u` 且可用 `gpu-hurry-speed=0` 关闭）。

### 阶段二：`mac-mini` `~/nuwa-nm-opt/` `D2`（保留）与 `M1`（隔离回退）
- **`#60 D2`（保留）**：`air_cache.cpp`、`NativeMetalPsoCache.hpp`、`NativeAdrenoMetalV2.mm` 共享缓存目录/文件创建权限由 `0755`/`0644` 升为 `0777`/`0666`（支持跨 UID 守护进程回写）。
- 最终 `16K` 重签产物：`NativeAdrenoMetal` `CDHash=e9c0fb171a126e9e9993489110fac82ecd4a09d6`（PAC rewrite `506 blr, 105 br, 0 x30 left`），`gpuaddon.bin` `23,733,688 B`（`air-cache.nmpack=26,234,765 B`，`entries=40`，`mach_o_cdhashes=13`），`vendor_boot_ios18_16k_d1_d8_align_d2.img` `100,663,296 B`（`SHA-256=1383834231413b44a4be7ebddd6c9b30669381c3cb885da16959453ebf6600d3`）。

## 2. 六方凉态 4 轨 `NUWABIN1 REPEAT` A/B 对比（`M1`、`0039` 与 `A740 HW VSC` 隔离实证）

| 轨道 | `0008_gmem` (`M1=NO`) | `m1_d1_d8_align` (`+M1`, 无 `0039`) | `d1_d8_align_d2` (`M1=NO`) | `m1_0039` (`+M1+0039`) | `a740_vsc` (`+M1+0039+VSC`) | **`a740_vsc_nom1` (`M1=NO+0039+VSC`)** |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `HOME_SWIPE10X` | `115.72 / slow=41` | `111.50 / slow=52` | `115.06 / slow=45` | `115.39 / slow=38` | **`116.27 / slow=39`** | `115.59 / 1x=96.4% / slow=37` |
| `CC_SWIPE` | `114.22 / slow=19` | `105.32 / slow=38` | **`117.57 / slow=19`** | `107.40 / slow=52` | `111.24 / slow=33` | `113.61 / 1x=97.6% / slow=15` |
| `TODAY_VIEW` | **`104.42 / slow=35`** | `84.65 / slow=119` | `101.59 / slow=49` | `99.80 / slow=54` | `99.32 / slow=60` | `101.42 / 1x=92.0% / slow=40` |
| `APP_LIBRARY` | **`104.32 / slow=47`** | `80.28 / slow=121` | `103.42 / slow=48` | `103.94 / slow=46` | `99.10 / slow=63` | `102.27 / 1x=84.6% / slow=51` |
| 四轨慢帧合计 | `142` | `330` | `161` | `190` | `195` | **`143`** |
| `PROF_GPU busy/tot` | `12.41s / 251.7s` | `16.27s / 168.4s` | **`11.38s / 185.89s (6.12%)`** | `16.00s / 243.22s (6.58%)` | `16.42s / 247.83s (6.63%)` | `14.79s / 239.21s (6.18%)` |

- **`0039` + `linear_fb_transient_extras`（`mac-mini` `emitter.cpp`，`CDHash=8b6e8bbe869ac4b87f62543941b3320596363eaa`，镜像 `.cache/vendor_boot_ios18_16k_m1_0039.img` `100,663,296 B`，`SHA-256=57703c283ab7b3cd1b8eeba7a16707d9846fd2cc8e56075a369d5f18e93d7ea0`）实证**：
  - 4 屏（主屏 / 负一屏小组件 / 控制中心 / App 资源库）目视清晰无花屏无伪影，`ADDN fail=0`、`CPUW idle latency us=12`、`IFPC reg=61`、`METAL_CACHE_DENY_KLOG_HITS=0`、`LAST_HANG none`、`crashes=0`。
  - **彻底消除了单开 `M1` 导致的 `-23 fps` 暴跌**：`APP_LIBRARY` 从 `80.28 → 103.94 fps`（`FIRST: 76.04 → 103.00 fps`, `slow: 121 → 46`），`HOME_SWIPE10X` 从 `111.50 → 115.39 fps`（`slow: 52 → 38`），`TODAY_VIEW` 从 `84.65 → 99.80 fps`。
- **`0040` 核查结论**：`nuwa` 当前 `NativeAdrenoMetalV2.mm`（`1077–1095`, `32928–32930`）与 `gmem_a740.cpp`（`2849`, `2936`, `3044`）**已内置**等价按 pass `DontCare` 映射逻辑（`DontCare` 时跳过 `BLIT_EVENT_LOAD`/`STORE`），无需额外移植 `0040`。
- **`a740_vsc`（`m1_0039` + A740 HW VSC + FB-fetch VSC + `pass_draw_count <= 64u`，`CDHash=19f5c45e8e9832924da0871dfbc9fe572e14e821`，镜像 `.cache/vendor_boot_ios18_16k_a740_vsc.img` `100,663,296 B`，`SHA-256=df0e8eb822871fe53b5bbd77bf8154a38f660f8ab47ef57dbf5127d7ad93fd90`）实证**：
  - 4 屏目视清晰无花屏无色偏，`GPU5 f0`，`ADDN fail=0`，`METAL_CACHE_DENY_KLOG_HITS=0`，`LAST_HANG none`，`crashes=0`。
  - **`HOME_SWIPE10X` 创新高 `116.27 fps`**（`p99=16.53ms`, `max=33.04ms`, `slow=39`；`seg 4/6/8/10 = 121.1 fps / 100% 1x`）；`CC_SWIPE` 较 `m1_0039` 恢复 **`+3.84 fps`**（`107.40 → 111.24 fps`, `slow: 52 → 33`）。
  - 对比 `d1_d8_align_d2`（`M1=NO`）：`a740_vsc` 在 `HOME_SWIPE10X` 领先 `+1.21 fps`，但 `CC_SWIPE`（`111.24 vs 117.57`）、`TODAY_VIEW`（`99.32 vs 101.59`）、`APP_LIBRARY`（`99.10 vs 103.42`）及 `PROF_GPU busy/tot`（`16.42s/247.83s` vs `11.38s/185.89s`）仍不如 `M1=NO` 方案。在 `color[0]` 仍为线性 `1284×2856` 的前提下，启用 `M1`（`supportsMemorylessRenderTargets = YES`）带来的额外 binning / `tile_load` / `tile_store` 开销抵消了省下的第二附件访存带宽。

- **`a740_vsc_nom1` 纯对照（`M1=NO` + `0039` + `A740 HW VSC` + `FB-fetch VSC` + `pass_draw_count <= 64u` + `D2`，`CDHash=68dcdf233dcebe824c3b34ff4c291877a2a566d8`，镜像 `.cache/vendor_boot_ios18_16k_a740_vsc_nom1.img` `100,663,296 B`，`SHA-256=4b8ca99ef395633ebb173fbc22cd41f851aa4965c62d190cbc09afe1ed94ac0a`）实证**：
  - 4 屏目视清晰无花屏无色偏，`GPU5 f0`，`ADDN files=40 wr=0 same=40 fail=0 err=0`，`METAL_CACHE_DENY_KLOG_HITS=0`，`IFPC fail=1 ito=0 reg=61`，`LAST_HANG none`。
  - **直接实证 `M1`（`supportsMemorylessRenderTargets=YES`）是此前性能与功耗回退的主因**：保持 `0039+VSC` 完全不变仅关掉 `M1` 后，`CC_SWIPE` `slow: 33 → 15`（`111.24 → 113.61 fps`）、`TODAY_VIEW` `slow: 60 → 40`（`99.32 → 101.42 fps`）、`APP_LIBRARY` `slow: 63 → 51`（`99.10 → 102.27 fps`, `REPEAT max=24.84ms`）、`HOME_SWIPE10X` `slow: 39 → 37`（`115.59 fps`）、`PROF_GPU busy/tot` 由 `6.63%` 降至 `6.18%`。
  - **对比 `d1_d8_align_d2`（同为 `M1=NO`）**：`a740_vsc_nom1` 将 4 轨总慢帧从 **`161` 压至 `143`**（其中 `HOME 37 vs 45`、`CC 15 vs 19`、`TODAY 40 vs 49` 三轨创或追平新低），`d1_d8_align_d2` 在平均帧率上略高（`CC 117.57 vs 113.61`、`APP_LIB 103.42 vs 102.27`）。两者 `vendor_boot` 均已暂存于 `.cache/`。

## 3. 最终实机安全与门禁状态

- `slot b` 当前运行 `vendor_boot_ios18_16k_a740_vsc_nom1.img`（`21.2s` 上线 `COM5`；已暂存 `vendor_boot_ios18_16k_d1_d8_align_d2.img` 供随时切换）：
  - `ADDN files=40 wr=0 same=40 fail=0 err=0`、`MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`
  - `CPUW idle latency us=12`、`IFPC req=1 st=2 gx=0x0 off=934 on=13057 fw=6 ret=78 fail=1 ito=0 reg=61`
  - `DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`GPU5 S MapsP1 x26971 c26962 f0`
  - `DATA st=2 er=0`、`WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`ACM st=1 kb=1/2 pw=0`
  - `LAST_HANG none`、`METAL_CACHE_DENY_KLOG_HITS=0`
  - 测后静置：`BAT 100% / 4468 mV / ma=0`、`THERM cpu=49.5C gpu=49.1C ddr=49.7C`。
- 临时媒体清理：`scratch/` 下全部 `.jpg`/`.mp4` 已清空（`REMAINING=0`）。
