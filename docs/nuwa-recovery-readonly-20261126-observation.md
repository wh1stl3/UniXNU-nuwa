# nuwa recovery 只读采集（2026-11-26）

状态：self-checked，六 LU 主备 GPT 已校验，live FDT 已复验，剩余缺口已逐项登记；独立 verifier 尚未复核。受限原始材料在本机忽略目录 `out/20261126-recovery-readonly/`，不入 Git；其中 `SHA256SUMS`、`status.tsv` 和 `failures.tsv` 记录实际产物与缺口。原始文本、FDT 和启动参数未作公开脱敏，不得上传。

## 基础采集（历史）

- 采前 adb 列举唯一 recovery nuwa；指定设备复核 product `nuwa`、hardware `qcom`，已有 `uid=0`。slot `_a`，verified boot state `orange`，内核 `5.15.215-KylinKernel-260925-Release`。本轮没有重启、切槽、挂载、写分区或读用户文件。
- 当前 recovery mountinfo 的 `/` 是 rw rootfs；`/metadata` 是已挂载的 rw f2fs `/dev/block/sda17`；该命名空间中未见 `/data` 挂载。`/etc/fstab` 的 `/data` 项是配置而非挂载证据。此观察不代表 XNU 根卷或正常 Android 状态。
- sysfs 有 sda–sdf，逻辑块大小均 4096 B；sysfs size 以 512 B 为单位分别为 494804992、40960、40960、65536、4710400、65536。KIOXIA SCSI 设备可见；这些不是当前 GPT 有效性证明。
- 主备 GPT 未读取：清单第 101 行要求具体采集器预先批准及主机验证，当前未满足；不能以历史 GPT 或 XNU 画面替代。DTBO 和分区原像未采，整分区须另行批准；禁止读取 userdata 原像。所有本轮状态均为刷后状态，不称刷前备份。
- FDT 当前原件 SHA256 `febcc784a5d9abca32cf383970c5f72b35f80c45d9d933f8a037329864757571`；magic 和声明长度与文件长度一致，尚未解码验证节点。命令行原始材料受限，尚无审过的脱敏输出。DTBO 选择、供电/时钟/PHY/SMMU 与外围拓扑未完成提取。
- recovery DRM 的 DSI connector 报告 connected/enabled，列出 1440×3200 的 60/120 等模式；不是 XNU 显示验收或实测帧时间。CPU online/possible 均为 0–7，clocksource 为 `arch_sys_counter`；USB gadget state `configured`。不据此推断 XNU、UEFI 或 DMA 所有权。
- 模板循环不报告每个缺失属性的退出状态；细项尚待审计，不能将整份非空输出解释为所有属性已采齐。Android、UEFI 和 XNU 当前运行态不可由本轮 recovery 重建；完整 manifest 逐子项结账、FDT 解码与脱敏尚未完成。

先前 root 观察及写入事件来源见 [root 观察](nuwa-recovery-root-20261126-observation.md)。本轮可继续离线解析已保存 FDT 与受限文本；GPT 须先解决清单的采集器审批和主机验证，之后才可在另一次只读执行中补齐。

## 后续只读尝试

用户随后明确批准限定六个普通块设备的 GPT 采集。主机采集器及合成测试保存在隔离目录 `host/`；采集器 SHA256 `01a66bfa935d49ba7ecfc917c878d80420ea7a7d47c1314dd06e39c7c7e56c79`。六组自检覆盖有效表、头/条目 CRC、长度、越界、过大、重叠、互指不一致及短读；self-checked，非独立 verifier。

重新确认唯一 nuwa recovery 和 root 后，六个 LU 均在首个 LBA1 读取触发第一版 `host/gpt-collector.py:104` 的 `short read`。其条件是 `len(data) != 4096`，并不是已实测 `<4096`；历史六次实际长度未记录。每个 LU 随即停止，未接受任何 GPT 头、未读备头或条目。同轮几何与分项结果保存在 `recovery/gpt/report.json`，第一版脚本原件在 `host/gpt-collector-v1.py`。

