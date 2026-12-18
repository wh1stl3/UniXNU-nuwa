# nuwa 阶段 1：原厂预置 App 全量恢复 + AppSync 运行期信任 + 桌面小组件 GPU 授权（2026-12-18）

## 1. 基线与硬边界
- **起始基线**：`UniXNU-nuwa@ece2cf7`（零 Vulkan `NativeMetal` + `air-cache.nmpack` + `Ath12kWifi` + `UFS 512 KiB` + `MEM 9214 MB` + `PSCI mode=2`）。
- **硬边界核验**：
  - `BOOT_ARGS = 602 B < 608 B`（零新增默认参数；`owner-staged-apps` 与 `appsync` 均默认代码开启、支持 `=0` 显式关闭）；
  - `UniXNU/` 零脏提交；UEFI 菜单倒计时未动；`NativeMetal`（含 `air-cache.nmpack`）与 `NUWA_GPU_DRIVER=adrenometal` 回退开关 100% 完好。

## 2. 改动清单
1. **原厂预置 App 全量恢复（`/private/var/staged_system_apps` → `/Applications`）**：
   - `patches/xnu/8796-nuwa-staged-apps-union.patch`（只读参考 `Denis0x00-UniXNU-j716f/patches/xnu/j716f-staged-apps-union.patch`）：在 XNU `8796` `bsd/miscfs/bindfs/bind_vfsops.c` 中实现 `bindfs_vget()`、置位 `MNTK_PATH_FROM_ID` 并保留 `VOL_CAP_FMT_PERSISTENTOBJECTIDS | VOL_CAP_FMT_PATH_FROM_ID`，使 `LaunchServices`（`lsd`）可通过 `fsgetpath` 解析 union 挂载下所有 App Bundle 文件 ID；
   - `package/nuwa-data/nuwa_data_mount.c`：在 Data 卷覆盖挂载 `/private/var` **之前**调用 `nuwa_staged_apps_union()`，将 OS 卷 `/private/var/staged_system_apps` 以只读 `bindfs MNT_UNION` 挂载到 `/Applications`，并导出 `nuwa_staged_union_stage` / `nuwa_staged_union_status`；
   - `package/NuwaBootPrefs.c`：一次性版本标记 `.nuwa-ls-staged-v1` 触发 `lsd` 用户域缓存重建（后续重启跳过）。
2. **内核级运行期 AppSync + 4 KiB `.ipa` 重签脚本**：
   - `patches/xnu/8796-nuwa-appsync-runtime.patch`（只读参考 `UniXNU-sheng/patches/xnu-12377/sheng-appsync-user-trust.patch`）：在 `ubc_cs_blob_add`（AMFI 查表前）自动将 `/private/var/.../*.app/...` 下经 `cs_blob_init_validated` 校验通过的 4 KiB 签名 CDHash 动态注册入工程 trust cache（锁内去重、上限 65536/次启动，保留 VM 代码页哈希校验），并在 `kern_exec.c` 清除用户 `.app` 的 `platform_binary` 位；默认开启（`appsync=0` 可关）；
   - `scripts/resign_ipa_4k.py`：借 `macos-vm` 解包任意已解密 `.ipa`，移除旧 `_CodeSignature`/`embedded.mobileprovision`，保留 entitlements 递归 4 KiB 重签并过 `codesign --verify --deep --strict`。已在 `macos-vm` 端到端通过自制 `arm64-apple-ios16.0` `NuwaTest4K.app` 重签与校验（`RESIGN_4K_OK`）。
3. **桌面小组件空白修复**：
   - 核查 `package/nuwa-watchdog/nuwa_watchdog_policy.c` 确认 `com.apple.chronod` 未被禁用；
   - `package/nuwa-gpu/NuwaGpuProbe.cpp`：定位并补齐 BSD `p_comm` 16 字节截断进程名（`WidgetRenderer_D`、`WidgetRenderer_S`、`iconservicesagen`、`CollectionsPoste`、`KaleidoscopePost` 等）以及全量预置 App 名称至 `NativeSandboxGrantProcess`。
4. **诊断增强**：
   - `package/nuwa-usb-debug/NuwaUsbDebug.cpp` + `NuwaAutotestCore.c`：`COM3 status` 新增 `APPS staged=<stage>/<status> appsync=<count>`，并允许只读 `COM3 ls /Applications`。

## 3. 实机验收（`<nuwa-serial>`，`vendor-boot-0.bin SHA-256=4a685a5a...`）
- **`staged_system_apps` union 挂载**：`APPS staged=5/0`（`/Applications/Weather.app/Info.plist` 验证通过）；
- **`COM3 ls /Applications`（全部 32 个原厂 App 完整可见）**：`Health.app`、`MobileStore.app`、`News.app`、`Shortcuts.app`、`Stocks.app`、`Podcasts.app`、`Reminders.app`、`Measure.app`、`Fitness.app`、`Compass.app`、`Home.app`、`Bridge.app`、`Magnifier.app`、`Freeform.app`、`Calculator.app`、`AppleTV.app`、`Passbook.app`、`MobileNotes.app`、`Tips.app`、`VoiceMemos.app`、`MobileTimer.app`、`SequoiaTranslator.app`、`FaceTime.app`、`FindMy.app`、`Maps.app`、`Contacts.app`、`Files.app`、`Books.app`、`MobileCal.app`、`Music.app`、`Weather.app`、`MobileMail.app`；
- **小组件与渲染**：`chronod`、`SpringBoard`、`backboardd`、`PosterBoard`、`FitnessWidget` 全部正常打开 GPU 客户端（`ref=0` 零沙盒拒绝），`flips=314 dir=314 cpy=0`、`pk=60.8 FPS`、`VB irq=351 sp=0 flt=0`、`GPU8 flt=0`、`BO[0] mb=9/28`；
- **全栈零回归**：`WIFI bss=21 ctl=sess:1/conn:1/disc:0`、`SPK st=3 otp=69/0`、`AUD svc=1/1/2/3`、`DATA st=2 er=0`、`MEM 9214MB`、`PSCI att=102 pd=102 err=0`；本次 SDP 450 mA 实测非净充（`+239 mA`），验完自动退回 `fastboot` 待机。

