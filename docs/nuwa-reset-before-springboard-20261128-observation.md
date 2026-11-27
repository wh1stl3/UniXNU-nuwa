# nuwa SpringBoard 采样前 RESET outer — 2026-11-28

状态：**device/self-checked；RESET 停屏结果尚未取得**。用户提出为后续
SpringBoard 采样清理满环；本轮未预读介质，满环是用户给定背景。已审 RESET
outer 被唯一一次刷入 `vendor_boot_a`，后经用户更正指令执行一次 reboot；
60 秒采样内未再看到重启时选定的 serial。尚无本轮菜单或 RESET 结果照片，
不能声称本轮已清环。

## 授权与审查

- 用户授权唯一 nuwa 的八项门禁、实算 RESET outer 和一次
  `vendor_boot_a` 刷写；原指令要求刷后不 reboot，随后明确更正为刷写成功后
  一次 `fastboot reboot` 和 60 秒采样。菜单出现时由用户手动选择 RESET 并
  确认、拍照。host 不刷其他分区、不切槽、不直接初始化或写 `userdata`。
- 相同 RESET 候选此前由 `deep_reviewer` **PASS WITH CONDITIONS**
  （主控转述 `ses_de25f5d93ffeusSAEXB3aMhcCY`）；送审 diff、候选合同及
  FUA 限制见 [前次记录](nuwa-sb0-reset-flash-20261127-observation.md) 与
  [离线记录](nuwa-sb0-reset-20261127.md)。本轮未更改候选。
- 刷写与重启由两个主机进程分别按型号识别唯一 nuwa；第二次只读重识别发生在
  用户更正后。脚本未输出或保存两进程之间 serial 相等的证据，因此无法独立
  证明重启所选 serial 与刷写所选 serial 相同；各自进程内针对目标的命令均
  使用各自固定 serial。serial 不入库，另一台仅作型号确认。

## 刷前门禁与产物

01:23:43.193 +08:00，adb 无设备，fastboot 两台，逐台只读 product 为
enuma 与 nuwa；唯一 nuwa 被选中。一个主机进程连续八项查询，均 exit 0、
无 FAILED、未重试：

| # | 时间 +08:00 | 字段 | 值 |
| --- | --- | --- | --- |
| 1 | 01:23:43.415 | product | `nuwa` |
| 2 | 01:23:43.474 | is-userspace | `no` |
| 3 | 01:23:43.532 | current-slot | `a` |
| 4 | 01:23:43.584 | partition-size:vendor_boot_a | `0x6000000` |
| 5 | 01:23:43.638 | product | `nuwa` |
| 6 | 01:23:43.693 | is-userspace | `no` |
| 7 | 01:23:43.746 | current-slot | `a` |
| 8 | 01:23:43.798 | partition-size:vendor_boot_a | `0x6000000` |

门禁后实算 `out/RESET-package-20261127-r3/vendor_boot.img`：100663296 B，
SHA-256 `1c9e7ec9c5d898e6550b17e6c166600378423e58516139ffda1e69f19fd6928f`。

## 唯一一次刷写与更正后的单次 reboot

```text
01:23:44.009  fastboot -s <nuwa-serial> flash vendor_boot_a <RESET outer>
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.266s]
Writing 'vendor_boot_a'                            OKAY [  0.035s]
Finished. Total time: 2.338s
01:23:46.402  exit 0
```

刷写成功后，用户更正为直接 reboot。01:24:52.168 再次枚举：adb 无设备、
fastboot 两台，逐台只读 product 识别 enuma 与唯一 nuwa；如上所述，未保留
跨进程 serial 等值证明。没有重刷：

```text
01:24:52.378  fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
01:24:52.429  exit 0
```

一次刷写、一次 reboot；未刷其他分区、未切槽、未由 host 直接写 Data。
bootloader 回执不是分区字节回读。

## 60 秒采样与待照片

七次 fastboot/adb 枚举均 exit 0，采样用时 60.137 秒：

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 重启时选定 serial | 不可读行 | adb 行数 |
| --- | --- | --- | ---: | --- | ---: | ---: |
| S0 | +0 s | 01:24:52.432 | 2 | 否 | 1 | 0 |
| S1 | +10 s | 01:25:02.436 | 1 | 否 | 0 | 0 |
| S2 | +20 s | 01:25:12.455 | 1 | 否 | 0 | 0 |
| S3 | +30 s | 01:25:22.431 | 1 | 否 | 0 | 0 |
| S4 | +40 s | 01:25:32.440 | 1 | 否 | 0 | 0 |
| S5 | +50 s | 01:25:42.455 | 1 | 否 | 0 | 0 |
| S6 | +60 s | 01:25:52.443 | 1 | 否 | 0 | 0 |

S0 不可读行未归属；S1–S6 剩余 fastboot 行未重新按型号识别，不能排除目标
以其他 serial 重枚举。USB 枚举不证明已进菜单或执行 RESET。

已提示用户：菜单出现时手动选择 **RESET** 并确认，拍写前摘要及包含
`AT=DONE RESULT=…` 的完整终态。尚未取得照片；若未看到菜单或为
FAIL/UNKNOWN，不重试或回滚，先报告。逐页 FUA 的真实掉电语义仍未验证。
