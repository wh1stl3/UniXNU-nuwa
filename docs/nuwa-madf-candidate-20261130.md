# nuwa MADF daily 候选 — 2026-11-30

2026-11-30：**审查状态：已通过。** `deep_reviewer` PASS WITH CONDITIONS（MADF 生命周期安全；唯一必修项 DSV 单发布者已实现并验证）；普通 `reviewer` PASS WITH CONDITIONS，接受 outer `1e10109e5ddd7a026087fda19165dfbd02f3d4e611954468c7eaedeaf2a58bbd` 与 kernel `1314729bfd067968f5113463d3884d16000998ddc19fed3a02546abde9f07dca`；参数唯一差异为 `disable-jobs` 删除 `com.apple.mobileactivationd`；CHMH `cea7b580…bf → ceac2f91…df`。审查不构成设备写入授权；本轮刷写已获用户当轮授权，重启未授权。

审查结论及 DSV 强制交错 fixture 的验证结果均为主控转述；
`nuwa_pid1_sample_internal(publish_dsv)` 中 monitor 传 `1`、
initproc 传 `0`。

先前请求仅授权单次刷写 `vendor_boot_a`，未授权重启。用户随后另授权
一次 `fastboot reboot bootloader`（不启动系统），并要求刷后不重启。

上次只读门禁 **self-checked**：fastboot 枚举到 `enuma`、`nuwa` 各一台；
`nuwa` 的 `getvar current-slot` 返回
`FAILED (remote: 'unknown command')`（进程 exit 0），没有槽位值。
已停止设备操作，未查询 `slot-unbootable:a`，未刷写、未重启。
镜像 SHA-256 本次只读核对与上述 outer 一致，大小 100663296 B。

此前 bootloader 恢复尝试 **self-checked**：复位前两台设备的型号
分别核对为 `enuma`、`nuwa`；目标首次 `getvar product` 返回
`FAILED (remote: 'GetVar Variable Not found')`，第一次重试为
`product: nuwa`。单次 `reboot bootloader` 返回
`Rebooting into bootloader OKAY`，exit 0；随后间隔各 15 秒的两次
`fastboot devices` 均只有一台设备，目标当时均未枚举；该次检查未继续
采集 getvar、复核镜像哈希或刷写，也未再次复位。

后续检查 **self-checked**：2026-11-30 02:07:25 +08:00 第一轮 30 秒
检查时目标重新在 fastboot 枚举，adb 无设备。立即重新枚举两台，
分别核对为 `enuma`、`nuwa`，目标为唯一 `nuwa`；
`current-slot: a`、`slot-unbootable:a: no`、
`max-download-size: 805306368`，均首次读取成功。outer 大小
100663296 B，本次 SHA-256 复核仍为上列 `1e10109e…a58bbd`。
当时因记录显示深审待完成而未执行刷写；现据主控补充更正为上述审查
状态。该次也未执行 `set_active` 或再次重启。

本轮单次刷写 **self-checked**：写前 fastboot 枚举两台，分别为
`enuma`、`nuwa`，目标为唯一 `nuwa`；outer 大小 100663296 B，
SHA-256 与文首一致。`flash vendor_boot_a` 完整输出：

```text
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.264s]
Writing 'vendor_boot_a'                            OKAY [  0.035s]
Finished. Total time: 2.331s
```

命令 exit 0；刷后 fastboot 枚举两台，目标仍在 fastboot。未重启、
未执行 `set_active`，未做分区镜像级回读或运行时验证。

状态：主机构建、打包与下述检查 **self-checked**；候选已单次刷入、
未启动、未 push。独立 `verifier` 尚未复跑。

## 构成和身份

相对已刷 outer
`1d0d3735373244665903386eca149c02356a5f6a06f8ba0b7eebd0bf0e2ef6fa`：

- 保留 retained v1 daily、`V1-NODUR`、原 `nuwa-mg-reset=1`，无
  `sheng-data-reset`；既有 UCRT 门禁满足后可能写 Data。V1-NODUR 不
  证明断电耐久。
- `disable-jobs` 只保留 `com.apple.iconservices.iconservicesagent`，
  撤掉 `com.apple.mobileactivationd`。旧 Data 上的禁用项只有在
  同一 Data 验证通过、启动策略成功 rename 覆盖 `disabled.plist`
  后才会移除；重写失败不能假定解除禁用。
- 新增 MADF；DSV 由 process monitor 发布，initproc 同步路径仍采集
  但不发布 DSV。单写者依赖 monitor 只启动一次及无其他发布入口的
  合同；DSV 单发布者确认不证明 SBTH 两条入口的实机并发行为。
