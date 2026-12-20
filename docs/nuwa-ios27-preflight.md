# nuwa iOS 27.0.1 (24A446 / arm64e / D94AP) 前置准备与迁移设计报告

> 日期：2026-12-19
> 分支：`feat/ios-27.0.1-24a446`（基于 `main` `@d5ab2c6`）
> 状态：前置调研与迁移设计完成，**暂未改动构建/刷机、未触碰设备，Stage 1 待用户确认后启动**。

---

## 1. iOS 16.7.16 里程碑冻结与分支状态

| 仓库 | 类型 | 名称 | 指向提交 | 远端推送状态 |
| --- | --- | --- | --- | --- |
| `nuwa/UniXNU-nuwa` | Annotated Tag | `milestone/ios-16.7.16-20h392` | `d5ab2c6`（`main`） | 已推送至 `origin` |
| `nuwa/UniXNU-nuwa` | 分支（冻结） | `main` | `d5ab2c6` | 冻结不动，与 `origin/main` 同步 |
| `nuwa/UniXNU-nuwa` | 新开发分支 | `feat/ios-27.0.1-24a446` | `d5ab2c6`（当前工作分支） | 已推送并跟踪 `origin/feat/ios-27.0.1-24a446` |
| `nuwa/UniXNU-sm8550-common` | Annotated Tag | `milestone/ios-16.7.16-20h392` | `2dc650c`（`main`） | **仅本地保留**（`origin` 指向官方 `UniXNU/UniXNU-sm8550-common`，未向官方仓推送） |

- `nuwa/UniXNU-nuwa` 工作树在冻结前已确认无未提交源码改动（仅保留 `.bk-cache/` 与 `.bk-work/`）。
- `nuwa/UniXNU-sm8550-common` 本轮暂未新建 `feat/ios-27.0.1-24a446` 分支；待正式启动 Stage 1 同步 `507be68` 时再拉取同名分支。

---

## 2. 上游与本地参考仓同步摘要

全部仓均通过 `http://127.0.0.1:7890` 以只读 `git pull --ff-only` 同步（`rc=0`，未修改全局 git 配置，未触碰根目录 `UniXNU/`）：

| 仓库 | 分支 | 同步前 | 同步后 | 新增提交 | 关键新特性与破坏性变化 |
| --- | --- | --- | --- | --- | --- |
| `UniXNU-upstream/` | `main` | `036dcad` | `e7b934c` | +57 | 新增 **UBWC 4.0 scanout**（`GopFramebuffer` & `NativeMetal`）、`zero-config-v4` 嵌入式 payload、`CoreFP libc++_shared.so`、16K AirDrop 签名、27.0.1 userland 4K AppSync 与符号修复、`QcomGeniSpi`/`DarwinBoot`/`XnuPrelink` 更新 |
| `UniXNU-sm8550-common-upstream/` | `main` | `2dc650c` | `507be68` | +2 | 主流化 `NativeMetal`/`QcomIris`/`NativeIOA2Audio`，新增 `kits/Sm8550Platform/dpu/`（DPU 9.0 目录/色彩/平面/同步）与 `kits/Sm8550Platform/ipc/`（Glink/MDT/QMP/RPMh/SMEM/SMP2P/AudioReach/GPR） |
| `pubglite55-UniXNU-nuwa/` | `a-track-ios18` | `2b6a816` | `d7ed79d` | +7 | shader 内计算 extended-range blends、新机空白 Data store 自动初始化、`SHNGROOT` 4 KiB manifest hash、100 GiB Data seed 工具与取消破坏 `22G100` swap 的 `backboardd` EDR env |
| `Kerfand-UniXNU-fuxi/` | `main` | `ec093b1` | `3646a69` | +14 | `fuxi` iOS 27 显示、电源、无线与启动文档/记录更新，蓝牙发现、手电筒 UI、Files 崩溃与自动亮度修复 |
| `UniXNU-sheng/` | `main` | `d2e65cc` | `c47c499` | +48 | SM8550 DPU 9.0 **UBWC 4.0** 对齐（`dpu-ubwc=2`）、`ShengUfs` 栈溢出修复、`wifi` 唤醒等待 MHI M3 退出、macOS `32 KiB` 内核栈、`tmp-dyld-cs-workaround` |
| `yigezhong011-unixnu-fuxi/` | `ios27-clean-v1` | `60d11e4` | `60d11e4` | 0 | 已是最新 |

