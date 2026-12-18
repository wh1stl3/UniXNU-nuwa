# nuwa `AdrenoMetal` → `UniXNU/NativeMetal`（零 Vulkan 原生 Metal）迁移记录（2026-12-18）

## 1. 概述与基线
- **设备 / 系统**：Xiaomi 13 Pro (`nuwa`, SM8550 / Adreno 740, `<nuwa-serial>`)，iOS 16.7.16 (`20H392`)，XNU `8796.141.3`。
- **起始基线**：`UniXNU-nuwa@0fae086` + `uefi-nuwa@010768e` + `DarwinBoot@59fcf5d` + 共享只读 `UniXNU/`（`Adreno740@5c79c4f`，零脏提交）。
- **上游参考源**（全部隔离在 `.bk-cache/nativemetal-work/`，严禁修改原仓、严禁跨用 `enuma` 资产）：
  - `UniXNU/NativeMetal@677cdbb`（主线，BSD-2-Clause-Patent，原生 A740 PM4 + `air-to-nir` + Mesa `ir3` + GMEM/VSC；已含 iPhoneOS SDK 宏与 `MD_OLD_NODE` bitcode v1 支持）
  - `FoXLinne/NativeMetal@4462109`（`port/marble-a725-ios18`，复用 `f3cfc3e` 无 scheme 绝对 metallib 路径修复）
  - `Allenwdk/NativeMetal@d3eaca6`（已核对 bitcode v1 AIR 兼容，主线 `677cdbb` 已包含）
- **硬边界核验**：
  - `UniXNU/` 保持 100% 只读零脏提交；
  - `BOOT_ARGS = 602 B < 608 B`（零新增默认参数）；
  - `kernel.macho.gpuaddon` 完整保留 `unixnu-wpa_supplicant 2.12`、`20H392` `launchd.plist` + `.sig`、`NuwaAudio.driver` 及全部有效 CDHash，过 `NGPUADD2` + `ValidTrustCaches` 构建门禁；
  - 100% 保留 `0fae086` 旧产物备份（`.bk-cache/adrenometal-backup-0fae086/`）与一键回退开关（`NUWA_GPU_DRIVER=adrenometal` + `scripts/stage_nuwa_nativemetal_addon.py --mode adrenometal`）。

---

## 2. 阶段 1：内核 ABI 核对（`Adreno740@5c79c4f` vs `NativeMetal@677cdbb`）
核对 `UniXNU/drivers/Adreno740/NativeAdrenoABI.h` 与 `UniXNU-NativeMetal/rust/backend-xnu-adreno/src/abi.rs`：
- **Methods 1–19 100% 一致**：`NativeAdrenoMethodSubmitManifest = 19`、`NativeAdrenoAbiSubmitManifest = 4080 B`、`NativeAdrenoParamsSubmitManifest = 8`、`SubmitManifestSeed = 16`、`StatusPage = 32`（`R2-1` 只读共享状态页）。
- `NativeMetal` 运行时自动探测并从 Method 21（`SubmitManifestFlex`）回落至 Method 19（`SubmitManifest`）。
- **结论**：**零内核补丁、零 ABI 修改**。

---

## 3. 阶段 2：iOS 16.7 (`20H392`) 适配与 4 项点亮根因修复
交叉编译环境：`macos-vm:~/nuwa-nativemetal-ios16/`，`arm64-apple-ios16.0`（`iPhoneOS16.5.sdk`，非 PAC），复用 `~/nuwa-gpu-ios16/build/mesa-tu-ios16/` 中预编的 11 个 `arm64-apple-ios16.0` Mesa `ir3`/`nir`/`util` 静态库，完全移除 `libvulkan_freedreno.dylib`（`17.3 MB`）。

