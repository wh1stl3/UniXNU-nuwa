# nuwa 驱动指南逐页证据索引（2026-11-26）

状态：仅主机静态阅读 / self-checked；本次没有访问设备。指南源为本机 `D:/Code/PortingiOS/UniXNU`，HEAD `693f5d9cae8a408dd18b39f3f9fdc4228c934241`，下表行号均相对该 revision 的 `docs/zh/drivers/`。45 页逐一列出；指南中的 sheng、iOS 27 或其他设备结果不是 nuwa 结果，其地址、配置和 ABI 不可照搬。

**阶段标记**：`R` = 在已确认唯一 nuwa 的 recovery ADB 窗口中，只读现有节点可能补采；`A` = 必须正常 Android 运行态才可观察其运行行为；`X` = 必须 UEFI 或 XNU 对应运行态/最终验收；`H` = 主机可分析；`N` = 当前目标不适用或推迟，不等于设备没有该硬件。R 不表示本次访问过设备，也不保证节点/权限存在；先核对设备型号、状态和允许的采集范围，不执行初始化或写操作。R/A 的数据不能代替 XNU 验收。

## 现有证据锚点

- `docs/nuwa-recovery-readonly-20261126-observation.md:25–47,49–84`：历史 recovery 六 LU 主备 GPT、FDT、DRM、CPU、USB、SPI 触控关联；为刷后快照、self-checked。受限原始材料在 `out/20261126-recovery-readonly/`，不得上传。FDT 声明不等于运行所有权；面板身份、framebuffer 几何和 GPU 固件身份未证。
- `docs/nuwa-ufs-info-20261125.md:7–15,54–92`：较早 GPT、LUN、OSS 和 live DT；其主备 GPT 缺口已由上条较新记录补采，不能把旧快照当当前数据。`docs/nuwa-launchd-reached-20261115.md:12–38`：主控转述真实 UFS 根卷及 initproc 进入用户态，非持久交互/认证验收。
- `../worktree-display-dsp/docs/nuwa-display-acceptance-20261125.md:7–16,26–32`：显示仅传输冒烟；需要已知图像、交换和通知/IOSurface 生命周期闭环及实测帧时序。`../worktree-display-dsp/docs/nuwa-hid-touch-identity-20261123.md:8–23`：HID stand-in 不产生触控报告，不能当输入验收。
- `docs/nuwa-r34-page-evidence-20261120.md`：boot CPU 时基观测；`../worktree-display-dsp/docs/nuwa-ufs-reinit-20261125.md` 和 `../worktree-display-dsp/docs/nuwa-ufs-desc-20261125.md`：UFS 接管与描述符仍有缺口。所有路径为工作区相对位置，保留各原记录的验证等级。

## 逐页阅读结果

