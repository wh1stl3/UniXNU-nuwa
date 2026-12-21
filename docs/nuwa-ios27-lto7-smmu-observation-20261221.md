# nuwa iOS 27.0.1 24A446 lto7 观察：到达 bsd_init/IOKit 后的 NativeUfs SMMU 映射冲突（2026-12-21）

## 结论

- lto7（含 IIG member-function PAC 修复）已越过 lto6 的 `IOService::_Dispatch` PAC 失败，进入 `bsd_init()` 并启动 `native_source_storage_start` → `NativeUfs::start` → `startRoot` → `hostBringUp` → `smmuBypassStream`。
- 新停点是 panic：`NATIVE_UFS smmu: conflicting UFS stream mapping slot=2 swr=80000060 s2cr=2 @NativeUfs.cpp:487`。栈符号化：`smmuBypassStream` → `hostBringUp` → `NativeUfs::startRoot` → `NativeUfs::start` → `_native_source_storage_start` → `_bsd_init` → `_kernel_bootstrap_thread` → `_Call_continuation`。
- 原因：nuwa 的 XBL 把 UFS 流 0x60 预映射在 slot 2、SMR=`0x80000060`、S2CR=`2`（TYPE=TRANS、CBNDX=2）。ShengUfs 31f953f 的 `planUfsSmmuBank` 只从顶部 context bank 向下尝试；当 `banks` 较大时，低编号 bank 2 不在尝试/移动窗口内，第一次尝试即报 `conflicting UFS stream mapping` 并作为最终错误返回。
- 修复：设备仓新增 `patches/components/ShengUfs-nuwa-smmu-reuse.patch` 和 `scripts/apply-nuwa-shengufs-patch.py`，在 `board.toml` archives 中于 `build-sheng-source-storage.py` 之前应用补丁；补丁采用 `pubglite55/UniXNU-nuwa@d7ed79d` 的 `patches/shengufs/nuwa-smmu-adopt-firmware-bank.patch` 思路（适配当前 ShengUfs 31f953f 的 `move/movable` 字段）：对已经匹配本流且 S2CR 为 TYPE=TRANS 的固件 context bank，检查无其他流共享后 `adopt` 该 bank，并在 `configureUfsSmmu` 中像新 bank 一样重写 SCTLR/CBAR/S2CR/SMR 为 VA64 pass-through。
- lto9 候选已构建（`vendor_boot_lto9.img` sha256 `6c19265e…`，`kernel.macho` sha256 `f4d51213…`，payload 内核 `e82201e2…`，BOOT_ARGS 553 B，`panic_screen=true`，prelink `missing={}`、4 个 Image4 stub）；设备当前在 fastboot，lto9 尚未刷写验证。

## lto7 设备门禁与刷写

- `fastboot devices`：`<nuwa-serial> fastboot`（唯一）；`getvar product`=`nuwa`，`current-slot: b`，`slot-unbootable:b: no`。
- `fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto7.img`：`Sending 'vendor_boot_b' (98304 KB) OKAY`，`Writing 'vendor_boot_b' OKAY`，exit 0；`reboot` OKAY；40 s 后 `fastboot devices` 与 `adb devices` 均为空。
- 用户照片：`da577379692f569a7c32ef2e73d8e8dc.jpg`（2000×1500）。panic screen 显示：

```
NATIVE_UFS smmu: conflicting UFS stream mapping slot=2 swr=80000060 s2cr=2 @NativeUfs.cpp:487
frames ffffff00b6404dc ffffff00b649404 ffffff00b64ab04 ffffff00b6488d0 ffffff00b657460 ffffff00b0a0ab4 ffffff00abc4e60 ffffff00ada68b0
pages=0x0000000001f2249 free=0x0000000001f0c7f
```

