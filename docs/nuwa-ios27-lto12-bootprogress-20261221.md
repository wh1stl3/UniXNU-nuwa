# nuwa iOS 27.0.1 24A446：lto11 实机观察与 lto12 BootProgress 接入（2026-12-21）

## lto11 实机结果

- 2026-12-21 已授权刷入 `vendor_boot_b`：`fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto11.img`（Sending/Writing OKAY，exit 0），随后 `fastboot reboot`。45 s 时 fastboot/adb 均未枚举到设备。
- 用户照片（`2db28c27cdc6ba257e507df00a5404a3.jpg`）：屏幕保留 DarwinBoot 文本，右下角出现三块色块——绿色（DarwinBoot `Entry.S` handoff）、蓝色（内核入口 stage 1）、品红（stage 2，开 MMU 前）；左上角另有 DarwinBoot 自己的红/蓝探针块。
- 用户观察设备在该画面停留数小时，无 panic screen 文本、无用户态；用户手动按键进入 fastboot。设备现为 `<nuwa-serial>` fastboot、product `nuwa`、slot b、`slot-unbootable:b: no`，`vendor_boot_b` = lto11，`userdata` = iOS27 SHNGROOT v2（`61f1af11…`）。
- 判读：DarwinBoot 交接与内核入口执行到 stage 2 已确认；lto11 去掉色块探针后，panic screen 不可见可能因 panic 发生在 vinfo/framebuffer 映射可用之前，或停在无 panic 的路径。仅凭屏幕不能定位停点，故接入 BootProgress。

## 跨仓差异核对（nuwa / sheng / pubglite55 / fuxi）

- `package/BootProgress.c`（sha256 `870d818c…`）与 `UniXNU-sheng`、`pubglite55-UniXNU-nuwa` 同版，已含 `boot_progress_prepare_scanout`、`boot_progress_ext_wide`、`boot_progress_panic_text/vinfo`；`package/BootProgressDisplay.h`（`231f5807…`）配套。iOS16 的 `package/boot-progress/BootProgress.c` 与带 `BP_MARGIN_ROWS` 的旧 display 头不混用。
- sheng 的调试开关来自 `BootWatchdogPolicy.c` 的 `PE_builtin_boot_args`（`sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 validation_disables=0x11040`）。检查 lto11 prelink `kernel.macho` 已含该字符串，source-storage 构建已编入 `BootWatchdogPolicy.o`，因此 nuwa 不需要改 553 字节的 `BOOT_ARGS`。
- `build-xnu-4k-baseline.sh` 的 BootProgress 门禁原先要求 `XNU_NATIVE_UFS=1`；nuwa 走 `CONFIG_XNU_SOURCE_STORAGE=1`（`XNU_OWNER_ROOT_AUDIT=1` 与 `XNU_SOURCE_CORECRYPTO14=1` 已满足），由设备侧补丁放行 `XNU_SOURCE_STORAGE=1`。
- `LegacyDisplaySupport27.o`、`NuwaStage1Stubs.o` 原有的 `boot_progress_*`/banner 桩会与真实 `BootProgress.o` 重复定义，`XNU_BOOT_PROGRESS=1` 时不再生成。
- `BootProgress.c` 引用 source-storage 内核没有生产者的 `native_virtio_*` 四个计数器与 weak `native_touch_rows`；新增 `package/BootProgressNuwaCompat.c` 提供零值变量/零数组（`native_virtio_ready=0`，显示走 `UFS` 分支读取 `native_ufs_*` 实时计数）。`BootFaultProbe.c` 同入 `libBootProgress.a`；`BootWatchdogPolicy/BootDiagExport/BootLatencyTrace` 已在 `libShengSourceStorage.a`，不重复打包。
- 新增 BootProgress 后 native `__TEXT_EXEC` 增大，`XnuPrelink`（submodule `1e1e0f00…`）的 `Layout` 原要求 native code 结束于 root `__DATA` 起始 `0xb6b0000`，报 `code_end=0xfffffff00b6b8000 > data_va=0xfffffff00b6b0000 (excess=0x8000)`。旧内核 `__DATA` 已清空，root `__DATA` 起始到首个保留 kext 数据段 `0xb884000` 之间有 `0x1d4000` 空洞；补丁 `patches/components/XnuPrelink-nuwa-data-prefix.patch` 让 `Layout` 在溢出时把 root `__DATA` 的 `va/fileoff/size/filesize` 后移到该空洞之后（`0xb6b8000` 代码结束，`0xb884000` 新 `__DATA` 起点），保留 kext 段地址不变。

