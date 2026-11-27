# nuwa RESET 手动启动准备 — 2026-11-27/28

状态：**device/self-checked，等待用户手动启动和拍照**。按上一轮 R2
`vendor_boot_a` 刷写回执，本轮把已审 RESET outer 重刷一次；Sending/Writing
均 OKAY、exit 0，**没有发送 reboot**。本轮 RESET 是否运行及窗口字节尚无新证据。

## 先前 RESET 与 R2

- 用户确认：上一轮 RESET outer 重启时设备未进入 UniXNU 菜单，接着 USB
  返回 fastboot，因此用户判断 RESET 未执行、窗口应仍为原状态。这是用户观察
  与判断；没有 Data 窗口回读，不将“原状态”当作介质实测。
- 随后按当时指令选择已审只读 R2。唯一 nuwa 门禁 8/8、exit 0：
  23:57:02.680–23:57:03.059 +08:00，`product=nuwa`、
  `is-userspace=no`、`current-slot=a`、
  `partition-size:vendor_boot_a=0x6000000` 各两次。实算 R2 outer
  `out/R2-package-r8/vendor_boot.img` 为 100663296 B，SHA-256
  `e4a8aaf191bba1b4b6c28222a8221bdd8826a5312a9b0183b7391c909933b03d`。
- 23:57:03.281–23:57:05.821 单次刷 R2：Sending OKAY `[2.399s]`、
  Writing OKAY `[0.037s]`、总计 `2.473s`、exit 0；23:57:05.823–05.949
  单次 reboot：Rebooting OKAY、exit 0。没有分区字节回读。
- 本执行者记录到的采样只有 S0–S6：+0 秒有一个不可读 fastboot serial；
  +10/+20 秒已选 serial 出现在 fastboot；+30 秒为不可读行；+40/+50 秒
  未见已选 serial 或不可读行；+60 秒已选 serial 再次出现。七次 adb 枚举均
  无设备。采样进程在 S6 后以 exit 1 结束，原因未捕获；**未取得 +70/+80/+90
  秒结果，不报告 90 秒完成**。未取得 R2 停屏或 Data 判读。
- 当前轮选择重刷 RESET 的依据是紧接此前对 R2 的成功刷写回执及本执行者其后
  未发送其他分区写命令；bootloader 分区字节没有回读，不能把回执等同盘上
  SHA-256。

## 本轮授权与门禁

用户授权：识别唯一 nuwa，执行八项门禁并实算 RESET outer；因上一轮已把 R2
发送到 `vendor_boot_a`，重新刷 RESET 一次；**不执行 reboot**，由用户拔线后
自行启动并选 RESET。host 不刷其他分区、不切槽、不初始化、不写 `userdata`。
RESET 原候选的 `deep_reviewer` **PASS WITH CONDITIONS** 为用户/主控转述，
session `ses_de25f5d93ffeusSAEXB3aMhcCY`；其送审 diff 与已审 outer 身份见
[上一轮记录](nuwa-sb0-reset-flash-20261127-observation.md)。

本轮 `adb devices -l` 无设备，fastboot 枚举两台，逐台只读 `product` 得 enuma
与 nuwa；唯一 nuwa 被选定，serial 不入库。一个主机进程连续查询两轮，每项
exit 0、无 FAILED，未重试：

| # | 时间 +08:00（11-27） | 变量 | 值 |
| --- | --- | --- | --- |
| 1 | 23:59:58.252 | product | `nuwa` |
| 2 | 23:59:58.312 | is-userspace | `no` |
| 3 | 23:59:58.365 | current-slot | `a` |
| 4 | 23:59:58.417 | partition-size:vendor_boot_a | `0x6000000` |
| 5 | 23:59:58.471 | product | `nuwa` |
| 6 | 23:59:58.522 | is-userspace | `no` |
| 7 | 23:59:58.574 | current-slot | `a` |
| 8 | 23:59:58.626 | partition-size:vendor_boot_a | `0x6000000` |

门禁后实算 `out/RESET-package-20261127-r3/vendor_boot.img`：
100663296 B，SHA-256
`1c9e7ec9c5d898e6550b17e6c166600378423e58516139ffda1e69f19fd6928f`。

## 本轮唯一一次刷写

```text
2026-11-27 23:59:58.854 +08:00
fastboot -s <nuwa-serial> flash vendor_boot_a <RESET outer>
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.277s]
Writing 'vendor_boot_a'                            OKAY [  0.036s]
Finished. Total time: 2.346s
2026-11-28 00:00:01.261 +08:00  exit 0
```

只发送这一次刷写；没有重试、没有 reboot、没有其他分区写入。回执不等于
分区回读，且刷写后没有再次查询设备。

## 用户操作与判据

用户获提示：**拔掉 USB → 长按电源 → UniXNU 菜单手动选择 RESET 并确认 →
拍完整结果 → 拍完再插线**。不要选普通 XNU；请同时拍写前 SHA-256 两行及
终态。成功字段为 `PHASE=DONE`、`AT=DONE`、`RESULT=OK`、`PAGES=770`、
`WRITES=771`。若无菜单、显示 FAIL/UNKNOWN 或无终态，拍当前画面，不重试
RESET。当前尚未收到新照片，不报告手动启动、RESET 执行或介质状态。
