# nuwa iOS 27.0.1 24A446 prelink 配对与 iOS 16 遗留清理（2026-12-21）

## 结论

- 用 macos-vm 的 Apple clang 17 / ld-classic LTO 参考内核（`mach.release.bcm2837.unstripped.noctf`，sha256 `372fcaff…`，`mode: lto`）替换 Linux snapshot 参考后，D94AP 配对从 **650 个未解析闭包引用 / 2258 个 stub 函数**降到 **93 / 284**；随后移植 iPad17,3 24A446 fixture 与已审阅的 vtable 槽位绑定，并补齐 D94AP 数据目标，最终为 **0 个未解析闭包引用 / 217 个 stub 函数**（`com.apple.kec.corecrypto` 为 0/0）。
- `scripts/fileset-24A446-d94ap-symbols.json` 从 172 函数 / 22 数据 / 1 site 增至 **231 函数 / 45 数据 / 1 site**；新增 `scripts/policies/ios-27.0.1-24A446/prelink-regression.json` 锁定上限（missing 为空，stubbed 217）。
- 实机照片（上一轮刷入的 `vendor_boot_lto1.img`）确认 slot 51 青（`source_corecrypto14_start_once` 返回）、slot 39 灰（`STARTUP_SUB_SYSCTL` 返回）、slot 60/61 青绿（`sysctl_register_oid_early` 返回）；slot 50 仍橙（未到 `machine_lockdown`），slot 27–29 缺失（未进 `bsd_init`）。新卡点在 slot 39 之后、slot 50 之前；本轮按要求不加新探针。
- 重新生成 `kernel.macho` sha256 `3ef45f1d1bde0c7c7f196cc9fd3f1fa40fa273308f6d6617e7ebdfaf4cf4d707`、`vendor_boot_lto2.img` sha256 `24797987407975dbdac006ebcb9c089d028ebe74f2b4fa6d924be670f2a8e7dd`（尚未刷入；设备当前停在旧探针色块屏）。

## 配对移植细节

- LTO 参考在 macos-vm 上用 `~/ios27-ref-pub55`（pubglite55 上游 1377404 树 + 设备补丁）与自定义 `xcrun-unixnu` 构建；CLT 缺 `iig`，DriverKit/TestServices 生成头从 WSL snapshot-obj 复用；`iPhoneOS27.3-ldcompat.sdk` 用于 `ld-classic` 链接。
- 通过 HTTP Range 从 iPad 24A446 IPSW 取回 `kernelcache.release.ipad17`，解压得到 iPad17,3 kernelcache sha256 `38e6d9fa…`（`out/ipsw/ipados-27.0.1-24A446/kernelcache.decompressed`），用于按 masked instruction 对照移植。
- 数据目标（全部 16 个 missing 目标）：7 个 vnodeop_desc（`_vnop_{access,create,whiteout,mknod,setattr,write,setlabel}_desc`）、metaClass 槽（`IOCPU/IOService/OSString/OSArray/OSBoolean/OSSymbol/OSAction`、`_kOSBooleanTrue/False`）、`_gIODTPHandleKey`、`_rootdev`、`_PE_arm_debug_panic_hook`、`_kext_assertions_enable` 等；来源为 iPad17,3 fixture 与 reference 槽位顺序/配对指针目标/配对函数引用。
- 函数：iPad fixture 中按 masked instruction 与调用/引用模式移植 24 个（含 6 个经 vtable/调用目标消歧）；另按配对 vtable 槽位（305 对 vtable 全部同长）补齐 35 个（含 `OSObject::free` 22 票 vs 1 个测试类例外）。剩余 82 个唯一 stub 函数（217 个 owner-target）为 libkern/IOKit 工厂方法与非虚函数，保留在 regression policy 上限内。

## iOS 16 遗留清理

- `board.toml` 扁平化为 iOS27-only（去除 iOS16 顶层默认值与 `os_overrides`；`unixnu status --json` 对比有效配置完全一致）。
- 删除 iOS16 配置 `configs/nuwa_defconfig`、`configs/nuwa_amnm_defconfig`、`configs/nuwa_pmap_ret_defconfig`；删除 `patches/armcpu`、`patches/gpu`、`patches/native-metal`、`patches/sheng-ufs`（20 个文件）与 iOS16 模板 `.github/workflows/package.yml`。
- 本地未跟踪备份：`backups/ios16-20h392-slotb/vendor_boot_b.img` 移至 `backups/stock/vendor_boot_b.img`（stock vendor_boot 模板仍用于 `unixnu vendor_boot --stock`），删除 iOS16 `boot_b.img`。
- 待用户手动批量删除（>50 文件规则）：`patches/xnu/`（58 个 iOS16 xnu-8796 补丁，命令 `git -C UniXNU-nuwa rm -r patches/xnu`）；其余 iOS16 历史脚本/测试/文档按项目记录保留，未自动批量删除。

## 验证状态

- 已验证（主机）：`unixnu prelink` exit 0，`unresolved closure references: 0; stubbed functions: 217`；`porting-record.py check` 见提交记录。
- 已验证（实机照片）：上一轮 `vendor_boot_lto1.img` 的探针色块判读，详见上文。
- 仅静态审查：本轮清理后的 `vendor_boot_lto2.img` 尚未刷机；macos-vm 参考内核与 iPad kernelcache 来源已核对 sha256。
