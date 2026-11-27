# nuwa RESET 后 R2 只读复验尝试 — 2026-11-28

状态：**device/self-checked；R2 屏幕结果尚未取得**。RESET 候选的 DONE
照片由用户观察、主控转述，待 vision 精确转录；其照片与自报范围见
[RESET 记录](nuwa-reset-manual-reflash-20261128-observation.md)。本轮将已审
R2 outer 唯一一次刷入 `vendor_boot_a` 并重启一次；尚无 R2 停屏照片，不能报告
空白回放判据已满足。

## 授权与审查

- 用户授权：唯一 nuwa 门禁、确认 R2 outer、只刷一次 `vendor_boot_a`、
  一次 reboot、90 秒 USB 采样；不切槽、不初始化、不写 `userdata`，不刷其他
  分区。
- R2 的普通 reviewer **PASS WITH CONDITIONS** 为主控转述，session
  `ses_de28b9723ffePflNk4Jxlo2HWn`；本轮使用相同 outer 哈希，未重新发起
  审查，未使用 `deep_reviewer`。R2 只读合同及已有审计见
  [离线记录](nuwa-sb0-r2-20261127.md)。
- 00:21:40.682 +08:00，adb 枚举无设备，fastboot 枚举两台；逐台只读
  product 得到 enuma 与 nuwa，唯一 nuwa 被选定，serial 不入库。另一台只作
  型号确认；后续针对目标的命令固定同一 serial。

## 门禁与 A 槽读数

一个主机进程连续查询两轮，八项均 exit 0、无 FAILED、无重试：

| # | 时间 +08:00 | 字段 | 值 |
| --- | --- | --- | --- |
| 1 | 00:21:40.905 | product | `nuwa` |
| 2 | 00:21:40.965 | is-userspace | `no` |
| 3 | 00:21:41.016 | current-slot | `a` |
| 4 | 00:21:41.069 | partition-size:vendor_boot_a | `0x6000000` |
| 5 | 00:21:41.122 | product | `nuwa` |
| 6 | 00:21:41.177 | is-userspace | `no` |
| 7 | 00:21:41.228 | current-slot | `a` |
| 8 | 00:21:41.287 | partition-size:vendor_boot_a | `0x6000000` |

另于 00:21:41.341 读得 `slot-unbootable:a: no`，00:21:41.400 读得
`slot-retry-count:a: 6`；两项 exit 0。这是刷写前读数，未在 reboot 后复查。

门禁后实算 `out/R2-package-r8/vendor_boot.img`：100663296 B，SHA-256
`e4a8aaf191bba1b4b6c28222a8221bdd8826a5312a9b0183b7391c909933b03d`。

## 唯一一次刷写及一次 reboot

```text
00:21:41.621  fastboot -s <nuwa-serial> flash vendor_boot_a <R2 outer>
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.267s]
Writing 'vendor_boot_a'                            OKAY [  0.036s]
Finished. Total time: 2.335s
00:21:44.006  exit 0

00:21:44.007  fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
00:21:44.058  exit 0
```

本轮没有重试、其他分区刷写、切槽或主机 Data 写命令。bootloader 回执不是
分区字节回读。

## 90 秒 USB 采样

十次 fastboot 和 adb 枚举 exit 均为 0，采样用时 90.122 秒：

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 已选 serial | 不可读行 | adb 行数 |
| --- | --- | --- | ---: | --- | ---: | ---: |
| S0 | +0 s | 00:21:44.062 | 2 | 否 | 1 | 0 |
| S1 | +10 s | 00:21:54.073 | 1 | 否 | 0 | 0 |
| S2 | +20 s | 00:22:04.071 | 1 | 否 | 0 | 0 |
| S3 | +30 s | 00:22:14.067 | 1 | 否 | 0 | 0 |
| S4 | +40 s | 00:22:24.079 | 1 | 否 | 0 | 0 |
| S5 | +50 s | 00:22:34.080 | 1 | 否 | 0 | 0 |
| S6 | +60 s | 00:22:44.075 | 1 | 否 | 0 | 0 |
| S7 | +70 s | 00:22:54.068 | 1 | 否 | 0 | 0 |
| S8 | +80 s | 00:23:04.064 | 1 | 否 | 0 | 0 |
| S9 | +90 s | 00:23:14.068 | 1 | 否 | 0 | 0 |

S0 的不可读行未归属；S1–S9 未看到先前选定的 serial，剩余 fastboot 行
没有重新按型号识别，不能排除目标以其他 serial 重枚举。仅凭 USB 采样不能
证明 R2 已启动、停屏或完成介质读取。

## 拍照判据

已提示用户拍摄 R2 汇总及详情。预期汇总：

```text
NUWA SB0-R2 ANCHOR=EXACT-SB0 HDR=1 REC=- REASON=NONE PAGES=0 WRITES=0
```

详情预期 `FAULT=NONE`；`PAGES>0`、`MISMATCH`、`UNKNOWN` 或 `IO` 也应拍照。
在照片及判读取得前，本轮结果是 **UNKNOWN**。即使得到预期 R2 判据，它也
只覆盖两页 SB、选中槽 map 和 ring；非活动槽 128 页 map 不在读取范围内，
不能独立证明 770 页全窗中其余 769 页逐字节全零，也不能证明断电持久性。