## lto12 改动

- `configs/nuwa_ios27_defconfig`：增加 `CONFIG_XNU_BOOT_PROGRESS=y`。
- `board.toml [kernel] archives`：加入 `apply-nuwa-bootprogress-build-patch.py`、`apply-nuwa-prelink-layout-patch.py`（均在对应构建步骤前幂等应用）。
- `scripts/build-boot-progress.py`：用 `startup.o.json` 编译命令编译 `kits/sheng/BootProgress.c`、`BootFaultProbe.c`、`BootProgressNuwaCompat.c`，加 `-DXNU_BOOT_PROGRESS=1 -mgeneral-regs-only -Wall -Wextra -Werror` 与 `uefi-nuwa/.../Font.h` include，生成 `build/boot-progress/libBootProgress.a`（sha256 `b98fdf76…`，成员 3 个）。
- `scripts/apply-nuwa-bootprogress-build-patch.py`：把 `build-xnu-4k-baseline.sh` 门禁改为接受 `XNU_SOURCE_STORAGE=1` 或 `XNU_NATIVE_UFS=1`。
- `scripts/build-nuwa-legacy-display-27.py`：`XNU_BOOT_PROGRESS=1` 时不生成 `LegacyDisplaySupport27.o` 的 `boot_progress_ext/prepare_scanout/cancel_scanout/stage/pulse_anchor` 桩，并给 `NuwaStage1Stubs.cpp` 传 `-DXNU_BOOT_PROGRESS=1`；`package/NuwaStage1Stubs.cpp` 用 `#ifndef XNU_BOOT_PROGRESS` 包住 banner 强定义。
- `scripts/apply-nuwa-prelink-layout-patch.py` + `patches/components/XnuPrelink-nuwa-data-prefix.patch`：上述 XnuPrelink 空洞利用补丁（基线 submodule `1e1e0f006da7a807e96e91f5919cff16255aa514`）。
- `package/BootProgressNuwaCompat.c`：4 个 virtio 计数器零变量 + `native_touch_rows[4][120]`。

## lto12 构建结果（主机已验证）

- 内核/预链接：`libBootProgress.a` 编译通过；`kernel.macho` sha256 `5072adc4ec4562e5d7cc997cc4ceb05830d231bf6edff9168ce9310176c91cf7`（98,942,976 B），`mapping_complete=true`，`missing {}`，stubbed 仍为 4 个 Image4 目标（`0xb11beac/0xb11bf24/0xb11bf90/0xb11bfb0`）。新增 segment 布局：root `__TEXT_EXEC` 至 `0xfffffff00b6b8000`，root `__DATA` 后移到 `0xfffffff00b884000`（size `0x11c000`），native `__DATA` 位于 `__NATIVE_DATA` `0xfffffff00c9d8000`。
- panic screen 补丁日志：`patched kernel.macho: stage 1 blue bar, stage 2 magenta bar, no reset probe, panic screen (0xa06 bytes at 0xfffffff00ada35c8; common funnel at 0xfffffff00ab6ab84)`；`patch-xnu-entry-probe.py` 已解析到 `_boot_progress_panic_text` 与 `_boot_progress_panic_vinfo`（无 BootProgress 时会退回 `_vinfo`，本次日志地址与长度变化表明已走 BootProgress 符号路径）。
- 产物：
  - payload 内核 sha256 `80e773e29a31dda1978b61942beafcea64faee4d83fb1c84f997e37831625992`
  - payload sha256 `981c8b3662077a73904d8e84f193ffcc279b571986ccfe8ec915effb8829452e`，193,986,560 B
  - payload packed sha256 `2434308bfb9c9e2a72fe1cc33de29a7e566cf18b7be8456b43c1c8ab7b98d408`，34,587,536 B
  - ADT sha256 `81732b9cbd25a872d19da85b2122007eae21eb4e368cdd1f981814dad00d09b3`
  - `vendor_boot_lto12.img` sha256 `38487f186305743d0d7fa953e518ed0753c924682948f56f3697767c5dc967e0`，100,663,296 B，位于 `C:\Users\Public\vendor_boot_lto12.img`
