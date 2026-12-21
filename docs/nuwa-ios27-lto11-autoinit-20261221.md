# nuwa iOS 27.0.1 24A446：lto11 Data store 自动初始化补丁（2026-12-21）

## 结论

- 已给 iOS27 使用的 upstream `drivers/RamBlock/NativeRamBlock.cpp` 增加 Data store 自动初始化：`data-persist=2` 且 store 为空白/外来（`persist::Open::Kept`）时，在 `attachStore()` 内以 `reset=true` 重试 `Overlay::open()`，成功返回 `Fresh` 后置 `direct=true`、state=3，并打印 `NativeRamBlock: persistent store initialised for this seed (generation N)`；`data-persist=1` 只读模式仍保持 `Kept`。
- 这样普通 `Boot` 在全新/空白 userdata 上即可自动建立 `SHNGDATA`，不再必须先选 `Install and boot`；`[payload.install]` 保留作为手动清空 Data / 显示 Hello 的入口。代价与 iOS16 fork 相同：mode 2 下损坏或外来 seed 的 store 会在普通启动时被自动重建（不再停在 Kept）。
- lto11 候选已构建：prelink `kernel.macho` sha256 `e505097f…`，payload 内核 `aa3af94b…`，payload `b4479a16…`，`vendor_boot_lto11.img` sha256 `45d50fa2…`；设备仍在 fastboot，`vendor_boot_b` 仍是 lto10，lto11 尚未刷入，首启尚未验证。

## 补丁与来源

- 设备仓新增 `patches/components/RamBlock-nuwa-auto-init.patch` 与 `scripts/apply-nuwa-ramblock-patch.py`；`board.toml [kernel] archives` 在 `build-sheng-source-storage.py` 之前加入该脚本。
- 脚本对构建树 `drivers/RamBlock/NativeRamBlock.cpp`（指向 `UniXNU-upstream/drivers/RamBlock`）幂等应用补丁；逻辑参照设备仓 `package/nuwa-ramblock/NativeRamBlock.cpp` 的 `Kept` 自动重置分支（自有代码，无新增第三方依赖）。
- 涉及位置：`NativeRamBlock::attachStore()` 的 `result == persist::Open::Kept` 分支；仅 `mode == 2` 且 `overlayBits && stage` 时重开 store，失败置 state=4 并保留错误日志。

## lto11 构建与产物

- 构建：应用补丁后重跑 `build-sheng-source-storage.py`（`NativeRamBlock.o` 含 `persistent store initialised for this seed` 字符串），强制重链内核（`mach.development.bcm2837` 14:46:10）并 prelink（`kernel.macho` 14:46:33，`missing {}`、4 个 Image4 stub、`mapping_complete=true`），再执行 payload + vendor_boot。
- 产物：
  - prelink `kernel.macho` sha256 `e505097f628e56254e8a38ec4ef95b0034d2b5ae4fd7bc897603ef1dee887d8c`
  - payload 内核 sha256 `aa3af94bd01d4a4a791268d499f42e5253b45c08fca5106807d7dc671891de20`（含自动初始化字符串）
  - payload sha256 `b4479a16d7c0e95fecffa5d78975bc651b4fd07a9ea9b52e4b199e575106748b`，193,986,560 B
  - ADT sha256 `b553305a125293628b6d241fa3796b35091a79062eeb067947bce025451631b2`，14,868 B（无 `ephemeral-storage`，有 `root-matching`/`RootPolicies`）
  - `vendor_boot_lto11.img` sha256 `45d50fa2a7f542b8c519c39c74b06687cae12e063e3766bc549688484c1d08c2`，100,663,296 B，位于 `C:\Users\Public\vendor_boot_lto11.img`

## 设备状态与下一步

- 设备 `<nuwa-serial>` 仍在 fastboot，`vendor_boot_b` 仍为 lto10（`18d94beb…`），`userdata` 为已刷入的 iOS27 SHNGROOT v2 根镜像（`61f1af11…`）。
- lto11 尚未刷入；刷入 `vendor_boot_b` 属于设备写操作，需当轮明确授权。刷入后可在空白 store 上直接选普通 `Boot` 验证自动初始化，再重启验证 `SHNGDATA` 持久化；也可继续用 `Install and boot` 做显式重置。

## 验证状态

- 已验证（主机）：补丁应用、archive 重建、内核重链/prelink、payload/vendor_boot 构建与哈希、payload 内核含自动初始化字符串。
- 尚未验证（设备）：lto11 刷入、普通 Boot 自动初始化、Data 挂载、持久化与交互目标。
