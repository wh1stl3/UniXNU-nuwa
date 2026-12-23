# nuwa iOS 27.0.1 24A446：lto11 实机观察与 lto12 BootProgress 接入（2026-12-21）

## lto11 实机结果

- 2026-12-21 已授权刷入 `vendor_boot_b`：`fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto11.img`（Sending/Writing OKAY，exit 0），随后 `fastboot reboot`。45 s 时 fastboot/adb 均未枚举到设备。
- 用户照片（`2db28c27cdc6ba257e507df00a5404a3.jpg`）：屏幕保留 DarwinBoot 文本，右下角出现三块色块——绿色（DarwinBoot `Entry.S` handoff）、蓝色（内核入口 stage 1）、品红（stage 2，开 MMU 前）；左上角另有 DarwinBoot 自己的红/蓝探针块。
- 用户观察设备在该画面停留数小时，无 panic screen 文本、无用户态；用户手动按键进入 fastboot。设备现为 `<nuwa-serial>` fastboot、product `nuwa`、slot b、`slot-unbootable:b: no`，`vendor_boot_b` = lto11，`userdata` = iOS27 SHNGROOT v2（`61f1af11…`）。
- 判读：DarwinBoot 交接与内核入口执行到 stage 2 已确认；lto11 去掉色块探针后，panic screen 不可见可能因 panic 发生在 vinfo/framebuffer 映射可用之前，或停在无 panic 的路径。仅凭屏幕不能定位停点，故接入 BootProgress。

## 跨仓差异核对（nuwa / sheng / pubglite55 / fuxi）

- `package/BootProgress.c`（sha256 `870d818c…`）与 `package/BootProgressDisplay.h`（`231f5807…`）复自 `UniXNU-sheng`（commit `a68662c`，许可 `MIT`），已含 `boot_progress_prepare_scanout`、`boot_progress_ext_wide`、`boot_progress_panic_text/vinfo`。iOS16 的 `package/boot-progress/BootProgress.c` 与带 `BP_MARGIN_ROWS` 的旧 display 头不混用。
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
- 2026-12-21 lto17 实机验证：设备从 fastboot 刷入 `vendor_boot_b`（Sending/Writing OKAY，exit 0）、`fastboot reboot` OKAY；启动前启动的持续 logger 打开 COM3 并记录 `C:\Users\Public\nuwa_live_lto17.log`。持续运行至 352 s uptime 仍在线、`fastboot devices` 为空、进程/APFS/`locationd` PAC 循环/`ReportCrashService` 正常出现且没有 `DebuggerXCallEnter>Debugger synch pending on cpu 5` panic，越过 120 s 冻结点后系统持续稳定；证明 `boot-progress=2` 根因修复有效。

## 验证状态

- 已验证（主机）：lto14 BootProgress 缩放修改、`libBootProgress.a`/kernel/prelink/payload/vendor_boot 构建；lto12 的 panic screen 符号解析与 4 个 Image4 stub 保持。
- 已验证（设备）：lto12 启动到 iOS 27 用户态（COM3）；lto13 同样进入用户态且 BootProgress 接管屏幕（scale=1），随后在 >120 s panic `DebuggerXCallEnter>Debugger synch pending on cpu 5`。
- 已验证（设备）：lto14 刷入并启动到用户态，COM3 `snap preview` 确认 BootProgress scale=3（40–44 px 行距），随后在 >120 s 复现同一 CPU5 panic。
- 已验证（设备）：lto15 刷入并抓到完整 COM3 日志至 137.1 s panic 现场；panic 自动回 fastboot 未生效（`nuwa_panic_reboot_fastboot` 仅发 PSCI RESET2 无兜底）。
- 仅静态审查 / 尚未验证（设备）：lto16 panic screen PSCI `SYSTEM_RESET`（`0x84000009`）兜底尚未在实机触发验证。
- 已验证（设备）：lto17（`boot-progress=2`）实机运行至 352 s uptime 无 CPU5 同步超时 panic。
- 尚未验证（设备）：panic screen PSCI `SYSTEM_RESET`（`0x84000009`）兜底尚未在实机触发；原生 display handoff 与最终断电重启持久化待解决。

## lto18 与阶段 1–3 基建升级（2026-12-22）

- **lto12–17 Review 修复**：`scripts/xnu-panic-screen.c` `reset_system()` 拆为独立 `x1/x2/x3` 硬件寄存器绑定；`scripts/build-nuwa-legacy-display-27.py` 将 `-DXNU_BOOT_PROGRESS=1` 移出 `22G100` 分支并过滤编译记录旧宏定义；`patches/components/XnuPrelink-nuwa-data-prefix.patch` 增加 `moved < data_root['va'] || delta > data_root['filesize']` 保护；`scripts/apply-nuwa-prelink-layout-patch.py` 改为在 build tree 内解链复制后打补丁（禁止穿透 symlink 修改 `UniXNU-upstream`）；`scripts/patch-xnu-entry-probe.py` 增加 `reboot % 4 == 0` 与 `EXEC_SEGMENTS`（`initprot & 4`）校验；`package/BootProgressNuwaCompat.c` 补 SPDX MIT 头。
- **阶段 1 上游同步**：`UniXNU-upstream` 备份 `backup/nuwa-ios27-base-pre-sync`（`1eac7b0`），`nuwa-ios27-base` 零冲突 rebase 到 `origin/main` `6281515` → **`1a0e8d8`**。关键子模块升级：`NativeMetal 82c2454→7b8620c`、`XnuPrelink 1e1e0f0→c9082c9`、`AppleKeyStoreState 4be1a2f→f08daaa`、`ArmCpu 1e2da72→13a27d4`（`NuwaStage1Stubs.cpp` 补 `native_external_display_active = 0`）、`GopFramebuffer 8bb92fc→53f49cd`、`Ath12kWifi a1f9737→aa9a1b0`；`UniXNU-sm8550-common` 无新提交（`507be68`）。上游 `2f32611`（`native-rodata-segment.patch`）已自动进入 `arm64e` series，但 `c9082c9` 未解决 `code_end > __DATA.va`，仍需 `XnuPrelink-nuwa-data-prefix.patch`。
- **`PE_builtin_boot_args`（保持 `BOOT_ARGS` 569 B `< 608 B`，保留 `boot-progress=2`）**：默认启用 `lite=1 gpu-power=9 gpu-metal=1 gpu-addon=1 gpu-dcvs=1 fb-gpu=1 backlight=2`（移除无内核消费方的 `fb-bgra=1`）。`lite=1` 绕过记录：现象=`locationd` 反复 `EXC_ARM_PAC_FAIL 0x105/0xdac11a30` 触发崩溃风暴；绕过=`BootWatchdogPolicy.c` 默认 `lite=1`（`lite=0` 可关）；代价=禁用 `locationd`/`CommCenter` 等非核心守护进程；解除条件=arm64e PAC 问题定位后逐项放回。
- **阶段 2 `buildkit` 9 节点 DAG 与 3 步缓存自验**（`profiles/nuwa-ios27/`，ext4 `/root/nuwa-ios27-bk/`，零改动共享 `buildkit/` 与 `UniXNU/`）：
  - `bk check inputs --profile profiles/nuwa-ios27/profile.json --deny-history`：`155 unique files, 0 failures, 0 historical dependencies` → `PASS inputs`。
  - Run 1（冷启全量）：**793.71 s**（全节点 MISS）。
  - Run 2（零改动重跑）：**4.76 s**（9 节点全部 HIT）。
  - Run 3（`package/BootProgressNuwaCompat.c` 末尾加注释）：**119.95 s**（`xnu-objects`/`upstream-archives`/`board-storage`/`board-display` 全部 HIT，仅 `board-bootprogress` 与下游重编）。
  - Run 4（还原后重跑）：**5.22 s**（全节点 HIT，与 Run 1 逐字节一致）。