---

## 3. `UniXNU-upstream` 组件与工具链版本清单（`e7b934c`）

| 组件 / 工具 | 路径 | 当前 Submodule / 固定提交 | 说明 |
| --- | --- | --- | --- |
| `NativeMetal` | `drivers/NativeMetal` | `82c2454f2289ec37954a408a5d9f8cbb690046c2` | 零 Vulkan 原生 Metal，已合入 UBWC 4.0 与 27.0.1 修复 |
| `Adreno740` | `drivers/Adreno740` | `0bd6c5e4528833401bd635224862c3f111587866` | Adreno 740 IOKit 加速器 |
| `GopFramebuffer` | `drivers/GopFramebuffer` | `8bb92fc1e1704e56be1f21cc49e606846bc11f9b` | 含 UBWC 4.0 scanout 支持 |
| `DarwinBoot` | `drivers/DarwinBoot` | `28bf7aead2e1aa5db8433c58db5d3c9bad8bc71d` | 引导器与 v4 payload 支持 |
| `RamBlock` | `drivers/RamBlock` | `847e7207056bd9d2b93543b43cc272fdf6ebf57d` | 并发 `directReadWrite` |
| `XnuPrelink` | `kits/XnuPrelink` | `1e1e0f006da7a807e96e91f5919cff16255aa514` | Fileset prelink 工具链 |
| `QcomGeniSpi` | `drivers/QcomGeniSpi` | `d73c35bae52f2404477c352239920ca5df8fba01` | GENI SPI 控制器 |
| `NativeIOA2Audio` | `drivers/NativeIOA2Audio` | `b96ef3d69b65cd8a63dbb682481dc4711539c235` | 原生音频驱动 |
| `QcaBluetooth` | `drivers/QcaBluetooth` | `f61266ce4e54bafd0986f967201b0fcc77406f6f` | `components.toml` 声明支持 `ipados-27.0.1-24A446` |
| `QcomIris` | `drivers/QcomIris` | `99942ebc94a8c3bfff8217fae3c12af66b0a4817` | `components.toml` 声明支持 `ipados-27.0.1-24A446` |
| `Ath12kWifi` | `drivers/Ath12kWifi` | embedded (`drivers/Ath12kWifi`) | 主线 `nw_abi` Wi-Fi |

---

## 4. `iPhone 16 Pro Max (iPhone17,2 / D94AP)` + `24A446` 现成资产清单

### 4.1 `UniXNU-upstream/`（官方基座）
- **OS Profile**：`profiles/os/ipados-27.0.1-24A446/profile.toml`（官方默认指向 `iPad17,3` / `j820ap`，未直接包含 `iPhone17,2` / `D94AP`）。
- **XNU 版本与内核补丁**：
  - `arch = "arm64e"`，`darwin = "25.5.0"`，`xnu_version = "12377.121.6"`（`ac9718fb1af618d5ce8678d0dc6e8a58f252216f`），`driverkit_tag = "xnu-12377.121.6"`，`trustcache_tag = "xnu-8796.101.5"`。
  - `profiles/arch/arm64e/patches/xnu/series` + `patches/xnu-12377/` 已自带完整的 `arm64e` PAC 与页表补丁（`native-pac-keys.patch`、`native-pac-arm64-user-jop.patch`、`arm64e-threaded-starts.patch`、`arm64e-workloop-active-eventsource.patch`、`darwin26-{syscalls,kpi,launch-constraint-kpi,shared-region}.patch`、`zzx-pmap-sync-64bit-pa.patch` 等）。
  - 回归策略：`scripts/policies/ipados-27.0.1-24A446/prelink-regression.json`。
  - 工具链脚本：`scripts/appsync/{AppSync.m,build.py,macho.py}`、`scripts/build-boot-runtime.py`、`scripts/build-adreno-metal-plugin.py`、`scripts/build-adreno740-accelerator.py`、`scripts/build-native-ioa2-audio.py`。

