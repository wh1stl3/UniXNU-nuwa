# SESSION-HANDOFF — nuwa iOS 27.0.1 24A446

- 分支：`UniXNU-nuwa` `feat/ios-27.0.1-24a446`，最新提交待本轮 observation 提交（前一个 `a7f52da`）。
- 当前结果：`kernel.macho` sha256 `3ef45f1d1bde0c7c7f196cc9fd3f1fa40fa273308f6d6617e7ebdfaf4cf4d707`，prelink 0 unresolved / 217 stubbed（corecrypto 0/0）；`vendor_boot_lto2.img` sha256 `24797987407975dbdac006ebcb9c089d028ebe74f2b4fa6d924be670f2a8e7dd` 已刷入 `vendor_boot_b`。
- 实机状态：重启后停在探针色块屏。照片判读：slots 0–44 到达，slot 45 缺失（40–44 固定色、45–49 启动 tag 色），27–29 缺失，50 橙、51 青、60/61 青绿。与 lto1 照片逐行一致，0-unresolved 配对未改变卡点；停在 `vm_commpage_init` 之后、`mac_policy_initmach`/`vnguard_policy_init` 之前。
- 参考环境：macos-vm `~/ios27-ref-pub55` 的 LTO 参考内核（sha `372fcaff…`）；iPad 24A446 kernelcache 在 `UniXNU-upstream/out/ipsw/ipados-27.0.1-24A446/kernelcache.decompressed`（sha `38e6d9fa…`）。
- 下一步：在 `mac_policy_initmach()`/`vnguard_policy_init()` 之间加细分探针（需重新授权加探针），或继续收敛剩余 82 个唯一 stub（security kexts 引用多项）；`patches/xnu/`（58 文件）待用户手动删除。
- 记录：`docs/nuwa-ios27-lto2-observation-20261221.md`、`docs/nuwa-ios27-prelink-fixture-port-20261221.md`、`docs/nuwa-ios27-preflight.md`；porting.toml 已更新并通过 `porting-record.py check --base origin/feat/ios-27.0.1-24a446`。