- **交付物（`self-checked`）**：`kernel.macho` `d907aa287a632bd884a53e4ce2aecdc77937a9c8e60be870ddb901d6ca0df627`（`mapping_complete=True`、`0 unresolved`、`4 Image4 stubs`）、`payload.img` `de8eadd04b84947be2cc048d70659b9fc337466c44e2cf57ccdb9b6f1dc965a7`（`mdir` 确认含 `kernel.macho.gpuaddon`）、`payload.packed.img` `1060cf166183053a26d65954d6eab04ef39a74042e5486fd801556b33c2f6039`、`kernel.macho.adt` `3a7a629e37bf353db0e6533ab118bfeeb5602f198ae28a93db34ad816dabd9f3`、`C:\Users\Public\vendor_boot_bk1.img` `9d7876666fbe898bb46e5bed6d693593bdb5a6fec69ec42307f14ce1b095b93d`。
- **刷机前审查留痕**：`deep_reviewer`（`Gemini Neon (High)`）裁决 **PASS**（可安全刷入 `<nuwa-serial>` `vendor_boot_b` 冒烟；仅提示 `porting.toml` 需同步删掉 `fb-bgra=1` 文本，已修正；另有 3 项非阻断卫生项留待后续清理）。
- **阶段 3 实机冒烟（`<nuwa-serial>` `vendor_boot_b`，`C:\Users\Public\nuwa_live_bk1.log`）**：
  - 越过 120 s 跑至 **154 s+**，**0 内核 panic**、**`hit a pac: 0`**、**`locationd: 0`**、**`Debugger synch: 0`**。
  - COM3 `status`：`DATA st=2 ... wr=77894 er=0`、`MEM max=8192MB tier=12G bo_cap=256MB`、`COH H d64/64 a1 r1024/0 w1024/1024 s0 k6 -> on`、`FENCE b=1,0,0,0,0,0,0,0 cp_ap=1/0/0/2`、`HAPTICS st=3`、`FLASH st=2`、`THERM cpu=37.3C gpu=36.9C ddr=37.0C`、`nuwa-panel: mode=122 st=3 sent=29 te_before=16515us te_after=8228us`。
  - **新定位的进桌面卡点**：`Sandbox: backboardd(63) deny(1) iokit-open-user-client AGXDeviceUserClient`（24 次），导致 `DISP flips=0`；下一步直接排查 `zzw-native-adreno-sandbox-grant.patch` / `backboardd` 授权与 GPU 用户态连接路径。

## bk17–bk24：Stage 1 桌面、触控、实体按键与重启持久化验收（2026-12-22）

- **全屏显示与背光（`bk17`–`bk19b`）**：
  - 接入 DPU 9.0 FP16 `'RGhA'` + QSEED3Lite `1320×2934 @3x → 1440×3200` 零拷贝缩放（`scripts/apply_nuwa_dpu_fp16.py`、`scripts/build-nuwa-legacy-display-27.py`、`package/LegacyDisplayProbe.cpp`、`package/IomfbUcSlots27.h`），`board.toml` `[adt.buttons.*]` 增加 `home-button-type = 2`（手势条）与 `button-names`。
  - `package/AppleARMBacklight.cpp` 在 `gPanel` 启动阶段保留 UEFI 亮度直通，交由 OS 接管。
  - `package/NuwaPanelProbe.cpp` 导出真实 `nuwa_panel_get_stats()` / `nuwa_panel_measure_te_us()`，移除 `package/NuwaUnportedDrivers27.cpp` 对应 `-19` 遥测桩。
  - `bk19b`（`vendor_boot_bk19b.img` `6223b964…`）实机锁屏运行 321 s+：`flips=12183 cpy=0`、`map=3/0`、`sys=8%`、`poison=0/0/0`。
- **修复 `offline-hid-input=1` 崩溃与 UFS 中毒假象（`bk20`–`bk23`）**：
  - `bk20` 开启 `offline-hid-input=1 offline-hid-home=1` 后复现 `disk2: I/O error` 与 `Text page corruption`。
  - `bk21`（`patches/components/ShengUfs-nuwa-poison-diag.patch`，加 `ml_get_interrupts_enabled()` 保护）捕获首现场 `P:clear-busy ... db=80000000`（`slot 31`），证明 UFS HC 正常、是内核先 `panic()` 触发 `boot_log_panic_flush()` 撞上并发 `hostRead4k()`。
  - `bk22`（临时 5 s `PANIC_TEXT` 驻留 + `NuwaUsbDebug.cpp` 弱导入 `boot_progress_panic_text`）抓获真凶：`__Block_copy+0x30`（由 `OSAction::SetAbortedHandler+0x1c` 调用）解引用 Apple `24A446` arm64e kext（`IOHIDFamily`）带 `0xC0BB` `ptrauth_key_asda` 签名的 `Block_layout::descriptor`（`x8=0x4281bef0082afbc8`）。
  - `bk23` 新增 `patches/xnu-12377/nuwa-block-descriptor-pac.patch`（`patches/xnu-12377/series` #36，Linux LLVM 24 无 `ptrauth_signed_block_descriptors` 时在 `_Block_get_descriptor` / `_Block_copy` 验签并重签 `< 0xffffff8000000000ULL` 的外部描述符）；`com.apple.AppleUserHIDDrivers` 稳定存活，**0 panic / 0 poison**。
- **`bk24` 启用真实触控与实体按键并通过 Stage 1 实机验收**：
  - `package/BootWatchdogPolicy.c` `PE_builtin_boot_args` 启用 `log=1 offline-key-events=1 aks-sls=3 gpu-owned-coherent=1 armcpu-edge=1 thermal=1 cpufreq=4 cpufreq-boost=1 offline-hid-input=1 offline-hid-home=1 touch=4 touch-hid=1 buttons=1`（`board.toml` `BOOT_ARGS` 保持 569 B 与 `boot-progress=2`）。
  - `package/HidInputProbe.cpp` 修复 `touchHid==1` 时即启动 `digitizerPairGuard`；提取 `patches/components/ShengHidInput-nuwa-edge.patch` 将 `kEdgeX/kEdgeY` 对齐至 `1440×3200`（`profiles/nuwa-ios27/unixnu-stage.py` 私有拷贝打补丁，`drivers/ShengHidInput` 子模块保持干净）；恢复 `scripts/xnu-panic-screen.c` 移除临时 5 s 驻留。
  - **实机产物**：`C:\Users\Public\vendor_boot_bk24.img`（sha256 `c91e95a1a545545742b25a041a9cb11566b06f8fb7861edb115b29834414842a`），刷入 `<nuwa-serial>` `vendor_boot_b`。
  - **交互与遥测验收（`t=219s`，用户实机确认“触控有效”“都正常”）**：手势条上滑解锁进桌面、桌面滑动/点击/控制中心、实体按键与显示全部正常；`BTN st=3 irq=57 rep=52 mask=0x0 err=0`、`DISP flips=3602 dir=3602 cpy=0 map=5/0 dpu=80000003 bl=1535/0 hz120=3`、`PANEL mode=122 peak=120Hz te=16505->8249us rc=3`、`DATA st=2 pres=1222037 ld=76842 wr=156531 er=0`、`poison=0/0/0`、`LOG st=2 r=108 err=0`、`crashes=1`（仅 `spotlightknowledged` SIGTRAP）。
  - **重启持久化验收（`COM3 reboot-fastboot` → `set_active b` → `reboot`，`C:\Users\Public\nuwa_bk24_persist.log` `3,882,602 B`）**：`t=93s` 回到同一持久 `SHNGROOT v2` 根卷 `DATA st=2 hdr=0 gpt=0/0 gib=0 lba=21bc0da pgs=26214400 pres=1234916 ld=72446 wr=89358 er=0`、`poison=0/0/0`、`0 panic`、`NativeHidInput:0x10000019b start`、`NuwaFtm5Touch: active id=36:40 hwfw=17:00 fw=0017 cfg=0020 super=1 thp-off=1 flip=0/0`、`flips=897 dir=897 cpy=0 map=3/0`、`MEM max=8192MB tier=12G`。
