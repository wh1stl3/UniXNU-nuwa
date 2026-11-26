# recovery 后续适配缺口核对（2026-11-26）

状态 self-checked；本记录为规划覆盖核对，不是驱动验收或写入许可。原采集与限制见 [观察](nuwa-recovery-readonly-20261126-observation.md)，采前清单为 `99e4159`，二进制安全修正为 `d947c71`，后续拓扑为 `5987519`。原始材料与索引仅在 `out/20261126-recovery-readonly/`；原 `status.tsv` / `failures.tsv` 是采集时快照，观察第 71 节的后续选项比它更新。

## 新增：Data 排他快照

唯一 nuwa recovery、product nuwa / hardware qcom、已有 root 下只读 sysfs holder 链接和 userdata by-name：`userdata -> /dev/block/sda32`；`sda32/holders` 为空，`sda31/holders` 有 dm-0..7。该瞬时 Linux holder 列表不证明无人打开块设备、所有 mount namespace 均无引用、XNU 写入排他或 DMA ownership。原 mountinfo 显示本 recovery namespace 无 `/data`，`/metadata` 已是 rw；这也不能证明全系统排他。

新证据 `out/20261126-recovery-readonly/gap-audit-20261126/{holders.txt,stderr.txt,status.tsv,SHA256SUMS}`，远端退出 0，2026-11-26 10:34:47 UTC；`holders.txt` SHA256 `3f817f0c67a60af3a916654657f99b53eae11801858b4d77d3482815c7719b92`。新索引逐项复算成功。未读 userdata 块、文件、密钥、寄存器或物理内存；未挂载、写设备或重启。

## 对照矩阵

| 功能 | 现有证据 / 本次新增 | 仍缺 |
|---|---|---|
| 板级与固件 | 官方 `steps.md` 1–5；`porting.toml` 固定 SM8550 feed 和 iOS 16 profile，`docs/step5-firmware.md` 有 UEFI/menu 历史观测；FDT 在 `recovery/fdt.bin` | 固件 GOP 与 XNU 交接的 framebuffer 范围、保留内存实际所有权和当前载荷关联需对应阶段；Linux DT 不证固件内存释放 |
| 分区、启动、UFS | `recovery/gpt-v2/report.json` 六 LU 主备及条目 CRC、范围和 by-name 对照；原厂 A 备份仅历史记录。`recovery/bindings.txt` 和 FDT 有 host/PHY/SMMU 拓扑 | 后续写前重验 live GPT、镜像身份及可恢复材料；实际 producer 排除、队列生命周期和 SID domain 不能由 DT 或空 holder 推断；认证仍 NOT REACHED |
| Data 位置与初始化 | 旧 persist 固定 PIX 的 mode-2 `hostStoreOpen` 恒拒及旧窗口 `[59491258,61588475)` 是历史候选；实际刷过的 disposable `6695da98…` 使用另一窗口，见下节。本次 holder 快照见上 | GPT 专用批准不覆盖 Data 内容；当前分类未执行。写门、持久性、失败恢复、全系统排他及将来写前重新确认仍缺；一次快照不是锁 |
| 面板、背光、DSI/DSC | `recovery/display-input.txt` 有 connector 状态和 1440×3200 模式；观察第 51–61 行有双 DSI 静态拓扑，default-panel 并非选中面板 | 实际面板及其 DSC、链路/命令时序、背光传输/供电需核源和已运行绑定或正常 Android 测量；不得照搬其他板值。XNU 官方 `display.md:30–56` 要求已知画面、像素/stride/大小/缓存、交换及 IOSurface 生命周期通知、请求刷新率与实测帧时序；现有传输计数不达验收 |
| 输入、中断与电源 | 观察第 59、79 行：fts input7 driver 和 `of_node` 均指向 SPI fts；静态 IRQ/reset 引用可用；Goodix 节点 disabled，input2 不能当物理绑定 | 坐标、方向、多点、事件、IRQ 行为及 reset/regulator 实际顺序需运行驱动和用户交互；不主动开启设备 |
| USB | 观察第 61 行静态 dwc3、PHY/SMMU；recovery UDC `configured` | XNU/UEFI role、供电、host/gadget 与传输可靠性另证，不能以 recovery 状态替代 |
| SMP/GIC/timer | `porting.toml` CPU 区域、`recovery/cpuinfo.txt`、`interrupts.txt`；r34 boot CPU CNTFRQ 读回 19.2 MHz | recovery 8 CPU online 不证 XNU 次核启动、IPI、定时器或休眠恢复；仅 boot CPU 时间转换一致不证物理时钟精度 |
| GPU/DSP/IOMMU | `recovery/bindings.txt` 中 ADSP/CDSP 链接，KGSL core 未证；FDT 可供离线分析 | model/firmware、协议、SMMU 映射及所有权未证；先完成 CPU 显示验收，GPU 加速与 DSP deferred；禁止凭 DT SID 假定运行映射 |
| 外围 | FDT 与原 `status.tsv` 保留音频、Wi-Fi、蓝牙、传感器、相机、电池、热管理静态来源 | 尚未逐项离线解析或确认已绑定驱动；功能、固件、校准和功耗依赖需正常 Android 或 XNU 单独验证，不采标识、校准和个人信息 |
| 用户态 | `worktree-display-dsp/docs/nuwa-open-deltas-20261125.md` 是历史 seed 与其他项目规格差异，不是当前 Data 状态 | 当前 XNU 的 Data 持久挂载、服务 domain、可见 UI 与断电重启仍未证；不伪造迁移/认证状态，也不跨机复制资产 |