### 4.2 `pubglite55-UniXNU-nuwa/`（`BSD-2-Clause-Patent` 同机型只读参考仓）
- `unixnu-patches/0001-ios-27.0.1-24A446-iphone17-2.patch`：提供完整 `ios-27.0.1-24A446` profile（`iPhone17,2` / `D94AP` / `iPhone 16 Pro Max` IPSW URL 与 ADT 属性、`abi/original-classes.json`、`configs/ios.config`）。
- `scripts/fileset-24A446-d94ap-symbols.json`、`scripts/data/ioaccelerator-base-abi-24A446.json`：24A446 D94AP 符号与 IOAccelerator ABI。
- `board.toml`（`[os_overrides."ios-27.0.1-24A446"]`）：`nuwa_ios27_defconfig`、`artwork-device-subtype = 2778`、`[payload.runtime]`（`target = "ios27"`, `build = "24A446"`, `trust_components = ["StaticTrustCache", "Cryptex1,SystemTrustCache", "Cryptex1,AppTrustCache"]`）。
- `scripts/build-nuwa-legacy-display-27.py`、`scripts/gen-{hid27,usb27}-abi.py`、`patches/xnu-12377/`（`zzzz-sheng-ipados27-bringup.patch` 等）。

---

## 5. `nuwa/UniXNU-sm8550-common` 同步评估

`nuwa/UniXNU-sm8550-common` 当前停留在 `2dc650c`（2026-11-07），而官方 `UniXNU-sm8550-common-upstream` 已更新至 `507be68`（2026-12-18，23 个文件、`+3683/-40` 行）：
- **新增共享 kit**：`kits/Sm8550Platform/dpu/`（DPU 9.0 目录/色彩/平面/同步及单测）与 `kits/Sm8550Platform/ipc/`（Glink/MDT/QMP/RPMh/SMEM/SMP2P/AudioReach/GPR）。
- **迁移影响**：`feat/ios-27.0.1-24a446` 切入 `507be68` 后，可直接使用上游共享 IPC 与 DPU 9.0 代码，减少 `nuwa/package/` 中重复的 `QcomRpmh`/`QcomMdt`/`Dpu9` 胶水；`main`（iOS 16）仍锚定在 `milestone/ios-16.7.16-20h392`（`2dc650c`），互不干扰。

---

## 6. 本机 / WSL / `macos-vm` 环境就绪与缺口清单

