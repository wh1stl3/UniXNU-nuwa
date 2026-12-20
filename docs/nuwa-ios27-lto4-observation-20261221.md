# nuwa iOS 27.0.1 24A446 `vendor_boot_lto4.img`（`wdt=-1`）实机观察（2026-12-21）

## 结论

- 在 `board.toml` `kernel_args` 增加 `wdt=-1` 后重建 `vendor_boot_lto4.img`（sha256 `bb3a591a8c669f711be0dd025ede97e051e926370a7c7be6dc6cfb1537645924`，BOOT_ARGS 553 B，payload kernel 仍为 `6958e377…`）并刷入 `vendor_boot_b`。照片判读结果与 lto3 **完全一致**：到达 slot 51/26，停在 slot 27（`bsd_init()` 进入）之前，row 2 的 slots 27–29 仍为黑。
- `wdt=-1` 在 `PE_parse_boot_argn` 的 `getval()` 中解析为有符号 `-1`；`osfmk/arm/arm_init.c:589` 会在 `wdt_disabled` 时把 `interrupt_masked_debug_mode` 与 `sched_preemption_disable_debug_mode` 都置 `SCHED_HYGIENE_MODE_OFF`。因此本轮结果否定了“500 µs 关中断 / 1 ms 关抢占的 DEVELOPMENT 卫生检查 panic 是 slot 50→27 停因”的假设。
- 仍需区分：停点在 `PE_lockdown_iokit()` 内（`StartIOKitMatching` / `ArmDTPlatform::configure` / `ArmCpu::start` 的 `prepareGic` 或 `IOCPU::start`），还是在其后的 `kperf_init_early()` → `ml_wait_max_cpus()` 等 `ml_set_max_cpus()`（仅 `ArmCpu::start` 经 `IOCPUInterruptController::initCPUInterruptController` 调用）。slot 51 的青色与 `source_corecrypto14_bootstrap` 写入色相同，不能证明 `PE_lockdown_iokit()` 已返回。

## 设备门禁与刷写

- `fastboot devices`：`<nuwa-serial> fastboot`（唯一）。
- `fastboot -s <nuwa-serial> getvar product`：`product: nuwa`；`current-slot: b`；`slot-unbootable:b: no`。
- `fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto4.img`：`Sending 'vendor_boot_b' (98304 KB) OKAY`，`Writing 'vendor_boot_b' OKAY`，exit 0。
- `fastboot -s <nuwa-serial> reboot`：`Rebooting OKAY`；40 s 后 `fastboot devices` 与 `adb devices` 均为空（停在探针色块屏）。
- 本轮首次刷写误把 WSL 路径 `/mnt/c/...` 传给 Windows `fastboot.exe`，报 `cannot load`，随后 `reboot` 重启的是旧 lto3；设备重新进 fastboot 后以 Windows 路径刷入 lto4 成功。

## 逐行判读（lto4 照片，像素采样）

| slot 行 | 观察 | 判读 |
| --- | --- | --- |
| 0（0–9） | 固定色 | 与 lto3 相同，全部到达 |
| 1（10–19） | 固定色 | 与 lto3 相同，全部到达 |
| 2（20–29） | 20–26 固定色，27–29 黑 | 到达 slot 26；仍未进入 `bsd_init()` |
| 3（30–39） | 10/10 固定色 | 全部到达 |
| 4（40–49） | 10/10 固定色 | 全部到达（与 lto3 相同） |
| 5（50–59） | 50 白、51 青，其余黑 | `machine_lockdown()` 返回；slot 51 青（与 prng 同色，不能单独证明 `PE_lockdown_iokit()` 返回） |
| 6（60–69） | 60 青、61 绿，其余黑 | `sysctl_register_oid_early` 到达 |
| 7+ | 无 | 未到达 |

## 构建与证据

- 构建：`payload` 日志 `kernel args: ... debug=0x14e wdt=-1 ...`；`payload.json` `kernel_args` 长度 553 B，`kernel_sha256 = 6958e377ee4c9e27840533a556e7c55fc34f0abae3698f963b1044a92ac0ccf6`，payload sha256 `b98cd28c6ca7faaf8ad18c508cba86a62545e942551c4963e5f9647952f7c472`；`unixnu.toml` 的 xnu entry args 已确认含 `wdt=-1`。
- 照片：用户提供 `3632b846aa13ca0a4280c4e92c1f8f37.jpg`（2000×1500）；blob 检测与 lto3 照片结构一致。

## 下一步候选（尚未执行）

1. 需要重新授权加探针：在 `PE_lockdown_iokit()` 返回后、`vm_set_restrictions()` 前后、`kperf_init_early()` 前后，以及 `ArmDTPlatform::configure()` / `ArmCpu::start()` 的关键分支加细分 slot；当前没有能区分 `StartIOKitMatching` 与 `ml_wait_max_cpus` 的探针。
2. 静态方向：核对 `StartIOKitMatching()` → `IOWorkLoop::workLoop()` / `_IOConfigThread` 与 `ArmCpu::start()` 的 `mapGic()`/`initDistributor()`/`wakeRedistributor()` 在 nuwa ADT 与当前基座补丁下的行为；同时评估补齐 `SoftwareAES`（fuxi/sheng 组件清单均有）与 AppleImage4 对 `IOAESAccelerator` 的等待是否影响 `/defaults` 匹配。

## 验证状态

- 已验证（设备）：fastboot 门禁、lto4 刷写与重启返回 OKAY；照片判读与 lto3 一致。
- 尚未验证：slot 51→27 的具体停点；`wdt=-1` 以外的候选原因。