## 2026-12-18 实机目视更正与根因修复（`ls-mi-v3`）
1. **现场取证定位根因**：
   - 修复前通过 `COM3` 读取 `/private/var/mobile/Library/SpringBoard/IconState.plist` 仅含 6 个基础 App（`mobilephone`、`mobilesafari`、`MobileSMS`、`mobileslideshow`、`AppStore`、`Preferences`）；
   - `/private/var/db/lsd` 与 `/private/var/installd/Library/MobileInstallation` 在 iOS 16.7.16 (`20H392`) 实机均为空/不存在；`lsd` 真实数据库位于 `/private/var/mobile/Containers/Data/InternalDaemon/EDC18727-.../Library/Caches/`，同时维护 **`SystemDataOnly-com.apple.LaunchServices-4035-v2.csstore`（6.70 MB）** 与 **`com.apple.LaunchServices-4035-v2.csstore`（5.25 MB）**；
   - 旧 `NuwaBootPrefs.c` 仅匹配前缀 `com.apple.LaunchServices-` 且受旧标记阻塞，**从未清理 `SystemDataOnly-com.apple.LaunchServices-*`**，导致 `lsd` 始终沿用旧系统域缓存、从未重扫 union 挂载后的 `/Applications`。
2. **最小修复**：
   - `package/NuwaBootPrefs.c`：`bp_trigger_mi_rescan_v2()` 升级为一次性 `.nuwa-ls-mi-v3`，扫描 `/private/var/db/lsd` 及三处容器根（`mobile/Containers/Data/InternalDaemon`、`containers/Data/InternalDaemon`、`containers/Data/System`），同步清理 `com.apple.LaunchServices-*` 与 `SystemDataOnly-com.apple.LaunchServices-*`，并清理 `MobileInstallation` 状态文件与 `IconState.plist`/`DesiredIconState.plist`；
   - `package/nuwa-usb-debug/NuwaAutotestCore.c` + `NuwaUsbDebug.cpp`：补齐只读诊断路径白名单、`ls` 显示文件大小/mtime、新增 `COM3 procs` 进程枚举、扩宽 `gCmdLine` 至 320 B（主机 `test_nuwa_autotest_core` ASan+UBSan `ALL PASS`）。
3. **硬验收实证（`<nuwa-serial> slot b`，`BOOT_ARGS = 602 B < 608 B`）**：
   - **`IconState.plist` 注册全量 38 个原厂 App**（6 基础 + 32 staged 预置）：第 1 页（FaceTime、Calendar、Photos、Mail、Notes、Reminders、Clock、News、TV、Podcasts、App Store、Maps、Health、Wallet、Settings + Dock 含 Music）+ 第 2 页（Weather、Stocks、Find My、Home、Books、iTunes Store、Fitness、Contacts、Translate、Files、Shortcuts、Utilities 文件夹含 Voice Memos/Compass/Measure/Magnifier/Calculator、Freeform、Tips）；
   - **DPU `snap preview` 截屏实证**：第 1 页、第 2 页全部图标渲染清晰（Clock 指针实时走动、Calendar 显示 `FRI 18`），实机点击打开 `Calendar.app` 正常进入 `"What's New in Calendar"` 界面零崩溃；
   - **Boot #2 持久化与全栈零回归**：二次重启 46s 进锁屏，`crashes=0`（零 `SpringBoard sig=6`）、10× 滑动 `pk=56.8 FPS` / `VB en=1 irq=856 sp=0 flt=0` / `cpy=0`、`DATA st=2 er=0`、`RTC restored=1 saves=0 errs=0`、`WIFI bss=16 ctl=sess:1/conn:1/disc:0`、`BT st=7 baud=3200000 rst=1`、`HAPTICS st=3 err=0`、`FLASH st=2 err=0`、`AUTH en=1 err=0`、`AUD svc=1/1/2/3 mic=7/100/95328/16/1776`、`MEM max=9214MB`、`PSCI mode=2 att=26 pd=25 err=0`、`ADSP bat=100% 4483mV -357mA`（BC 1.2 CDP 净充）。
   - **遗留未闭环项（如实记录）**：原生 `SpringBoard` 小组件（如今日视图 `Batteries 100%`）渲染正常；但所有 `WidgetKit`（`chronod`）小组件（Weather/Calendar/News/Maps/Tips/Stocks/Photos）虽然标题已从 `Waiting...` 恢复、扩展进程均正常存活且 `chronod` GPU 授权无拒绝（`CLI[3] op=1 ref=0`），在桌面/今日视图仍显示纯白框；提取 `com.apple.chrono/snapshot-cache/.../Tips/*.private.snapshot` 发现仅生成了 `2847 B` 品红（`#FF00FF`）占位骨架 JPEG，属独立的 `ChronoCore`/`NativeMetal` 离屏 `RenderBox` 快照渲染问题，待后续专项定位。