- **遗留非阻断项（转入 Stage 2）**：`cameracaptured` 触及 150 MB 上限重启循环与 `file-write-unlink .nm_probe` 拒绝（导致启动阶段 `THERM cpu=70–90°C`）、`spotlightknowledged` `SIGTRAP`、挖孔与灵动岛垂直偏移（用户延后）、`NuwaUsbDebug` `FTS n/a`/`HID st=0` 仍读旧遥测桩。

## bk25–bk26：软键盘修复、关闭底部 banner 与 buildkit 入口拆分（2026-12-22）

- **`bk25`（`vendor_boot_bk25.img` `c96010a8…`，`10m37s` 全 9 节点）**：
  - `package/BootWatchdogPolicy.c` `PE_builtin_boot_args` 增加 `banner=0`（保留 `boot-progress=2` 监控与 panic 捕获），实机确认底部诊断 banner 消失。
  - 新增 `patches/components/ShengHidInput-nuwa-nokbd.patch`（配合 `ShengHidInput-nuwa-edge.patch`），移除 Report ID 1 假外接键盘集合，将 Report ID 2 改为独立 Consumer Control 集合（保留 Home/Power/Vol+/Vol- 与 Report ID 3 触控）；实机确认 `ReportDescriptor` 以 `0x05 0x0c 0x09 0x01` 开头、`BTN st=3 irq=15 rep=14 err=0` 无回归、`NuwaFtm5Touch active id=36:40 fw=0017`、`DATA st=2 er=0`、`poison=0/0/0`。
  - 实机现象：软键盘弹一次后消失，`nuwa_bk25_kbd_crash.txt` 捕获 `Spotlight [306]` 突破 400 MB 内存水位（`EXC_RESOURCE` / `ActiveSoft 400 MB`，`cpu=89.9°C`）。
- **`bk26`（`vendor_boot_bk26.img` `77ead86e…`，仅重打 `payload`+`vendor_boot` 17 s）**：
  - 在 `board.toml [payload]` 加入 3 条 `24A446` `UIKitCore` 听写循环 `text_fixups`（复自 `Kerfand-UniXNU-fuxi` / `Mrioosts/UniXNU-fuxi` `549ed16`、`f11809b`，由内核已编入的 `native-text-fixup.patch` 逐字校验原指令后应用）：`4c8e65c`（`isDictationLanguageEnabled:`）、`4702038`（`UIDictationController init`）、`4c191dc`（`postNotificationName:userInfo:`）。
  - **实机验收（`<nuwa-serial>` `vendor_boot_b`，`C:\Users\Public\nuwa_bk26_cap.log` 4.79 MB）**：用户确认 **“键盘没问题”**、`flips=735 dir=735 cpy=0 map=3/0`、`DATA st=2 pres=1337761 er=0`、`poison=0/0/0`、`0 panic`。
- **buildkit 入口拆分（修复单文件误伤 `xnu-objects` 缓存）**：
  - 删除单体 `profiles/nuwa-ios27/unixnu-stage.py`（及冗余 `stage_payload`/`stage_vendor_boot`），拆为 `stage_common.py`、`stage_hid_patch.py`（仅 `board-display`/`kernel-link`）与 7 个独立节点入口 `stage_{xnu_objects,upstream_archives,board_storage,board_bootprogress,board_display,kernel_link,prelink}.py`，同步更新 `profiles/nuwa-ios27/profile.json`。
  - `bk check inputs --deny-history`：**`168 unique files, 0 failures, 0 historical dependencies`（PASS）**。
- **音量键动画位置**：iOS 27 `SpringBoard` 按 `iPhone 16 Pro Max (D94AP)` 写死在左侧，`[adt.buttons]` 无左右边字段；如需移至右侧须后续专项 patch 用户态 `SBHardwareButtonBezelEffectsCoordinator` / `SBElasticVolumeViewController`。
- **后续体验问题登记（UX polish）**：
  - 键盘底部圆角与屏幕物理圆角未对齐（已抓 `COM3 snap` 截图留档）；
  - 挖孔摄像头与灵动岛垂直位置略偏上（用户之前已确认延后）；
  - 音量键屏幕边缘动效在左侧（D94AP 默认），`nuwa` 物理音量键在右侧；
  - 进 Settings 后 APP 卡住滑不动（`bk27` 实机观察；`bk28` 消除 2,205 次/s GLINK 风暴后复测，若仍复现则单独抓 `COM3 procs`/`klog`/沙盒与 GPU 状态排查）。

## bk27–bk30：Stage 2A 降功耗、温控、真息屏休眠、UCSI PD 与亮度条修复（2026-12-23）

- **`bk28`（`vendor_boot_bk28.img` `c856a5f2…`）**：
  - 修复 GLINK `PMIC_RTR_ADSP_APPS` 2,205 次/s 轮询风暴（`msg=731/699 -> 731/699`，2 s 零新增），接入 `UCSI owner=32779`（`package/NuwaUcsiCore.h`、`package/NuwaUcsi.c`）、`ShengChargeAuth`、`XM_PROP_MTBF_CURRENT` (`0x5D`) 上限保护、`armcpu-psci-idle=2` 真实核掉电、`RTC` 只读差值持久化。
  - **实机验证**：`UCSI st=9 ver=0x0110 ready=1 conn=1 pd=5 err=0 vbus=1 rx=125 tx=108 ntf=17`、`BAT cyc=8 rsp=192 ntf=18 to=0 err=0 lim=3/0 mtbf=2/1/0`、`QRTR st=3 rx=19 tx=10 lr=7 la=7 bad=0 un=0`、`PSCI att=4862 pd=4836 inl=25 err=0`、`RTC restored=1`。主机单测 `TEST_NUWA_UCSI PASS`、`TEST_MTBF_CAP PASS`（`-O2 -Wall -Wextra -Werror`）。
- **`bk29`（`vendor_boot_bk29.img` `2b5cc409…`）**：
  - 迁回 `NuwaUnportedDrivers27.cpp` 中的 `SPMI`/`HID`/`COM3 snap`/`BootProgress crash`/`IOKit busy`/`THERM cap` 遥测（142 行缩至 100 行）：`FTS active id=36:40 hwfw=17:00 fw=0017 cfg=0020`、`HID st=5`、`CRASH crashes=0`、`IOKIT busy=1`、`THERM cap=87%/L8`。
