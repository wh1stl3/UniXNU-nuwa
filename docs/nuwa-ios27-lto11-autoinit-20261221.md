# nuwa iOS 27.0.1 24A446：lto11 Data store 自动初始化补丁（2026-12-21）

## 结论

- 已给 iOS27 使用的 upstream `drivers/RamBlock/NativeRamBlock.cpp` 增加 Data store 自动初始化：`data-persist=2` 且 store 为空白/外来（`persist::Open::Kept`）时，在 `attachStore()` 内以 `reset=true` 重试 `Overlay::open()`，成功返回 `Fresh` 后置 `direct=true`、state=3，并打印 `NativeRamBlock: persistent store initialised for this seed (generation N)`；`data-persist=1` 只读模式仍保持 `Kept`。
- 这样普通 `Boot` 在全新/空白 userdata 上即可自动建立 `SHNGDATA`，不再必须先选 `Install and boot`；`[payload.install]` 保留作为手动清空 Data / 显示 Hello 的入口。代价与 iOS16 fork 相同：mode 2 下损坏或外来 seed 的 store 会在普通启动时被自动重建（不再停在 Kept）。
- lto11 候选已构建：prelink `kernel.macho` sha256 `c39d5a7a…`，payload 内核 `23f4d949…`，payload `04a4dfc6…`，`vendor_boot_lto11.img` sha256 `7c028b79…`；设备仍在 fastboot，`vendor_boot_b` 仍是 lto10，lto11 尚未刷入，首启尚未验证。
- 已移除 `patches/xnu-12377/nuwa-boot-probes.patch`（slot 色块探针与 start.s 白块）并从 `patches/xnu-12377/series` 删除；lto11 内核中不再含 `nuwa_probe` 字符串，`panic_screen` 仍由 payload 的 `patch-xnu-entry-probe.py --panic-screen` 提供（`panic screen (0xa16 bytes at 0xfffffff00ada35c8; common funnel at 0xfffffff00ab6ab84)`）。

## 补丁与来源

- 设备仓新增 `patches/components/RamBlock-nuwa-auto-init.patch` 与 `scripts/apply-nuwa-ramblock-patch.py`；`board.toml [kernel] archives` 在 `build-sheng-source-storage.py` 之前加入该脚本。
- 脚本对构建树 `drivers/RamBlock/NativeRamBlock.cpp`（指向 `UniXNU-upstream/drivers/RamBlock`）幂等应用补丁；逻辑参照设备仓 `package/nuwa-ramblock/NativeRamBlock.cpp` 的 `Kept` 自动重置分支（自有代码，无新增第三方依赖）。
- 涉及位置：`NativeRamBlock::attachStore()` 的 `result == persist::Open::Kept` 分支；仅 `mode == 2` 且 `overlayBits && stage` 时重开 store，失败置 state=4 并保留错误日志。

## lto11 构建与产物

- 构建：应用补丁后重跑 `build-sheng-source-storage.py`（`NativeRamBlock.o` 含 `persistent store initialised for this seed` 字符串），移除 `nuwa-boot-probes.patch` 后重新准备 XNU、强制重链内核并 prelink（`kernel.macho` 无 `nuwa_probe` 字符串，`missing {}`、4 个 Image4 stub、`mapping_complete=true`），再执行 payload + vendor_boot。
- 产物：
  - prelink `kernel.macho` sha256 `c39d5a7a85c1018bb257b0f719fe858b8ac87ba320a51877d6f8e74c08e46194`
  - payload 内核 sha256 `23f4d949fa87936310b1c79fefbaa617f00b7f066630c9eca41f1227e446735f`（含自动初始化字符串，无 `nuwa_probe`）
  - payload sha256 `04a4dfc6e1829eeb9e52dedeb8697ac374912fffd60830580af72d88a725d833`，193,986,560 B
  - ADT sha256 `2f848e9a93c573e49cfe27d3b9336e8d1a69f177ba24d2ff2fb0432618714dd5`，14,868 B（无 `ephemeral-storage`，有 `root-matching`/`RootPolicies`）
  - `vendor_boot_lto11.img` sha256 `7c028b799b64c4d789df7cd71a893bbe7c9264ee69df00c15edc2337fc479d65`，100,663,296 B，位于 `C:\Users\Public\vendor_boot_lto11.img`

## 设备状态与下一步

- 设备 `<nuwa-serial>` 现处于 fastboot，`vendor_boot_b` 已刷入 lto11（`7c028b79…`），`userdata` 为已刷入的 iOS27 SHNGROOT v2 根镜像（`61f1af11…`）。
- lto11 已授权刷入并首启：`fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto11.img` OKAY、`fastboot reboot` 后屏幕上仅见 DarwinBoot 文本与右下角绿/蓝/品红色块（DarwinBoot handoff / stage 1 / stage 2），停留数小时后用户手动按键回 fastboot，无 panic screen 文本；尚不能区分 panic 发生在 framebuffer/vinfo 就绪前还是无 panic 停点，后续由 lto12 的 BootProgress 继续定位（见 `docs/nuwa-ios27-lto12-bootprogress-20261221.md`）。
- 刷写前最终 diff 审查（2026-12-21，主控自查，未经 deep_reviewer）：本提交只包含 `RamBlock-nuwa-auto-init.patch`（mode 2 `Kept` 自动重建 store）、移除 `nuwa-boot-probes.patch` 色块探针、`board.toml`/defconfig/记录更新；未改动 root policy、显示、panic screen、SMMU 与存储验证逻辑。结论：可刷入 `vendor_boot_b` 验证首启，失败可按 lto10/旧镜像回退。

## 验证状态

- 已验证（主机）：补丁应用、archive 重建、移除色块探针后内核重链/prelink、payload/vendor_boot 构建与哈希、payload 内核含自动初始化字符串且无 `nuwa_probe`、panic screen 补丁日志正常。
- 已验证（设备）：lto11 刷入 `vendor_boot_b` 并首启到内核入口 stage 2（右下角绿/蓝/品红块），停留数小时无 panic screen/用户态；尚未验证普通 Boot 自动初始化、Data 挂载、持久化与交互目标。
