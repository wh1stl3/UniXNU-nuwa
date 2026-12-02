# nuwa ARK6 激活阶段与 abort 观察 — 2026-12-01

状态：设备读数均为主控转述的用户观测；主机检查为 self-checked，未由独立 verifier 复跑。已观察到进度条阶段结束及 mobileactivationd 采样稳定，但未到可操作锁屏或桌面。

## 候选

- daily outer：100663296 B，SHA-256 `896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`。
- kernel：52277248 B，SHA-256 `94294319188b8351d6601018fc27af4e5b6fd70a123f0f472a7651db31c2e62c`。
- CHMH SHA-384：`5d0501dde8a54e3d19181d064072e483cb3b31062b40a11dbdb65d26bd81dc405baaf6d37187cde5b4df6c3b9ae35bd6`。
- 相同 seed SHA-256：`0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`；daily 包 `reset=false`，参数不含 `sheng-data-reset=1`。

build4 和 package4 均 exit 0；打包器 `--audit-only` 与 `fsck.fat -vn` exit 0。outer 回读的 kernel、CHMH 和 seed 与上述值一致。CHMH 是未认证的实验绑定，认证仍 **NOT REACHED**。

## 启动链输入与主机审计

磁盘清理后历史链接输入丢失，以下三项使用重建或存活副本，显式启用默认关闭的 `--inputs-rebuilt`：

| 归档 | 大小 | SHA-256 | 来源 |
| --- | ---: | --- | --- |
| `libObserveNativeUfs.a` | 522416 B | `a2fc296d63d7840a79a897052ab6eb0726e0267296c44a02befd117f12709425` | 存活的 `out/nuwa-cfx-sbw-20261130-build/nuwa-retained-persist/` |
| `libNuwaPlatformPower.a` | 244984 B | `91127cc9973a732246107685ffbb7edea47ccf5196fb0699a8716c05ce83522e` | `scripts/build-nuwa-platform-power.py --out out/nuwa-power-restore-20261130` 重建 |
| `libNativeRamBlock.a` | 324848 B | `330db715be981edcfab6744272ee7887bf0a953988c2c126b70909e975728f9c` | 存活的 `out/nuwa-cfx-sbw-20261130-build/` |

`libVerifiedRootProviders.a` 与 `libNuwaRootInputs.a` 也已重建，分别与历史 SHA-256 `144ea75698720db92f523ab7bf72cba78f619951646aff0d28f6cf8a1dc908f4`、`dc975e12945ef567763d530a5aac427f58ad321e5ff3b223db7998bf82388c57` 一致。

重建输入开关仅接受上述三项固定大小和哈希，控制链接对新 RamBlock 使用所列副本；原始 961 项 filelist 与其他链接输入仍检查。控制门禁改为结构和关键符号检查，不再声称旧内核逐字节等同；原 ABI、符号、CHMH、FAT 等其他门禁保留。`build-report.json` 与 `rebuilt-inputs-audit.json` 记录实际来源、哈希和新基线警告；本机快照不独立证明历史字节或运行时行为。

四个 retained UFS 目标符号在 984 个链接输入中各有一个定义，最终 kernel 中也各有一次；来源门禁修订后对 build4 保存的链接命令和当前输入重跑，唯一来源均为候选 `libObserveNativeUfs.a[NativeUfs.late.o]`。build4 本身在该来源约束补入前完成；负例及两种模式自检见 `docs/nuwa-ucrt-container-fix-20261129.md`。

重建 PMGR 与旧 kernel `792410c256b4471c828de5349a2b9d4c9256892041b9738fe9e08715029ffce4` 对比：174 个函数、1199 条指令的文本在地址和重定位归一化后一致；325 个 provider 虚表槽与 14 个 MetaClass 目标均对应同名符号。八个原始绑定值及 ApplePMGR 可执行段一致。继承函数中未变页内偏移的所有数据重定位及完整调用链语义未逐一证明。

## 审查与授权

主控转述 `deep_reviewer` 对上述 outer 给出 **PASS WITH CONDITIONS**，条件为：（a）堵住 UFS 唯一来源门禁漏洞；（b）PMGR 代码级对比；（c）最终 outer 回读；（d）用户接受本轮残余风险。不是「方案 B 审查，未经 deep_reviewer」。

用户转述普通 `reviewer` 的最终接受原文：

> 2026-12-01，reviewer 只读复核并接受 outer SHA-256 `896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`。沿用上轮对符号来源门禁、PMGR 代码级对比及最终 outer 回读的结论；本轮确认已补记主控会话所引用户原话「接受风险」、所指三项风险及证据性质。至此四项审查条件已满足。审查范围仅为该镜像单次刷写 `vendor_boot_a`，不含重启或其他分区操作，不代替当轮刷写授权及设备门禁。本次未操作设备。