- 除新增 MADF、DSV 发布者收敛及参数外，保留既有诊断路径。对本次
  与基线实际 kernel 的 `SBW/SBU/SBU0/SBU1/SBT/SBF/DSV/BK/CLI/SGM/
  SGT/SGD/MCM/UCRT` 字符串格式集合逐字节比较相同；这不证明实现、
  调度时序或行预算导致的可见性完全相同。

| 项目 | 数值 |
| --- | --- |
| kernel | `out/nuwa-madf-candidate-20261130-build/kernel.macho`；52260864 B；SHA-256 `1314729bfd067968f5113463d3884d16000998ddc19fed3a02546abde9f07dca` |
| outer | `out/nuwa-madf-candidate-20261130-package/vendor_boot.img`；100663296 B；SHA-256 `1e10109e5ddd7a026087fda19165dfbd02f3d4e611954468c7eaedeaf2a58bbd` |
| FAT | SHA-256 `de168eda5c4b5e18c3d1cadf8c571a203138be73b95a145ca293acc067cb4c51`；空闲 10968576 B |
| seed | SHA-256 `3c81135b384d8e090521205f2d69b3c197521e6d03c63682419d021bf0f24e5e` |
| staged manifest | SHA-256 `cc990ec75419c1b4773c108b1d2c13344aa983e444ef2f75f330b5095932bfa5` |

CHMH 是未认证实验绑定，认证仍 **NOT REACHED**。新包不因通过主机
检查而获设备放行。

## MADF 字段和判读

以下是 host fixture 的合成示例，不是设备读数：

```text
MADF p112 R pc=abcdef 0:5000 1:5004 +1
MADF p112 ?
MADF -
```

`p112` 是本次 census 的动态候选 PID。先按截断的 `p_comm` 匹配
`mobileactivation`，再对引用进程用 `proc_best_name` 核对完整
`mobileactivationd`；前缀碰撞仍可能使 census 先选错候选而漏掉目标。
`R/W/U/S/H/?` 为近似 runnable/wait/uninterruptible/suspended/
terminated/未知，`R` 包含运行中或可运行。状态是一次无 scheduler
锁的标量读取，和寄存器、帧链不构成原子快照。

`pc` 是保存的用户 PC，`0:` 等是依次读取的 `[fp+8]` 返回地址；
最多八帧，每次 VM 读 16 B，首错停止。`+n` 是本行未显示的已采帧，
`+n+` 还表示链可能超出采集上限；`err=` 表示展开出错，可能仍有
部分帧。列宽和行预算会影响可见帧或整行。
`MADF -` 表示本次 census 未匹配或复核时进程已消失；`MADF p<pid> ?`
表示对应样本不可用、身份失效或超六秒；`MADF ?` 也可表示 census
不可读。都不是全时段进程存在性的证明。

两秒是**最短尝试间隔，不是周期或实时保证**。调度、缺页、
`vm_map_read_user` 阻塞、进程寿命和横幅分页均可导致漏采；单次读
无已证实墙钟上限，也会延迟同一 monitor 的 SBU 与后续 census。
MADF 只证明采样时刻附近读取到的位置，不是崩溃点、连续调用链或
因果证明。没有堆扫描。

将来若经另行授权上机，出现以下任一项即停止该轮并记录，不自动回退：

1. panic；
2. `DATA` 偏离既有预期 `st=2 why=ok`、出现错误；
3. 在观察窗口内 MADF 样本全为 `?`（包含 `MADF p<pid> ?`）。

`MADF -`、行被预算挤掉和 `?` 不应互相替代；设备回退或修改 Data
均须另行授权。

## FAT、CHMH 和 ADT

从两个实际 outer 回读 FAT，完整 `unixnu.toml` 仅有下列参数值差异，
长度 604 → 576 B，其他参数字节与顺序一致，均无 `sheng-data-reset`：

```diff
-disable-jobs=com.apple.iconservices.iconservicesagent,com.apple.mobileactivationd
+disable-jobs=com.apple.iconservices.iconservicesagent
```

FAT 文件内容仅 `kernel.macho`、`kernel.macho.adt`、`unixnu.toml`
变化；其他文件以及 outer 首尾一致，新 FAT 内核等于上表构建内核。
以实际 kernel、loader、trust、args、parent ADT 分别重新计算：

- 旧 CHMH SHA-384：`cea7b580ad919e91367a4ce06c24f263844dd4c4c38f4da0a655d56383bc812c21a4161781d9abe4801dafce2d7cf3bf`
- 新 CHMH SHA-384：`ceac2f9132bc7ee1a9ea88b745009e11000552c80cd23005a736feeb3fa6c1e79a68543d23d9ea45e854236d064143df`

两份 ADT 唯一允许变化区间为 `/chosen/boot-manifest-hash` 的
`0x2560` 起 48 字节，其中 46 字节实际不同；清零该区间后完整 ADT
逐字节相等，SHA-256 均为
`c3953d040f09e71cad8be861cb1fac27b8ec7c4f2391fddccecc0727c0dc0eb4`。
解析整棵 ADT 仅 CHMH 属性变化；四项安全属性保持 `0/0/1/1`，身份、
随机种子和 AMNM 属性未变。