| 环境 / 资产 | 当前状态 | 详情与缺口处理 |
| --- | --- | --- |
| WSL 工具链 | **就绪** | `/opt/unixnu-linux`（LLVM 24 XNU clang、`cctools`、`iig`、`lzfse`）`setup-toolchain.py --check` 通过；Ubuntu `clang 14.0.0` / `lld 14.0.0` / `Python 3.11.18` 就绪 |
| `buildkit` | **就绪** | `d:\Code\PortingiOS\buildkit`（`ee6beb2`）就绪，`.bk-cache`/`.bk-work` ext4 挂载规范保持不变 |
| `macos-vm` SDK | **已补齐（无需 Xcode）** | 免密 SSH 正常，`Apple clang 17.0.0`（CommandLineTools）就绪；已从 `xybp888/iOS-SDKs` 拉取 `iPhoneOS27.3.sdk`（`iPhoneOS27.3.sdk.zip` SHA-256 `9FC238E579D82ED826750933A087374DED4753C15FA98039D50371D1FE6058E3`，保留原版于 `~/sdks/iPhoneOS27.3.sdk`）。原版 SDK 可直接完成 `arm64e` 编译（`-target arm64e-apple-ios27.0 -c`）；链接阶段因 macOS 15.8.3 CLT `ld`/`tapi` 不识别 `.tbd` 中的 `arm64e.x1-ios`（WSL `/opt/unixnu-linux` `ld64-956.6` 亦报 `framework not found Foundation`），已在副本 `~/sdks/iPhoneOS27.3-ldcompat.sdk` 中剔除 `, arm64e.x1-ios` 并实测通过 `Foundation` dylib 链接（`Mach-O 64-bit dynamically linked shared library arm64e`）。**当前无需安装完整 Xcode**（未写入构建脚本，按需显式指定 `-isysroot ~/sdks/iPhoneOS27.3-ldcompat.sdk`） |
| `24A446` IPSW | **已补齐** | 路径：`d:\Code\PortingiOS\ipsw\iPhone17,2_27.0.1_24A446_Restore.ipsw`（`12,314,041,166 B`，SHA-256 `2B846DFD495F17EB074DACC6D892529DF7F18587AFDF930645747CD42286F538`）；`tar -tf` 已核验 `BuildManifest.plist`、`kernelcache.release.iphone17`、`Firmware/all_flash/DeviceTree.d94ap.im4p` 及各 `trustcache` 成员。备注：后续拉取大包建议提前安装多线程工具（`aria2c -x16 -s16`）或使用 partial zip 按需提取 |
| `xnu-12377.121.6` 源码与头文件 | **已补齐** | 源码路径：`nuwa\offline-sources\xnu-12377.121.6`（`ac9718fb1af618d5ce8678d0dc6e8a58f252216f`，与上游 pin 完全一致）；`TrustCache` 头文件：`nuwa\offline-sources\xnu-8796.101.5-trustcache\EXTERNAL_HEADERS\TrustCache`（`API.h`、`RawTypes.h`、`Return.h`、`Types.h`、`TypesConfig.h`）。剩余按需项：Stage 1 执行 `unixnu fetch` 时自动拉取 `libplatform`/`libdispatch`/`IOStorageFamily` 等 OSS 依赖 |

---

## 7. `nuwa` 现有功能迁移矩阵（iOS 16 `20H392` → iOS 27 `24A446 arm64e`）

> **Feature 不退化硬红线（见工作区 `docs/decisions.md` D11）**：`feat/ios-27.0.1-24a446` 从 iOS 16 迁过来的 Feature **必须与 iOS 16 已达成的全部功能保持一致——只能比 iOS 16 多，不能比 iOS 16 少**（精细调优可留到后期，但核心功能不可缺席；`NuwaUnportedDrivers27.cpp` 占位接口须随 Stage 2 逐组迁移直至清空）。

