# nuwa ARK daily 写入观察 — 2026-11-30

状态：`vendor_boot_a` 单次刷写后发出一次 reboot（device/self-checked）；屏幕与启动结果未观察，完整序列号不入库。

## 写前审查与授权

用户提供的普通 reviewer 结论原文：

> 普通 reviewer 已核对三项既有深审约束，并从最终 outer 回读 kernel、seed 和 ADT。接受 SHA-256 `47d3c9eb687a818c9761567491286068c3d3225522283f9d0c65513fbaf44b51` 用于仅写 `vendor_boot_a`；不写 `boot_a`、不切槽、不重启。整包未作新的 deep review；本结论不证明旧 overlay 可恢复，不构成设备授权。

用户当轮另行授权刷入并重启；重启不在上述普通 reviewer 结论的覆盖范围内。

## 设备门禁与执行

- `fastboot devices`：恰好一台 fastboot 设备，exit 0。
- `fastboot -s <redacted> getvar product`：`product: nuwa`，exit 0。
- `fastboot -s <redacted> getvar current-slot`：`current-slot: a`，exit 0。
- `fastboot -s <redacted> getvar slot-unbootable:a`：`slot-unbootable:a: no`，exit 0。
- Windows `Get-FileHash -Algorithm SHA256`：镜像 SHA-256
  `47d3c9eb687a818c9761567491286068c3d3225522283f9d0c65513fbaf44b51`；
  cmdlet 成功，无独立进程退出码。
- `fastboot -s <redacted> flash vendor_boot_a <image>`，exit 0：

  ```text
  Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.267s]
  Writing 'vendor_boot_a'                            OKAY [  0.035s]
  Finished. Total time: 2.335s
  ```

  主机计时开始 `2026-11-30T18:08:13.6679444+08:00`，结束
  `2026-11-30T18:08:16.0404015+08:00`；单调计时 2.371 秒。
- `fastboot -s <redacted> reboot`，exit 0：

  ```text
  Rebooting                                          OKAY [  0.000s]
  Finished. Total time: 0.000s
  ```

仅证明 bootloader 接受刷写和 reboot 请求；未做设备侧镜像回读、屏幕观察或其他后续设备操作。未刷其他分区，未切槽、擦除或使用 wipe 选项。