- 刷写前审查（2026-12-21，主控自查，未经 deep_reviewer）：改动限于 BootProgress 构建链、显示桩去重、source-storage 门禁、XnuPrelink 空洞利用与兼容符号；未改 root policy、panic screen 代码、存储/SMMU 逻辑或 BOOT_ARGS。XnuPrelink 只移动已清空的 root `__DATA` 前缀并保持保留 kext 段地址；若实机异常可按 lto11/lto10 镜像回退。

## lto12 实机结果（COM3，2026-12-21）

- 已授权刷入 `vendor_boot_b`（`fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto12.img`，Sending/Writing OKAY，exit 0）并 `fastboot reboot`（OKAY）。45 s 时 fastboot/adb 无枚举，随后出现 COM3（Windows `USB 串口设备 (COM3)`，`USB\VID_1209&PID_316D\<nuwa-serial>`）。
- COM3 `klog`/`procs` 显示内核已进入 iOS 27 用户态：APFS `disk2s1`（24A446）挂载并有 `tx_flush` 写入；`launchd` PID 1、`SpringBoard` PID 30、`backboardd` PID 65、`PosterBoard` PID 327 等数百进程运行。`status` 的 `DATA st=2 hdr=0 gpt=0/0 ...` 对应 `NativeRamBlock` 的 Resumed 读写持久 store（mode 2 `direct=true`），说明 lto12 已在真实 UFS 持久根卷/Data 上启动到用户态。
- `boot-progress=1` 缺失导致 BootProgress 未接管：`package/BootProgress.c:573` 的 `boot_progress_init()` 只在 boot arg `boot-progress=1` 或 `2` 时设置 `enabled`；lto12 `BOOT_ARGS` 没有该参数，因此 `boot_progress_bind()`/`boot_progress_putc()`/`boot_progress_prepare_scanout()` 全部按 disabled 早退/直通，屏幕没有 BootProgress 诊断（`DISP flips=0`、`PANEL mode=0 rc=-19`、`dpu=80000003`）。
- 用户态日志同时显示 `locationd` 反复 PAC 异常退出：`pac_exception_triage: process locationd[N] hit a pac violation`，`FATAL exception: type=0x1 reason=0x1c code=0x105 subcode=0xdac11a30`；`liveactivitiesd` 也有 `sheng-exc`（type=0x6/0xa, esr=0xf2000001）。此为后续待查项。

## lto13 候选（仅 boot args 修复）

