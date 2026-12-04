# nuwa：逐页对照移植指南的证据与采集缺口（2026-11-26）

状态：主机资料逐页实读、静态归纳，**self-checked**；没有访问设备。本文件不改变共享矩阵或 `porting.toml` 状态。指南是本机 UniXNU 固定基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241` 的 `docs/zh/porting/`，以下行号均指该版本。设备目标为 nuwa / SM8550 / iOS 16.7.16；不把 sheng 的参考板数据当作 nuwa 测量。

后续补采状态：本清单中的 input 能力、显示和 pstore 项已按只读接口结账，结果与剩余不可得项见 [补充记录](nuwa-recovery-final-fields-20261126.md)；以下为原始采集计划，不代表仍未尝试。

## 离开 recovery 前：优先补齐

这里的“补齐”是后续采集清单，**不是本轮已采集**，也不假定设备现在仍在 recovery。先以型号唯一识别目标，所有实际 ADB 命令带 `-s <serial>`；只读取有权限且存在的节点，不为补证据更改分区、挂载状态、驱动、系统属性或设备配置。保存时间、recovery/内核版本及失败/权限拒绝，原始结果仅本机留存并脱敏。

1. **交互的触控输入**（`input.md:3–4,35–51,54–79`）：已有 [`nuwa-recovery-readonly-20261126-observation.md:59,79`](nuwa-recovery-readonly-20261126-observation.md) 的 input7 `fts`、SPI driver 和 `of_node` 指向 `fts@0`；原候选 Goodix I2C 节点 disabled，不能当已绑定物理控制器。缺触点轴/范围、固件版本、方向、按键映射及实际事件；后续只读检查现有 input 能力和设备属性，不采用 Novatek 示例作为事实。需用户交互的按下/移动/抬起采样另行明确操作，避免无界读取 event 节点。
2. **屏幕与亮度基线**（`display.md:3–4,21–26,80–110`）：枚举 `/sys/class/drm`、`/sys/class/graphics`、`/sys/class/backlight` 中存在的节点；只读实际 connector 的 `status`、`modes`，framebuffer 的 `virtual_size`、`stride`、`bits_per_pixel`、`name`，亮度 `brightness`、`max_brightness`、`actual_brightness`，以及驱动/设备链接。缺失就记不可得；FDT 中多套候选 panel 不能证明当前面板型号、工作模式或物理刷新率。Android framebuffer 不是 UEFI GOP 或 XNU surface。
3. **存储与恢复可达性**（`ufs.md:32–44,107–116`；`log-capture.md:101–130`）：[`nuwa-recovery-readonly-20261126-observation.md:25–40`](nuwa-recovery-readonly-20261126-observation.md) 已补六 LU 主备 GPT、4096 B 块及 129 项 by-name 对照，slot `_a` 是当时恢复属性；无需重复历史采集。缺当前启动镜像回读身份、可恢复前像核验；未来写前须重新核对 live GPT/slot，且读取分区内容须单独授权。不运行 `plan/apply` 或写测试；日志区域及 reader 仍须针对本次镜像证实。
4. **硬件描述**（`steps.md:9–18`；`device-tree.md:19–25,53–79`）：新 FDT 938828 B、完整性和 SHA-256 已核，iomem/IRQ 及 CPU 也已保存，见 [`nuwa-recovery-readonly-20261126-observation.md:42–47`](nuwa-recovery-readonly-20261126-observation.md)；优先主机离线解析而非重复抓取。bootconfig 报 `dtbo_idx=44`，不证明分区内容或 overlay 已应用；原始 DTBO 表头及选中 entry 需限定范围的单独读取授权，整分区另批。禁止把禁用或备用节点直接视为活动硬件，也不读取敏感身份种子。
5. **电源与外围基线，延后于上述交互项**（`power.md:8–15,126–139`；`network.md:28–41`）：只读 `/sys/class/power_supply/*/{type,status,capacity,voltage_now,current_now,temp}` 及存在的型号/单位；枚举 `/sys/bus/pci/devices/*/{vendor,device,class}`、驱动链接和无线固件版本（可见时）。电流符号/单位按节点 ABI 校对，缺失记不可得；不收集 MAC、SIM、IMEI、EFS/NV、序列号。网络、音频、GPU、基带当前非交互里程碑阻塞。

已有历史恢复采集见 [`device-evidence-2026-11-07.md:8–42,44–126`](device-evidence-2026-11-07.md)：TWRP 3.7.1_12、Linux 5.15.195、历史 `_a`、sda 4096 B 逻辑块及 userdata 起止、CPU/GIC/19.2 MHz DT 属性。原始目录 `../../.cache/device-evidence/20261107-recovery/` 仅本机；其中 `live.dts` 及 `dmesg-hw.txt` 可供离线再分析。其时 `/sys/fs/pstore` 空、未做重启持久性测试（同文 `:170–185`）。之后 r34 页面记录 boot CPU `cntfrq=19200000` 和约 6144 s 的计数对照，见 [`nuwa-r34-page-evidence-20261120.md`](nuwa-r34-page-evidence-20261120.md)；不能扩展为所有核。

## 逐页对照：24/24

记法：**存**＝现有具名证据或配置，范围按原文；**ADB**＝可能通过后续 recovery 只读调查补齐，节点受 recovery 支持限制；**其他**＝必须靠主机产物、UEFI、目标 iOS 或实机实验，ADB 不可替代；**不适用**＝限定于明确不匹配的路径，不把 deferred 说成硬件不存在。

1. **`index.md:9–27`** 六层启动与交接。存：[`nuwa-launchd-reached-20261115.md:8–36`](nuwa-launchd-reached-20261115.md) 记录 native UFS 根卷与 initproc，属主控转述；`AGENTS.md` 记录本地基座和固件。ADB：当前 slot/分区链接仅能帮助确认恢复环境。其他：逐层固件日志、payload/ADT 哈希及目标用户态证据；进入 initproc 不等于交互或认证。
2. **`steps.md:9–18,20–39,89–128`** 硬件清单、版本、DTS/固件、八步及启动。存：`board.toml`、`feeds.toml`、`dts/nuwa.dts`、`porting.toml` 和历史恢复记录；SoC feed pin `a9f45dc6…` 见 `AGENTS.md`。ADB：优先上述触控、面板、块设备字段。其他：每个输出对应日志和目标实机观察；步骤完成不由配置存在推出。
3. **`soc-support.md:6–16,72–104,126–134`** SoC 型号/修订、DTSI 和板级依赖。存：历史恢复记录 `:94–118` 的 SoC ID 519、revision 2.0、CPU 及 GIC；`feeds.toml` 记录版本。ADB：再读 SoC 属性和活动 CPU。其他：所选组件 ABI、目标电源/固件和实机行为；sheng 示例不证明 nuwa。
4. **`sm8550.md:1–16`** 仅重定向到 `soc-support#sm8550`，没有独立观察条件；适用该目标但不重复创建证据，见上一项。
5. **`device-repository.md:39–82,133–172,217–226,474–480`** 仓库配置、输入、几何及证据等级。存：现有 `board.toml`、`feeds.toml`、`unixnu.lock`、`porting.toml` 与历史 GPT；不是本次重新运行解析器的证明。ADB：当前分区几何和设备链接。其他：干净配置解析、构建及记录检查；现有用户数据不能当作可随意覆盖的模板。
6. **`device-tree.md:19–25,53–79,134–146,163–192`** FDT/ADT、CPU affinity、范围、引用、root 和内存交接。存：`dts/nuwa.dts`、历史 `live.fdt/live.dts` 和 `device-evidence-2026-11-07.md:103–168`。ADB：新的 FDT、reserved-memory、interrupts；历史树仅为当时快照。其他：候选 payload 的 ADT 及 DarwinBoot 填充、当前 UEFI 内存映射；recovery FDT 不能证明它们。
7. **`uefi-firmware.md:24–46,57–75,237–245`** FD 模块、FAT 发现、菜单及加载器。存：[`nuwa-launchd-reached-20261115.md`](nuwa-launchd-reached-20261115.md) 的已到内核/用户态观察能证明当次至少跨过相关路径，不证明完整模块清单。ADB：boot/vendor_boot 的路径、尺寸、slot。其他：候选 FD/DSC/FDF 静态检查、UEFI 菜单/串口/QR 日志、DarwinBoot 的 framebuffer 和地址；不能用 recovery 代替。
8. **`bring-up.md:9–19,27–45,47–70,74–115`** 七阶段检查点。存：`nuwa-launchd-reached-20261115.md:24–36` 用户转述 initproc；`../worktree-display-dsp/docs/nuwa-display-acceptance-20261125.md:7–16` 仅显示传输冒烟。ADB：当前恢复环境与分区；其他：UEFI/内核日志、Data 挂载、可操作界面和断电重启后同系统。认证仍 NOT REACHED；不能将 initproc、返回计数或未枚举 ADB 推断为完成全部阶段。
9. **`platform.md:21–39,56–66,69–84`** CPU/GIC/IPI、内存/DMA 所有权及 OS 服务。存：历史 CPU/GIC/保留区见 `device-evidence-2026-11-07.md:94–168`，r34 仅 boot CPU 时基；`AGENTS.md` 的 SMP 候选未上机。ADB：online CPU、`/proc/interrupts`、iomem/FDT。其他：UEFI map、目标 XNU 的次核/IPI、中断、每个 DMA/SMMU 所有权及服务生命周期；Android 中断计数不是 XNU 证明。
10. **`ufs.md:24–44,54–66,107–116`** 控制器、LUN/GPT、命令、root、持久化。存：历史 GPT `device-evidence-2026-11-07.md:44–92`；`nuwa-launchd-reached-20261115.md` 记录 8,446,279,680 B 写入及整段回读哈希、native root；`nuwa-data-persist-fix-20261125.md:8–17,70–94` 记录 Data `st=4` 和布局计算。ADB：当前块大小、LUN/分区和挂载状态。其他：目标 XNU 的有界命令与所有权、Data 写入及断电后保持；历史整镜像回读不证明 Data 持久化。
11. **`dual-system-partition.md:7–20,22–45,87–110,142–159`** TWRP/F2FS 缩容和独立 `unixnu` 分区。**当前路线不适用**：nuwa 已使用真实 UFS `userdata` 的 iOS 根卷，历史 Android userdata 已被覆盖，未选双系统/F2FS 缩容；历史 GPT 不是当前 F2FS 可缩依据。ADB：只读核对当前挂载/几何可辅助未来判断；不要运行 `plan`（会写 recovery `/tmp`）或 `apply`。若未来改变策略，重新确认 F2FS、加密映射及独立授权。
12. **`display.md:21–26,30–51,80–112`** GOP 参数、CPU 已知图、交换、IOSurface、请求刷新率与测得时序、亮度。存：`../worktree-display-dsp/docs/nuwa-display-acceptance-20261125.md:7–16` 明确 `co=6 ret=6` 可能含清屏，仅传输冒烟；该工作树 `docs/nuwa-display-client-20261125.md:249–250` 指出请求及实测均缺。ADB：connector/modes、fb 几何、亮度与实际 panel 驱动；这是 Android 侧基线。其他：UEFI GOP 物理地址/大小/stride/format，XNU 已知画面实拍、缓存处理、surface 引用及用户通知闭环、目标帧时序；完成后才启用 GPU。
13. **`input.md:3–4,26–51,54–79`** 传感器协议、固件、坐标、HID 和按键。存：`nuwa-recovery-readonly-20261126-observation.md:59,79` 的 input7 fts driver 与 SPI fts 节点关联；Goodix 节点 disabled，非物理绑定。ADB：轴范围、固件和按键仍缺。其他：目标 XNU HID 每指按下/移动/抬起、多点、边缘及 UI 方向；recovery 绑定不能证明 iOS HID。
14. **`gpu.md:20–27,37–57,63,120–147`** A740/GMU 固件、SMMU、fence、已知图与 Metal。存：SM8550 目标及 `soc-support.md` 的参考 A740 范围；不是 nuwa GPU runtime 证据。ADB：若导出，GPU 型号/驱动、固件版本、保留区；记录权限不足。其他：板级 GMU、固件和地址所有权，目标提交/fence、已知图、Metal；当前依赖 CPU 显示验收，deferred。
15. **`gpu-diagnostics.md:3–21,35–65`** 参考帧延迟跟踪/导出，分别记录 CPU/GPU 时间域。存：`../worktree-display-dsp/docs/nuwa-display-acceptance-20261125.md` 的显示缺口；没有 nuwa 对应 GPU trace 运行证据。ADB：不能提供 XNU GPU 提交/完成环。其他：目标启用并适配后获取版本匹配的 trace 和时钟校准；当前 GPU 未验收，诊断暂缓，不照搬 sheng 参数或解码器。
16. **`network.md:28–41,44–63,65–82`** PCIe/无线芯片、固件、扫描及收发。存：历史 FDT 在本机可供定位，未把 sheng WCN7850/PCI ID 推为 nuwa 值。ADB：PCI vendor/device、绑定驱动和可见固件版本；不采集 MAC。其他：XNU 端点中断/DMA、扫描、关联、DHCP、收发和重连；Wi-Fi deferred。
17. **`baseband.md:7–8,22–31,33–48,50–62`** modem、固件、QMI、SIM、注册和数据。nuwa 为手机，**不能按无基带平板标 not-applicable**。存：历史 GPT 清单 `device-evidence-2026-11-07.md:63–67` 出现 `modem_a` 分区名，仅是分区存在。ADB：可读 modem 驱动/固件版本和接口名称，不取身份或 EFS/NV。其他：目标启动、QMI、SIM/注册/数据与复位，隐私数据仅在单独授权和必要时处理；deferred。
18. **`power.md:8–15,21–42,60–85,116–165`** DSP 通道、音频 PCM、battery 状态/单位、调频与恢复。存：历史 `dmesg-hw.txt:1` 含 `glink-native-adsp` IRQ 计数，仅为当时 Android 观测，不代表 XNU DSP 通道；`nuwa-platform-power-kernel-20261113.md` 记录 host PMGR 工作及限制。ADB：power_supply 测量与可见 codec/DSP 绑定、频域目录。其他：XNU 请求/响应、已知 PCM、插拔状态与电源转换、休眠恢复；deferred。
19. **`drivers.md:8–18,32–48,62–97`** 硬件/传输/内存/OS ABI、归档和实际操作。存：设备 `board.toml`、`porting.toml` 与显示验收方案，均需按各次产物和结果解释。ADB：硬件绑定与版本作为输入，不能证明 XNU ABI。其他：候选内核归档/符号、实际 provider 与操作完成；逐子系统分别记录。
20. **`log-capture.md:6–11,58–80,90–130,137–158`** UEFI QR、XNU 检查点、持久日志与 reader。存：`device-evidence-2026-11-07.md:170–174` 仅 pmsg 节点存在、pstore 空；`../worktree-display-dsp/docs/nuwa-data-persist-fix-20261125.md:53–57` 所指候选 log open/write 为 stub。ADB：pstore 文件名/大小、可读 reader 环境与存储边界，空目录也记录；不可将其当成跨重启成功。其他：UEFI 菜单 QR、XNU 写入器/启动 ID、一次匹配区域的回读与返回路径；自动循环须先完成手动循环。
21. **`migration.md:23–49,103–141,182–204,254–266,358–399`** 固定版本、组件规范名、DTS 和 ABI 输入。存：`AGENTS.md` 称格式 2 骨架和 iOS16 pin；本次未重新执行迁移/构建。ADB：FDT 和固件版本有助验证板级输入。其他：主机 `status`、DTS/ADT、匹配 iOS16 kernelcache/候选 ABI；`:358–399` 是 iPadOS27 arm64e 公开源码路径，**对本次 iOS16 目标不适用**，其未 qualify 状态不能套作本目标结果。
22. **`arm64e.md:3–10,16–25,27–31`** PAC 前提及受支持设备。本指南目前列 sheng，nuwa 的固定目标是 iOS16 arm64，因此 arm64e 迁移/每核 PAC 测试**不适用于本次目标**；这不是“nuwa 无 PAC”的结论。ADB：普通 CPU 特征只作参考；其他：未来正式选择 arm64e 且获得支持后，按页要求在每个启用核验证 EL0/EL1 与密钥行为。
23. **`packaging.md:3–12,74–99,110–138`** 干净构建、产物尺寸/哈希/参数和 seed 身份。存：`../worktree-display-dsp/AGENTS.md` 指向 pixsig outer `28d45ab6…c831dbcc` 的主机候选；同工作树 `docs/nuwa-pixsig-20261125.md` 记录候选边界，并非本次 build。ADB：当前 slot 和分区容量，不证明包的来源。其他：确切输入、最终产物 manifest/完整哈希、审核及构建日志；`:110–138` 为 iPadOS27 专项运行输入，不直接适用于 iOS16。Apple 内容只保留本地 `out/`，不上传 CI artifact，即使指南示例允许。
24. **`records.md:14–36,38–75,77–97`** 每区域来源、条件、限制、命令、完整 revision。存：`porting.toml` 与具名 observation；历史采集文档 `:3–6` 明确当次未声称 device-verified。ADB：只提供新一次带环境标识的原始观测。其他：按证据更新权威记录并运行检查；本文件不修改或提升状态，主机 self-check 不等同独立 verifier。

## 证据使用边界

历史只读回收数据包含设备信息，原始 FDT、GPT、命令行、日志和设备身份保留本地；入库只写脱敏结论和可公开的哈希。恢复环境不存在节点、权限不够或旧采集缺少对应字段时，明确记 `未取得`，不要猜设备值；不为读取而卸载 Data、执行写入、重启或更换环境。本轮无 ADB、fastboot、刷机、设备写入、构建或测试；后续设备操作与候选审核仍遵守当轮授权。