- **`bk30`（`vendor_boot_bk30.img` `784507f4939facf327caf33b54d9316f47ce0e262986095fde5fc7dbe648328e`）**：
  - **iOS 27 `CoreBrightness` 亮度条修复**：升级 `package/userspace/NuwaBacklightMode.m` 至 v2（衍生自 `Kerfand-UniXNU-fuxi/scripts/nativemetal/fx-backlight.inc` MIT，BSD-2-Clause-Patent），保留 `initBLControl:` `3->1` swizzle，新增 `nuwa-slider` / `nuwa-display-power` / `nuwa-dim-factor` 属性桥接、禁用 `DisplaySyncBrightnessTransactions` 与 `CBAODState`/`CBAODModule`；修复 `-Werror`（以 `NSLog` + `nuwaSendBacklightDiag` 替代 `os_log_error`），重新签名 `gpuaddon.bin`（`146812f0…`）与 `owner-trust.bundle`（`251d6752…`）。`package/AppleARMBacklight.cpp` 同步接入 `onDisplayPower`、`native_legacy_panel_off` 与 `nuwa-slider`/`nuwa-display-power`（清理重复 `native_legacy_panel_off` 声明）。
  - **FP16 `COM3 snap` 修复**：`scripts/apply_nuwa_dpu_fp16.py` 移除 `|| d->shownFp16` 跳过条件，新增 FP16 `'RGhA'` -> BGRA32 + `1320×2934 -> 1440×3200` 缩放，实机恢复 `864028 B` 清晰截屏。
  - **温控收紧与后台止血**：收紧 `ThermalPolicy.h`/`ThermalLevel.h`/`CpuFreqProbe.cpp` 温控阈值与 `primeFramePct=75`；`BootWatchdogPolicy.c` 修正 24A446 精确 launchd label（`com.apple.filesystems.fskitd`、`com.apple.WorkflowKit.BackgroundShortcutRunner`）。
  - **实机全栈验收（`<nuwa-serial>` `slot b`，`C:\Users\Public\nuwa_bk30_cap.log`）**：
    - `bk check inputs --deny-history`：**`173 unique files, 0 failures, 0 historical dependencies`（PASS）**；
    - **亮度条 `COM3 swipe` 闭环**：基线 `bl=340/340 req=152 peak=120Hz sw=0` → 下拖 `bl=2/2 req=345 peak=60Hz sw=3`（`nuwa_snap_bk30_low.png` 滑块到底）→ 上拖 `bl=3071/3071 req=554 peak=120Hz sw=6`（`nuwa_snap_bk30_high.png` 滑块到顶）→ **拉回最低亮度省电 `bl=2/2 req=757 peak=60Hz sw=7`**（`THERM cpu=49.1C`、`BAT ma=-115 mA`）；
    - **3 轮真息屏/唤醒（`key power 120` × 3）**：`SLEEP st=2 phase=1 entries=3 pwr_wakes=3 asleep_ms=25040 spur=0 rc=0`；息屏第 3 轮 `bl=0/0`、**`THERM cpu=43.6C gpu=43.6C ddr=43.0C`**、**`BAT ma=-55 mA`**、`PSCI pd=103 -> 304`（`pd_cpu=0/89/124/11/21/23/24/12`）；唤醒后 `bl=69/69 flips=1319` 零回归；
    - **ADSP / UCSI / 电池 / RTC**：`ADSP st=13 err=0`、`UCSI st=9 ver=0x0110 ready=1 conn=1 pd=5 err=0 vbus=1`、`BAT cyc=37 rsp=859 ntf=65 to=0 err=0 lim=3/0 mtbf=2/1/0 pct=77% mv=4171 t=3480`、`RTC restored=1`、`SWP2 ok=387 rej=0`、`DATA st=2 er=0`、`poison=0/0/0`、`crashes=1`（仅 `spotlightknowledged` SIGTRAP）、`0 panic`；
    - 因 USB 口仍净掉电（`-55 mA`），验收后已按要求 `COM3 fastboot` 重启回 fastboot 省电。

## Stage 2B：无线全栈（Wi-Fi + BT）+ 音频/录音 + 马达/手电筒（2026-12-23，实机验收 PASS）

- **构建产物**：`vendor_boot_bk34.img`（sha256 `a84295a805db400eb30d7b85bba7f552aac8f81429c8fcd7019a2659fdc2c508`，增量构建 29 s，7/9 节点复用缓存，`BOOT_ARGS` 保持 569 B / `boot-progress=2`）。
- **关键修复与迁回**：
  - **手电筒与马达**：将 `nuwa_flash_pulse_safe` 移回 `package/NuwaFlashProbe.cpp`（移除 `NuwaUnportedDrivers27.cpp` 桩），并在 `package/ShengAudioAbi.h`、`package/ShengAudioService.cpp` 增加 `ShengAudioSetTorch = 9` 与 `SpringBoard` 沙盒授权。
  - **音频与麦克风**：在 `package/AudioProbe.cpp` 迁回 `#ifdef SHENG_NATIVE_IOA2_AUDIO`（导出 `nuwa_audio_*`、`nuwa_speaker_status_row`、`nuwa_adsp_mic_test`、`nuwa_adsp_xm_scan`，移除 `NuwaUnportedDrivers27.cpp` 桩），在 `scripts/build-nuwa-legacy-display-27.py` 与 `profiles/nuwa-ios27/stage_board_display.py` 接入 `NativeIOA2Audio`。
  - **蓝牙（`QcaBluetooth`）**：从只读参考仓 `Kerfand-UniXNU-fuxi/drivers/QcaBluetooth` 引入 `drivers/QcaBluetooth/`（保留全部 SPDX/许可：`GPL-2.0` `btqca`、`APSL-2.0` `qbt_transport`、`BSD-2-Clause-Patent`/`BSD-3-Clause` 胶水；源码将 `userland/{BlueTool.c,Type0.c}` 的 `os_log` 改为 `syslog` 以过 `-Werror`，零 `-Wno-*`），新增 `scripts/build-qca-bluetooth.py` 与 `firmware/bluetooth/manifest.json`，`dts/nuwa.dts` 增补 `/bluetooth` 节点，`package/BluetoothProbe.cpp` 接入 `/bluetooth` fallback 与 `nuwa_bt_status_row`。
  - **Wi-Fi（`Ath12kWifi`）**：`package/WifiNet.cpp` 补齐 `nuwa_wifi_sleep_stats`/`nuwa_wifi_sleep_radio`（M3 宏保护）、`nuwa_wifi_aj_stats`、`nuwa_wifi_status_row`、`nuwa_wifi_scan_now`；移除 `NuwaStage1Stubs.cpp` 与 `NuwaUnportedDrivers27.cpp` 中对应桩。
  - **用户态 `gpuaddon.bin`（20 条目 / 14.10 MB，`7b7c180b…`）与 `owner-trust.bundle`（10 模块，`f8a25881…`）**：在 `macos-vm` 针对 `24A446` 构建 `BlueTool`、`bluetoothd`、`QcaBTType0.dylib`、`QcaBluetooth.runtime`、`unixnu-wpa_supplicant`（4K）、合并版 `xpc/launchd.plist{,.sig}`，并通过 `.cache/firmware/` 注入 6 个固件（`WCN7850/hw2.0/{amss.bin,m3.bin,board-2.bin}`、`qca/{hmtbtfw20.tlv,hmtnv20.bin}`、`qcom/sm8550/sheng/vpu30_4v.mbn`，二进制绝不入库）。辅助脚本为 `scripts/stage_nuwa_2b_wireless_addon.py`。
  - **ADT `unique-chip-id` 修复**：`profiles/nuwa-ios27/unixnu-payload.py` 改为从 `UNIXNU_UNIQUE_CHIP_ID` 或 `unixnu.local.toml` 读取（修复 `bk33` 下 `BT st=3 rc=-2` 与 Wi-Fi `mac-address-wifi0` 缺失）。
  - **`BootWatchdogPolicy.c`**：`PE_builtin_boot_args` 加入 `audio=5 wifi=5 bluetooth=1`，从 `lite_jobs[]` 移除 `com.apple.bluetoothd`。