- `board.toml [payload] kernel_args` 增加 `boot-progress=1`；BOOT_ARGS 553 → 569 B（≤608 B 上限）。仅重打 payload/ramdisk/vendor_boot，内核/prelink 不变。
- 产物：`kernel.macho` 仍 `5072adc4…`，payload kernel `80e773e2…`，payload `bc4c20bfba66bb165d3f5d6b57aa955f101c8bdac9aebe3f19d5bfe16950f18e`，payload.packed `969417dd007a5fa8173c75f7edd5d3de5cb762ba1775cb3c174c9993230d6f4b`，ADT `92ea8e173d74a5b1bf2712a2a23d91cca2e6ea8a4dd83ed3174f7c84d25cbd01`，`vendor_boot_lto13.img` `d5865cac841493df8682dc3bc3f5454d94370a5d24f936de26b58c63d3fb04ce`（100,663,296 B，`C:\Users\Public\vendor_boot_lto13.img`）。
- 刷写前审查（2026-12-21，主控自查，未经 deep_reviewer）：lto13 相对 lto12 仅新增 `boot-progress=1` 到 kernel_args（569 B < 608 B）并重打 payload/ramdisk/vendor_boot，内核/prelink/补丁与存储逻辑未变；结论：可刷入 `vendor_boot_b` 验证 BootProgress 接管。
- `vendor_boot_lto13.img` 已刷入 `vendor_boot_b`（Sending/Writing OKAY，exit 0）并 `fastboot reboot`；COM3 在约 35 s 上线，`status` 显示 `launchd`、`SpringBoard`、`backboardd`、`DATA st=2` 持久 store Resumed，证明 lto13 仍能进入用户态。用户确认 **BootProgress 已接管屏幕**，但字体比 iOS16 小很多（`BootProgress.c` 原始 `display.scale=w>=2160 && h>=1400?3:1`，nuwa 1320/1440 宽竖屏选中 scale=1，故 6x14 字符只有 1x）。
- lto13 实机后续 panic：用户照片显示 BootProgress 页面（顶部红条 `STOP: 120s OBSERVATION LIMIT - activity does not prove forward progress`）上叠加 panic screen：`DebuggerXCallEnter>Debugger synch pending on cpu 5`、`model_dep.c:1251`、`frames fffffff00adae4fc fffffff00ab6a24c fffffff00adb5978 fffffff00ada0d00 fffffff00ad9f2b4 fffffff00ad9e874 fffffff00ab69a30 fffffff00ab1ba58 fffffff00ab1cac4 fffffff00b12fde4 fffffff00b2787b8 fffffff00ad9f4b0 fffffff00ad9e874 ...`、`pages=0x00000000001f202d`、`free=0x000000000000d61cb`。panic 后 COM3 无法打开、fastboot 未枚举；因 `patches/xnu/` 的 `8796-nuwa-panic-fastboot.patch` 未挂到 iOS27 系列，设备需手动重启回 fastboot。
- 上述 frames 用 lto14 内核符号（与 lto13 核心符号布局一致）解码为：`stack_snapshot_with_config+0x138` → `kern_stack_snapshot_internal+0x454` → `stackshot_trap+0x54` → `DebuggerTrapWithState+0xf0` → `sleh_synchronous`/`fleh_synchronous` → `handle_debugger_trap+0xa8` → `DebuggerXCallEnter+0x480`。即用户态发起 `stack_snapshot_with_config`（stackshot，通常由 ReportCrash 等在进程异常时触发），`stackshot_trap` 进入 debugger 后 `DebuggerXCallEnter` 等待其它 CPU 响应 SIGPdebug，CPU5 超时未响应（`proceed_on_sync_failure=false`）于是调用 `panic`。直接原因是 stackshot debugger 同步超时、CPU5 未响应 debugger IPI；深层原因是 CPU5 当时停在关中断/不可中断自旋/锁等待或 IPI 未送达，照片本身不足以区分。与 `locationd` PAC 异常不是同一直接原因，但进程崩溃触发的 stackshot 会暴露该问题。

## lto14 候选（字体缩放修复）

