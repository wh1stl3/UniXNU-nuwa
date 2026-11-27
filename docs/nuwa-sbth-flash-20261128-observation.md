# nuwa SBTH r5 刷写与启动尝试 — 2026-11-28

状态：**device/self-checked；SBTH 与 DATA 屏幕结果待照片**。一次
`vendor_boot_a` 刷写与一次 reboot 均获得 bootloader OKAY；60 秒 USB 采样
不能证明进入内核、完成 Data 挂载或取得线程样本。

## 授权、审查与边界

- 用户本轮授权唯一 nuwa 的八项门禁、指定 outer 一次刷写、一次 reboot 和
  60 秒采样；不切槽、不初始化、不刷其他分区。原指令为“不写 userdata”；
  执行前经明确补充，允许该包运行时向 **userdata 既有 Data overlay 的环和
  数据页自动写入**，但主机不直接写 userdata。运行时是否实际写入未观测。
- 用户报告此前 RESET 已执行，结果待照片确认；不将此转述作为独立空白基线
  或完整介质读回。前次 RESET 刷写与 reboot 记录见
  [RESET 观察](nuwa-reset-before-springboard-20261128-observation.md)。
- 普通 `reviewer` 的 r5 最终审查 **PASS WITH CONDITIONS**
  （会话 `ses_de1fff79dffeQRPjeijaW4LjWI`；本增量未经 `deep_reviewer`）。
  审查绑定的 outer SHA-256 为
  `2c36f34a1d7b1d8371a96cb29a62d36ea7bc36142eaef9f0d7d453398a3ee677`。
  条件包括当轮授权、唯一识别 nuwa、固定 serial、核对槽位和回滚备份、刷前
  复算 outer 哈希，以及不把整包启动称为只读。审查者检查新增探针和最终链接
  代码，没有将结论扩展到整个 XNU；实际屏显和运行时采样未验证。
- 指定包继承 FUA-permissive disposable Data；只有新增线程探针只读。被接受的
  FUA 请求不等于 UFS 介质 FUA 或断电持久性。认证仍 **NOT REACHED**。
- 构建记录来自 `worktree-ufs-owner-api-20261126` 的
  `docs/nuwa-sb-threads-20261128.md`，源码基线为
  `964d7e09c9397dcc306caba88fdbacc2ab82f35f` 加既有工作树改动。该源码工作树
  有其他未提交修改；本次观察提交未改动或提交候选源码。

## 刷前核对与门禁

刷前实算本地原厂回滚备份：

| 文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| `boot_a.stock.img` | 201326592 | `d530872b80f9cc44a260411a1a7d1c6357a9d3e562577e803e7a82945226c0d9` |
| `vendor_boot_a.stock.img` | 100663296 | `493ca426964adabb195a00ded4ff49793bc7efd5d7bea2a567bcfd0c970a8dad` |

两文件和 `ROLLBACK-r9.md` 位于
`UniXNU-nuwa/out/nuwa-boot-payload-write-20261115-01/`；文件核对不是回滚，
启动分区备份也不恢复 Data overlay。

01:35:40.993 +08:00，adb 无设备，fastboot 两台；逐台只读 product 为 enuma
与 nuwa，唯一 nuwa 被选中。一个主机进程固定同一 serial 完成门禁、刷写、
reboot 和采样；另一台只作型号确认，serial 均不入库。

| # | 时间 +08:00 | 字段 | 值 |
| --- | --- | --- | --- |
| 1 | 01:35:41.110 | product | `nuwa` |
| 2 | 01:35:41.162 | is-userspace | `no` |
| 3 | 01:35:41.211 | current-slot | `a` |
| 4 | 01:35:41.264 | partition-size:vendor_boot_a | `0x6000000` |
| 5 | 01:35:41.313 | product | `nuwa` |
| 6 | 01:35:41.362 | is-userspace | `no` |
| 7 | 01:35:41.412 | current-slot | `a` |
| 8 | 01:35:41.464 | partition-size:vendor_boot_a | `0x6000000` |

八项均 exit 0、无 FAILED、无重试。门禁后实算
`worktree-ufs-owner-api-20261126/out/nuwa-sbth-20261128-package-r5/vendor_boot.img`：
100663296 B，SHA-256
`2c36f34a1d7b1d8371a96cb29a62d36ea7bc36142eaef9f0d7d453398a3ee677`。

## 一次刷写与一次 reboot

```text
01:35:41.667  fastboot -s <nuwa-serial> flash vendor_boot_a <SBTH r5 outer>
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.265s]
Writing 'vendor_boot_a'                            OKAY [  0.036s]
Finished. Total time: 2.333s
01:35:44.057  exit 0

01:35:44.059  fastboot -s <nuwa-serial> reboot
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
01:35:44.110  exit 0
```

没有重试、切槽、其他分区刷写或主机 Data 写命令；bootloader 回执不是设备
分区字节回读。

## 60 秒 USB 采样与待照片

七次 fastboot/adb 枚举均 exit 0，采样用时 60.115 秒：

| 采样 | 相对 | 时间 +08:00 | fastboot 行数 | 已选 serial | 不可读行 | adb 行数 |
| --- | --- | --- | ---: | --- | ---: | ---: |
| S0 | +0 s | 01:35:44.115 | 2 | 否 | 1 | 0 |
| S1 | +10 s | 01:35:54.117 | 1 | 否 | 0 | 0 |
| S2 | +20 s | 01:36:04.117 | 1 | 否 | 0 | 0 |
| S3 | +30 s | 01:36:14.117 | 1 | 否 | 0 | 0 |
| S4 | +40 s | 01:36:24.123 | 1 | 否 | 0 | 0 |
| S5 | +50 s | 01:36:34.120 | 1 | 否 | 0 | 0 |
| S6 | +60 s | 01:36:44.113 | 1 | 否 | 0 | 0 |

S0 不可读行未归属；S1–S6 剩余 fastboot 行未重新按型号识别，不能排除目标
以其他 serial 重枚举。用户已被提示拍摄 `SBTH` 线程数和 PC 排名及 `DATA mnt`
行；截至记录时未取得本轮照片。脱敏主机日志留在
`out/nuwa-sbth-flash-20261128-013540764/host-run.log`，不作为唯一证据。