用户当轮回复原文（2026-12-01，本会话）：「接受风险」。原文来自主控会话中的用户消息，本仓库不保存会话日志，因此是用户自述引用，不是独立可审计的第三方证据。

接受的风险为可能丢失 retained Data 窗口（含 MCM UUID 容器和 `2DE17A60` 内的 `data_ark.plist`）、非耐久写和旧 DMA 排除未证；用户决定本轮不先备份窗口。恢复 `vendor_boot_a` 载荷不能撤销已经发生的 Data 写入。

用户分别授权一次 `vendor_boot_a` 刷写及一次 reboot。主机实测两次命令均 exit 0，刷写 Sending/Writing 和 reboot 均为 OKAY；普通 reviewer 的接受范围不含重启。完整命令输出、设备门禁及时间见 `docs/nuwa-ark6-daily-flash-20261201-observation.md`。未做设备侧镜像回读。

## 设备观测时间线

以下均为**主控转述的用户观测**，不是本记录编写者或独立 verifier 的设备复验。斜杠分隔的 PID 和箭头为主控汇总，不声称是单帧完整原行。

1. 开机进入诊断页：`D1 st=2 h=0 why=ok`，`DATA0 st=4 err=0 ro=0 dev=1000002 seed=1`。主控据此判断原生 UFS 根卷与 retained 路径正常；这些行不证明断电耐久或旧 DMA 已排除。
2. `ARK c=a u=2DE17A60 act=replaced fmt=b len=166`。主控报告容器中原有 166 B 二进制 plist 被替换；候选构建使用 452 B、六键 XML：`-ActivationState=Activated`、`-BrickState=false`、`-BuildVersion=20H392`、`-ProductVersion=16.7.16`、`-DataMigrationCompleted=true`、`-PreSydroDataMigrationCompleted=true`。该内容是写入模板的声明，不是激活认证或 daemon 返回内容的证明。
3. `DSV mad=138` 自约 t=330 s 保持到 t=1980 s，约 28 分钟内没有该进程的 `EXIT`；该结论限于采样窗口。
4. 进度条持续推进，在约 t=1964 s 进度条与 Apple logo 消失，变为黑底加诊断横幅；横幅仍由内核绘制，并非锁屏或桌面证据。
5. 随后持续出现 `EXIT p324/p326/p329 SpringBoard sig=6 st=6 xN=17+→20+` 和 `EXIT p235/p320 homed sig=6 st=6 xN=3+→7+`。两者的 `XP pc` 均为 `0x1efea3198`，主控符号化为 `libsystem_kernel.dylib __pthread_kill + 0x8`，slide `0x2d88c000`；该 PC 落在 abort 路径，调用者未知。
6. t≈1964 s 后 `D1 pres` 停在 `231896`，主控判断 Data 写入停止；标题计数 `crashes` 由 24 至 28、`exits` 由 31 至 35，主控归于上述两个进程。
7. 采样中 `UCRT uuid=BA627DBD plist=8/8 act=ok`、`SGD hit=9/34 ucrt=- tot=17 ext=8`、`b bd=54 mcm=61` 保持。

## 达成、阻塞与边界

- 主控判断进度条所对应的迁移阶段首次走完，激活相关阻塞在现象层面解除：ARK 替换动作已观测，mobileactivationd 在上述窗口内稳定。这不证明 UCRT、DCRT、UIK 或 MFi 的真实迁移已完成。
- 新阻塞为 SpringBoard 与 `homed` 反复 SIGABRT；两者的 PC 都只到 `__pthread_kill+0x8`，不能据此确定共同的上层调用者或 abort 原因。
- 未证：daemon 实际返回的激活状态内容、SpringBoard 的 abort 原因和调用栈、崩溃日志是否存在、旧 DMA 排除；认证仍 NOT REACHED。
- 未达成：可操作锁屏或桌面，以及断电重启后回到同一系统并可交互。
- 绕过台账：写 data_ark 6 键 / 声明已激活与迁移完成 / 代价：认证仍 NOT REACHED、UCRT/DCRT/UIK/MFi 未真实迁移 / 解除条件：真实激活记录或真实迁移跑通。

下一步不加探针：先查同 donor 仓先例；若需证据，优先只读检查 `/private/var/mobile/Library/Logs/CrashReporter/`，是否存在日志尚未确认，设备访问仍须按当轮规则授权。

设备照片位于 `nuwa/media/`，按项目规则不入库；本记录只保存主控转述的结论与读数。