- 参照同仓 iOS16 `package/boot-progress-r12/BootProgress.c` 的 nuwa r12 缩放逻辑，在 `package/BootProgress.c` 的 `boot_progress_bind()` 中把 scale 选择改为：默认 `display.scale=3`，允许 `boot-progress-scale=1..3` 覆盖，并按 `display.width/(6*scale) >= 40` 自动下调；nuwa 1320/1440 宽竖屏得到 scale 3（与 iOS16 时代一致的 18x42 字符）。
- 仅重编 BootProgress/kernel/prelink/payload；prelink `kernel.macho` sha256 `2833a499b81f76e09f0897561dc4f672710d6204297aa7a600a3336cf9ea74fa`；payload kernel `1c2cb988741e8a746c305873bfff91785fc00334384f014d06901a742ae4058a`；payload `4ce0e0bb06d0872a7c80724951bc815ae05f204cb4aae9195130ce23c1d2e5aa`；payload.packed `e46116fa283e9d3e1529681c43ae9cb39e07355590cb4a62765a80e39aef8e1c`；ADT `84ae2adea9ae47eb93932eb7c2103a5bf969b9fb6f7da3c19f1e2bbe797d5aae`；`vendor_boot_lto14.img` `8ba614cfb46c3cc0f50fc59fcc62fc14d3d01a1b6cca26bd28fbef9e4ceca847`（100,663,296 B，`C:\Users\Public\vendor_boot_lto14.img`）。
- 刷写前审查（2026-12-21，主控自查，未经 deep_reviewer）：lto14 仅改 `package/BootProgress.c` 的 scale 选择（默认 3、boot arg 覆盖、宽度下限回退），其余同 lto13；结论：可刷入 `vendor_boot_b` 验证字体缩放。
- 2026-12-21 用户手动回 fastboot 后已刷入 lto14：`fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto14.img`（Sending/Writing OKAY，exit 0）、`fastboot reboot` OKAY。COM3 正常上线，`status` 显示 `launchd`、`SpringBoard`、`backboardd` 运行、`DATA st=2`（Resumed），`DISP flips=0` 仍保持 BootProgress 页。
- 通过 COM3 `snap preview` 抓取屏幕帧（`NUWABIN1` type=1，360x800 预览 = 1440x3200 每 4 像素采样，payload 864,000 B CRC32 `0xdeccb543` 校验通过），保存为 `C:\Users\Public\nuwa_snap_lto14.png`。像素行距分析显示文字行 pitch 预览 10–11 px = 原帧 40–44 px，符合 `14*3=42 px`（scale=3，旧 lto13 为 14 px），文字列宽也按 3x 展开；确认 lto14 字体缩放已恢复 iOS16 时代比例。
- lto14 后续同样 panic（照片 `bb5f949e6fbadefce8431835b8bd292f.jpg`）：BootProgress 页已以 scale=3 可读显示，顶部红条 `120s OBSERVATION LIMIT`，行含 `time=120s idle=3s IRQ=680210 monitor=1 ost=24308 root=1 procs=242 free=9299`、`UFS requests=403158 verified4K=1811520 failures=0 integrity=0 published=2`、`stage: target pid=397 ReportCrashService exec process signature accepted`；随后仍是 `DebuggerXCallEnter>Debugger synch pending on cpu 5` + `model_dep.c:1251` + 同一组 stackshot frames（`stack_snapshot_with_config`…`DebuggerXCallEnter`）。说明该 panic 在 lto14 复现，由用户态 stackshot（进程崩溃触发的 ReportCrashService 等）进入 debugger 时 CPU5 未响应 SIGPdebug；COM3 随即卡死需手动重启。
- 未持续抓 log 的教训：此前只在需要时发 `status`/`klog`/`snap`，没有保持 COM3 打开连续读；已编写主机端自动重连持续日志脚本 `C:\Users\Public\nuwa_live_log.ps1`（按 `<nuwa-serial>` 定位 COM3，DTR/RTS、逐块 flush 到 `C:\Users\Public\nuwa_live.log`，跨重启/掉线自动重连），下次启动前先挂后台运行。
- 尚未验证：lto14 修复 stackshot panic 后的稳定性、display handoff (`DISP flips`)、最终断电重启持久化。

## lto15 候选：panic 自动回 fastboot + 持续 COM3 日志