## DTBO 边界

观察第 77–78 行有 recovery bootconfig `dtbo_idx=44` 和同包参考 hash；前者不绑定当前实际分区内容，后者不是设备读回。既有明确批准只覆盖六 LU GPT 窗口，清单对 DTBO 分区内容要求单独批准；“核对能否按既有授权读取”不是该批准。未读取表头或 entry。若之后获明确的**限定 dtbo 槽、表头与选中 entry**只读授权，先核对活动槽、分区几何、格式与所有偏移长度上限，使用已验证的二进制安全通道、完整性与来源记录；选择字段仍不能单独证明该 entry 已应用。不得扩大为整分区镜像。

## 官方阶段和待完成工作

官方 8 步中已有配置和多轮构建证据不等于全部完成：1 输入仍有本矩阵缺口；2–4 检查锁定依赖和实际构建配置；5 固件/ADT 交接复核；6 显示、输入及 deferred 外设；7 现有原生 UFS root 与用户态推进但 Data 持久性和交互未闭合；8 最终记录、发布尚未验收。bring-up 7 阶段中，历史达到内核及根卷/launchd，不把阶段 6 所有官方检查与阶段 7 Data 挂载、持久交互宣布完成。阶段 1–4 的每个日志/哈希和内存交接细项须回查同一次载荷记录，不能由后续启动倒推完整通过。

## Data 分类：实际 disposable 与旧方案分开

实际刷过的 `vendor_boot_a` outer `6695da98…`（刷写记录见 `nuwa-recovery-root-20261126-observation.md`）对应 `worktree-ufs-owner-api-20261126` 的 `9dee6fe` disposable 实现，不能套用旧 persist/double-slot 或生产 v3 的分类合同。`package/nuwa-data-write/DualBankLogOverlay.h:9–17,240–288`：逻辑 seed 为 8 GiB（8,589,934,592 B），物理双 bank 窗口为 LU0 4096 B LBA `[57393401,61588475)`，共 17,183,023,104 B；不是旧窗口，也不是逻辑 seed 的大小。该内核为 resume-only，不自行创建或重置；格式 magic 为 `NUWAXSB3` / `NUWAXLOG`。

按该源码可回答的问题分层如下；所有对 userdata 的读取均不在本次授权，下面是离线判据而非已采证据：

- 两个 superblock 的内容可识别部分格式、校验封装和 seed 身份，并拒绝外来或损坏项；disposable 要求有效 SB0、空 SB1，SB0 的 generation/count/head 均为零。单凭 header 不能判定可恢复、全窗为空或数据归属。
- 校验 SB0 引用的两张 map 及整个 512 页 ring，可判断 map 校验和、计数和日志序列是否符合该实现；空 map、空 ring 与有效初始 anchor 可识别 fresh 元数据状态。非空日志仅靠元数据不能完成恢复验证：`replay` 还读取每个逻辑页最新日志引用的 bank 数据页并核对 CRC（`:123–200`），不读取所有旧版本或所有 bank 页。CRC 和 seed 绑定不是所有权证明，也不是持久性证明。
- 外部从 seed 初始化是另一个明确授权的一次性操作：方案生成 770 页 `prepare.bin`（双 anchor、两组 map、整个 ring 清零）和最后提交的 SB0；准备后及提交后各回读比对该 770 页。未引用的旧 bank 页无需为从 seed 初始化盲扫或清零；770 页全零只证明该元数据区域，不证明物理窗全零或内容归属。已有 fresh/resume 状态应保留；外来、受损或不明确状态须停止并明确处置。详见 `worktree-ufs-owner-api-20261126/docs/nuwa-disposable-data-20261126.md` 的 Fresh 和初始化范围。
- 若问题是证明**整个物理窗全零**，则需读取并检查全窗；若需要恢复旧内容，则需单独取得并验证全窗可恢复前像。两者不是从 seed 初始化的通用前提，且均不在本次授权。

不得把元数据读取当作当前授权；未来任何限定读取需明确范围和隐私方案。初始化还需单独写授权、live GPT、排他与失败处置；该 disposable 路径不提供已证实的 FUA/断电持久性。空 holder 快照不能替代这些条件。

## 离线 provider 解引用：此前明确列出的 16 个

逐一在 `host/live-restricted.dts` 按 `phandle` 属性匹配，以下是 FDT 内节点名，不是实时电压、频率、使能或 Linux 驱动身份：

