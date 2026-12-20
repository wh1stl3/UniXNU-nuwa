# SESSION-HANDOFF — nuwa iOS 27.0.1 24A446

- 分支：`UniXNU-nuwa` `feat/ios-27.0.1-24a446`，最新提交为本轮 lto4 记录（父提交 `89caf65`）。
- 当前结果：`kernel.macho` sha256 `6958e377ee4c9e27840533a556e7c55fc34f0abae3698f963b1044a92ac0ccf6`，prelink 0 unresolved / 4 stubbed（仅 `com.apple.security.Image4` 的 TXM/Image4 四目标 `0xb11beac/0xb11bf24/0xb11bf90/0xb11bfb0`）；fixture 309 functions / 45 data / 1 site；regression policy 已更新。
- 设备状态：`vendor_boot_lto4.img`（`wdt=-1`，BOOT_ARGS 553 B，sha256 `bb3a591a8c669f711be0dd025ede97e051e926370a7c7be6dc6cfb1537645924`，payload kernel `6958e377…`）已刷入 `vendor_boot_b` 并重启；设备停在探针色块屏，不在 fastboot/adb。
- 实机进度（lto4 照片判读）：与 lto3 相同，到达 slot 51/26，停在 slot 27（`bsd_init()` 进入）之前；row 2 的 slots 27–29 仍黑。`wdt=-1` 已关闭 DEVELOPMENT 调度卫生检查 panic，仍未推进，故该假设被否定。slot 51 青色与 prng 同色，不能证明 `PE_lockdown_iokit()` 返回；停点在 `PE_lockdown_iokit`/`StartIOKitMatching` 或 `vm_set_restrictions`/`kperf_init_early` 之间。
- 下一步：需重新授权加细分探针，区分 `PE_lockdown_iokit()` 与 `kperf_init_early()`（`ml_wait_max_cpus()`）；剩余 4 个 Image4/TXM stub 待启用 TXM 或取得 Apple 符号证据；`patches/xnu/`（58 文件）待用户手动删除。
- 记录：`docs/nuwa-ios27-lto4-observation-20261221.md`、`docs/nuwa-ios27-crossrepo-compare-20261221.md`、`docs/nuwa-ios27-lto3-observation-20261221.md`、`docs/nuwa-ios27-prelink-78-bindings-20261221.md`；porting.toml 已更新并通过 `porting-record.py check --base origin/feat/ios-27.0.1-24a446`。