离线 `dtc` 已生成受限 DTS，但产生校验警告；`fdtget` 的 `/chosen` 子节点枚举另报 `Unknown tag`，因此完整 DT 拓扑、overlay 选择及逐项清单结账仍未完成。原始 DTS 含敏感内容，不入 Git；不能据此声称全部解析完成。索引复算 18 项匹配，self-checked。

## 修正传输并补采（2026-11-26 10:22 UTC）

- **原因是旧 ADB 通道污染二进制，不是六个 LU 都读不到。** 旧命令用 Windows `adb.exe exec-out dd if=/dev/block/<LU> bs=4096 skip=1 count=1`；词均为固定安全字面量，节点和 `dd` 参数无 quoting 问题。主机 Python 字节管道自检保留了 4096 B 和独立 stderr，也保留了 NUL、CRLF 和退出 23。实机合成探针在 Windows `exec-out` 得 `rc=0`、stdout `610d0a6200646961676e6f73746963`（末尾 `diagnostic`）、stderr 空，实际远程请求退出 23。Windows `shell -T` 虽保留退出 23 和 stderr，却把探针 `610d0a6200` 改为 `610d0d0a6200`，不适合裸二进制。使用同一 Windows ADB server、WSL 原生 Linux ADB 37.0.1、显式 `shell -T -n`（`shell_v2`）后，探针恰得 `610d0a6200`、退出 23、独立 stderr `diagnostic`。
- recovery `/system/bin/dd -> toybox`，版本 `0.8.4-android`；帮助确认 `bs`、`skip` 和 `count` 的块单位。`/dev/block/sda` 为可读块节点 `8:0`，与 sysfs 一致，size `494804992`（512 B 单位），逻辑块 4096 B。经新通道单读 sda LBA1：stdout **4096 B**，远程 **0**，stderr `1+0 records in\n1+0 records out\n4096 bytes (4.0 K) copied, 0.000295 s, 13 M/s`；`EFI PART` 与头 CRC 正确，SHA256 `5da0934e38031178980c684e86c495f7f838f675e03963461ea169284726a16c`。同样 `dd` 参数改读合成源 `/dev/zero` 证实旧通道得 **4173 B / rc 0 / stderr 空**，其多出的 77 B 正是 `dd` 统计；新通道为 **4096 B / rc 0 / 独立统计 stderr**。没有用旧通道重读磁盘。
- [采集器](../scripts/collect-nuwa-recovery-storage.py)（本仓 `142946d` 上的当轮补丁，执行文件 SHA256 `fe048ef0dde78d76642d71b679f418c1a5c860cd6de10ca13c51b94b727f2f5b`）只读原固定 `sda`–`sdf`，六节点号与对应 sysfs、原确认容量及 4096 B 几何相符，排除 RPMB。仅访问 LBA1、末 LBA 及两份有效且互指的 GPT 头限定的条目窗口（单份最大 1 MiB）。只有单页诊断通过后才运行完整采集；总计 24 次 `dd`，各远程 rc 0：22 次 4096 B、2 次 12288 B，共 114688 B。六组主备头/条目 CRC、互指、条目一致、可用范围和不重叠均通过；sda 主头再次 SHA256 与诊断一致。报告 `recovery/gpt-v2/report.json` SHA256 `71010cb4dc5be36b8fffcde6088be0c19aa99bbb0eef504a12827b1acbba49e8`，含每次读取的字节数、退出和独立 stderr。

| LU | 4096 B LBA 数 | 有效条目数 | 每份条目窗口 |
|---|---:|---:|---:|
| sda | 61850624 | 32 | 4096 B |
| sdb | 5120 | 5 | 4096 B |
| sdc | 5120 | 5 | 4096 B |
| sdd | 8192 | 5 | 4096 B |
| sde | 588800 | 76 | 12288 B |
| sdf | 8192 | 6 | 4096 B |

129 个 GPT 名称与现有 sda–sdf `by-name` 的目标磁盘和分区索引逐项匹配。`sda` 的 super 为 `751680..3110975`、userdata 为 `3110976..61850618`，**只核对条目，没有读内容**。`boot/vendor_boot/init_boot/recovery/dtbo/vbmeta` 两槽均在 `sde`，分区范围及 GPT 属性留在受限报告；活动槽 `_a` 源于 recovery 属性，不由 GPT 位推断。结果是刷后元数据快照，不是刷前备份或未来写入许可。

