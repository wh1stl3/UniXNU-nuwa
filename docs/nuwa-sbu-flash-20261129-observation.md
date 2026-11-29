# nuwa SBU daily 刷写与重启 — 2026-11-29

状态：**device/self-checked；屏幕及运行结果未知**。单次刷写
`vendor_boot_a` 后单次 reboot，两个命令均 exit 0。

## 刷写前审查与授权

主控转述：普通 `reviewer` **PASS**，接受最终 outer SHA-256
`7451848c8d89f8779f2684439b6ef5baaf0b82d1869399accc2bdef3186c9ee2`
与 kernel SHA-256
`f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe`。
`deep_reviewer` **PASS WITH CONDITIONS** 的 `_vm_map_read_user` 定义及绑定
放行条件已由普通 `reviewer` 独立核实：`BL 0xfffffff0073717a8`，
指令字 `0x97e743a5`。这是经 `deep_reviewer` 审查，不是「方案 B 审查，
未经 deep_reviewer」。候选构成见 [候选记录](nuwa-sbu-candidate-20261129.md)。

用户已当轮授权单次刷写 `vendor_boot_a` 与刷写成功后的重启。具体设备门禁、
哈希和回执以本轮实际执行记录为准；设备 serial 不入库。

## 身份与只读门禁

命令输出为 stdout/stderr 合并采集，serial 在下文替换为型号占位符；
具体执行时后续定向命令均使用枚举后确定的同一个 nuwa serial。每项均
首次完成，无重试；未用 adb。

```text
fastboot devices
<enuma-serial>	 fastboot
<nuwa-serial>	 fastboot
exit: 0

fastboot -s <enuma-serial> getvar product
product: enuma
Finished. Total time: 0.009s
exit: 0

fastboot -s <nuwa-serial> getvar product
product: nuwa
Finished. Total time: 0.004s
exit: 0

fastboot -s <nuwa-serial> getvar current-slot
current-slot: a
Finished. Total time: 0.005s
exit: 0

fastboot -s <nuwa-serial> getvar slot-unbootable:a
slot-unbootable:a: no
Finished. Total time: 0.005s
exit: 0

fastboot -s <nuwa-serial> getvar partition-size:vendor_boot_a
partition-size:vendor_boot_a:  0x6000000
Finished. Total time: 0.005s
exit: 0
```

## 产物、单次刷写与重启

对 `out/nuwa-sbu-candidate-20261129-package/vendor_boot.img` 实算长度
100663296 B，恰等于读取到的分区大小；SHA-256
`7451848c8d89f8779f2684439b6ef5baaf0b82d1869399accc2bdef3186c9ee2`，
与审查接受值一致。哈希及刷写期间保持镜像只读句柄，以 `FileShare.Read`
排除其他常规写句柄；未核算设备分区回读。

```text
fastboot -s <nuwa-serial> flash vendor_boot_a D:/Code/PortingiOS/nuwa/worktree-container-owner-20261128/out/nuwa-sbu-candidate-20261129-package/vendor_boot.img
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.266s]
Writing 'vendor_boot_a'                            OKAY [  0.036s]
Finished. Total time: 2.339s
flash exit: 0

fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
reboot exit: 0
```

`OKAY` 表示 bootloader 接受操作，不证明分区回读、系统启动、屏幕、
交互或持久性。本轮未切槽，也未对 enuma 执行写入；未做后续设备采样。
设备操作和记录均为 **self-checked**，独立 `verifier` 尚未复跑；不为
复核重放刷写或 reboot。
