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

## 设备状态与下一步

- `vendor_boot_lto12.img` 尚未刷入；设备写操作需当轮明确授权。授权后刷入 `vendor_boot_b`，正常 `Boot`，根据 BootProgress 屏幕阶段/panic 文本继续定位；若到根卷挂载再重启一次验证 `SHNGDATA` 持久化。

## 验证状态

- 已验证（主机）：BootProgress archive 构建、Legacy display 重建、内核链接/prelink、payload/vendor_boot 打包、panic screen 符号解析与 4 个 Image4 stub 保持。
- 尚未验证（设备）：lto12 刷入与首启、BootProgress 屏幕输出、Data 自动初始化/挂载与持久化。