- 为避免 panic screen 停死导致无值守循环中断，在 `scripts/xnu-panic-screen.c` 增加可选 `PANIC_REBOOT` 调用（panic 文本绘制并写首 panic 标记后调用 `_nuwa_panic_reboot_fastboot`，该符号由内核 `NuwaUsbDebug.cpp` 的 `nuwa_panic_reboot_fastboot()` 提供：3 s 等待 + PMIC SDAM 0x7148=bootloader + PSCI SYSTEM_RESET2）；`scripts/patch-xnu-entry-probe.py` 从 kernel 符号解析 `_nuwa_panic_reboot_fastboot` 并通过 `-DPANIC_REBOOT` 注入绝对地址，未解析到时保持旧 park 行为。
- 仅重打 payload/ramdisk/vendor_boot，内核/prelink 仍为 lto14（`2833a499…`）。panic screen 大小由 `0xa06` 变为 `0xa16`，仍能放入 padding；日志：`patched kernel.macho: ... panic screen (0xa16 bytes at 0xfffffff00ada35c8; common funnel at 0xfffffff00ab6ab84)`。
- 产物：payload kernel `c1f65133566cecf13de9ae9e73cc50a33be312edde935453ba22f145acf3638e`，payload `680bd83ed2a06019e0ba6b84409703167421f72af1474a77a8e9253d85924c3d`，payload.packed `80c447d69752a4234b52673e563188e608d8a4f8ca7238b11e201fd4cd82864c`，ADT `37aeb9f0c71a6dcf59458b6353f31b7d248052843cdb7837a350a2ed2dbcdb4d`，`vendor_boot_lto15.img` `9735ba8587614665e11de4c23a1a5680b254a9bc9e15a2270dc2e142a7eaf121`（`C:\Users\Public\vendor_boot_lto15.img`）。
- 持续日志：此前 logger 启动时设备已进入 panic（COM3 打开卡死）导致未抓到现场，且初版 Find-Port 通过嵌套 PowerShell 有引号/阻塞问题。已改为进程内 `Get-CimInstance` 查 `<nuwa-serial>`，在 fastboot（无 COM3）时先启动，boot 后自动打开 COM3 并每 ~0.6 s 发送 `klog 32768`、按块 flush 到 `C:\Users\Public\nuwa_live_lto15.log`；掉线/重启后自动重连。下次刷入 lto15 前先启动该脚本。
- 刷写前审查（2026-12-21，主控自查，未经 deep_reviewer）：lto15 仅改 payload panic screen 生成物，在绘制完成后按绝对符号调用内核已有 `_nuwa_panic_reboot_fastboot`；未改内核/prelink/存储/显示逻辑，找不到符号时回退旧 park；结论：可刷入 `vendor_boot_b` 验证 panic 自动回 fastboot。
- 2026-12-21 lto15 已刷入并重启；这次在 fastboot 阶段先启动持续 logger，boot 后成功打开 COM3 并每 ~0.6 s 轮询 `klog 32768`，持续写入 `C:\Users\Public\nuwa_live_lto15.log`（5,791,197 B）直到 21:32:40 设备 panic（端口错误退出）。日志捕获了完整早期启动（UFS/OS/SystemOS 发布、NativeLegacyDisplay `installDefaultSurface 1440x3200 created`、`nuwa-panel mode=122` 等）和用户态到 137.1 s 的崩溃现场（locationd PAC 崩溃循环、ReportCrashService[399] 启动后 panic）；55.5 s 的 `stackshot: debugger call failed: 52` 是 `KERN_INSUFFICIENT_BUFFER_SIZE` 正常重试，不是 debugger 超时。
- lto15 的 panic 自动回 fastboot 未生效：panic screen 已包含 `PANIC_REBOOT` 调用（cave 0xa16，指令构造 0xfffffff00b4f23c0），但 `nuwa_panic_reboot_fastboot()` 只执行 PSCI SYSTEM_RESET2（0xc4000012），返回后直接 park，无 SYSTEM_RESET 兜底；设备仍停在 panic screen。
- lto16（仅重打 payload/vendor_boot）：在 `scripts/xnu-panic-screen.c` 中给 `PANIC_REBOOT` 返回后加 PSCI SYSTEM_RESET（0x84000009）兜底；panic screen 0xa2e 字节。产物：payload kernel `9909414bbfeb60142269dba0f5cde875e83b080babb2b150634a1791082fa69d`，payload `d7bee37200023951d045826dcb3e6a2393143f89f4fb480acea31c04dec0639b`，payload.packed `dc944eefa3f3e1768e8de7a9eba0deb478019c008884acb1525ea3c663662f8b`，ADT `74d1add3f08ecd1c8c6d95bc8d315a443e098aae88b2489fc0d83485907fb3d1`，`vendor_boot_lto16.img` `bb00fe2702c0b956f87fd059907b5df98e12063ad8d3ec0caf0e062ba64840e3`。
- 持续 logger 修复：出错/panic 后先等待 COM3 消失（设备重启）再重开，避免在已 panic 的 COM3 上 `SerialPort.Open()` 卡死；下次 lto16 刷入前在 fastboot 先启动。

## lto17：panic 根因与修复

