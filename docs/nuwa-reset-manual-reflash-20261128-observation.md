# nuwa RESET 手动启动准备 — 2026-11-27/28

状态：**用户照片主控转述 / self-checked 记录，待 vision 精确转录**。一次
`set_active a` 后 A 槽恢复启动至 RESET 停屏，照片转述的终态为 `RESULT=OK`；
介质持久性和空白基线尚未独立验证，详见文末。
按上一轮 R2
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
RESET。此前尚未收到新照片；其后用户报告的手动启动见下，不报告 RESET 执行
或介质状态。

## 拔线启动与一次 continue（2026-11-28）

用户报告：拔掉 USB 后长按电源 20 秒，设备震动并直接进入 fastboot，未见
UniXNU 菜单。为区分启动加载问题与音量减按键，本轮授权只读查询及一次
`fastboot continue`；不刷写、不切槽、不初始化、不写 `userdata`。

00:06:57.891 +08:00，adb 枚举无设备，fastboot 枚举两台；逐台只读 product
得到 enuma 与 nuwa，唯一 nuwa 的 serial 固定用于后续针对设备的命令。
00:06:58.110–00:06:58.186 的 `getvar all` exit 0；电量、充电、槽位及下载
大小相关的原始输出如下（serial 未记录）：

```text
(bootloader) off-mode-charge:1
(bootloader) charger-screen-enabled:1
(bootloader) battery-soc-ok:yes
(bootloader) battery-voltage:4352
(bootloader) slot-retry-count:b:7
(bootloader) slot-unbootable:b:no
(bootloader) slot-successful:b:no
(bootloader) slot-retry-count:a:0
(bootloader) slot-unbootable:a:yes
(bootloader) slot-successful:a:no
(bootloader) max-download-size:805306368
```

筛选结果中没有单独的 `battery-soc`、`boot-error`、`boot-reason` 或
`reboot-reason` 字段。电压单位与电量百分比未由这些输出给出。

其余各项查询原文及退出码：

```text
00:06:58.193  getvar partition-size:vendor_boot_a  exit 0
partition-size:vendor_boot_a:  0x6000000
Finished. Total time: 0.005s
00:06:58.255  getvar product  exit 0
product: nuwa
Finished. Total time: 0.005s
00:06:58.308  getvar current-slot  exit 0
current-slot: a
Finished. Total time: 0.005s
00:06:58.359  getvar is-userspace  exit 0
is-userspace: no
Finished. Total time: 0.005s
```

00:06:58.414–00:06:58.463，仅一次：

```text
fastboot -s <nuwa-serial> continue
Resuming boot                                      FAILED (remote: 'Failed to load image from partition: Load Error')
fastboot: error: Command failed
exit 1
```

随后仅作指定的 adb/fastboot 枚举；没有第二次 continue：

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 已选 serial | adb 行数 |
| --- | --- | --- | ---: | --- | ---: |
| S0 | +0 s | 00:06:58.466 | 2 | 是 | 0 |
| S1 | +10 s | 00:07:08.479 | 2 | 是 | 0 |
| S2 | +20 s | 00:07:18.483 | 2 | 是 | 0 |
| S3 | +30 s | 00:07:28.485 | 2 | 是 | 0 |
| S4 | +40 s | 00:07:38.472 | 2 | 是 | 0 |
| S5 | +50 s | 00:07:48.472 | 2 | 是 | 0 |
| S6 | +60 s | 00:07:58.482 | 2 | 是 | 0 |
| S7 | +70 s | 00:08:08.469 | 2 | 是 | 0 |
| S8 | +80 s | 00:08:18.480 | 2 | 是 | 0 |
| S9 | +90 s | 00:08:28.479 | 2 | 是 | 0 |

十次 fastboot 与 adb 枚举 exit 均为 0，采样用时 90.132 秒；所有采样点都
看到已选 serial 在 fastboot，未观察到其离开。十秒采样不排除采样点之间的
短暂变化。

**判读**：bootloader 报告当前 A 槽不可启动、重试次数为 0；这次 continue
明确在加载分区镜像时失败，但输出未指出具体分区或失败原因。
`battery-soc-ok:yes` 是 bootloader 的电量标志，不证明实际电量或排除所有
供电问题。以上结果不能证明音量键是否被识别为按下，也不能证明 RESET
已执行或窗口内容已改变。本轮没有写分区、切槽或发起 Data 写入。

## set_active a 与单次 reboot（2026-11-28）

用户明确授权一次 `set_active a` 和一次 reboot，即使标记不变也重启；不刷
分区、不作其他切槽、不初始化、不直接写 `userdata`。本次 `set_active`
是获授权的**槽位元数据写操作**，不是只读查询。