| 模块 | 策略 | 迁移说明 |
| --- | --- | --- |
| **多档配置兼容（8G/12G + 128/256/512G）** | **必须保持一包通刷** | RAM（`8G / 12G`）由内核窗外内存采纳运行时动态适配；ROM 基于 `24A446` `skip-setup` 稀疏 `DBRDISK1` 种子重新生成 **`NUWADLT1` 多档差量包**（`92 / 206 / 210 / 450 GiB` 开机自动匹配，fail-closed 护盘，不新增 `BOOT_ARGS`） |
| **Display / QSEED3Lite + UBWC 4.0** | **复用 + 重建 ABI** | QSEED3Lite 硬件缩放复用并默认对齐 **`1320×2934 @3x`**（满屏 0% 拉伸无黑边）；`OriginalLegacyFramebufferABI` 按 `24A446` 重建，同步协同验证上游 `UBWC 4.0` 压缩直扫 |
| **120 Hz LTPO** | **复用** | `NuwaPanelCore.h`、`INTF_1_TE` `VSYNC_COUNT` 减半、`GIC_SPI 83` 硬件 VBlank IRQ 与 `DBV=328` / 唤醒恢复逻辑直接复用 |
| **NativeMetal (零 Vulkan)** | **按 arm64e 重建** | 基于 `UniXNU-upstream/drivers/NativeMetal@82c2454f` 与 `Adreno740` 为 `24A446 arm64e` 构建并 4K 签名；Stage 2 评估合入 `UniXNU-sheng` GPU IFPC |
| **FTS 触控 + 按键 + 曲面防误触** | **复用 + 后期升级** | `FtsTouchCore`、SMMU bypass、1-based ID、`IOLock` 串行化、`NuwaEdgeFilter.h` 与中断物理按键直接复用，`24A446` HID ABI 重建；Stage 3 升级为 OEM 级分区/抬手补发/slot 独立防误触 |
| **Wi-Fi (`Ath12kWifi`) + 跨重启自动重连** | **复用 + 重建用户态** | 内核 `Ath12kWifi` 复用并吸收 `UniXNU-sheng` MHI M3 唤醒等待修复；`wpa_supplicant`、`MNT_UNION` 只读根穿透与 Keychain/SC 持久化完整迁移 |
| **蓝牙 (`QcaBluetooth`)** | **复用 + 核对 `bluetoothd`** | `QcaBluetooth` 全栈（搜索/配对/A2DP）完整迁回，核对 `24A446 bluetoothd` 4K 重签与 `0x2005` 补丁 |
| **音频 (`WCD938x` / `NativeIOA2Audio`)** | **升级/重建** | 保留外放 + `AMIC1/ADC1` 录音闭环（`bobb1` `AUTO` + `60 ms lead_frames`），评估对接 `NativeIOA2Audio@b96ef3d6` + `Sm8550AudioReach` |
| **VPU30 (`QcomIris`)** | **按 24A446 重建** | `QcomIris@99942ebc` 已支持 `24A446`，按 `24A446` `IOSurface`/沙盒白名单重建 `VtHost`/`VtParavirt` |
| **息屏休眠 + CpuFreq + 温控** | **复用 + 调度增强** | `NuwaSleep`、`NuwaCpuFreqPolicy.h`（200 ms 触摸 Boost/视频防误锁频/空闲降 OPP）、PSCI 核掉电完整复用；Stage 2 评估补入 `sheng-edge-prime-cpu` |
| **电池 / 快充 / USB VBUS 防抖 / UCSI PD** | **复用 + 补齐 PD** | 锁屏首帧充电、`ShengChargeAuth`、USB VBUS 3 拍防抖完整复用；Stage 2 补齐 **`owner=32779` UCSI PD 握手**突破 QC3.0 12W 上限 |
| **马达 / 手电筒 / RTC / `last-hang`** | **全量迁回** | PM8550B 线性马达（`/product/haptics` + `Actuator`）、双 LED 手电筒（`NuwaFlash`）、PMK8550 只读 RTC 墙钟差值持久化、无锁 `last-hang` 诊断全量迁回 |
| **应用生态（AppSync → 原生 App Store）** | **升级主线** | 保留 `24A446` 4K AppSync + `IPAInstaller` 脱机侧载，Stage 3 按 `nx789j` 路线 1 落地原生 Apple ID / iCloud / 独立 APNs / 原生 App Store |
| **`NuwaBootPrefs` / `text-fixups`** | **按 24A446 重建/退役** | `20H392` dyld cache 专有偏移全部退役；保留 `/Applications` 固定 `fsid_t` + `.csstore` 清理，按 `24A446` 重建 |

---

## 8. 显示目标对齐评估：`1320×2934 @3x`

- **几何与拉伸评估**：
  - `nuwa` 物理面板为 `1440×3200`（精确 `20:9 = 2.2222...`）。
  - 目标逻辑分辨率 `1320×2934 @3x`（`440×978 pt`，精确匹配 `iPhone 16 Pro Max` 440 pt 宽度）：
    - 宽高比：`2934 / 1320 = 489 / 220 ≈ 2.222727...`；
    - 与 `3200 / 1440 = 2.222222...` 相比，**存在约 `0.0227%` 的极微纵向拉伸**（非理论绝对 `0.000%`，肉眼不可见）；
    - 说明：若要绝对 `20:9`，`1320 × 20 / 9 = 2933.33...`（非整数不可取），而 `1323×2940` 宽度为奇数且不能被 `3` / `2` 同时整除，因此 **`1320×2934 @3x` 是最优选**。
