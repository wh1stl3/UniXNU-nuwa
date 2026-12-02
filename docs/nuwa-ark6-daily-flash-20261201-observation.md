# nuwa ARK6 daily 写入观察 — 2026-12-01

状态：初次型号门禁未满足；用户重新进入 fastboot 后单次刷写 `vendor_boot_a`，随后获授权单次发送 reboot，均 exit 0（device/self-checked）；启动结果未知，设备序列号不入库。

## 写前审查与授权

主控转述 `deep_reviewer` 对该 outer 给出 PASS WITH CONDITIONS，非「方案 B 审查，未经 deep_reviewer」；风险接受记录见 `docs/nuwa-ucrt-container-fix-20261129.md`。

用户提供的普通 reviewer 最终接受原文：

> 2026-12-01，reviewer 只读复核并接受 outer SHA-256 `896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`。沿用上轮对符号来源门禁、PMGR 代码级对比及最终 outer 回读的结论；本轮确认已补记主控会话所引用户原话「接受风险」、所指三项风险及证据性质。至此四项审查条件已满足。审查范围仅为该镜像单次刷写 `vendor_boot_a`，不含重启或其他分区操作，不代替当轮刷写授权及设备门禁。本次未操作设备。

用户在刷写时另行授权单次刷写 `vendor_boot_a`，当时不授权重启、其他分区写入或切槽；后续单独授权一次 reboot。

## 初次尝试设备门禁

- `fastboot devices` 枚举两台设备，exit 0。
- 第一台 `getvar product`：`product: enuma`，exit 0。
- 第二台 `getvar product`：`FAILED (remote: 'unknown command')`，进程 exit 0；不能据此判定型号。
- 因该次未能确认恰好一台 `nuwa`，停止；未查询槽位、未重新计算镜像哈希、未执行 flash。
- 未发送 reboot，未切槽、擦除或写其他分区；上一轮的型号结果不替代本轮门禁。

## 重新进入 fastboot 后的门禁与执行

用户自述已手动重新进入 fastboot，明确授权只检查型号与镜像哈希后单次刷写 `vendor_boot_a`，不重启、不切槽。

- `fastboot devices` 枚举两台设备，exit 0；逐台 `getvar product` 分别为 `enuma` 和 `nuwa`，均 exit 0，唯一 `nuwa` 为目标。
- Windows `Get-FileHash -Algorithm SHA256`：镜像 SHA-256 `896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`，与已审 outer 一致。
- 本次按用户指示未查询槽位。重新进入 fastboot 之前，目标的 `getvar current-slot` 和 `getvar slot-unbootable:a` 均返回 `FAILED (remote: 'GetVar Variable Not found')`；不能由此推断本次槽位状态。
- `fastboot -s <redacted> flash vendor_boot_a <image>`，exit 0：

  ```text
  Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.263s]
  Writing 'vendor_boot_a'                            OKAY [  0.035s]
  Finished. Total time: 2.331s
  ```

  主机计时开始 `2026-12-01T01:38:58.9681546+08:00`，结束 `2026-12-01T01:39:01.4151363+08:00`，单调计时 2.444 秒。

刷写阶段未发送 reboot，未切槽、擦除或刷写其他分区。上述结果仅证明 bootloader 接受刷写；没有设备侧镜像回读或启动结果。

## 后续单次重启

用户在刷写成功后单独授权 reboot；上述普通 reviewer 结论的范围不含重启。

- 重启前 `fastboot devices` 枚举两台设备，逐台 `getvar product` 分别为 `enuma` 和 `nuwa`，均 exit 0；唯一 `nuwa` 与刷写目标为同一序列号。
- `fastboot -s <redacted> reboot`，exit 0：

  ```text
  Rebooting                                          OKAY [  0.000s]
  Finished. Total time: 0.000s
  ```

  主机时间开始 `2026-12-01T01:41:41.4506158+08:00`，结束 `2026-12-01T01:41:41.5668214+08:00`。

重启命令后未再操作设备或等待开机；设备是否完成启动、屏幕状态及交互结果均未知。
