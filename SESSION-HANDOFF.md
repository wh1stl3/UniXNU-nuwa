# SESSION-HANDOFF — nuwa iOS 27.0.1 24A446

- 分支：`UniXNU-nuwa` `feat/ios-27.0.1-24a446`，最新提交为本轮 lto2 观察 `87e57a6`（随后本轮 78 绑定待提交）。
- 当前结果：`kernel.macho` sha256 `6958e377ee4c9e27840533a556e7c55fc34f0abae3698f963b1044a92ac0ccf6`，prelink 0 unresolved / 4 stubbed（仅 `com.apple.security.Image4` 的 TXM/Image4 四目标 `0xb11beac/0xb11bf24/0xb11bf90/0xb11bfb0`）；fixture 309 functions / 45 data / 1 site；regression policy 已更新。
- 待刷：`vendor_boot_lto3.img`（sha256 `67b644b5aeea24f0348e8a785948f18c6d27a759a81bf6f39e6d5d6650b17b06`，payload kernel `6958e377…`）已生成，设备当前停在探针色块屏，需长按 音量下+电源 进 fastboot 后刷 `vendor_boot_b`。
- 实机状态（lto2 照片判读）：slots 0–44 到达，slot 45 缺失（40–44 固定色、45–49 启动 tag 色），27–29 缺失，50 橙、51 青、60/61 青绿；停在 `vm_commpage_init` 之后、`mac_policy_initmach`/`vnguard_policy_init` 之前。
- 参考环境：macos-vm `~/ios27-ref-pub55` 的 LTO 参考内核（sha `372fcaff…`）；iPad 24A446 kernelcache 在 `UniXNU-upstream/out/ipsw/ipados-27.0.1-24A446/kernelcache.decompressed`（sha `38e6d9fa…`）。
- 下一步：设备进 fastboot 后刷 `vendor_boot_lto3.img` 验证 78 绑定是否越过 slot 44→45；若仍停在原地，在 `mac_policy_initmach()`/`vnguard_policy_init()` 之间加细分探针（需重新授权）；剩余 4 个 Image4/TXM stub 待启用 TXM 或取得 Apple 符号证据；`patches/xnu/`（58 文件）待用户手动删除。
- 记录：`docs/nuwa-ios27-prelink-78-bindings-20261221.md`、`docs/nuwa-ios27-lto2-observation-20261221.md`、`docs/nuwa-ios27-prelink-fixture-port-20261221.md`；porting.toml 已更新并通过 `porting-record.py check --base origin/feat/ios-27.0.1-24a446`。