- **SM8550 DPU 9.0 QSEED3Lite 兼容性**：
  - `1320` 与 `2934` 均为 `3` 的整数倍且均为偶数；
  - 双 VIG 分半缩放时，单 VIG 源宽 `srcW = 1320 / 2 = 660`（偶数），无奇数分半中缝错位风险；
  - 目标搭配 120 Hz LTPO（`mode=121/122`）实现全屏无黑边 120 Hz 呈现。

---

## 9. 基座接入与分支隔离策略

- **基座路径隔离**：`feat/ios-27.0.1-24a446` 分支通过 `-D` / 配置路径显式指向 `../UniXNU-upstream`（及同步后的 `UniXNU-sm8550-common` 同名分支），**严禁修改根目录 `UniXNU/`**，确保 `enuma` 与 `nuwa` 的 `main`（iOS 16）随时可无损回切构建。
- **约束保留**：不修改 UEFI 菜单倒计时；`BOOT_ARGS` 严格 `< 608 B`。

---

## 10. 刷机前 `slot b` 回退与备份步骤

在任何 iOS 27 刷机操作前，必须执行以下备份并保留锚点：
1. 进入 fastboot 读取并备份当前可用的 `slot b` iOS 16 镜像：
   - `fastboot -s <nuwa-serial> fetch vendor_boot_b backups/ios16-20h392-slotb/vendor_boot_b.img`
   - `fastboot -s <nuwa-serial> fetch boot_b backups/ios16-20h392-slotb/boot_b.img`
   - 记录两份镜像及既有原厂备份的 `SHA-256` 校验值。
2. 保留 Git 回退锚点：`milestone/ios-16.7.16-20h392`（`UniXNU-nuwa@d5ab2c6`、`UniXNU-sm8550-common@2dc650c`）。
3. **Data Overlay 提醒**：当前 `slot b` 上的 `210 GiB` APFS Data overlay 绑定 `20H392` `seed_sha256`；**切入 iOS 27 `24A446` 新 seed 会触发 Data overlay 重置**，如需保留当前 iOS 16 用户数据需提前做好备份或认知确认。

---

## 11. Stage 1 实施计划（**待用户确认后启动**）

**目标**：在 `nuwa` 上完成 `iOS 27.0.1 (24A446 / arm64e / D94AP)` 最小可启动进桌面 + `NativeMetal` + FTS 触控 + 120 Hz LTPO + `1320×2934 @3x` 满屏显示。

1. **基座与环境拉取**：
   - 在 `nuwa/UniXNU-sm8550-common` 拉取 `feat/ios-27.0.1-24a446` 并快进同步至 `507be68`；
   - 基于 `UniXNU-upstream` + `pubglite55` `D94AP`（`BSD-2-Clause-Patent`）落地 `ios-27.0.1-24A446` profile 与 `board.toml`；
   - 使用 `unixnu fetch` 拉取 `xnu-12377.121.6`、Apple OSS 依赖及 `iPhone17,2_27.0.1_24A446_Restore.ipsw`（确认 `BOOT_ARGS < 608 B`）。
2. **最小可启动内核与桌面**：
   - 构建 `arm64e` XNU + `ShengUfs` + `RamBlock` + `24A446` `build-boot-runtime.py` 最小 `skip-setup` Data 种子；
   - 备份当前 `slot b` 后刷机验证进锁屏/桌面（`crashes=0` / 关键守护进程存活）。
3. **核心交互与显示栈合入**：
   - 接入 `NativeMetal@82c2454f`（4K bundle + UBWC 4.0）与 `Adreno740`；
   - 接入 FTS 触控 + 硬按键 + `24A446` HID ABI；
   - 启用 120 Hz LTPO（`GIC_SPI 83`）+ QSEED3Lite `1320×2934 @3x`（`srcW = 660`），验证满屏无黑边、无中缝撕裂、120 FPS 滑动与键盘/触控正常。