- 帧符号化（lto7 `kernel.macho`）：
  - `0xfffffff00b6404dc` = `smmuBypassStream(unsigned short, OSSharedPtr<IOMemoryMap>&, unsigned int*, unsigned long long, unsigned long long, unsigned int) + 0x540`
  - `0xfffffff00b649404` = `(anonymous namespace)::hostBringUp(char const**) + 0x658`
  - `0xfffffff00b64ab04` = `NativeUfs::startRoot(IOService*) + 0x5c`
  - `0xfffffff00b6488d0` = `NativeUfs::start(IOService*) + 0x1bc`
  - `0xfffffff00b657460` = `_native_source_storage_start + 0x360`
  - `0xfffffff00b0a0ab4` = `_bsd_init + 0x70c`
  - `0xfffffff00abc4e60` = `_kernel_bootstrap_thread + 0x7fc`
  - `0xfffffff00ada68b0` = `_Call_continuation + 0x70`

## lto7 构建与产物

- lto7 prelink `kernel.macho` sha256 `c18113277f16ac6516cf89b4ed3c4b80ef081df3f36f697a14843bbfc38e1aae`；payload 内核（panic screen 补丁 + POST 重封）`cbc30f6225f2ea99210d189a8d3c4a4275ba6769088f506f0c76aadf58a5a575`；`vendor_boot_lto7.img` sha256 `2812bdf7c5989f74009bcd04ffeb2029acc446a80eb5c774c67f4b82c26ed6fa`；BOOT_ARGS 553 B；`panic_screen=true`；prelink `missing={}`、`stubbed={'com.apple.security.Image4': 4}`。
- lto7 构建中验证：`kernel.macho` 的 `IOService::_Dispatch` 对 `IOService::StateNotificationItemCreate_ID` 分支已改为直接 `bl IOService::StateNotificationItemCreate_Impl`（无 PAC 间接调用），`SetDispatchQueue` 等仍走 `_Invoke` 的路径生产端与消费端 discriminator 一致（`0xbcad`）。

## lto9 候选与构建注意事项

- 设备仓 `patches/components/ShengUfs-nuwa-smmu-reuse.patch`（基于 `pubglite55/UniXNU-nuwa@d7ed79d` 的 adopt 方案）由 `scripts/apply-nuwa-shengufs-patch.py` 幂等应用到 `drivers/ShengUfs`；`board.toml` `[kernel] archives` 在 `build-sheng-source-storage.py` 前增加该脚本。
- 构建注意：只改外部 archive（`libShengSourceStorage.a`）时，`build-xnu-4k-baseline.sh` 的 `make` 不会重建 `mach.development.bcm2837.unstripped.noctf`；需删除该 `.noctf`（以及 `.unstripped`/`.ctf`）强制重新链接，否则 prelink 会继续使用旧内核。
- lto9 重建 archive（`apply-nuwa-shengufs-patch.py` exit 0、`build-sheng-source-storage.py` exit 0，`NativeUfs.o` mtime 13:44，archive/kernel 内含 `adopted context bank shared` 字符串）并强制 relink + prelink 后：
  - prelink `kernel.macho` sha256 `f4d512138c15d0ce5414f455ab5f31c4eccd436615d23a7d45b948e6ce2d76c0`
  - payload 内核 sha256 `e82201e244e62afadb5859837952e317564d9332733932957866083a8ba9f41e`
  - `vendor_boot_lto9.img` sha256 `6c19265e7441d403bf0dac369bd96b37923789343ea4e0843213038c721a7455`
  - BOOT_ARGS 553 B，`panic_screen=true`，prelink `missing={}`、4 个 Image4 stub

## 验证状态

- 已验证（设备）：lto7 刷写、panic screen 文本与 NativeUfs SMMU 冲突停点。
- 已验证（主机）：lto7 栈符号化；ShengUfs adopt 补丁应用与 archive 重建；lto9 内核/prelink/payload 产物。
- 尚未验证：lto9 实机行为（SMMU 冲突是否消除、能否进入根卷挂载/用户态）。