- 根因（跨仓对比 + 源码）：nuwa 用 `boot-progress=1`，BootProgress 诊断模式在 `limit=120s` 时由 `BootProgressCore.h:bp_poll` 置 `state.frozen=1`；`package/BootProgress.c` 的 `boot_progress_poll()` 在 `state.frozen` 分支执行 `msr daifset,#15` 后无限 `wfe` 停住当前 CPU。`boot_progress_poll()` 由 `boot_progress_irq()` 在每次 IRQ 入口调用（`osfmk/arm64/sleh.c:3032`），因此 120 s 后最先命中的 CPU（临场为 CPU5）被永久停住且关中断；随后 `locationd` PAC 崩溃触发 `ReportCrashService` 的 stackshot (`stack_snapshot_with_config` -> `stackshot_trap` -> `DebuggerTrapWithState` -> `handle_debugger_trap` -> `DebuggerXCallEnter`)，debugger 向各 CPU 发 SIGPdebug 时 CPU5 永不响应，超时后 `panic("DebuggerXCallEnter>Debugger synch pending on cpu 5")`。
- 跨仓核对：`UniXNU-sheng/board.toml` 正常启动使用 `boot-progress=2`（continuous 模式：`bp_poll` 只保留 `reason`，不置 `frozen`，`boot_progress_start` 也打印 `monitor continuous: deadlines warn only; OS remains running`），因此不会停核；nuwa 之前误用 `boot-progress=1`。`lto12` 无 `boot-progress` 运行 >480 s 无此 panic、lto13/14/15 启用 `boot-progress=1` 均在 120 s 后复现，均吻合。
- 修复：`board.toml [payload] kernel_args` 将 `boot-progress=1` 改为 `boot-progress=2`（BOOT_ARGS 仍 569 B）；lto17 仅重打 payload/vendor_boot，内核/prelink 不变，并保留 lto16 的 panic 后 SYSTEM_RESET 兜底。
- lto17 产物：payload kernel `9909414bbfeb60142269dba0f5cde875e83b080babb2b150634a1791082fa69d`，payload `6419b1bda08e7f9a29e0e997f357d9491a045b4bd31856a0e87988abaa0f3ad0`，payload.packed `382bb8c9582446785f3bbea8309b26d101ac62c79a0805408ee80514e198e135`，ADT `925c66f8e540de49c6ceeff9ed3c7063f98168a721eab79abd149a3cbaac05ad`，`vendor_boot_lto17.img` `7583c6181cbf616b5ad16b06d92f84e3ea1a70fd0ee4629748dd59bb38ca4965`（`C:\Users\Public\vendor_boot_lto17.img`）。
- 刷写前审查（2026-12-21，主控自查，未经 deep_reviewer）：lto17 仅将 `boot-progress` 从 1 改为 2 并重打 payload/vendor_boot；内核/prelink 与 lto16 相同，无存储/显示代码变化；结论：可刷入 `vendor_boot_b` 验证。
- 2026-12-21 lto17 实机验证：设备从 fastboot 刷入 `vendor_boot_b`（Sending/Writing OKAY，exit 0）、`fastboot reboot` OKAY；启动前启动的持续 logger 打开 COM3 并记录 `C:\Users\Public\nuwa_live_lto17.log`。到 187 s uptime 时 COM3 仍可轮询、`fastboot devices` 为空、进程/APFS/`locationd` PAC 循环/`ReportCrashService` 正常出现且没有 `DebuggerXCallEnter>Debugger synch pending on cpu 5` panic，越过 120 s 冻结点后系统持续运行；证明 `boot-progress=2` 根因修复有效。logger 继续 soak 到 600 s。

## 验证状态

- 已验证（主机）：lto14 BootProgress 缩放修改、`libBootProgress.a`/kernel/prelink/payload/vendor_boot 构建；lto12 的 panic screen 符号解析与 4 个 Image4 stub 保持。
- 已验证（设备）：lto12 启动到 iOS 27 用户态（COM3）；lto13 同样进入用户态且 BootProgress 接管屏幕（字体过小，scale=1），随后在 >120 s panic `DebuggerXCallEnter>Debugger synch pending on cpu 5`。
- 已验证（设备）：lto14 刷入并启动到用户态，COM3 `snap preview` 帧与像素行距确认 BootProgress scale=3（40–44 px 行距）。
- 尚未验证（设备）：lto14 长时稳定性/panic、原生 display handoff 与最终持久化重启。