- **实机验收结果（`<nuwa-serial>` `slot b`，`COM3`，`bk34`）**：
  - `ADDN files=20 wr=4 same=16 fail=0 err=0`；`[bluetooth-runtime] library=5/0 executables=5/0`；`wifi: launchd cache/service executable mount stage 5 status 0`。
  - **Wi-Fi**：`unixnu-wpa_supplicant`（PID 43）在线；`COM3 wifi-scan` 首次即扫到 **23 个 BSS**（`WIFI st=17 mhi=21 pwr=1 sta=1 bss=23 sc=1 bcn=0 err=0`）。
  - **蓝牙**：`bluetoothd`（PID 89）稳定驻留无重启循环；`BT st=2 rc=0 baud=3200000 pwr=0x3..0x5 tx=248618 rx=22760 inq=0 le=0`。
  - **音频/功放/麦克风**：`SPK amps=3 pll=0 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2`；`AUDIO st=60 rc=0 map=0xb0e00f18 mic=1 ioa2=1/0`；`NativeIOA2: published IOAudio2Device endpoints (Speaker, HPMic) ring=4096 slew=1`。
  - **马达与手电筒**：`HAPTICS st=3 id=277/278 rev=404 err=0 flt=0`；`FLASH st=2 apid=591 own=0 id=11807 err=0`。
  - **息屏/唤醒联动与温度**：1 轮 `key power 120` 息屏/唤醒 PASS（息屏 `SLEEP st=2 phase=2 entries=1 wifi_m3=1 bl=0/0 cpu=45.1C ma=-442mA PSCI pd=6198/6220`；唤醒 `SLEEP st=2 phase=1 entries=1 pwr_wakes=1 wifi_m3=1 asleep_ms=10908 bl=69/69 cpu=50.3C`，`WIFI sta=1 bss=23 m3=1/1/0 | wifi: radio on applied`）。
  - **零回归**：`crashes=0 failed=7 total=255`、`SWP2 ok=353 rej=0`、`UCSI st=9 pd=5 err=0`、`RTC restored=1`、`DATA st=2 er=0`、`poison=0/0/0`。
  - 因 USB 净掉电（`ma < 0`），验收后已按规则 `reboot-fastboot` 回 fastboot 省电（`product: nuwa`）。
  - **待人工终验项**：蓝牙耳机实际听声、外放与人声麦克风录音回放。
  - **遗留观察项**：`klog` 存在 `Sandbox: backboardd(64) deny(1) iokit-set-properties iokit-class:NativeLegacyDisplay property:IOMFBBrightnessLevel` 刷屏，以及启动峰值时 `THERM cpu=88.4C`（静置息屏回落至 `45.1C`）。

## Stage 2C + 提帧优化：VPU30 + DPU9 + SoftwareAES + NUWADLT1 + HW VBlank/GPU DCVS（2026-12-23，实机双启验收 PASS）

- **构建产物**：
  - `vendor_boot_bk35.img`（sha256 `82312b06e02006fbe1b174c20432442d6f9df9ca732f0de4af216fe76d14f182`）
  - `vendor_boot_bk36.img`（sha256 `d62e8fd38e87428bf67a8791bf46165960cc4b2c0ff08518db6bbe89473f116e`，增量构建 **1m52s**，复用 `xnu-objects`/`upstream-archives`/`board-bootprogress`/`board-display`，`prelink` 0 unresolved / 4 Image4 stubs，`bk check inputs --deny-history` `189 unique files, 0 failures`，`BOOT_ARGS` 保持 **569 B** / `boot-progress=2`）。
- **核心移植与提帧优化**：
  - **`QcomIris` VPU30 硬解（`24A446`）**：`package/video/QcomIris/kernel/VtHost.cpp` 恢复 iOS 27 `IOSurfaceRootUserClient` 布局（`LockResultBytes = 0xc68`、`view.size = u64(0x20)`、`view.format = u32(0x48)`、`view.planes = u32(0x58)`、`at = 0x88 + p * 0x98`）；`shim/linux/types.h` 以 `#ifndef __cplusplus` 隔离 Linux 2 参数 `ALIGN` 宏；`NuwaVideoProbe.cpp` 导出 `sheng_video_probe` 并隔离未使用的 LUN4 fallback（直接经 VFS 读取 `gpuaddon.bin` 已内置的 `vpu30_4v.mbn`）。
  - **`NuwaDpu9Backend.cpp`（DPU 9.0 CSC10 `NV12/P010` + UBWC 4.0）**：自 `UniXNU-sheng/package/ShengDpu9Backend.cpp` 适配至 `nuwa`（`1440×3200`、单 mixer 仅刷 `kCtlFlushLm0`、移除 NT36532E video-mode `kCapVfpDcs`、`splash 0xb8000000`、`120 Hz`）；主机 ASan/UBSan 单测 `package/tests/nuwa_dpu9_backend_host.cpp` PASS。
  - **`SoftwareAES`（`24A446`）**：从真实 `24A446` `kernelcache.decompressed`（`fa07057b…`）提取并校验 `scripts/software-aes-24A446.json`（`collection_slide: 0x0`、`181/181` PAC diversities 与 `26C5035r` 保序一致、`instance_size: 0x120`、`getAlgorithmName() -> "AES-CBC"`、`69` bindings 含 11 数据符号全过校验）；接入 `UniXNU-upstream/drivers/SoftwareAES/NativeAES.cpp`（`-DNATIVE_AES_DARWIN26=1`）与 `package/SoftwareAesProbe.cpp`（导出 `nuwa_aes_*` 封装）。
  - **D10/D11 `NUWADLT1` 4 档稀疏 Data 自动扩容（`92/206/210/450 GiB`）**：在 `macos-vm` 基于 `100 GiB` `data.dbr`（`2bc2abd5…`）派生 `92`（APFS 无损缩容 `fsck_apfs -n` exit 0）/ `206` / `210` / `450 GiB`（均保留 UUID `0BAA9208-4C2C-44A5-A57A-B134ABD0F66E`），打包为 `21,108 B` 的 `.cache/data-deltas-24A446.bin`（`9b3d4bec…`，不入 Git）；新增 `patches/components/ShengUfs-nuwa-avail-blocks.patch` 与 `patches/components/RamBlock-nuwa-data-deltas.patch`，接入 `profiles/nuwa-ios27/stage_board_storage.py`。
  - **硬件 VBlank IRQ + GPU DCVS 提帧优化**：从 iOS 16 `ae91485:package/power/NuwaBacklight.cpp` 迁回 `package/NuwaVblank.cpp`（`GIC_SPI 83` / `INTID 115`，`INTF_1_TEAR RD_PTR`，`IOSimpleLock` + 息屏 `nuwa_vblank_set_suspended` 挂起/唤醒）；`package/BootWatchdogPolicy.c` `PE_builtin_boot_args` 启用 `gpu-dcvs-span=1 gpu-dcvs-display-top=1 gpu-dcvs-min=3 gpu-dcvs-active-min=5`（`cpufreq-boost-max-c` 维持 `68°C` 安全裕度）。
  - **沙盒刷屏与守护进程止血 + 清空临时桩**：`package/LegacyDisplayProbe.cpp` 增加 `display->setProperty("NativeSandboxGrantProcess", "backboardd")` 消除 `IOMFBBrightnessLevel` 刷屏；**彻底删除 `package/NuwaUnportedDrivers27.cpp`**（`NuwaUsbDebug.cpp` 中 Stage 3 `CAM`/`BB`/`GPU_DIAG` 直接输出 `n/a`）。针对 `SoftwareAES` 解除 `IOKIT busy=0` 后 `en0` 上线触发的 `gamed`/`dasd` `sig6`（`+[NSURL fileURLWithPath:nil]`），在 `lite_jobs[]` 隔离 `com.apple.gamed,com.apple.dasd`。
