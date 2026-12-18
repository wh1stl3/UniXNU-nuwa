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

## 2026-12-18 实机目视更正
- VFS 层 `/Applications` 已可见全部 32 个 staged 原厂 App（`APPS staged=5/0`），且桌面小组件较此前多出 1 个；
- **SpringBoard 桌面 App 图标与此前无区别**（仍仅显示原有几个图标），`.nuwa-mi-rescan-v2` 尚未触发 `MobileInstallation` 将新增 `/Applications/*.app` 刷到 SpringBoard 图标层，列为后续专项排查项。