| 指南页及行 | 对 nuwa 的接口、需观察量与已有证据 / 阶段 |
|---|---|
| `adreno-firmware.md:3–17` | GMU 固件加载与 HFI；需核固定固件来源/hash、板级投票与启动检查点。现有 recovery GPU 固件身份未核（锚点 1）；H 离线盘点，R 仅读现有导出，X 验启动，N 主线显示前推迟。 |
| `adreno-metal.md:3–19,30–46` | `MTLAddDevice`、command buffer 完成回调和队列容量；需像素、资源回收、回调、并发帧间隔；示例针对 iOS 27，非 iOS 16 合同。锚点 2 显示门未闭；H 可查目标 ABI，X 验渲染；N GPU 后置。 |
| `adreno-pm4.md:3–17` | PM4 编码与 Adreno740 提交匹配；需包解析、提交与 fence 的对应证据。现无 nuwa 运行结果；H 查源码/测试，X 验硬件执行，N 后置。 |
| `adreno740.md:3–22,24–38` | A740 内核接口、4K SMMU、队列、ring/fence；需 GMU/CP 启动、提交完成、像素及并发帧间隔。锚点 1 GPU model/frequency 未输出；R 可读现有节点、A 才能采正常 Android GPU 运行态、X 验驱动；N 后置。 |
| `air-nir.md:3–17` | 离线 AIR→NIR→IR3，不是运行时 metal2vulkan；需输入版本、编译输出及错误。无 nuwa 专项结果；H 可查，X 仍需实际 shader/像素；N 当前后置。 |
| `apple-key-store-state.md:5–11` | AppleKeyStore selector/状态回调、`native_aks_device_id` 软件封装；需目标 ABI、解锁/状态及 keychain 行为；不支持设备锁定且不是硬件数据保护。锚点 2 认证 NOT REACHED；H 查接口，X 验消费者，不采设备标识/密钥。 |
| `arm-cpu.md:5–17` | CPU、GICv3、通用定时器和 PSCI；需 CPU 发布、计时读数、中断路由及次核行为。锚点 1 recovery online 0–7，锚点 3 仅 boot CPU 时基；R 可读已有拓扑，X 验 XNU 中断及 SMP。 |
| `arm-dt-platform.md:5–17` | 从 ADT 发布 CPU 与 `arm-io` nub，依赖 `/cpus`、`/arm-io`、`/defaults`、`/options` 和 NVRAM proxy；需节点、属性类型、实际 provider 发布。锚点 1 是 recovery FDT 非 XNU ADT；H 对比生成物，X 看注册。 |
| `arm-smmu4k.md:5–19` | 4K stage-1/2 表、批量映射/解除、TLB 同步及 context/stream 所有权；需实际映射、故障、域和旧 owner 排除。锚点 1 的 UFS SID 仅 DT 声明；H 查合同，X 验 ownership/DMA；不得用 R 值当接管证明。 |
| `arm-virt-platform.md:3–15` | QEMU virt 平台设备发布；nuwa 是物理 SM8550，N 不作为硬件实现，H 可用 fixture 验通用逻辑；现无 nuwa 对应运行证据。 |
| `ath12k-wifi.md:3–14,34–58,68–88` | `nw_abi.h`/`org.unixnu.wifi.control`，MHI/QRTR/QMI、PCIe/MSI/DMA/固件；需扫描、关联、DHCP、数据、断线、固件身份及性能。锚点 1 外围专项待盘；R 可只读已导出拓扑、A/X 分别验各自网络栈；N 交互前推迟，sheng 结果非 nuwa。 |
| `community-adreno830.md:3–11` | SM8750 A830/GMU/CP，非 nuwa A740；其桌面结果仅另一设备，N 不适用；H 可比较结构，不能复制寄存器。无 nuwa 专项结果。 |
| `community-native-adreno-fuxi.md:3–11` | fuxi 同 SM8550 分支但页面无实机结果；H 可比较提交及接口，不能推断 nuwa 板值；X 仍需目标设备像素/fence；N GPU 后置。 |
| `community-native-adreno-myron.md:3–11` | SM8850 A8XX 表和线程选择，N 不适用于 A740；H 仅作架构参考，无 nuwa 证据。 |
| `community-native-dwc3.md:3–11` | nabu DWC3 DRD；锚点 1 已有 nuwa recovery `dwc3` gadget configured，不能推出 XNU 驱动可用。R 可只读 role/绑定，A/X 分别验证对应栈；不得套 nabu 板配置。 |
| `community-native-emmc.md:3–11` | merlinx eMMC 块驱动；nuwa 主线是 UFS，N 不适用，锚点 2 为原生 UFS 根卷；不能把另一设备存储结果迁移。 |
| `community-native-msdc.md:3–11` | MT8167 MSDC/eMMC，页面仅编译未启动；nuwa UFS，N 不适用；无 nuwa 对应数据。 |
| `community-native-ufs-alioth.md:3–11` | alioth UFS 控制器/根读取分支无真机结果；H 可比较接口，锚点 2 为 nuwa 原生根卷，X 仍验本机持久读写/冷启动；板级不通用。 |
| `community-native-ufs-myron.md:3–11` | myron UFS 分支无真机结果；H 可比较根读取结构；锚点 3 接管未闭，X 验目标设备，不复制配置。 |
| `community-nativefocaltechtouch.md:3–11` | FT8203 + GENI SPI；另一平板点击/滑动有效，不能认定 nuwa 控制器。锚点 1 的 input7 与 `fts@0` 已关联；R 可补输入属性，X 须验坐标/事件。 |
| `community-unixnu-nativemobiledisplay.md:3–11` | CPU framebuffer 复制及呈现、无 vblank 时定时器示例；需实际像素和显示时序，不能把 timer 当硬件 vblank。锚点 2 显示未验收；H 参考，X 验 nuwa。 |
| `community-unixnu-nativeramblock.md:3–11` | RAM Data 与可选持久 overlay；N 内存根不能满足 nuwa 真实 UFS 持久根目标；锚点 2 已是无 ramdisk 的 UFS 根。X 如使用 overlay 仍须断电后验证。 |
| `community-unixnu-nativeufs.md:3–11` | SM7325 UFS/SMMU、固件到 XNU 交接仍需实机；H 比较控制器选择；锚点 3 的 nuwa owner 问题不能由该页解决，X 验 nuwa。 |
| `darwin-boot.md:3–8,16–22` | `UNIXNU_LOADER_PROTOCOL` 交付 kernel/ADT/trust cache/ramdisk；需 loader 接受、实际交接和信任内容，`MH_FILESET` 不支持是本页范围。锚点 2 trust cache 空、认证未达；H 核产物，X 验交接，R 不能替代。 |
| `device-tree-matching.md:7–37,79–108,143–151` | `IOClass`、`IOProviderClass`、`IONameMatch`、`IOResourceMatch`；核 format 2 `reg` 宽度、compatible、provider 和 probe 顺序。锚点 1 有 UFS FDT，H 对比生成 ADT/personality，X 核实际匹配；FDT 不证明 nub 发布。 |
| `gop-framebuffer.md:5–11,23–25` | `PE_current_console`、MobileFramebuffer ABI、交换 fence 及取消；需 framebuffer 格式/stride/尺寸、真实 surface、完成通知与显示时序。锚点 2 未闭；R 只能尝试已导出几何，X 实拍及生命周期验收。 |
| `kexts.md:3–13,91–107,125–127,150–158` | kext 暂存与 loader 注入不同；发布 DarwinBoot 拒绝暂存 kext，需 revision 2 loader、匹配 ABI、签名及 trust cache。锚点 2 信任未达；H 验产物/loader 合同，X 验加载，不能仅凭 staging 声称运行。 |
| `overview.md:5–19,35–60` | UEFI、内置 XNU、kext 三层；personality、`provider->getProperty(\"reg\")`；需分别记录源、构建和设备行为。锚点 2/3 可定位现有服务和缺口；H 校配方，X 验发布，R 不代表 XNU。 |
| `qca-bluetooth.md:17–44,71–93` | H4/IBS、`kern.qbt_boot`/`kern.qbt_power_on`/`kern.qbt_firmware`，需 UART、时钟、电源、固件及配对/数据；sheng 数值和 iPadOS 27 栈不可直接用于 nuwa。锚点 1 外围待盘；R 可查现有导出，A/X 各验运行态；N 推迟。 |
| `qcom-baseband.md:3–11` | QMUX/QRTR、QMI、SAHARA、AppleBaseband 与 IPA；需 modem 资源及注册/数据行为。示例是 SC7180，非 nuwa 证明；锚点 1 外围待盘，H 静态盘点，A/X 对应运行验收；N 交互前推迟，不采标识。 |
| `qcom-geni-spi.md:5–13` | GENI SPI 寄存器访问与平台回调；需控制器资源、时钟、引脚、协议和目标设备绑定。锚点 1 recovery input7→SPI fts；R 只读绑定/参数，X 验 SPI 与事件，不能以 sheng 回调推定适配。 |
| `ram-block.md:5–9` | RAM 块设备及 `native_ufs_store` 可选持久回调；需实际后端、断电数据保留。锚点 2 根非 RAM；N 不代替真实 UFS 根，X 验 Data 持久性。 |
| `repositories.md:3–37,39–56` | 官方组件仓与社区设备仓索引；需核实际源码 commit、许可、设备 ABI，目录存在不等于已接入。H 可与本机 pins 比对；锚点 2/3 为实际 nuwa 证据，X 验实际运行。 |
| `sheng-hid-input.md:5–9,21` | `IOHIDFamily 2031.120.4` ABI 与板级按键/触控状态；nuwa iOS 16 必须核所选 donor ABI。锚点 3 stand-in 无事件；R 可查 input 能力，X 验真实 HID 报告及 UI 操作。 |
| `sheng-novatek-touch.md:5–16,29–39,62–73,91–102,120–137` | `nvt_bus.xfer/delay`、identify/firmware/frame、HID digitizer；需芯片身份、协议、坐标及中断→帧→HID 时序。锚点 1 是 `st,spi` fts，不证明 NT36532E；R 只读既有属性，A 可验 Android 事件，X 须真实触控验收，不套 Novatek 固件。 |
| `sheng-preflight.md:5–17` | UEFI 板级预检固件输入、内存图、启动入口；需目标板 recipe、输出及固件启动结果。H 查 nuwa 固件集成，X/UEFI 看运行结果；sheng 内存布局不适用。 |
| `sheng-ufs.md:5–16,22–28` | SM8550 UFS 控制器、命令队列、SMMU、`CONFIG_XNU_NATIVE_UFS`；需时钟/PHY、domain/ownership、读写与根卷。锚点 1/2/3 分别是资源声明、历史根、接管缺口；R 可补非侵入导出，X 验冷启动及持久性。 |
| `sm8550-platform.md:5–18,29–39` | GMU、GPU SMMU、RPMh 资源数据库；需固件、context、故障、投票以及 GPU 帧结果。锚点 1 GPU 运行身份未核；H 查本机 common pin，R 查已有导出，X 验 GPU；N 后置。 |
| `software-aes.md:5–9` | `IOAESAccelerator` ABI、软件 AES-CBC、所选 IOCryptoAcceleratorFamily；需 ABI 和已知向量、消费者实际结果。锚点 2 认证未达，不能由 AES 成功推定信任；H 查构建/向量，X 验消费者。 |
| `uefi-drivers.md:3–10,114–132,162–187,198–208` | `[[driver]]` path/args/connect、`EFI_DRIVER_BINDING_PROTOCOL` 与 `InstallMultipleProtocolInterfaces`；需 load/start 状态、协议发布和绑定。H 核 DSC/FDF/配置，UEFI/X 验日志；R 不可证明固件阶段。 |
| `verified-root.md:5–17` | owner 签名根策略和 verified block archive；需策略、签名及真实验证结果。锚点 2 明示 root auth 绕过、认证 NOT REACHED；H 查输入和合同，X 验认证，不能把已挂根当通过。 |
| `virtio-mmio-block.md:5–9` | VirtIO 1.2 split queue 和 MMIO 块、可选 verified block；nuwa 物理 UFS 根，N 不适用生产目标，H 可用虚拟测试，X 虚拟结果不能代表 UFS。 |
| `virtio-mmio-console.md:3–7` | VirtIO MMIO console 的范围/IRQ；nuwa 未证该虚拟设备，N 当前不适用；H 可用 QEMU 测通用日志，不能视作 nuwa 硬件控制台。 |
| `xnu-drivers.md:5–13,157–203,228–247` | `probe/start/registerService/stop`、personality、`reg`、`IODMACommand`；需编译 ABI、匹配、发布及中断/DMA 行为。锚点 1 FDT 仅声明，锚点 2 显示未验收；H 看构建及 ADT，X 看服务/行为，DMA 所有权另审。 |
| `xnu-prelink.md:3–17,44–50,54–58` | 原始 kext 匹配与符号映射、`--fileset-map`、缺失映射与 `--skip-prelink`；需目标 donor hash、映射完整和实际 consumer。锚点 2 的 initproc 不证明所有 donor ABI；H 核版本/映射，X 验消费者；iOS 27 例子不等于 iOS 16 合同。 |

## 优先补证顺序

1. H：先从已存 FDT/采样与目标构建物核对显示 geometry、provider 和实际面板可否定位；缺失项保持未知。R 只在仍有已确认的 recovery 窗口时读现有节点；不能把 DRM mode 当实测 XNU 帧率。
2. X：按显示验收锚点先完成已知画面、服务身份、每次交换/通知及 surface 生命周期、实测帧时序，再考虑 GPU。触控需要真实事件与 UI 响应；stand-in 不够。
3. H + X：UFS 分别核旧 DMA 排除、ownership、介质描述符和持久 Data 设计，最终在授权的 XNU 冷启动场景验证；现有 GPT/根挂载不能代替这些证明。正常 Android、UEFI、XNU 不在历史 recovery 运行态中；本次没有确认当前设备状态。