- **实机双启与提帧验收结果（`<nuwa-serial>` `slot b`，`COM3`）**：
  - **提帧前后对比（`120 Hz`，`DBV=340`，`mode=122`）**：`bk34`（`VB en=0`）`fps=21.9 dir_fps=21.0 pk=43.3/42.4 avg=33.7` → **`bk36`（`VB en=1`）实时满帧 `fps=119.9 dir_fps=119.9 pk=120.1/120.1 avg=70.3`**（`flips=744 dir=744 cpy=0`、`VB en=1 irq=753 sp=0 flt=0`、`SWP2 ok=745 rej=0`）；`10× swipe` 窗口（含 COM3 串口往返间隙）`avg=66.1`（前窗口 `avg=89.1`，累计 `5,315` 次翻转 `SWP2 ok=5315 rej=0`、`VB irq=5278 sp=0 flt=0`）。
  - **`SoftwareAES` 与 IOKit 静默**：`AES rc=1 kat=1 reg=1 if=1 done=3`，**`IOKIT busy=0 (quiet)`**（iOS 27 首次）。
  - **`QcomIris` VPU30**：`VPU st=6 state=2 err=0 fw=0 rpmh=7 cc=0 irq=2 rec=0 | VTPV st=2/1 op=1 msg=1 e=0(0:0)`。
  - **D10/D11 `NUWADLT1` 双启持久化**：Boot #1（`bk35`）`DATA st=3 hdr=1 gib=206 lba=73bd8a pgs=54001664 er=0 bm=4454us rej=0 why=ok`；Boot #2（`bk35` & `bk36`）**`DATA st=2 hdr=0 gib=206 lba=73bd8a pgs=54001664 pres=324123 er=0 bm=4378us rej=0 why=ok`**，**`RTC restored=1 saves=0 errs=0`**。
  - **息屏/唤醒（`bk35`）**：1 轮 `key power 120` 正常（息屏 `SLEEP phase=2 wifi_m3=1 bl=0/0 cpu=58.1C`；唤醒 `entries=1 pwr_wakes=1 asleep_ms=10637 bl=340/340 PANEL peak=120Hz WIFI sta=1 bss=20 m3=1/1/0`，唤醒瞬间 `pk=117.8/118.5 FPS`）。
  - **零回归与崩溃清零**：`IOMFBBrightnessLevel_DENIALS=0`；**`crashes=1`**（`gamed`/`dasd` 已彻底消失，仅剩既有 `spotlightknowledged` SIGTRAP）；`WIFI bss=25 sc=1 err=0`、`BT st=2 rc=0 tx=248163 rx=24157`、`SPK amps=3 err=0`、`AUDIO st=60 mic=1 ioa2=1/0`、`HAPTICS st=3`、`FLASH st=2`、`UCSI st=9 pd=5 err=0`、`ADDN files=20 wr=0 same=20 fail=0 err=0`。
  - 验收后已回 `fastboot`（`product: nuwa`）降温省电。
- **待人工终验项**：
  1. 拔 PC USB 改接墙充 + ATK-C2 实测 PD/PPS 协商报文与快充功率；
  2. 蓝牙耳机配对与实际听声；
  3. 外放与人声麦克风录音回放；
  4. 视频硬解肉眼色彩复核（`NV12/P010 CSC10` 是否零偏色）与 `120 Hz` 肉眼观感。

## bk50–bk54：亮度曲线/频闪修复、Wi-Fi 连通性、流畅度波次与 ARMv8 硬件 SHA-256（2026-12-23）

- **构建产物（均未提交，待人工复核体验后统一提交）**：
  - `bk50`（`8075d125…`）：`1320×2934` @ `390 MHz` 120 Hz + `NuwaBacklightMode` 缓存环境变量 + `jetsam-min-mb=256`（`pk=120.5 FPS`、`46.7°C`）；暴露出亮度频闪/1/3 黑屏/偏黄回暗、Wi-Fi 无网与 `backboardd` 缓存写入拒绝问题。
  - `bk51`（`52a9dbad…`）：`AppleARMBacklight.cpp` 迁回 iOS 16 17 点 CIE 1976 L\* LUT（`200..2047`，上限 `0x7ff`，移除 `33 ms`/`±12` 死区），`NuwaPanelCore.h` 对齐 `kPanelMaxLevel=0x7ff`，`GpuPowerProbe.cpp` 开启 `enable_acd=1`，`WifiNet.cpp` 丢弃 ICMPv6 RA（type 134）并补齐 `WIFIT`/`COM3 wifi-log`。**实机用户确认 Wi-Fi 可正常上网**（`WIFIT ip=192.168.1.16 tx_ref=0`），中高亮度区间观感正常。
  - `bk52`（`07caf51b…`）：对齐 LineageOS `m2-38-0c-0a` 跳过 `[326..331]` 禁区并在 `DBV=328` 切换 `16-pulse`/`3-pulse` EM 周期；`NativeAdrenoMetal` 合入 Liquid Glass `SYSMEM` 降级与 bit-63 constexpr sampler 修复（rev `air-to-nir-v121-nuwa-tpcap`）；预编译 `air-cache.nmpack`（312 个 `fc0` 着色器，1.10 MiB / 压缩 0.40 MiB）。实测抓取到 `klog` 关键拒绝：`Sandbox: backboardd(64) deny(1) file-write-create .../org.unixnu.metal/NativeAdrenoMetalV2-air-cache/...`。
  - `bk53`（`c7ee3089…`）：修复 `patches/xnu-12377/nuwa-metal-cache-access.patch` 致命早退 bug（此前命中内层 `NativeAdrenoMetalV2-air-cache` 时因父目录非 `Caches`/`tmp` 直接 `break` 返回 `false`；修正为仅在 `org_name` 时 `break` 并同步 hunk 行数 `+3666,45`）；`NuwaBacklightMode.m` 增加 `SpringBoard` 120 Hz hook（将 `20..119` 抬升至 `120`）；`BootWatchdogPolicy.c` 增加 `gpu-dcvs-boost-ms=1000`。实测 **`org.unixnu.metal` `file-write-create` 拒绝清零**，缓存子目录由 `25` 增长至 `28`（开机）→ `65`（滑动后）。
  - **`bk54`（`d67b4909db357af0f866cc45d769dedbcd2c713ef7c4cc702ec0545b24085368`，当前刷入 `<nuwa-serial> slot b`）**：在 `profiles/nuwa-ios27/stage_upstream_archives.py` 对齐 iOS 16 `1fa0f36` 启用 `corecrypto` ARMv8 硬件 SHA-256（`531` 个内核 C 源 0 错误，`"assembly_enabled": true`，`.a` 含 `_AccelerateCrypto_SHA256_compress{,_arm64neon}`）。
- **`bk54` 实机验收与检查结果**：
  - 主机检查：`bk check inputs --deny-history` **`189 unique files, 0 failures, 0 historical dependencies`（PASS）**；`package/tests/nuwa_dpu9_backend_host.cpp`（GCC `-Wno-attributes` 忽略 macOS `weak_import`）**PASS**。
  - 实机启动与滑动基准（`<nuwa-serial>` `slot b`，`COM3`）：0 panic / 0 缓存拒绝；缓存子目录 `67`；`ADDN files=21 same=21 fail=0`；`AES rc=1 kat=1 reg=1 done=3`；`VPU st=6 rpmh=7`；自动 `mdp=390MHz`，`dbv=284/328`（16-pulse）下维持 `te=8246us` 120 Hz；冷启 `THERM cpu=66.8°C`（较 `bk53` `75.0°C` 下降），静置 **`cpu=43.6C gpu=42.8C ddr=43.4C`**，`PSCI pd=885/885`；滑动 + 控制中心 + 回桌面基准 **`DISP pk=90.3/91.2 avg=29.7 low1=5.2 flips=585 SWP2 ok=587 rej=0`**。
  - **电池安全**：因测试结束时净放电（`BAT pct=46% mv=3852 ma=-479`），已按无人值守省电规则 `reboot-fastboot` 停在 `fastboot`（`product: nuwa`）。
