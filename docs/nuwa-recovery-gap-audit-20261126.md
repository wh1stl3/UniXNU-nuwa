# recovery 后续适配缺口核对（2026-11-26）

状态 self-checked；这是有界初查，不是全量复核完成或写入许可。原采集与限制见 [观察](nuwa-recovery-readonly-20261126-observation.md)，采前清单为 `99e4159`，二进制安全修正为 `d947c71`，后续拓扑为 `5987519`。原始材料与索引仅在 `out/20261126-recovery-readonly/`；原 `status.tsv` / `failures.tsv` 是采集时快照，观察第 71 节的后续选项比它更新。

## 新增：Data 排他快照

唯一 nuwa recovery、product nuwa / hardware qcom、已有 root 下只读 sysfs holder 链接和 userdata by-name：`userdata -> /dev/block/sda32`；`sda32/holders` 为空，`sda31/holders` 有 dm-0..7。该瞬时 Linux holder 列表不证明无人打开块设备、所有 mount namespace 均无引用、XNU 写入排他或 DMA ownership。原 mountinfo 显示本 recovery namespace 无 `/data`，`/metadata` 已是 rw；这也不能证明全系统排他。

新证据 `out/20261126-recovery-readonly/gap-audit-20261126/{holders.txt,stderr.txt,status.tsv,SHA256SUMS}`，远端退出 0，2026-11-26 10:34:47 UTC；`holders.txt` SHA256 `3f817f0c67a60af3a916654657f99b53eae11801858b4d77d3482815c7719b92`。新索引逐项复算成功。未读 userdata 块、文件、密钥、寄存器或物理内存；未挂载、写设备或重启。

## 对照矩阵

| 功能 | 现有证据 / 本次新增 | 仍缺 |
|---|---|---|
| 板级与固件 | 官方 `steps.md` 1–5；`porting.toml` 固定 SM8550 feed 和 iOS 16 profile，`docs/step5-firmware.md` 有 UEFI/menu 历史观测；FDT 在 `recovery/fdt.bin` | 固件 GOP 与 XNU 交接的 framebuffer 范围、保留内存实际所有权和当前载荷关联需对应阶段；Linux DT 不证固件内存释放 |
| 分区、启动、UFS | `recovery/gpt-v2/report.json` 六 LU 主备及条目 CRC、范围和 by-name 对照；原厂 A 备份仅历史记录。`recovery/bindings.txt` 和 FDT 有 host/PHY/SMMU 拓扑 | 后续写前重验 live GPT、镜像身份及可恢复材料；实际 producer 排除、队列生命周期和 SID domain 不能由 DT 或空 holder 推断；认证仍 NOT REACHED |
| Data 位置与初始化 | `worktree-display-dsp/docs/nuwa-data-persist-fix-20261125.md` 的固定 PIX：mode-2 `hostStoreOpen` 恒拒；候选 Data 半开区间 `[59491258,61588475)` 以 4096 B LBA 计，处于上述 userdata GPT 内且与记录的 root 镜像不重叠；本次 holder 快照见上 | 当前 Data 窗口元数据是否存在、版本与有效性未证；禁止读 userdata 内容，现有 GPT 专用批准并未覆盖窗口读取。缺经审计的仅返回必要元数据且不会触及用户内容的有界方案及其明确授权，不能声称可安全初始化。写门、持久性、失败恢复、全系统排他及将来写前重新确认仍缺；一次快照不是锁 |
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

**剩余工作：**尚未逐一对照全部官方驱动页面、README 每个状态与外围 DT phandle，也未完成 Data 元数据只读方法的代码审计；本记录不能代替用户要求的全量复核。独立 verifier 尚未重跑；建议复算原 `SHA256SUMS` 和新目录 `SHA256SUMS`，再复核 holder 输出及上述来源，不需设备连接。