## 链接与主机检查

- 新内核的完整 derive 显式使用本次 `--staged-inputs`，exit 0；
  `proc.p_comm` offset 1464、width 17，`_task_set_uniqueid` 由 map
  `[102]` 本次 `waitchain-task.o` 提供。导出 JSON 的通用 `status`
  仍是 `baseline-only`，这里不改写其含义。
- `_vm_map_read_user` 定义来自 map `[186]`
  `osfmk/DEVELOPMENT/vm_map.o`，地址 `0xfffffff0073717a8`；
  native 和最终 kernel 的 `_nuwa_sbu_map_read` 均在
  `0xfffffff0079a0914` 直接 `bl` 到该地址，两者无未解析符号。
  最终 MADF worker 以 `w3=8` 调用共享
  `_nuwa_sbu_walk_limited`；该 walker 使用读回调，不是静态直连
  `vm_map_read_user`。源码将回调设为上述 `_nuwa_sbu_map_read`；
  实机缺页、map/exec 竞争及锁序未验证。
- `_nuwa_data_mount_prepare` 静态帧为 `96+3408=3504 B`，4096 B
  plist 缓冲在 `__DATA,__bss`。`_uio_createwithbuffer` map `[562]`
  来自 `bsd/DEVELOPMENT/kern_subr.o`，native 与最终 kernel 绑定
  `0xfffffff007711328`，mount 调用同址。默认栈 16384 B；
  这些静态帧不是实测栈余量。
- 比较基线与本次 build 的对象：`nuwa_data_mount.o`、
  `NativeRamBlock.o` 等若干对象逐字节相同；`bsd_init.o`、
  `kern_exit.o`、`ux_exception.o`、`ux_handler.o` 及四个 waitchain
  IPC/task 对象的对象文件不同，但反汇编代码文本逐行相同。该比较
  不证明所有其他内核行为不变。
- 内核 `标签+空格` 计数：`MADF=4 SBW=11 SBU=3 SBU0=1 SBU1=1
  SBT=5 SBF=4 DSV=2 BK=6 CLI=2 SGM=4 SGT=2 SGD=2 MCM=2 UCRT=7`。
  无 `CFX `、容器 fixup 两个符号，mount 对象无 `_vnode_setattr`
  引用；这不是系统无写入或实机行显示的证明。
- MADF、DSV 单写者、SBU、全部 waitchain、PIX 并发（含 ASan/UBSan）、
  scanout-cli、display census、container-snapshot（含 dirent64
  ASan/UBSan）、UCRT（含 ASan/UBSan）、seed guard、post-event
  合成与最终链接、SBTH、UFS、XR、crashcap、RG、retained v1 均
  exit 0；retained fixture 的 reset/CDB 均为主机模拟。
- outer `--audit-only` 和 `fsck.fat -vn` exit 0，后者为 9 files、
  107599/129022 clusters。完整日志在
  `out/nuwa-madf-candidate-20261130-host.log`，机器审计在 build 的
  `baseline-audit.json`。
- Windows Git `git diff --check` exit 0，本文及本轮新建的两个 `out/`
  脚本另检查尾随空白；`porting-record.py check --base origin/main`
  检查 14 个 area，工作树变更的 area 检查覆盖 21 个路径，均 exit 0。
- 首次自写基线审计因未将 `scripts/` 加到 Python 导入路径而停止；
  修正审计脚本后从同一产物续跑。随后 post-event 与 SBTH 的旧链接
  fixture 分别只检查 `_nuwa_pid1_sample` 包装器而停下；改为检查
  包装器参数及可达的 `_nuwa_pid1_sample_internal`，加入错误参数/
  缺跳转负例后完整检查重跑。均未重建或修改 kernel/outer。
- 构建前后远端 HEAD 均为设备仓
  `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`、UniXNU
  `47657585ad2b357de7d544e7bd94057d0cef6c13`；本地设备工作树
  `4908ea8f2405f232b2bb3a9182538a6cf00b92ee` 加未提交改动，UniXNU
  基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`，均未更改 pin。

## 独立复跑

WSL root、设备工作树内，使用全新目录；以下会构建和运行主机 fixture，
不访问设备：

```sh
bash out/nuwa-madf-candidate-20261130-host.sh all \
  out/nuwa-madf-VERIFIER-build \
  out/nuwa-madf-VERIFIER-package \
  out/nuwa-madf-VERIFIER-host.log
```

Windows Git 在工作树另运行 `git diff --check`；未跟踪文件不包含在该
命令检查内。审查状态及其依据见文首；实机缺页、map/exec 竞争、
锁序和 SBTH 并发行为仍未验证。