### FDT 与清单结账

- 经同一安全通道从唯一 `/sys/firmware/fdt` 有界读取（1 MiB + 1 上限，以便识别超限）：rc 0，stderr 空，magic `0xd00dfeed`，v17，声明 `totalsize=938828`，实际 **938828 B**，与 `recovery/fdt.bin` 逐字节相等，SHA256 不变；未另存第二份。离线 libfdt `fdt_check_full=0`；libfdt 子节点 API 枚举 `/soc` 509、`/reserved-memory` 65、`/cpus` 9、`/chosen` 0。`/chosen` 有合法 `FDT_NOP`（首个结构偏移 760），`fdtget -l` 在该节点报 `Unknown tag`，不是传输损坏；保留 dtc 语义告警，不据此判定 overlay。
- DT 中核到 UFS host 的 `reg`、`interrupts`、`iommus`、`dma-coherent`、clock/reset、PHY 和电源引用；host、PHY、apps-smmu 另有 recovery 绑定路径。显示仅有 DRM 模式/状态及 DSI 静态源，未见 framebuffer geometry/bpp；八个 input 名称中七个有驱动链接，`input2` 缺链接，input `of_node` 未证。KGSL core 未见有效绑定链接、model/frequency 未输出；ADSP/CDSP 有绑定，固件身份未核。CPU 0–7 与时基源、IRQ/iomem、UDC 及其 `configured` 状态有记录；八个 dm 块设备可见，未读动态分区 extent。没有把已有 mountinfo 当作本轮挂载。
- 缺项逐项列在 `status.tsv` / `failures.tsv`：原像及 DTBO 需单独授权；overlay 选择、完整 provider/phandle/IRQ/power/PHY/ICE 拓扑、GPU/DSP 固件身份、输入关联与外围分类仍未提取。音频、Wi‑Fi、蓝牙、传感器、相机、电池、电源/热管理逐组保留为静态来源可用、专项盘点待做。Android/UEFI/XNU 不是当前运行阶段，无其运行态资料。保留历史原厂 boot A 备份记录引用，但未重哈希历史镜像。共 45 个 `captured`、4 个 `unavailable`、20 个 `deferred`、1 个 `reused`；结账不等于补采全部内容。
- 主机 `python3 -B scripts/test-collect-nuwa-recovery-storage.py` 8 项通过，覆盖收发二进制、非零退出、诊断脱敏、长度、GPT 边界/CRC 及 FDT 长度；离线重解析 24 个 GPT 文件并复算 `SHA256SUMS` 43 项。独立 verifier 可离线复跑该测试和 `sha256sum -c SHA256SUMS`，再按报告重解析主备，不需要连接设备。采集前后同一唯一 nuwa 登记为 root recovery；未读取分区内容或密钥，未挂载、写入、切槽或重启。

## 离线拓扑与剩余清单（2026-11-26）

状态 self-checked；本节仅复用上述 recovery 采样，未再访问设备。重算 `recovery/fdt.bin` 为 938828 B、SHA256 `febcc784a5d9abca32cf383970c5f72b35f80c45d9d933f8a037329864757571`；以下具体 DT 值核对受限 `host/live-restricted.dts`，源自该 FDT 的离线 dtc 输出，保留先前语义告警。phandle 只在此 FDT 内有意义，寄存器范围和 IRQ 是**声明，不是寄存器读数**。

