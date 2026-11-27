# nuwa RESET outer 刷入与 90 秒采样 — 2026-11-27

状态：**device/self-checked**。门禁 8/8 后，RESET outer 以一次
`flash vendor_boot_a` 被 bootloader 接受，随后一次 reboot；+10 至 +90 秒
已选 serial 在 fastboot 枚举，adb 全程无设备。未取得 UniXNU 菜单、写前摘要或
RESET 停屏照片：**是否执行了 RESET、Data 窗口现状均为 UNKNOWN**。

## 授权、审查和范围

- 用户明确同意丢弃目标 Data 窗口现有内容，并授权本轮一次刷 RESET outer、
  一次 reboot 和 90 秒采样；host 不刷其他分区、不切槽、不直接初始化或写
  `userdata`。用户被提示若看到菜单，手动选择 RESET 并确认，不选普通 XNU。
- 主控转述 `deep_reviewer` 最终审查 **PASS WITH CONDITIONS**，session
  `ses_de25f5d93ffeusSAEXB3aMhcCY`；并非「方案 B，未经 deep_reviewer」。
  刷前核对工作树完整 diff 与送审包相同，均 SHA-256
  `14efc0d111ae1830fde5c7af56ebb4b26d9dab6acb42eb2b796f274c8e0bba9a`。
- 本轮 `adb devices -l` 无设备；fastboot 枚举两台，逐台只读
  `getvar product` 得 `enuma` 与 `nuwa`，唯一 nuwa 被选定。此后针对目标的
  命令均固定同一 serial；serial 不入库，另一台只作型号确认。
- 本轮没有主机发起 Data 写命令。菜单是否被实际操作、设备是否执行过 RESET
  未知；不能据此断言目标窗口已清空或保持原样。

## 门禁与产物

一个主机进程按 `product`、`is-userspace`、`current-slot`、
`partition-size:vendor_boot_a` 的顺序连续查两轮；每次 exit 0、输出无
`FAILED`，未重试：

| # | 时间 +08:00 | 变量 | 值 |
| --- | --- | --- | --- |
| 1 | 23:38:39.055 | product | `nuwa` |
| 2 | 23:38:39.249 | is-userspace | `no` |
| 3 | 23:38:39.297 | current-slot | `a` |
| 4 | 23:38:39.343 | partition-size:vendor_boot_a | `0x6000000` |
| 5 | 23:38:39.393 | product | `nuwa` |
| 6 | 23:38:39.440 | is-userspace | `no` |
| 7 | 23:38:39.484 | current-slot | `a` |
| 8 | 23:38:39.531 | partition-size:vendor_boot_a | `0x6000000` |

门禁至刷写开始间隔约 4 分 19 秒；期间本执行者未发送其他设备命令，门禁是
当时读数而非刷写时的持续状态证明。

门禁后、刷写前实算：

```text
path   out/RESET-package-20261127-r3/vendor_boot.img
bytes  100663296
sha256 1c9e7ec9c5d898e6550b17e6c166600378423e58516139ffda1e69f19fd6928f
```

## 唯一一次刷写及一次 reboot

```text
23:42:59.016  fastboot -s <nuwa-serial> flash vendor_boot_a <RESET outer>
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.276s]
Writing 'vendor_boot_a'                            OKAY [  0.035s]
Finished. Total time: 2.344s
23:43:01.500  exit 0

23:47:24.290  fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
23:47:24.442  exit 0
```

刷写结束到 reboot 间隔约 4 分 23 秒，本执行者未发送其他设备命令。未重刷、
未重启第二次。`Sending`/`Writing OKAY` 和退出码只证明 bootloader 的接收回执，
本轮没有分区字节回读。

## 90 秒 USB 采样

每 10 秒分别执行 `fastboot devices` 与 `adb devices -l`，两者十次退出码均为 0；
表内“已选 serial”是枚举匹配，不是重启后的再次型号查询。

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 已选 serial | 不可读 serial 行 | adb 行数 |
| --- | --- | --- | ---: | --- | ---: | ---: |
| S0 | +0 s | 23:47:24.448 | 2 | 否 | 1 | 0 |
| S1 | +10 s | 23:47:34.451 | 2 | 是 | 0 | 0 |
| S2 | +20 s | 23:47:44.452 | 2 | 是 | 0 | 0 |
| S3 | +30 s | 23:47:54.448 | 2 | 是 | 0 | 0 |
| S4 | +40 s | 23:48:04.449 | 2 | 是 | 0 | 0 |
| S5 | +50 s | 23:48:14.448 | 2 | 是 | 0 | 0 |
| S6 | +60 s | 23:48:24.451 | 2 | 是 | 0 | 0 |
| S7 | +70 s | 23:48:34.469 | 2 | 是 | 0 | 0 |
| S8 | +80 s | 23:48:44.453 | 2 | 是 | 0 | 0 |
| S9 | +90 s | 23:48:54.464 | 2 | 是 | 0 | 0 |

采样窗口 90.112 秒。S0 的不可读行不能独立归属；S1–S9 可见先前选中的
serial。10 秒粒度无法证明这段时间内菜单是否曾出现，不能推断 reset 的结果。

## 停屏判据与后续

若用户实际看到 UniXNU 菜单，所授权动作是手动选择 **RESET** 并确认，不选
普通 XNU；拍下包括前置 SHA-256 两行及终态的完整屏幕。成功字段要求
`PHASE=DONE`、`AT=DONE`、`RESULT=OK`、`PAGES=770`、`WRITES=771`。
缺少照片时这些字段均未取得；若看到 FAIL/UNKNOWN 或无结果，不自动重试、
不回滚、不继续。真实 FUA/断电持久性、旧生产者排除和认证仍未验证。
