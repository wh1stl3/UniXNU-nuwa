# nuwa iOS 27.0.1 24A446 D94AP 预链接第二批 reviewed 绑定（2026-12-21）

## 结论

- 在 `scripts/fileset-24A446-d94ap-symbols.json` 中追加 78 个 reviewed 函数绑定（231 → 309 函数，45 data / 1 site 不变），覆盖此前 82 个唯一 stub 目标中的 78 个。
- 重跑 `unixnu prelink` 成功：`missing {}`、`unresolved closure references: 0`，stubbed 从 **217 owner-target（25 owners / 82 unique）** 降到 **4 owner-target（1 owner / 4 unique）**；`mapping_complete: True`。
- 新 `kernel.macho` sha256 `6958e377ee4c9e27840533a556e7c55fc34f0abae3698f963b1044a92ac0ccf6`；`scripts/policies/ios-27.0.1-24A446/prelink-regression.json` 已更新为新的 4-target 上限。
- 新打包 `vendor_boot_lto3.img`（sha256 `67b644b5aeea24f0348e8a785948f18c6d27a759a81bf6f39e6d5d6650b17b06`，payload kernel `6958e377…`）已生成，尚未刷入。

## 绑定方法

- 以 LTO 参考内核（`mach.release.bcm2837.unstripped.noctf`）的类内函数顺序和长度做 DP 对齐（允许少量 gap），再按 Apple 原始函数的调用/数据引用/字符串和反汇编语义逐类核对。
- 对小型 getter/setter/thunk 直接比较原始与参考/native 指令；例如 `_mach_vm_region`、`_ml_get_wake_timebase`、`__get_commpage_priv_address`、`_OSTestAndSet/Clear`、`_memchr`、`_proc_isinitproc`、`_fg_get_vnode`、`_fifo_select/ioctl`。
- 工厂方法（`OSDictionary/OSArray/OSSet/OSData/OSString/OSNumber/OSSerialize/OSSerializer`、`IOBufferMemoryDescriptor/IODMACommand/IOCommandGate/IOCommandPool/IOInterruptEventSource/IOFilterInterruptEventSource/IODMAEventSource/IOSharedDataQueue/IOSimpleReporter/IOStateReporter/IOHistogramReporter/IOReportLegend/IOMemoryDescriptor/IOUserClient` 等）按参考顺序 + 固定长度差（多为 +6 指令）与类邻居确认。
- `IOService::SearchProperty` 通过反汇编结构与 native 117 指令版本比对确认；`IOService::getResourceService` 通过 gap 顺序和 APFS 调用方确认；`IOService::nameMatching(const char*, OSDictionary*)` 通过调用 `OSSymbol::withCString`/`OSDictionary::withCapacity` 和引用 `_gIONameMatchKey` 确认。

## 剩余 4 个 stub（保留在 policy 上限）

`com.apple.security.Image4` 引用的 4 个 Apple 24A446 TXM/Image4 函数在当前 native 构建中没有对应符号（本构建未启用 CONFIG_SPTM/TXM 的 txm_image4_* 实现）：

| 原地址 | 长度 | 观察 |
| --- | --- | --- |
| `0xfffffff00b11beac` | 30 insn | 构造 txm_call（selector 0x34、failure_fatal、num_input_args=3）并调用 0xb11bfe0（TXM kernel call），读取 txm_ret 后返回 |
| `0xfffffff00b11bf24` | 27 insn | 构造 txm_call（selector 0x35、num_input_args=1）并调用 0xb11bfe0 |
| `0xfffffff00b11bf90` | 8 insn | 4 个参数非空检查后尾调用 0xb11e068（allocate/memcpy/txm_kernel_call/deallocate） |
| `0xfffffff00b11bfb0` | 6 insn | 2 个参数非空检查后尾调用 0xb11e1a0 |

- 这 4 个目标均位于 `_kernel_image4_monitor_trap` 与 `_xnu_set_compilation_service_cdhash` 之间，和 reference/native 的 `_xnu_image4_*`/`txm_image4_*` 函数顺序/签名不能可靠对应；本轮不臆测绑定，留待启用 TXM 或取得对应 Apple 符号证据后再处理。
- 其余已确认的 Image4 目标 `0xb4182c8`（`_kernel_image4_storage_data`）已绑定：原函数是调用 txm_image4_storage_data panic（`txm.c` "unsupported AppleImage4 interface"）的 4 指令 wrapper，native 对应导出 wrapper。

## 验证状态

- 已验证（主机）：`unixnu prelink` exit 0，`missing {}`，stubbed 4 owner-target / 4 unique；fixture 校验无重复 original、native symbol 唯一。
- 尚未验证（设备）：`vendor_boot_lto3.img` 未刷入；实机卡点仍待 slot 44→45 的验证。