4. **Stage 1 验收标准**：
   - 实机稳定进入 iOS 27.0.1 桌面、真实手指触控解锁与滑动流畅；
   - `NativeMetal` 渲染正常、120 Hz VBlank 稳定、`1320×2934 @3x` 满屏无黑边；
   - 重启持久化与 `BOOT_ARGS < 608 B` 门禁通过。

### Stage 2：全量 iOS 16 Feature 对齐 + 多档配置兼容 + 性能/快充补齐
- **目标**：100% 迁回 iOS 16 已具备的所有外设与系统能力（只多不少），清空 `NuwaUnportedDrivers27.cpp` 占位：
  1. 迁回 **Wi-Fi 跨重启自动重连** + **WCN7850 蓝牙（搜索/配对/A2DP）** + **WCD938x 扬声器/AMIC1 录音** + **PM8550B 线性马达** + **双 LED 手电筒** + **PMK8550 RTC 持久化** + **真息屏休眠/秒唤醒** + **QcomIris VPU30 硬解** + **USB VBUS 防抖 / `last-hang`**；
  2. 基于 `24A446` `skip-setup` 稀疏种子重建 **`NUWADLT1` 多档差量包（`92 / 206 / 210 / 450 GiB`）**，并验证 **`8G / 12G RAM` + 全系存储配置一包通刷**；
  3. 补齐 **`owner=32779` UCSI PD 握手**（联合 `ShengChargeAuth` 突破 QC3.0 12W 上限），协同验证 **UBWC 4.0 + QSEED3Lite** 与 `UniXNU-sheng` **GPU IFPC / `edge-prime-cpu`** 调度调优。

### Stage 3：原生生态闭环 + iOS 27 增量新特性
- 参照 `nx789j-hakios-ios26` 路线 1 落地 **原生 Apple ID + iCloud + 独立 APNs + 原生 App Store**（保留脱机 `IPAInstaller`）；
- 推进 **OEM 级曲面防误触**（分区 + 抬手补发点击 + 按 slot 独立过滤）、**SLPI/SSC 自动旋屏与光感**、以及 **摄像头拍照**。

---

## 12. 工程约定与 Stage 1 构建收口记录（2026-12-20）

- **分支定位**：`feat/ios-27.0.1-24a446` **专用于 iOS 27.0.1（`24A446` / `arm64e`）**，永不合并回 `main`；iOS 16.7.16（`20H392`）冻结在 `milestone/ios-16.7.16-20h392`。本分支已移除 iOS 16 构建配置（`profiles/nuwa/`、`board.toml` 中的 `ios-16.7.16-20H392` overrides 与 defconfig 项）。
- **源码修复原则**：直接修改源码适配 `arm64e` / `-Werror` / iOS 27 内核接口，**禁止在构建脚本中通过额外 `-Wno-*` 或绕过补丁规避问题**。
- **COM3 USB 调试收敛**：所有 USB 调试逻辑集中保留在 `package/nuwa-usb-debug/NuwaUsbDebug.cpp` 单文件（与 iOS 16 一致）；未移植的 iOS 16 驱动遥测/动作接口暂由 `package/NuwaUnportedDrivers27.cpp` 提供 Stage 1 默认占位（及基于 `IOLock` 的 `nuwa_spmi_lock/unlock`），随对应驱动移植逐组删除直至清空该文件。
- **COM3 心跳变更**：iOS 27 上 `boot_log_export_put` 与 `boot_log_tick` 由上游 `libShengSourceStorage.a(BootLog.o)` 提供，因此移除 `NuwaUsbDebug.cpp` 中的重复定义；原 iOS 16 时代每 5 秒向 COM3 主动推送状态的心跳取消，改为按需发送 `status` 命令查询。
- **Apple USB（`QcomDwc3`）延后**：上游 `usb-xdci-24A446.json` / `usb-xhci-24A446.json` 匹配 iPad kernelcache（`38e6d9fa…`），与 `D94AP`（`fa07057b…`）不匹配；Stage 1 保持 `NUWA_APPLE_USB` 关闭并由 `NuwaStage1Stubs.cpp` 提供 UCSI/VBUS 桩，`Sm8550Gcc.c` 无条件保留。
