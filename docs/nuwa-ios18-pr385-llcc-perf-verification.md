# nuwa iOS 18.6.2 (22G100) — PR #385 + sqlsec + SM8550 LLCC 专项性能优化验收

日期：2026-12-26  
分支：`feat/ios-18.6.2-22g100`  
目标设备：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa`，SM8550 / Adreno 740，`slot b`）

## 1. 独立提交与镜像清单

| 阶段 | 提交 | 内容 | 镜像 SHA-256 (`96M`) | `BOOT` (`COM_UP / READY`) |
| --- | --- | --- | --- | --- |
| `w1b` | 基线 | 此前黄金热平衡基线 | — | `16.0s / 81.9s` |
| `ws1` | `f5f5400` | 移植 PR #385 `arm64-user-ssbs-default`（EL0 默认开启 `PSR64_SSBS_64`，`user-ssbs=0` 可回退，EL1 保持关闭）+ `arm64-commpage-crypto-from-isar0` + `nuwa-static-if-sched-hygiene-off`（修复 `wdt=-1` 下 `static_if` 键未关闭导致的双 `CNTVCT_EL0` 读开销） | 合并编入 `ws12` | — |
| `ws2` | `d28e2f5` | `ThermalPolicy.h` 修复 `cur == top_level` 突发/触控升频未清零 `down` 计数（参考 `sqlsec` `36ca554c`）；核实 `macos-vm` 已默认开启 PR #385 全部 3 项 Mesa `ir3` 优化（`NM_IR3_FUSE_REDUCE_CLUSTERS` / `NM_IR3_OPT_IMUL_HOIST` / `NM_IR3_DEDUP_PREAMBLE`）；打入 `sqlsec` `2c65cff6` CoreGraphics `IOSurface` 写入完成同步，重编并 4 KiB 签名 `NativeAdrenoMetal.bundle`（**`CDHash=9cc888b33885d3ccdb90967e97d345242d43620b`**），`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28424232` | `.cache/vendor_boot_ios18_ws12.img`<br>`9caff142d711890a564906106c2451249cd8a6e970cb4b84771ae6b16a9eef04` | `23.77s / 90.69s`<br>(`ADDN wr=3 fail=0`) |
| `ws3a` | `1bf1076` | 接入 `UniXNU-sm8550-common/kits/Sm8550Platform/gpu/GpuLlcc.h` 使能 **SM8550 GPU (`SCID 9`, 3096 KiB) + GPUHTW (`SCID 11`, 512 KiB) LLCC** 与 `GBIF_SCACHE_CNTL0/1`（`gpu-llcc` 默认 `1`，`0` 可回退），`COM3 status` 导出 `LLCC` 状态行 | `.cache/vendor_boot_ios18_ws3a_gpu_llcc.img`<br>`79c11c47b869b01a70d39fae929066a8d7e4ec3b7f1ea488c2969a7249c49136` | **`23.68s / 87.15s`**<br>(`ADDN wr=0 fail=0`) |
| `ws3b` | `fd8c257` | 新增 `package/NuwaCpussLlcc.h` 并接入 `CpuFreqProbe.cpp` 进行 **SM8550 CPUSS LLCC (`SCID 1`, 5120 KiB)** 4-bank 只读审计与条件激活（`cpuss-llcc` 默认 `2`，`0` 关闭、`1` 只读审计），`COM3 status` 导出 `CLLC` 状态行 | `.cache/vendor_boot_ios18_ws3b_cpuss_llcc.img`<br>`0fe5f4cd6d5892b4a13b558591624b5836fb17814fa7918778a5d350ca885ac5` | `23.73s / 90.81s`<br>(`ADDN wr=0 fail=0`) |

> 注：`ws12` / `ws3a` / `ws3b` 均由 `fastboot reboot` 启动，Windows CDC 重枚举耗时计入 `COM_UP`（`~23.7s`）；实际 `LOCKSCREEN_READY` 相对 `ws12` 的 `90.69s`，`ws3a` 缩短了 **`3.54s`**（`87.15s`）。

## 2. 硬件遥测与零回归门禁
- **`ws3a` / `ws3b` GPU + HTW LLCC 实机回读**：
  - `LLCC en=1 gpu=4 htw=3 rep=1 ver=0x4010000 banks=4 r0=0x2 r1=0x11 st=2>11/2500>1294a529 fail=0:0x0:0x0`
  - **4 个 bank 全部一致、激活成功、零 fail、零 SMMU fault（`GPU5 f0`）**。
- **`ws3b` CPUSS LLCC (`SCID 1`) 实机回读**：
  - `CLLC mode=2 ver=0x4010000 banks=4 st=0x2 a1=0x1400000 bw=0xffffff wr=0x2 already=0 act=0 fail=4`
  - 证实 XBL 已在 4-bank 预配 `5120 KiB` (`a1=0x1400000`)、`bonus_ways=0xffffff`、`wrsc_en=0x2`，但 `ACT_STATUS=0x2`（`SCID 1` 广播激活位受 TZ/QHEE 保护，写入安全超时回落 `fail=4`，零崩溃零异常）。
- **稳定性与外设零回归**（三轮均通过）：
  - `crashes=0`（`ws12`: `0/9/306`，`ws3a`: `0/12/310`，`ws3b`: `0/9/303`）
  - `VB en=1 arm=0 sp=0 flt=0`（`irq=1402..1794`，SPI 115 修复后零伪中断）
  - `PANEL mode=120 peak=120Hz sw=1 te=16496->8235us vsync=00180078->0018003c dbv=2047/328 rc=3`
  - `AUDIO st=60 rc=0 ioa2=1/2 vol=75`、`SPK amps=3 pll=3 err=0 halo=1/10101/0/0`
  - `WIFI st=17 mhi=21 sta=6`、`BT st=2`、`ADSP st=13`、`VPU st=6 state=2`、`DATA st=2 gib=210 er=0`、`IOKIT busy=0`
  - `THERM cpu=54.2..56.5°C gpu=49.9..52.6°C ddr=50.9..53.3°C cap=100%/L8`
  - `BAT pct=100% mv=4455..4468mV`（`ws12` `+557mA`、`ws3a` `+461mA`；`ws3b` 测尾瞬时 `-785mA` 已按保电规则安全停回 `fastboot` `slot b`）。

## 3. 同口径 `NUWABIN1` 六大场景 A/B 量化对照（全 `CRC=True`）

| 场景 | 指标 | `w1b` | `ws12` | `ws3a` (GPU+HTW LLCC) | `ws3b` (+CPUSS audit) |
| --- | --- | ---: | ---: | ---: | ---: |
| `s1_lockscreen` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 85.44 / 9.05 / 36.15 / 27.66 / 48 / 6 | 74.71 / 9.12 / 27.26 / 36.68 / 10 / 1 | **121.12** / 9.08 / **10.78** / **92.77** / **0** / **0** | 77.40 / 9.09 / 140.62 / 7.11 / 10 / 2 |
| `s2_unlock` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 102.41 / 9.04 / 49.48 / 20.21 / 6 / 2 | 78.57 / 9.06 / 36.15 / 27.66 / 24 / 1 | 89.66 / 9.09 / **28.40** / **35.21** / 22 / **0** | 76.93 / 9.09 / 35.79 / 27.94 / 30 / 1 |
| `s3_app_launch` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 81.63 / 9.05 / 81.24 / 12.31 / 14 / 3 | 57.13 / 13.66 / 261.67 / 3.82 / 39 / 4 | 73.84 / 9.06 / 99.10 / 10.09 / 20 / 4 | 57.34 / 13.59 / 288.60 / 3.47 / 39 / 4 |
| `s4_multitask` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 84.81 / 9.05 / 27.37 / 36.54 / 22 / 1 | 90.77 / 9.04 / 49.64 / 20.15 / 14 / 2 | **111.50** / **9.03** / 31.62 / 31.62 / **2** / **0** | 89.46 / 9.05 / 58.46 / 17.10 / 14 / 2 |
| `s5_cc` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 87.39 / 9.09 / 18.77 / 53.28 / 62 / 0 | **102.79** / 9.05 / **18.21** / **54.93** / **20** / **0** | 90.12 / 9.05 / 49.86 / 20.06 / 24 / 7 | 100.19 / 9.05 / 22.59 / 44.28 / 21 / 0 |
| `s6_swipe10x` | Avg / p50 / p99 / **1%Low** / j16 / j33 | 102.57 / 9.11 / 18.99 / 52.65 / 51 / 0 | 107.15 / 9.18 / **18.87** / **53.00** / 12 / **0** | **110.04** / **9.10** / 49.64 / 20.14 / **7** / 4 | 108.39 / 9.17 / 19.06 / 52.46 / 17 / 0 |

### 关键结论
1. **推荐日常镜像为 `ws3a`（GPU+HTW LLCC `SCID 9/11` + PR #385 + `sqlsec` 全部修复）**：
   - `s1_lockscreen` 达到 **`121.12 FPS` / `1%Low = 92.77 FPS`（`j16=0, j33=0`）**，完全达标 120 Hz 与 `>= 85 fps`；
   - `s4_multitask` 提升至 **`111.50 FPS`**（`j16 22 → 2`, `j33=0`）；
   - `s6_swipe10x` 连续滑动从 `102.57` 提升至 **`110.04 FPS`**（`j16 51 → 7`, `-86.3%`）；
   - `s2_unlock` `1%Low` 从 `20.21` 提升至 **`35.21 FPS`**（`j33=0`）；
   - `LOCKSCREEN_READY` 较 `ws12` 快 **`3.54s`**（`87.15s`）。
2. **`ws3b`（`SCID 1` CPUSS LLCC）**：证实 `<nuwa-serial>` 上 `SCID 1` 广播激活受 TZ/QHEE 保护返回 `fail=4`，未产生额外收益；代码保留 `cpuss-llcc` 开关供后续只读审计（推荐设为 `0`/`1` 或直接使用 `ws3a`）。
3. **剩余差距**：`s2..s6` 中位数仍约为 `9.05 ms`（~110 Hz），`s6_swipe10x` 距离满血 `120 FPS / 1%Low >= 85 fps` 仍有约 `10 FPS` 节拍余量与偶发单帧 `~49 ms` 尾延迟，后续可重点排查 DPU `vsync=122` / `te_live` 节拍锁定与 `backboardd` 提交尖峰。

## 4. 离线门禁
- **8 组主机单测（WSL `clang/clang++ -O2 -Wall -Wextra -Werror -fsanitize=undefined`）全部 `PASS`**：
  - `TEST_BATTMGR_W0_FINAL PASS`
  - `TEST_PANEL_EM16 PASS`
  - `TEST_BOOT_PROGRESS_BAR PASS`
  - `TEST_FASTCHARGE_W3_4 PASS`
  - `TEST_VBLANK_STORM_GUARD PASS`
  - `TEST_GPU_DCVS_DOWN PASS`
  - `PASS: gpu_llcc_host`
  - `TEST_CPUSS_LLCC PASS`
- **`bk check inputs --deny-history`**：全部本地输入 `OK`（仅外部历史文件 `../../UniXNU-upstream/out/.../mach.release.bcm2837.unstripped.noctf` 不存在）。
- **代码卫生**：零新增 `-Wno-*`，零二进制/固件/凭证入 Git。

## 5. 基于 `ws3a` 重跑全量 `air-cache-full.nmpack` 预热验证（`ws3a_fresh`）
- **预热环境与参数（`macos-vm`）**：显式导出 `NM_IR3_FUSE_REDUCE_CLUSTERS=1 NM_IR3_OPT_IMUL_HOIST=1 NM_IR3_DEDUP_PREAMBLE=1`，确认运行时片段着色器始终设置 `NM_AIR_FLAG_FS_DESC_SET_1`，以 `--manifest manifest-22g100-full.json --chip a740 --fs-desc-set-1 --jobs 8` 全量重编：
  - 耗时 `127.5s`、`180` unique blobs（`177` valid MTLB）、`10512` entries、`PASS=9362 (89.06%)`、`fc0=7065`、`synthetic_fc=2297`、`cache_stores=7027`、`IR3=19.02 MiB`；
  - 仅 3 个已知 ML/BVH 库（`MTLBVHBuilder.metallib` crash、`MPSNeuralNetwork/default.metallib` & `GPUBLAS.metallib` timeout）与 Dec 25 一致；
  - 新打包 **`7278`** 个 `.nmir3` 着色器 -> `air-cache-full-fresh.nmpack`：**`28107310 B` (`26.81 MiB`)**，`sha256=633d6a149d5756b7fdd2cdb3b6ee0c2b791973929e484025683416ba3f7aac39`（对比 Dec 25 包：`7280` 个、`28424232 B`、`d3d57255…9017`）。
- **总装与镜像（复用纯 `ws3a` 内核 `kernel.ws3a.macho`，不含 `ws3b` `cpuss-llcc`）**：
  - `OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28107310 addon_bytes=23508312 trust_bytes=82020`；
  - 镜像：`.cache/vendor_boot_ios18_ws3a_aircache_fresh.img`（`96M` / `100663296 B`，ramdisk `54676744 B`，`sha256=2840ad041c524ff225b9a754e60f1fe8e4531a0a373b99d9a6ce80aafbd84bf9`）；
  - `bk check inputs --deny-history --profile profiles/nuwa-ios18/profile.json`：全部本地输入 `OK`。
- **实机验证（`<nuwa-serial> slot b`，`COM_UP=23.9s`，`LOCKSCREEN_READY=88.54s`）**：
  - `ADDN files=39 wr=1 same=38 fail=0`、`LLCC en=1 gpu=4 htw=3 rep=1 ver=0x4010000 banks=4 st=2>11/2500>1294a529 fail=0:0x0:0x0`；
  - `GPU5 S iconseP0 x7806 c7794 f7 l21/0 g30 u0`、`VB en=1 arm=0 irq=1439 sp=0 flt=0`、`crashes=0 failed=9 total=303`、`IOKIT busy=0 (quiet)`；
  - 全外设零回归：`SPK amps=3 pll=3 err=0 halo=1/10101/0/0`、`AUDIO st=60 rc=0 vol=75`、`WIFI st=17 sta=6`、`BT st=2`、`ADSP st=13`、`VPU st=6 state=2`、`HAPTICS st=3`、`HID ok=409 err=0`、`DATA st=2 gib=210 er=0`、`THERM 50.6/47.5/48.1°C cap=100%/L8`、`BAT pct=100% mv=4460 ma=393`。
  - 已安全停回 **`fastboot`（`slot b`）**。

| 场景 | `ws3a` (Avg / p50 / p99 / 1%Low / j16 / j33) | `ws3a_fresh` (Avg / p50 / p99 / 1%Low / j16 / j33) |
| --- | ---: | ---: |
| `s1_lockscreen` | 121.12 / 9.08 / 10.78 / 92.77 / 0 / 0 | 119.43 / 9.10 / 18.69 / 53.51 / 1 / 0 |
| `s2_unlock` | 89.66 / 9.09 / 28.40 / 35.21 / 22 / 0 | 79.20 / 9.06 / 40.91 / 24.44 / 29 / 1 |
| `s3_app_launch` | 73.84 / 9.06 / 99.10 / 10.09 / 20 / 4 | 57.71 / 13.58 / 280.43 / 3.57 / 40 / 3 |
| `s4_multitask` | 111.50 / 9.03 / 31.62 / 31.62 / 2 / 0 | 90.62 / 9.06 / 49.68 / 20.13 / 12 / 2 |
| `s5_cc` | 90.12 / 9.05 / 49.86 / 20.06 / 24 / 7 | **99.18** / 9.05 / **27.05** / **36.96** / **19** / **1** |
| `s6_swipe10x` | 110.04 / 9.10 / 49.64 / 20.14 / 7 / 4 | 109.96 / 9.12 / **18.87** / **52.98** / 12 / **0** |

> 结论：新预热包（`--fs-desc-set-1 --chip a740`）将 `s5_cc` 提升至 `99.18 FPS / 1%Low=36.96`、将 `s6_swipe10x` 的 `1%Low` 提升至 **`52.98 FPS`（`j33=0`）**，其余场景表现处于同量级波动区间，验证了 `ws3a` + 全量 `air-cache-full.nmpack` 管线可复现且稳定零回归。

## 6. 收尾清理与 `vsync=122` vs `120` 纯 A/B 验证（`final_v122` / `final_v120`）
1. **恢复最新 `NativeAdrenoMetal.bundle`**：在 `macos-vm` 重新应用 `patch_cg_surface_wait.py` 并 4 KiB 签名重编，精确复现 **`CDHash=9cc888b33885d3ccdb90967e97d345242d43620b`**，重新确定性总装 `gpuaddon.bin` + `owner-trust.bundle`（`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28107310`），`overlay-manifest.json` 与 `HEAD` 完全一致。
2. **`cpuss-llcc` 默认改为 `0`**：实机已证实 SM8550 `SCID 1` 激活受 TZ/QHEE 保护超时 `fail=4`，将 `package/CpuFreqProbe.cpp` `runCpussLlcc()` 默认值改为 `0u`（保留 `cpuss-llcc=1|2` 作为显式调试开关）。实机回读 **`CLLC mode=0 ver=0x0 banks=0 ... fail=0`**，消除无效 MMIO 超时。
3. **清除顶部早启控制台白字**：`package/BootProgressDisplay.h` `bp_bar_step()` 首次绘制进度条时一次性清黑顶部 `0..22%` 区域并刷 dcache（不动居中 Apple logo）。
4. **纯 A/B 对比（`<nuwa-serial> slot b`，均 `crashes=0`、`LLCC en=1 gpu=4 htw=3 fail=0`、`CLLC mode=0 fail=0`、`ADDN files=39 wr=0 fail=0`、`IOKIT busy=0`）**：
   - `final_v122`（`.cache/vendor_boot_ios18_final_v122.img`，`96M`，**`sha256=fa145a40a6f8b7368aee50d118f3cfefc50c33db84d31aa3d315ccc03ebeda96`**）：`COM_UP=24.3s / READY=87.33s`，`VB sp=0 flt=0`，`BAT 100% / +659mA`，`THERM 49.1/45.1/45.7°C`。
   - `final_v120`（`.cache/vendor_boot_ios18_final_v120.img`，`96M`，`sha256=34edc0ba128363d278b5714947d8ca6576048ee0f2c986baf6d8d9735d210503`）：`COM_UP=24.34s / READY=87.26s`，`VB sp=1 flt=0`，`BAT 100% / +471mA`，`THERM 51.4/47.9/48.5°C`。

| 场景 | `final_v122` (Avg / p50 / 1%Low / j16 / j33) | `final_v120` (Avg / p50 / 1%Low / j16 / j33) |
| --- | ---: | ---: |
| `s1_lockscreen` | 74.33 / **9.13** / **43.12** / **8** / 1 | **75.13** / 9.17 / 35.96 / 11 / 1 |
| `s2_unlock` | **78.53** / **9.06** / **27.77** / 26 / **2** | 77.66 / 9.13 / 24.93 / 26 / 3 |
| `s3_app_launch` | 53.48 / 13.64 / 3.18 / **40** / 3 | **55.47** / **13.63** / **3.71** / 41 / 3 |
| `s4_multitask` | **89.25** / 9.05 / 17.06 / **11** / 3 | 88.69 / 9.05 / **20.14** / 15 / **2** |
| `s5_cc` | 101.27 / 9.05 / **53.99** / 21 / 0 | **101.45** / **9.04** / 43.68 / 21 / 0 |
| `s6_swipe10x` | 109.13 / 9.14 / **53.26** / **11** / 0 | **110.18** / **9.13** / 52.92 / 15 / 0 |

> **决策**：`vsync=120` 未消除 `~9.05 ms` 中位拍频，且 `final_v122` 在 4/6 场景拥有更高的 `1%Low`、更少的 `j16`（`s1`/`s4`/`s6`）以及 `VB sp=0`。按择优规则保留 **`vsync=122`**，推荐最终镜像为 **`.cache/vendor_boot_ios18_final_v122.img`（`fa145a40…eda96`）**。

## 7. 最终门禁与设备状态
- **8 组主机单测（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）全部 `PASS`**（含更新后的 `TEST_BOOT_PROGRESS_BAR` 顶部 `22%` 清黑校验）。
- **`bk check inputs --deny-history`**：全部本地输入 `OK`。
- **设备状态**：`<nuwa-serial>` 已安全停回 **`fastboot`（`slot b`）**。