| 引用 | 节点 |
|---|---|
| `0x37` / `0x38` / `0x4f` | `/soc/clock-controller@100000` / `/soc/apps_rsc@17a00000/drv@2/clock-controller` / `/soc/clock-controller@1fc0000` |
| `0x2bc` / `0x4c6` | `/soc/qcom,gdsc@177004` / `/soc/qcom,gdsc@19e000` |
| `0x2f6` / `0x2fb` / `0x2c` / `0x2d` | RPMh regulator 的 `pm-humu-l17` / `pm-v6d-l1` / `pm-v6e-l1` / `pm-v6e-l3` |
| `0x305` / `0x308` / `0x30a` | RPMh regulator 的 `pm-v6g-s4` / `pm-v6g-l1` / `pm-v6g-l3` |
| `0x79` / `0x3e` | `/soc/pinctrl@f000000` / `/soc/apps-smmu@15000000` |
| `0x667` / `0x672` | `/soc/qcom,mdss_mdp@ae00000` / 其 `qcom,mdss_dsi_vtdr6130_fhd_plus_cmd` 子节点 |

覆盖分母是观察第 55–60 行明确列出的 16 个**去重引用**，不是声称整棵 DT 所有 phandle 均已解析。regulator 上游父链、clock ID、所有设备引用及有效电源时序尚未逐节点解析；影响是不能据此实施初始化。外围新增仅离线确认 DTS 存在 `qcom,kalama-adsp-pas`、`qcom,kalama-cdsp-pas`、`qcom,battery-charger`、`qcom,camera-flash`、`qcom,thermal-pause` 和 `xiaomi-touch`；这些 compatible 不是完整外围枚举或运行绑定。音频、Wi-Fi、蓝牙、传感器、相机与电池各自的完整 phandle 链仍需按选中的驱动逐项离线解析，缺链的影响是该项不可初始化；正常 Android 或 XNU 才能验证功能。

## 页面与设备条目的覆盖清单

官方基座固定 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`；`git ls-files docs/zh/porting docs/zh/drivers` 得 **69 页 = porting 24 + drivers 45**。本节是名称到相关性/证据的索引，不声称逐页完成接口或设备验证：

- porting 24：`index, steps, bring-up, device-repository, device-tree, drivers, dual-system-partition, log-capture, migration, packaging, records, soc-support, sm8550, uefi-firmware` 对应上文官方阶段、板级与固件及 GPT 行；`platform, ufs, display, input, gpu, gpu-diagnostics, network, power, baseband` 对应各硬件行；`arm64e` 不适用于当前 20H392 arm64 目标。
- drivers 45：`overview, repositories, kexts, device-tree-matching, uefi-drivers, xnu-drivers, xnu-prelink, darwin-boot` 对应构建、ABI 和固件；`arm-cpu, arm-dt-platform, arm-smmu4k, sm8550-platform` 对应 CPU/内存/交接；`sheng-ufs, ram-block, verified-root, community-unixnu-nativeramblock, community-unixnu-nativeufs, community-native-ufs-alioth, community-native-ufs-myron` 对应 UFS/Data，社区实现仅作比较而非已选；`gop-framebuffer, community-unixnu-nativemobiledisplay` 对应显示；`qcom-geni-spi, sheng-hid-input, sheng-novatek-touch, community-nativefocaltechtouch` 对应输入且不能假定具体芯片兼容；`adreno-firmware, adreno-metal, adreno-pm4, adreno740, air-nir, community-adreno830, community-native-adreno-fuxi, community-native-adreno-myron` 对应 GPU，型号和 ABI 未证；`ath12k-wifi, qca-bluetooth, qcom-baseband` 对应 deferred 网络/蜂窝；`apple-key-store-state, software-aes, sheng-preflight` 对应 OS 服务和安全绕行；`community-native-dwc3` 对应 USB；`arm-virt-platform, virtio-mmio-block, virtio-mmio-console, community-native-emmc, community-native-msdc` 为其他平台/总线参考，不作为本机实现。
- 设备 `porting.toml` **14/14 area**：configuration、firmware、cpu、memory、storage、display、input、gpu、network、audio、power、packaging、diagnostics、cellular 均 `planned`，分别映射上述阶段、矩阵各行及本节外围条目；cellular 记录有 `QcomBaseband` 不等于已启用或已验证。`board.toml` 显式选择 5 个：ArmDTPlatform、ArmCpu、XnuPrelink、DarwinBoot、GopFramebuffer；仅选择不保证归档链接或运行。构建归档、候选分支和设备历史运行版本必须分开。
- `README.md:3–25` 以历史 root/launchd 和 r34 为快照；显示分支的后续服务/传输观察与 `worktree-display-dsp/AGENTS.md` 不应被旧“显示服务未接”句覆盖。`README.md:34–69` 明示历史或含旧授权，不能作为当前 live、写授权或未写 userdata 的证据；`porting.toml` 各区域的旧 `limits/next_action` 也需按具体日期对照最新 observation，而非机械视为当前。

本次追加未访问设备；原采集与新 holder 索引保留不变。外围完整 provider 语义与所有官方页面的逐项细则尚未逐一人工核验，上述 69 项是分类映射而非逐页实质审核；独立 verifier 尚未重跑。建议 verifier 复算两份 `SHA256SUMS` 并复核来源，不需连接设备。
