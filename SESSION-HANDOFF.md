# SESSION-HANDOFF — nuwa iOS 27.0.1 24A446

- 分支：`UniXNU-nuwa` `feat/ios-27.0.1-24a446`，最新提交为本轮 78 绑定 `7820832`（lto3 观察记录待提交）。
- 当前结果：`kernel.macho` sha256 `6958e377ee4c9e27840533a556e7c55fc34f0abae3698f963b1044a92ac0ccf6`，prelink 0 unresolved / 4 stubbed（仅 `com.apple.security.Image4` 的 TXM/Image4 四目标 `0xb11beac/0xb11bf24/0xb11bf90/0xb11bfb0`）；fixture 309 functions / 45 data / 1 site；regression policy 已更新。
- 设备状态：`vendor_boot_lto3.img`（sha256 `67b644b5aeea24f0348e8a785948f18c6d27a759a81bf6f39e6d5d6650b17b06`，payload kernel `6958e377…`）已刷入 `vendor_boot_b` 并重启；设备停在探针色块屏，不在 fastboot/adb。
- 实机进度（lto3 照片判读）：到达 slot 51（`PE_lockdown_iokit()` 返回），停在 slot 27（`bsd_init()` 进入）之前；row 4 的 slots 45–49 已为完整固定色、row 5 的 slot 50 为白（`machine_lockdown()` 返回）、slot 51 青；slot 27–29 仍缺失。卡点在 `vm_set_restrictions()` 或 `kperf_init_early()`。
- 下一步：在 `vm_set_restrictions()` 与 `kperf_init_early()` 之间加细分探针（需重新授权加探针）；剩余 4 个 Image4/TXM stub 待启用 TXM 或取得 Apple 符号证据；`patches/xnu/`（58 文件）待用户手动删除。
- 记录：`docs/nuwa-ios27-lto3-observation-20261221.md`、`docs/nuwa-ios27-prelink-78-bindings-20261221.md`、`docs/nuwa-ios27-lto2-observation-20261221.md`、`docs/nuwa-ios27-prelink-fixture-port-20261221.md`；porting.toml 已更新并通过 `porting-record.py check --base origin/feat/ios-27.0.1-24a446`。