归档补丁位于 `patches/native-metal/`：
- `nmv2_ios16_sdk_compat.h`：补齐 `iPhoneOS16.5.sdk` 缺失的 iOS 17/18 声明（`MTLAllocation`、`MTLResidencySet`、`MTLBufferSparseTier`、`MTLTextureSparseTier`、`MTLShaderValidation`、`MTLDataTypeBFloat*`、`MTLAttributeStrideStatic`、`#define MTLFunctionReflection NSObject`）。
- `0002-ios16-nativemetal-compat.patch`（99 行统一补丁，基于 `UniXNU/NativeMetal@677cdbb`，内含 `FoXLinne@f3cfc3e` 无 scheme 绝对 metallib 路径修复，并解决以下 4 项实机点亮根因）：
  1. **IOKit install-name（构建脚本）**：`iPhoneOS16.5.sdk` 链接生成 macOS 路径 `/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit`，导致 `dlopen` 静默失败 → `install_name_tool -change` 修正为 `/System/Library/Frameworks/IOKit.framework/IOKit`；
  2. **iOS 浅层 Bundle 布局**：`nm_check_publish_marker()` 原按 4 层 macOS 路径查找 `NativeAdrenoMetal.publish` → 兼容 2 层 iOS 浅层目录 `NativeAdrenoMetal.bundle/NativeAdrenoMetal`；
  3. **iOS 16 `QuartzCore` `pixelFormat 551` 崩溃**（`COREANIMATION code=4 spec=P0551Xm_TlutA2Xhf_Isrc_Isrc`）：`NativeAdrenoMetalV2.mm` 关闭 `supportsExtendedXR10Formats`/`isRGB10A2GammaSupported`/`supportsExtendedYUVFormats`，注入 iOS 16 `CA_DISPLAY_EDR_HEADROOM=1` / `CA_FORCE_FP16_FRAMEBUFFER=0` / `CA_ALLOW_EDR_MIRRORING=0` / `CAEnableDeepFramebuffer=false`，并在 Rust FFI `nm_v2_map_mtl_pixel_format` 中兜底映射 `550/551/554/555 → Bgr10A2Unorm`、`552/553 → Rgba16Float`；
  4. **iOS 16 `QuartzCore` `fixed_frag_lph_cph` AIR 采样器指针加载崩溃**（`COREANIMATION code=7 unsupported load result type`）：通过离线解析 `20H392 QuartzCore/default.metallib` 定位到该着色器对 `Select(cond, @_ZL14unused_sampler, %sampler_param)` 做 GEP 后加载 `struct._sampler_t*`，在 `air_to_nir.cpp` `lower_load` 指针分支补齐 `ConstGlobalData`/`Invalid`（死常量空指针）与直接 `Sampler`/`InlineSampler`/`Texture` 引用的处理。

构建与签名产物：
- `NativeAdrenoMetal`：`17,014,848 B`（4 KiB 签名 `CDHash=ce9e018a96483d175547f9ef8268b460e747d6ac`，零 `libvulkan_freedreno.dylib`）
- `kernel.macho.gpuaddon`：`17,224,232 B`（**16.4 MiB**，较旧 `AdrenoMetal` `25.0 MiB` 缩减 **8.6 MiB / -34%**），`NGPUADD2 entries=58`，`SHA-256=a9a87a3abaa4cf9417eaedc14cf8d8f91f099e79fa43ca422f5b7e6dd07602f7`
- `kernel.macho.trustcache`：`69,692 B`（34 modules，`ValidTrustCaches` PASS），`SHA-256=1d22ea056a1290d22e0c372f6d0a90508d3dd5a807a4b6385e90a93bbc5bb92b`
- `vendor-boot-0.bin`：`SHA-256=8cbcb20c87c08d05ac79a42e2f75e881d5ebfc549876e26a721fd32d3b3a18e5`

---

## 4. 阶段 3：实机 L1 / L2 / L3 验收与 A/B 对比（`<nuwa-serial>`）