- **追加定位与评估**：
  - **Wi-Fi 周期重关联（`assoc:3/0/1`）**：`COM3 wifi-log` 在 `t=241s` 抓到 `wifid` 主动下发 `kDisassociate`（`op 22 S`，`wlan0: deauthenticating ... Reason: 3=DEAUTH_LEAVING`），随后触发 `scan type 3` 与 `scan type 1` 重扫；当前未盲改，待接电源复测抓 `klog` 定位触发条件。
  - **额外 `.metallib` 预编译评估（`macos-vm`）**：扫描 `CoreMaterial3D`、`ci_filters_stitchable`、`ci_uberwrapper`、`MercuryPosterExtension` 等 20 个额外文件；`CoreMaterial3D` 与 CI stitchable 均属 visible function（`skipped_vis=2723`），`MercuryPosterExtension/default.metallib` 超时；仅 4 个文件可新增 `49` 个 `fc0` 着色器（`DynamicBackgroundPosterExtension` 30、`WatchFacesWallpaperSupport` 10、`PhotosSwiftUICore` 8、`GradientBackgroundPosterExtension` 1，共 `0.06 MiB` IR3），收益有限，暂未重打 `bk55`。
- **待人工复核清单**：
  1. `bk53`+`bk54` 控制中心 / 多任务 / APP 打开退出肉眼流畅度（含 67 缓存目录、Liquid Glass `SYSMEM`、`SpringBoard` 120 Hz、`gpu-dcvs-boost-ms=1000`、`enable_acd=1`、ARMv8 硬件 SHA-256）；
  2. `bk52` 低亮度约 1/4 处的跳变/切换观感；
  3. 延后体验问题：进 Settings 后卡住、键盘圆角与屏幕圆角不齐、灵动岛挖孔略偏上；
  4. 硬件人工项：ATK-C2 墙充 PD 报文、蓝牙耳机听声、外放/麦克风录音回放、视频色彩肉眼复核。

## bk55–bk56 + Stage 3 离线构建：Settings 闭环、去纯侧载、MTBF 15s 续命与真 120 Hz 提帧（2026-12-23）

- **提交基线**：`bk50–bk54` 已干净提交为 `8098e3e`（`BOOT_ARGS=605 B < 608 B`，`ca-triple-buffer=1`/`ca-free-wakeup=1` 保留因用户态 `NativeAdrenoMetalV2.mm` 读取；`dpu9=0` 因 `NuwaDpu9Backend` 硬编码 1-LM 而实机为 2-LM，暂保持关闭）。
- **Settings 卡顿实机闭环（`bk54`）**：自动解锁进桌面并精准点击 `Settings (886, 2268)` → 下滑 3 次到底 → 上滑 1 次回顶（`s2_set1/2/3.png` 全正常，`FPS pk=86.6`，`SWP2 ok=1463 rej=0`，`THERM cpu=43.2C`，`Preferences[337]` 无异常/崩溃），**已不再复现**。
- **`bk55`（`63ce926d…`）：MTBF 15s 周期续命 + 移除纯侧载 `sheng-appsync-runtime.patch`**：
  - `ShengBattmgr.{h,c}` + `ShengBattery.cpp` 恢复 iOS 16 `XM_PROP_MTBF_CURRENT (0x5D)` 回读 + ~15s 周期续命（息屏/非 SDP 停发，连续失败 3 次退避、成功清零），`BAT` 行新增 `port=` 与 `rb_mA`；`TEST_MTBF_CAP` 主机 7 组单测 PASS（`-O2 -Wall -Wextra -Werror`）。
  - `patches/xnu-12377/series` 移除纯侧载覆盖 `sheng-appsync-runtime.patch`，保留 `sheng-appsync-user-trust.patch`（App Store 解密重签 App 运行必需）。
  - 实机验证（`<nuwa-serial> slot b`）：`port=1 lim=3/0 mtbf=4/3/0/1500mA → 6/5/0/1500mA`（`to=0 err=0`），`IOKIT busy=0 (quiet)`、`AES rc=1`、`DATA st=2 er=0`、`PANEL mode=120 te=8254us` 零回归。
- **`bk56`（`bc77bb0d…`，当前刷入 `<nuwa-serial> slot b`，已回 `fastboot` `3842 mV`）：真 120 Hz 提帧整合**：
  - **同步上游 `UniXNU/NativeMetal @ 24d1597`（PR #69–#88）**：合入 `nuwa` 5 文件补丁（`bit-63` constexpr sampler、Liquid Glass `SYSMEM` 降级、**`RenderBox` `MTLGPUFamilyApple3 -> NO` 小组件防白块修复**、`nm_check_publish_marker()`、`lto="fat"`）+ `LC_LOAD_DYLIB @loader_path/NuwaBacklightMode.dylib`，`CDHash=352a14e7…`，`Page size=4096`。
  - **修复 `air-cache.nmpack` 漏传 `--fs-desc-set-1` 缺陷**，扩充至 23 个 `.metallib`（`361 fc0`，`1.25 MiB` 原始 / `0.44 MiB` 压缩，rev 完全匹配）。
  - `CpuFreqProbe.cpp` 对齐 `fuxi`（`boostMs=400`、`frameMs=100`、`framePct=100`、`primeFramePct=100`、轻载降频 `72%`、`A510 1344MHz`、`memDownNs=960ms`，**保留 `boostMaxC=82`**）；`BootWatchdogPolicy.c` `gpu-dcvs-span=1→3`；`apply_nuwa_dpu_fp16.py` 预测唤醒 `1200/300 us` 与 `directToBoot()` 清 `hasBackendLayout=false;`；`NuwaBacklightMode.m` 放开 `Preferences` 120 Hz hook（严格仅 `20..119 → 120`）。
  - **实机对照（`bk54` → `bk56`）**：桌面连续滑动 **`pk=90.3/91.2 → 96.0/96.0 FPS`**、window **`avg=29.7 → 43.5 FPS`（`+46%`）**、GPU fence **`lat_us=1136–1285 → 766 us`（`-40%`）**、滑动后温度 **`52.6 → 48.3°C`**；Liquid Glass CC 截图（`bk56_settings_ok.png`）与天气/日历小组件（`bk56_after.png`）渲染完美无白块；**`ZERO org.unixnu.metal denials`**、`SWP2 ok=1592 rej=0`、`BAT port=1 lim=3/0 mtbf=9/8/0/1500mA`、`PSCI pd=2262/2271`、`WIFI sta=6 bss=18`、`BT st=2`、`VPU st=6`、`AES rc=1`、`DATA st=2 gib=206 er=0`。
  - *注：测试脚本中第 2 步 `CC` 收起未完全关闭，导致第 3 步 `55.1 FPS` 实际是在全屏 Liquid Glass CC 模糊背景上滑动；`NUWA_TR_DPU (cat=4)` 逐帧 trace 埋点待下轮接入 `NativeLegacyDisplay`。*