| 项 | 可得证据 | 尚缺及原因 |
|---|---|---|
| UFS / ICE | `/soc/ufshc@1d84000` 的 `qcom,ufshc`，`ufs_mem` 0x1d84000/0x3000、`ufs_ice` 0x1d88000/0x8000、`ufs_ice_hwkm` 0x1d90000/0x9000；IRQ cells `<0 0x109 4>`；PHY 引用 `/soc/ufsphy_mem@1d80000`，`qcom,ufs-phy-qmp-v4-kalama`，两方向各两 lane 的声明。host 和 PHY 的 recovery driver 链接见原采集。shared-ice 指向 `shared_ice`，其中 alg2 为 `ok`。 | ICE 实际状态、密钥、队列和 DMA ownership 未采且不在范围；声明不证明硬件可用。 |
| 时钟 / 供电 / reset | host 的 9 个 clock 名包括 core、bus、iface、unipro、ice、ref 和 lane sync；其中多数引用 phandle `0x37`，PHY 另引用 `0x38`、`0x4f`；host reset `<0x37 0x18>`，PHY reset `<0x55 0>` 指向 host。host 供电分别为 vdd-hba `0x2bc`、vcc `0x2f6`、vccq `0x308`、vddp-ref-clk `0x30a`、vccq-parent `0x305`；PHY 供电为 vdda-phy `0x2fb`、vdda-pll `0x2d`、vdd-phy-gdsc `0x4c6`、vdda-qref `0x2c`。 | 这里只列引用，未完成全部 regulator 父链和 clock ID 语义解析；运行电压、速率和 enable 状态未知，不读寄存器、不更改状态。 |
| IOMMU | UFS `iommus = <0x3e 0x60 0>` 指向 `/soc/apps-smmu@15000000`，compatible `qcom,qsmmu-v500`、`#iommu-cells = 2`；host 和 SMMU 均有 `dma-coherent` 声明。SMMU 子节点 `anoc_1_qtb@16f0000` 声明 stream-id-range `<0 0x400>`。 | `0x60 0` 是 DT specifier，不证明运行映射、domain、ownership 或可供 XNU 使用的配置；其他 provider 链未完整盘点。 |
| 显示 | primary `qcom,dsi-display` 引用 DSI ctrl0/1 `0xae94000`/`0xae96000`、PHY0/1 和 MDP `0xae00000`；secondary 标 `disabled`。其 default-panel phandle `0x672` 指向 `qcom,mdss_dsi_vtdr6130_fhd_plus_cmd`，仅为默认引用，不当作当前面板身份。另有候选面板 timing 声明 1440×3200、60/120 Hz。已保存的 recovery DRM 报 DSI connector connected/enabled 和 1440×3200 模式。 | 实际选中面板、framebuffer 格式/stride、实测帧时间和 XNU surface/交换闭环均未证；候选 timing 和 DRM mode 不证明实际刷新率。 |
| 触控 | `/soc` 中 `i2c@a90000` 标 `disabled`，其子节点声明 `goodix,gt9916`；同地址 `spi@a90000` 标 `ok`，子节点 `fts@0` compatible `st,spi`、IRQ parent `0x79`、cells `<0x19 0x2008>`、reset GPIO `<0x79 0x18 0>`。采样时 input7 名 `fts` 且 driver 链接指向 SPI `fts`；input2 名 `uinput-goodix`，未见 driver 链接。 | 保存的 input 输出未核 `of_node`，不能把 input7 与具体 DT 节点严格关联或把 input2 当作已绑定 Goodix 物理控制器；未采事件及实际坐标。 |
| 中断 | UFS `<0 0x109 4>`、SPI 控制器 `<0 0x165 4>`；DSI ctrl0/1 分别 `<4 0>`/`<5 0>`，显式 parent `0x667` 指向 MDP，不能直接当 GIC SPI。`0x79` 是触控 GPIO interrupt parent。 | 上述为原始 interrupt cells，不将其直接转换成 Linux IRQ 或声称已触发；完整 IRQ 域与有效绑定未逐项核对。 |
| USB | `/soc/ssusb@a600000` 为 `qcom,dwc-usb3-msm`，含 `snps,dwc3` 子节点；后者声明 SMMU `<0x3e 0x40 0>`、`dma-coherent`、IRQ `<0 0x85 4>`、两个 USB PHY 引用和 `dr_mode = otg`。已保存 recovery UDC 为 `a600000.dwc3`、driver `dwc3`，state `configured`。 | DT 的 OTG 不等于实际 role 全程状态；未采描述符、唯一标识或改变 gadget。 |

