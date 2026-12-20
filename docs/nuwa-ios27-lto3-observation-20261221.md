# nuwa iOS 27.0.1 24A446 `vendor_boot_lto3.img` 实机观察（2026-12-21）

## 结论

- 把 `vendor_boot_lto3.img`（sha256 `67b644b5aeea24f0348e8a785948f18c6d27a759a81bf6f39e6d5d6650b17b06`，payload kernel `6958e377…`，78 个新 reviewed 绑定）刷入 `vendor_boot_b` 并重启后，照片判读到达 **slot 51（`PE_lockdown_iokit()` 返回）**，停在 **slot 27（`bsd_init()` 进入）之前**。
- 与 lto1/lto2 相比并非只有最后一行变化：**row 4（slots 40–49）从启动 tag 色变为完整固定色**（说明 slots 45–49 全部到达：`mac_policy_initmach/vnguard_policy_init`、`trust_cache_runtime_init`、`load_static_trust_cache`、`STARTUP_SUB_LOCKDOWN`、`OSKextRemoveKextBootstrap`），且 **row 5 的 slot 50 从橙变白**（`machine_lockdown()` 返回，覆盖了 `source_corecrypto14_bootstrap` 的橙色），slot 51 为青色（`PE_lockdown_iokit()` 返回）。
- 卡点从上一轮的 slot 44→45 推进到 **slot 51 与 slot 27 之间**，对应 `vm_set_restrictions(machine_info.max_cpus)` 与 `kperf_init_early()`（native 构建的 `_kernel_bootstrap_thread` 在 `_PE_lockdown_iokit` 后依次调用这两个函数，再调用 `_bsd_init`）。slot 27–29 仍缺失，未进入 `bsd_init()`。

## 设备门禁与刷写

- `fastboot devices`：`<nuwa-serial> fastboot`（唯一）。
- `fastboot -s <nuwa-serial> getvar product`：`product: nuwa`；`current-slot: b`；`slot-unbootable:b: no`。
- `fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto3.img`：`Sending 'vendor_boot_b' (98304 KB) OKAY`，`Writing 'vendor_boot_b' OKAY`，exit 0。
- `fastboot -s <nuwa-serial> reboot`：`Rebooting OKAY`；约 35 s 后 `adb devices` 与 `fastboot devices` 均无设备（停在探针色块屏）。

## 逐行判读（lto3 照片，像素采样）

| slot 行 | 观察 | 判读 |
| --- | --- | --- |
| 0（0–9） | 10/10 固定色 | 与 lto1/lto2 相同，全部到达 |
| 1（10–19） | 10/10 固定色 | 与 lto1/lto2 相同，全部到达 |
| 2（20–29） | 20–26 固定色，27–29 黑 | 到达 slot 26；仍未进入 `bsd_init()`（27–29 缺失） |
| 3（30–39） | 10/10 固定色 | 与 lto1/lto2 相同，全部到达 |
| 4（40–49） | **10/10 全为固定色**（白青蓝黄橙品红红绿紫灰） | **新变化**：lto1/lto2 的 45–49 是启动 tag 色；本轮 45–49 全部到达 |
| 5（50–59） | **50 白、51 青**，其余黑 | **新变化**：lto2 的 50 为橙（未到 `machine_lockdown`）；本轮 50 白说明 `machine_lockdown()` 返回，51 青说明 `PE_lockdown_iokit()` 返回 |
| 6（60–69） | 60 青、61 绿，其余黑 | 与 lto1/lto2 相同，`sysctl_register_oid_early` 到达 |
| 7+ | 无 | 未到达 |

## 下一步候选（尚未执行）

1. 在 `vm_set_restrictions()` 与 `kperf_init_early()` 之间加细分探针（需重新允许加探针），区分两个候选。
2. 静态线索：`_kernel_bootstrap_thread` 在 `_PE_lockdown_iokit` 返回后依次 `bl _vm_set_restrictions`、`bl _kperf_init_early`、再 `bl _bsd_init`；`vm_set_restrictions()` 只做 boot-arg 解析与 `vm_pageout_state` 赋值，`kperf_init_early()` 更可能涉及未适配的硬件/子系统。

## 验证状态

- 已验证（设备）：fastboot 门禁、刷写 `vendor_boot_b` 与重启命令均返回 OKAY；照片为当轮用户提供，判读基于像素采样与 `startup.c` 槽位定义。
- 尚未验证：slot 51→27 的具体停点（`vm_set_restrictions()` 还是 `kperf_init_early()`）。