| 指标 | 旧基线 `AdrenoMetal` (`0fae086`) | 新 `UniXNU/NativeMetal` (`8cbcb20c`) | 结论 |
| --- | --- | --- | --- |
| `gpuaddon` 体积 | 25.0 MiB（含 17.3 MB Turnip） | **16.4 MiB**（零 Vulkan dylib） | **-8.6 MiB (-34%)** |
| 系统崩溃（`crashes`） | `0` | **`0`**（`t=176s`，`backboardd`/`SpringBoard`/`chronod`/`mediaserverd` 零崩溃） | PASS |
| GPU 故障 / 恢复（`GPU8 flt` / `MF fail`） | `0` / `0` | **`0` / `0`**（`FENCE b=290`，零故障零恢复） | PASS |
| 显示直扫（`flips` / `dir` / `cpy`） | `dir=100%`, `cpy=0` | **`flips=283`, `dir=283`, `cpy=0`** | PASS |
| 10× 连续滑动峰值帧率（`DISP fps / pk`） | `59.9–60.3 / pk=60.9 FPS` | **`60.4 / pk=60.8 FPS`**（`VB en=1 irq=317 sp=0 flt=0`） | **持平满帧** |
| `backboardd` BO 显存峰值（`BO[0] mb`） | ~45–60 MB | **`live=22 pk=28 mb=6/29`**（峰值仅 **29 MB**） | **显著下降** |
| 静置温度（`THERM` @ `t=176s`） | `cpu ~39–41°C` | **`cpu=36.9°C gpu=36.9°C ddr=37.0°C`** | **更凉爽** |
| 充电与功耗（BC 1.2 CDP） | `-357 mA` 净充 | **`-390 mA` 净充**（`bat=100% 4459mV`, `usb=1/4831mV/828mA`） | **净充更优** |
| 全栈 L3（Wi-Fi / Audio / UFS / RAM / PSCI） | PASS | **`WIFI st=12 ctl=sess:1/conn:1/disc:0 bss=24`**, **`SPK st=3 otp=69/0`**, **`AUD svc=1/1/2/3`**, **`DATA st=2 er=0`**, **`MEM 9214MB`**, **`PSCI att=110 pd=110 err=0`** | **全栈零回归** |

---

## 5. 一键切换 / 回退指南
默认已切换至 `nativemetal` 并固化至 `slot b`（设备在 BC 1.2 CDP `-390 mA` 净充下留驻系统）。如需回退至旧 `AdrenoMetal`：
```bash
# 1. 恢复旧 gpuaddon 与 trustcache（自动过 NGPUADD2 + ValidTrustCaches 门禁）
python3 scripts/stage_nuwa_nativemetal_addon.py --mode adrenometal
# 2. 使用旧配置重新打包 vendor-boot
NUWA_GPU_DRIVER=adrenometal python3 profiles/nuwa/build.py --to vendor-boot --allow-9p
```
或直接刷回备份镜像：`.bk-cache/adrenometal-backup-0fae086/vendor-boot-0fae086.bin`。

## 6. 离线预编译 `air-cache.nmpack`（2026-12-18 补充）
- 在 `macos-vm` 构建原生 macOS Mesa 编译器静态库（`libnir.a`/`libfreedreno_ir3.a`，46 s），使用 `UniXNU-NativeMetal/cpp/air-to-nir/tools/{precompile_corpus.py,pack_air_cache.py}`（封装脚本 `scripts/precompile_nuwa_aircache_macos.py`）离线扫描全量 `20H392` `139` 个去重 `.metallib`（`8,326 / 9,379` 着色器通过，**88.77%**，`fc0=6196`、`synthetic_fc=2130`），打包 **`6,434`** 个 A740 IR3 着色器为单文件 `NMAIRPK1` 索引包 `NativeAdrenoMetal.bundle/air-cache.nmpack`（原始 `23.28 MiB`，zlib 压缩 `8.09 MiB`，`SHA-256=11998a744a358a4e...`）。
- 4 KiB 重签 `NativeAdrenoMetal.bundle`（`CDHash=30a3653f5e67656fe0aac80ff892866e14b800ba`）并打入 `kernel.macho.gpuaddon`（总大小 `24.38 MiB` / `25,568,912 B`，仍小于旧 `AdrenoMetal` 的 `25.0 MiB`；`NGPUADD2 entries=59`，`SHA-256=53e6e92a...`；`trustcache SHA-256=3df2b308...`）。
- 实机 `<nuwa-serial>` 验证（`vendor-boot-0.bin SHA-256=8d46685f...`）：`crashes=0`、`flips=302 dir=302 cpy=0`、`pk=61.2 FPS`、`VB irq=338 sp=0 flt=0`、`GPU8 flt=0`、`BO[0] mb=6/28`、`WIFI bss=24`、BC 1.2 CDP 净充留驻系统；同时实测定位冷启大头为 UFS 读取（`total read=60.6s`，占 ~65%），`air-cache.nmpack` 主要消除系统框架与 App 首次打开时的现场着色器编译卡顿。

## 7. 附属修复
- `package/nuwa-watchdog/nuwa_watchdog_policy.c`：同步将 `lite_jobs` 中锁屏壁纸进程名更新为实机真实 Bundle ID（`com.apple.WatchFacesWallpaperSupport.KaleidoscopePoster`、`com.apple.NanoUniverse.AegirProxyApp.AegirPoster`）。