00:14:20.020 +08:00，adb 无设备，fastboot 两台；逐台只读 `product`
分别得到 enuma 与 nuwa，唯一 nuwa 的 serial 固定用于针对设备的命令。
设置前五项均 exit 0：

| 时间 +08:00 | 字段 | 值 |
| --- | --- | --- |
| 00:14:20.262 | product | `nuwa` |
| 00:14:20.323 | current-slot | `a` |
| 00:14:20.381 | slot-unbootable:a | `yes` |
| 00:14:20.435 | slot-retry-count:a | `0` |
| 00:14:20.492 | slot-unbootable:b | `no` |

一次 `set_active`：

```text
00:14:20.547  fastboot -s <nuwa-serial> set_active a
Setting current slot to 'a'                        OKAY [  0.006s]
Finished. Total time: 0.010s
00:14:20.607  exit 0
```

紧接着的三项复查均 exit 0：

| 时间 +08:00 | 字段 | 值 |
| --- | --- | --- |
| 00:14:20.607 | current-slot | `a` |
| 00:14:20.661 | slot-unbootable:a | `no` |
| 00:14:20.716 | slot-retry-count:a | `7` |

即在 reboot **之前**，A 槽不可启动标记从 `yes` 变 `no`，重试数从 `0` 变
`7`；未在 reboot 后再次查询这些标记。

```text
00:14:20.776  fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
00:14:20.827  exit 0
```

随后十次 fastboot/adb 枚举均 exit 0，耗时 90.132 秒：

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 已选 serial | 不可读行 | adb 行数 |
| --- | --- | --- | ---: | --- | ---: | ---: |
| S0 | +0 s | 00:14:20.830 | 2 | 否 | 1 | 0 |
| S1 | +10 s | 00:14:30.845 | 1 | 否 | 0 | 0 |
| S2 | +20 s | 00:14:40.848 | 1 | 否 | 0 | 0 |
| S3 | +30 s | 00:14:50.837 | 1 | 否 | 0 | 0 |
| S4 | +40 s | 00:15:00.841 | 1 | 否 | 0 | 0 |
| S5 | +50 s | 00:15:10.832 | 1 | 否 | 0 | 0 |
| S6 | +60 s | 00:15:20.840 | 1 | 否 | 0 | 0 |
| S7 | +70 s | 00:15:30.830 | 1 | 否 | 0 | 0 |
| S8 | +80 s | 00:15:40.834 | 1 | 否 | 0 | 0 |
| S9 | +90 s | 00:15:50.843 | 1 | 否 | 0 | 0 |

S0 的不可读行未归属；S1–S9 未看到已选 serial，剩余 fastboot 行没有
再次按型号识别，不能排除设备重枚举为不同 serial。采样当时未取得 UniXNU
菜单或 RESET 画面；随后用户照片的主控转述见下。本轮未刷分区，未发起其他
槽切换或主机 Data 写命令。

## RESET 停屏照片与下一步（2026-11-28）

用户照片 **主控转述，待 vision 精确转录**：屏幕停在 `t=9s`，字很小，
上方几行被遮挡；终态转述为：

```text
NUWA-SB0-RESET PHASE=DONE LBA=036bc0f9 PAGES=770 WRITES=771 RESULT=OK AT=DONE
```

照片文件 `reset.jpg`，SHA-256
`0fc36d4cc242551d3dad59e635dce635968a0092f90f78e0035c31fc83cc0653`；
照片不入 Git。遮挡部分的写前 SHA-256 等字段没有取得，不能据此补写。

- `set_active a` 后，A 槽路径已恢复启动到 RESET 候选停屏（照片为用户观察、
  主控转述），不代表正常用户态启动或交互。
- `RESULT=OK`、`PAGES=770`、`WRITES=771` 是候选**自报**完成 770 页清零
  和单页 SB0 写入；这不是独立介质验收或断电持久性证据。候选逐页发 FUA，
  真实设备的掉电语义未验证。
- 下一步使用**已审只读 R2**复验空白回放判据，预期
  `ANCHOR=EXACT-SB0 HDR=1 FAULT=NONE PAGES=0`（摘要行对应
  `REASON=NONE`，详情行显示 `FAULT=NONE`），之后再做后续启动。
  R2 读取两页 SB、选中槽的 128 页 map 和 512 页 ring，不读取非活动槽的
  128 页 map；因此该判据不独立证明 770 页全窗的其余 769 页逐字节全零。
  本记录更新不接设备、不刷写，后续任何设备动作须当轮授权。
