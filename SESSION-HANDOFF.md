# SESSION-HANDOFF — nuwa iOS 27.0.1 24A446

- 分支：`UniXNU-nuwa` `feat/ios-27.0.1-24a446`，最新提交 `17a5ec6`（fixture 移植 + iOS16 构建遗留清理）。
- 当前结果：`kernel.macho` sha256 `3ef45f1d1bde0c7c7f196cc9fd3f1fa40fa273308f6d6617e7ebdfaf4cf4d707`，prelink 0 unresolved / 217 stubbed（corecrypto 0/0）；`vendor_boot_lto2.img` sha256 `24797987407975dbdac006ebcb9c089d028ebe74f2b4fa6d924be670f2a8e7dd` 已生成待刷。
- 实机状态：设备当前停在旧探针色块屏；上一轮 `vendor_boot_lto1.img` 照片确认 slot 51 青、slot 39 灰、slot 60/61 青绿，slot 50 橙、slot 27–29 缺，卡点在 `STARTUP_SUB_SYSCTL` 之后、`machine_lockdown` 之前。
- 参考环境：macos-vm `~/ios27-ref-pub55` 的 LTO 参考内核（sha `372fcaff…`）；iPad 24A446 kernelcache 在 `UniXNU-upstream/out/ipsw/ipados-27.0.1-24A446/kernelcache.decompressed`（sha `38e6d9fa…`）。
- 下一步：设备进 fastboot 后刷 `vendor_boot_b`（`vendor_boot_lto2.img`），观察是否越过 slot 39–50 卡点；按需加细分探针；继续补剩余 82 个唯一 stub 函数；`patches/xnu/`（58 文件）待用户手动删除。
- 记录：`docs/nuwa-ios27-prelink-fixture-port-20261221.md`、`docs/nuwa-ios27-preflight.md`；porting.toml 已更新并通过 `porting-record.py check --base origin/feat/ios-27.0.1-24a446`。
