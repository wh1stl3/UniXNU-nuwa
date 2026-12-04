# nuwa recovery root 单次观察（2026-11-26）

状态：self-checked；recovery ADB 的 `shell id` 为 root。未验证 TWRP 界面或功能。

## 先前写入顺序（主控转述，按执行事件，非回读证据）

1. `ses_de944bc9affeUcux5E6YJM2NE6`「Resolve fallback and flash」先写 disposable `vendor_boot_a`，镜像哈希前缀 `6695da98…`，2.322 s、OKAY、exit 0。
2. 用户批准按名称刷三分区、免 GPT；`ses_de8ca0226ffeIJZsk3rV3U97gl` 先只刷 .44 `boot_a` 后停止。
3. 同一 session「Finish two remaining flashes」写 .44 `vendor_boot_a`，镜像哈希前缀 `493ca426…`，Sending 98304 KB / Writing OKAY、exit 0；随后写 `recovery_a`，镜像哈希前缀 `bc6b6883…`，102400 KB、OKAY、exit 0。
4. 此后无写操作，仅主机归档 `a0c8000` 和审查。上述为主控提供的事件顺序，本次未回读或重刷。

## 本次设备观察

- 初始 `adb devices -l` 无设备；`fastboot devices -l` 枚举唯一一台。对该设备 `getvar product` 返回 `nuwa`，`getvar current-slot` 返回 `a`，`getvar is-userspace` 返回 `no`。
- 单次 `fastboot -s <serial> reboot recovery`：`Rebooting into recovery OKAY [ 0.002s]`，exit 0。该结果本身不证明 TWRP 或 root。
- 等待 45 秒后，`adb devices -l` 显示唯一设备为 `recovery product:nuwa model:Xiaomi_13_Pro device:nuwa`；`fastboot devices -l` 无设备。
- 单次 `adb -s <serial> shell id`：`uid=0(root) gid=0(root)`，`context=u:r:su:s0`，exit 0。未执行 `adb root`、挂载、初始化或刷写。

reviewer `ses_de8ae5b62ffe8hrrbpxXHyYNJG` 条件接受为主控转述；独立 verifier 尚未复核。