### 本会话未闭合项

- **DTBO 是两个独立项目**：采集时尚无选择证据；下节补得 bootconfig 选择字段及同包参考，不等于当前设备原像。GPT 仅证 `dtbo_a`/`dtbo_b` 分区条目；整分区原像须单独明确批准。
- **可离线继续但尚未完成**：完整 regulator/clock/reset/provider、reserved-memory、全部中断域与外围逐项关联；音频、Wi-Fi、蓝牙、传感器、相机、电池和热管理专项盘点。现有 FDT 能提供声明，但现有绑定文本不覆盖所有类别，不能将未盘点写成不存在。
- **现有采样不可确定**：input `of_node`、选中面板、fb geometry/bpp、GPU model/frequency 和 GPU/DSP 固件身份；采集模板遗漏或节点未输出，不将空输出解释为硬件不存在。动态分区 extent 和当前启动镜像 hash 未采，不能由 GPT 名称推导。
- **本阶段不可获得**：正常 Android、UEFI、XNU 当前运行态，以及 UEFI/XNU 交接、UFS/SMMU ownership、XNU 显示验收；当前资料来自 recovery，禁止为补齐而重启或初始化。历史原厂 boot A 备份仍仅为既有记录引用，未重哈希，不能代表当前内容。
- 本次未重新采 GPT、未读任何整分区、用户文件、密钥或受保护区域；无设备写入、挂载/卸载、切槽、重启或初始化。既有 `status.tsv` / `failures.tsv` 是采集时快照，本节为离线细化，不把其历史计数改写为新采集。

## recovery 窗口最后只读补项

重新枚举 adb/fastboot，唯一匹配 nuwa 的设备处于 adb recovery；指定设备读取 product `nuwa`、hardware `qcom`、已有 root。`ro.bootmode` 返回 `unknown`，recovery 模式以 adb 枚举为准；不记录 serial。只读取现有 symlink 和 `/proc/bootconfig` 中匹配 `androidboot.dtbo...` 的选择字段，未导出完整 bootconfig。

| 子项 | 状态 | 结果 / 剩余边界 |
|---|---|---|
| DTBO 选择 | captured | `/proc/bootconfig` 可读，`androidboot.dtbo_idx = "44"`；这是当前 recovery 启动参数报告的索引，不独立证明 overlay 内容、来源分区或应用过程。 |
| .44 同包 DTBO 参考 | reused | `nuwa/out/nuwa44-recovery-original/dtbo.img`，16777216 B，主机重算 SHA256 `c5dd80b3846b725aabb3df5ba4cfc8c869af565235e4e29a4e7b8c7f5e0ca1fb`；为已提取的 .44 包参考，不是设备读回或设备当前分区原像，也未比对索引 44 的内容。 |
| input `of_node` | captured / unavailable | input7 的 `device/of_node` 链接指向 `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0`，与已采 `fts` driver 同属该 input；input0、1、3–6 亦有链接。input2 的 `device/of_node` 链接不存在，仍不能把 `uinput-goodix` 当作物理 Goodix 绑定。 |
| 实际面板 | unavailable | `card0-DSI-1/panel`、`device/panel`、`of_node` 和 `device/of_node` 均无现有链接；既有 DRM 状态不识别面板。DT 的 default-panel 及候选不能替代实际选择。未主动 bind 或唤醒。 |
| framebuffer / GPU / DSP | unavailable / deferred | framebuffer geometry/bpp、KGSL model/frequency 与 input2 driver 先前模板未输出，不重复采；GPU/DSP 固件身份仍未核，声明不能替代运行态。 |
| 其余 | deferred | 完整 provider/外围关联可继续离线；分区原像及动态 extent 未授权；Android、UEFI、XNU 不在当前运行阶段，不能用 recovery 代替。 |

本次补项无设备写入、卸载、整分区 dump、初始化、切槽或启动恢复操作。表中 captured 是本次有界命令输出的脱敏结论；原 `status.tsv` / `failures.tsv` 为先前采集快照，不覆盖历史；本表为后续子项状态。未作独立 verifier 复核。