- **Stage 3 纯离线前置完成（详见 [nuwa-ios27-appleid-appstore-plan.md](nuwa-ios27-appleid-appstore-plan.md)）**：完成 `24A446` 15 个目标 LaunchDaemon 审计（发现 `appleaccountd` 位于 `/usr/libexec/appleaccountd`、`AppStore.app` 不在 `/Applications/`、`itunesstored deny com.apple.fairplayd`）；在 `macos-vm` 独立目录 `~/nuwa-stage3-24a446/`（零接触 `enuma`）交叉编译并 4K 重签 `nuwa-ldid`、`redwood_fpdec`、`redwood_anisetted`、`libNuwaAppleID.dylib`（`STAGE3_VERIFY_PASS`，`ckdiscretionaryd` 样本完整保留 XML slot 5 + DER slot 7），同步至 `.cache/stage3-24a46/`（未污染 `gpuaddon.bin`）。

## bk57：Stage 3 原生 Apple ID / iCloud / APNs / App Store 全链路接线验证（2026-12-23）
- **内核注入与瘦身打包（`vendor_boot_bk57.img` `2fb9f1988a9c…`，已刷入 `<nuwa-serial> slot b`，已回 `fastboot` `3828 mV`）**：
  - 新增 `patches/xnu-12377/nuwa-appleid-compat-inject.patch`（`NUWA_P_LCOMPAT` + `AMFI __mac_syscall call 90`，修正 `/usr/libexec/appleaccountd`、`/usr/libexec/installd`、`/private/var/staged_system_apps/.../AppStore.app/AppStore`），零拷贝苹果系统二进制。
  - 重编 4K 签名 `redwood_anisetted`（补 `/anisette` 路由、指向 `/usr/libexec/{redwood_fpdec,nuwa-ldid}`、零凭证打等待日志）与 `libNuwaAppleID.dylib`（禁用硬编码 LAN IP、接入 `kRoleInstalld` 优雅等待 `/private/var/hakios/fairplay/credential.bin`）；经 `scripts/stage_nuwa_stage3_addon.py` 合入现有 `bluetooth-lib/` 与 `wifi-bin/` 并向 `xpc/launchd.plist` 添加 `org.unixnu.anisetted`（`730 -> 731`，4K detached sig）。`gpuaddon.bin` 仅 `+419 KB`（`14,950,448 B`），`size_mib = 185` 与 `BOOT_ARGS = 605 B < 608 B` 不变；`bk check inputs --deny-history` `189 unique files, 0 failures`。
- **实机验证（双启 + 解锁截图 `bk57_unlocked.png`）**：14 个 Stage 3 进程（含 `redwood_anisetted[64]`、`akd`、`apsd`、`cloudd`、`appleaccountd`、`appstored`、`itunesstored`、`installd`、`accountsd`、`amsaccountsd`、`cdpd`、`com.apple.sbd`、`fairplaydeviceidentityd`）全部常驻 **0 崩溃循环**；`klog` 确认 `[nuwa-appleid-inject]` 生效；`bk56` 全部外设零回归（`ADDN files=25 wr=0 same=25 fail=0`、`PANEL mode=120 te=16485->8237us`、`SWP2 ok=352 rej=0`、`ZERO org.unixnu.metal denials`、`WIFI sta=6`、`BT st=2`、`UCSI st=9 pd=5`、`BAT port=1 mtbf=6/5/0/1500mA`、`VPU st=6`、`AES rc=1`、`IOKIT busy=0`、`DATA st=2 gib=206 er=0`、`PSCI pd=135/135`），天气/日历小组件无白块。停在等待人工放置 `arm64e` `credential.bin`（及可选 `apns_identity.p12`）步骤。

## bk58–bk59：2-LM `dpu9=1` + OEM 曲面防误触 + SM8550 ADSP Sensors（2026-12-23）
- **`bk58`（`04222c9`，`ba1c30bd5df7…`）：`NuwaDpu9Backend` 2-LM 修复并恢复 `dpu9=1`**：
  - 根因：`NuwaDpu9Backend.cpp` 硬编码 `kNuwaPanelMixers = 1u` 且仅在 `width >= 2048` 切 `2-LM`，而实机 `1440×3200`（逻辑 `1320×2934`）运行在 `2-LM`（`VIG0/VIG1` 各 `660×2934 → 720×3200`）。
  - 修复：默认 `2-LM` + 启动探测硬件 `VIG0/VIG1`；全屏线性 BGRA 保留引导程序 `QSEED4` 缩放器并双 pipe 刷 `0x3`；全量重配（`NV12/P010/UBWC`）自动把逻辑坐标映射至 `1440×3200` 并双 LM 刷新；`BootWatchdogPolicy.c` 恢复 `dpu9=1`（保留 `dpu9=0` 覆写），`NuwaUsbDebug.cpp` 新增 `DPU9` 行；主机 ASan+UBSan PASS。
  - 实机（`<nuwa-serial> slot b`）：`DPU9 reg=1 mix=0x102 hbb=16 uerr=0`、`SWP2 ok=914 rej=0`、`pk=94.5 FPS`、`PANEL mode=120 te=16503->8220us`、`THERM cpu=48.7C`、`VPU st=6`、Stage 3 14 进程零回归、`bk58_unlocked.png` 零闪屏。注：`1320×2934 → 1440×3200` 缩放路径仍由 `NativeLegacyDisplay::flipScaled()` 直接完成，故 `DPU9 pres=0`。
- **Task 3（`966495c`，纯主机 0 耗电）：OEM 曲面防误触**：升级 `package/nuwa-touch/NuwaEdgeFilter.h`（分区过滤 `INTERIOR`/`EXEMPT`/`INNER_EDGE`/`DEAD_BEZEL`、10-slot 独立状态机、纵向掌缘滑锁、多指并发晋升、抬手补发误拦截短点击）并新增 `NuwaEdgeFilterTests.c`，`-Wall -Wextra -Werror -fsanitize=address,undefined` 8 组全通。
- **`bk59`（`8beae83d36b1…`）：SM8550 ADSP Sensors（严格只读物理 `persist` + 纯内存覆写层）**：
  - `package/sensors/`：`NuwaExt4Ro.{c,h}`（源自 `j716f` BSD-2-Clause-Patent，严格只读 `native_ufs_part_find/read`）、`NuwaPersistOverlay.{c,h}`（纯内存写/重命名/tombstone，物理 `persist` 零写入）、`Sensors{Pb,Ssc,Fixed,Orient}.{c,h}`（源自 `fuxi` BSD-2-Clause-Patent，保留完整版权）、`NuwaSensorProbe.cpp`（动态扫描 `nuwa` `persist` 芯片名、`INIT_ATTACH_SNS` + `apps_std` + QRTR `0x190` `accel`/`gyro`/`ambient_light` + `SnoState`）；`AdspProbe.cpp` `kClients=4→6`、`ShengQrtr.c` 暴露查询接口、`NuwaUsbDebug.cpp` 新增 `SENS` 行。
  - 主机 `clang -O2 -Wall -Wextra -Werror -fsanitize=address,undefined` 全通（含物理 ext4 镜像逐字节未改动断言）；`arm64e-apple-ios27.0` `-Werror` 编译与 `bk check inputs --deny-history`（`190 unique files, 0 failures`）PASS。
  - 实机：`bk59` 刷入 `slot b` 后 `COM3` `28s` 上线、`t=32s` 出帧（无 panic/卡死），随即触发启动峰值电量 `BAT < 35%` 保护自动回退 `fastboot`（`3825 mV`）；遵守电量红线立即停止上机，待充至 `>= 40%` 后补抓 `SENS` 完整读数。
