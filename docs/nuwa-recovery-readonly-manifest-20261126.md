# nuwa recovery 一次采集清单与只读执行方案（2026-11-26）

状态：这是采前方案；当轮 GPT/FDT 补采以[实测记录](nuwa-recovery-readonly-20261126-observation.md#修正传输并补采2026-11-26-1022-utc)及受限 `out/20261126-recovery-readonly/status.tsv` 为准，后续子项以[窗口最后只读补项](nuwa-recovery-readonly-20261126-observation.md#recovery-窗口最后只读补项)为准，self-checked。本文不是刷写、重启、切槽、挂载或驱动操作授权。只读采集也必须在当轮明确许可后执行。源目录均相对 `D:/Code/PortingiOS/nuwa`，官方指南相对 `D:/Code/PortingiOS/UniXNU`，本地官方 checkout `693f5d9cae8a408dd18b39f3f9fdc4228c934241`；参考 `docs/zh/porting/{steps,bring-up,device-tree,ufs,display,input,gpu,power,log-capture}.md`。无需联网或替换 pin。

## 标记与优先级

- P0：本次恢复机会优先，尤其任何未来分区操作前的状态和恢复材料；P1：适配必要静态拓扑与已运行绑定；P2：其他外围，只采当前可见非秘密元数据。
- R=历史可复用但非当前状态；S=同次刷新；I=只有当前 iOS/XNU 可见；E=需另行设计并授权的专门实验。每行注明用途、来源和阶段；不存在的来源记 `UNAVAILABLE`，不得用猜测补齐。
- **刷前**必须指明具体分区和具体哪一次写入：写入之后的 A 分区回读是该次刷后回读，绝不能称为该次刷前备份或原厂备份；即使它在未来另一次写入之前，也只能称未来那次写入前的当前状态。2026-11-15 `userdata` 前 8446279680 B 已写 iOS；旧 Android Data 已丢失，不建议恢复、不读取其内容。任何将覆盖当前 iOS 的操作之前，先明确要不要保存当前内容；本次禁止 dump userdata，不自动把它设为必备原像。
- Linux recovery 中运行的驱动状态不是正常 Android 状态，更不是 UEFI 或 XNU；DT 的描述、驱动绑定与硬件实际寄存器状态分别记录，不能互相替代。不得因一项缺失主动绑定驱动、启动服务或改硬件状态。

## 采集 manifest

所有源文件敏感级别默认 restricted：先保存在本机私有目录、检查和脱敏，只有审过的非秘密摘要才能入库。产物命名为 `<UTC>-<runid>/{recovery,android,uefi,xnu,host}/{item}.{txt,bin}`，同一时段附 provenance、成功/失败、字节数与 SHA256，未知值显式标识。序列号仅在执行进程内作为 `-s` 参数，不能出现在日志、文件名或报告；原始文本可能含序列号、GUID、MAC、路径、启动参数和地址，禁止未经审查上传。

| 级别 / 标记 | 项目与用途 | 只读来源 / 阶段、缺项与权限 |
|---|---|---|
| P0 S | 型号、模式、时间、版本、slot、锁状态与来源界线；关联全部证据 | recovery: `getprop ro.product.device`, `ro.boot.hardware`, `ro.boot.slot_suffix`, `uname -r`, `id`；fastboot 若已处该模式则 `getvar product/current-slot`；不可为采集切模式。私有记录产品值，序列号不落盘；slot 空则未知。 |
| P0 S/R | 主备 GPT、各 LUN 几何、分区映射及 A/B 属性，用于分区设计和未来门禁 | recovery `/sys/class/block/*/{size,queue/logical_block_size,ro}`、`/dev/block/by-name` 的名称与链接；主备 GPT 只读解析需要已验证、限定 LUN 和长度的工具及明确许可。无此工具即记 BLOCKED，不以旧主表代替 live/备表，也不输出未经审查的 GUID。注意 sysfs size 单位 512 B，GPT LBA 单位按逻辑块大小。 |
| P0 S/R | 启动/固件版本、boot、vendor_boot、init_boot、recovery、dtbo、vbmeta、A/B 状态和未来可恢复原像 | 先列分区名、容量、slot、当前镜像与已保留备份的来源及 hash；只对本次拟改变的非受保护分区，经单独明确批准、核实整分区大小且具可靠只读传输时采整分区，两次设备哈希+主机长度/hash 比较。当前无可用读回工具或权限即 BLOCKED，先报缺口再决策，不能以 fastboot flash 成功代替 readback；不要提取密钥或受保护固件。原厂备份只证明备份时刻，不证明现在的内容。禁止自动 dump xbl/abl/tz/hyp/modem/persist、RPMB 或其他受保护内容。 |
| P1 S/R | live DT、DTBO/overlay 选择、reg/interrupt、reserved-memory、IOMMU/SID、DMA coherency、clocks/resets/power domains、PHY、ICE 拓扑 | recovery `/sys/firmware/fdt` 若可读；历史 `live.fdt/live.dts` 可离线解析。DTBO 内容仅当属于明确批准的非受保护分区原像且可读时取得；`/chosen` 和整棵 DT 可能含标识/随机种子，原始只留私有；解析后过滤。DT 是 Linux 启动时描述，不证明 DMA 所有权、UFS ICE 密钥或 UEFI/XNU 状态。 |
| P1 S/R | UFS host/PHY/clock、块设备、SCSI vendor/model/revision 与驱动绑定，确定 controller/provider | recovery 的 `/sys/class/scsi_device/*/device/{vendor,model,rev}`、`/sys/bus/platform/devices/*/{driver,of_node}` 的相关链接、块几何；常规 Android 驱动运行态另记 android 阶段。ICE 只记录 DT 兼容串/拓扑和内核配置，不读密钥、描述符、RPMB、寄存器或队列 DMA 内存。 |
| P1 S/R | 显示、DSI、面板模式/尺寸/像素信息，触摸 input 名称和绑定；为显示与输入适配 | recovery 可读 `/sys/class/drm/*/{status,modes,enabled}`、`/sys/class/graphics/fb*/{virtual_size,bits_per_pixel}`、`/sys/class/input/input*/name` 与 driver/of_node 链接；只读不操作背光或截屏。Recovery 不一定驱动面板/触摸；Android 正常态同项另采。mode 不等于实测刷新或 XNU IOSurface 验收。 |
| P1 S/R | GPU/DSP 名称、绑定、可用频率、固件名称及 DT 拓扑 | recovery/正常 Android 已暴露的 `/sys/class/kgsl/kgsl-3d0/{gpu_model,gpu_available_frequencies}`、相关 platform driver/of_node 和 DT；固件只记名称/版本，不取二进制、内存或 IPC 数据。缺少驱动时标不可见。 |
| P1 S/R | CPU 型号、在线拓扑、时钟源、内存区间与中断控制器/IRQ 对应 | `/proc/cpuinfo`、`/sys/devices/system/cpu/{online,possible}`、`/sys/devices/system/clocksource/clocksource0/{current_clocksource,available_clocksource}`、`/proc/interrupts`、`/proc/iomem` 和 live DT；受权限掩码时记录，不从它推断 boot CPU 以外的 CNTFRQ 实测。 |
| P1 S/R | USB 调试控制器、PHY、实际 gadget 状态/端口绑定 | DT 和 `/sys/class/udc` 名称、对应 device/driver 链接及只读 `state`；不读 USB 描述符中的设备唯一标识，不改变 gadget、role 或配置。 |
| P1 S | 存储挂载及动态分区元数据 | `/proc/self/mountinfo` 仅读并离线去设备 ID、路径中个人信息；`/proc/partitions` 与 by-name 对照。只报告当前 recovery 命名空间，不挂载、不打开用户文件、不遍历 data，dm 映射不可见则记缺。 |
| P2 S/R | 可见外围：音频、Wi-Fi、蓝牙、传感器、相机、电池、电源/热管理 | 仅 DT 的 compatible、reg/中断引用与已绑定 driver 名称；在 sysfs 可见时记录 class 节点名称及型号，不采 MAC、IMEI、校准、序列号、摄像数据、账户或持久配置。固件/调制解调器状态不等于可用性。 |
| P1 I | XNU 实际 DT/IORegistry 服务、GOP 几何、像素格式、stride、surface 生命周期/交换、帧时间、UFS provider 与根卷 | 仅当前 iOS 可见、使用已有经审计诊断输出；recovery 无法重建。像素/交换与实测帧时序按官方 display 指南验收，不从 Linux mode 推导。 |
| P1 E | UEFI GOP/内存映射/固件交接、运行时 UFS/SMMU ownership、时钟/电源实际状态 | 需单独方案、审查及授权；不从 recovery 推断。不扫描物理内存、不读 MMIO、不更改锁/时钟/电源/驱动；活跃 DMA 所有权不能由瞬时空队列推断。 |
| P2 E | 正常 Android 下传感器/触摸事件、面板时序和运行负载、外围功能 | 恢复环境未必初始化；另定有界实验，不为了补数据而擅自重启正常 Android 或生成用户输入。 |

## 既有材料与局限

以下均是本机 2026-11-07 recovery 文件的本次 SHA256 重算，日期是目录标注的采集日期，并非本轮设备读数。原始内容可能有标识，不直接入库。

| 文件 | SHA256 |
|---|---|
| `live.fdt` | `adddcb93ea0c59c7b78e169ba19077081790a67b7e62a183384947869cb9d1a2` |
| `live.dts` | `1a329e36397fbc64b98b745e6a1f6794d18d3ff2a0c3f25202a68d2459c66101` |
| `gpt-sda.bin` | `e96313e15bd43deeb7c871b863c27e8b253d2c6d9b2116f2f79347a4b030529c` |
| `gpt-sdb.bin` | `1bcee5bf8b6317e7dc517f8d02502d041e1bd53808b907429021fc62ec084a56` |
| `gpt-sdc.bin` | `76da5eae27726e0b5595f413680b8b333a61abe592b386db8ef990b68c03dc3b` |
| `gpt-sdd.bin` | `0fc00b28ccf8eb4f542464ef3decc22088450fd2f6c32bcbd436cfd49090ab08` |
| `gpt-sde.bin` | `07fd32f95eece23c6a450afa902ed5e46242bdab8f3d15ef818ddb95de92f882` |
| `gpt-sdf.bin` | `8c9fd97dfdbc24541d600dae443f121fbde25a041e1adf3e05652b6fe849a2ca` |
| `by-name.txt` | `d2478654ebf25fd87a46d84e3e67cefe18e5312b5b3737afc8cdf7f9f440aa04` |
| `blk-sizes.txt` | `63ba7a52163a373d76982fc028010f6ef70e9abb89e12e0cd324cbdf90fc06da` |
| `blockdev.txt` | `66be3b1e4ad95c13a97cc98ac9eca7688dfc263f7c107d621018ff31cd856a0c` |
| `cmdline.txt` | `5971d873796b58f73a27ba4cd288a4c4c038c04f6015f42e22695f4dcb080ddf` |
| `cpuinfo.txt` | `4f4ece01e20466ffdd6300148c3d366c67a5fae52dcf526a7b6d49c3d7b28999` |
| `midr.txt` | `fc7fc586dff9fd2e0dcb051faaf2604fc35fa466d92495ef5feae242b4cec267` |
| `iomem.txt` | `42bcdd400e28e928f7e64fe2e0336c062049e5e350ff270b5e087797916c97cf` |
| `dmesg-hw.txt` | `9f8bd12269e3e973dc06f0046fc2eff2805e04d8897631fb0ff7d6f3293b7ac3` |
| `meminfo.txt` | `735769241a5e56bc5de5031ece42eeb0fd92c0d615ed0e4bc6db4abacdc80088` |
| `pstore.txt` | `9632f1f7fb398ad26877cbb2aba5c23eee9229a7368186ae026bbf49ae0f331d` |
| `soc.txt` | `ed4f3fd2c212e33aa7ff80d3e2ddcc63c0d107e733bbc46d64efe418152e10af` |
| `version.txt` | `77bae624bb1026b66e288db2b886d0b3cdd10cb2a83877beb2f31be14b2a804f` |
| `sgdisk-sd{a,b,c,d,e,f}.txt` 每份 | `1b46ce6dc7fbbcbbabe31a3b2fd5362395249bc2b98d6a02718215e31d9c4d78` |

`sgdisk` 六份均为 `invalid option -- p` 错误，不是分区表；`gpt-sdc/sdd` 虽有 32 KiB 文件，既有 UFS 汇总未确认其 GPT，不能称有效。`docs/nuwa-ufs-info-20261125.md` 对 sda/sdb/sde/sdf 的历史主 GPT CRC 做了核对，未采备 GPT；写前须重读主备，解析长度按实际 header/entries，不假定 32 KiB 总能覆盖。`scripts/collect-android-driver-evidence.py` 有可复用的只读命令清单，但直接运行使用未指定 serial 的 `adb exec-out` 且假定 `su`，违反本项目设备选择规则，**不要直接运行**；下面人工指定设备并逐项执行。

2026-11-26 XNU 两帧报告 `GPT p/b/id=ok/ok/ok`，为主控转述 vision 的画面摘要，来源 `worktree-ufs-neon-20261126/docs/nuwa-ufs-neon-20261126-observation.md`，非独立 verifier。它不是保留的原始主、备 GPT 二进制，也不是本次 recovery 同轮采集，不能替代未来写前主备读取、原始文件哈希及解析核验；候选刷写亦无分区回读，不单凭画面声称镜像级关联。

`UniXNU-nuwa/out/nuwa-boot-payload-write-20261115-01/BACKUP.json` 记录 2026-11-15 写前 recovery 双重设备哈希及 host 对照：原厂 `boot_a.stock.img` 201326592 B，SHA256 `d530872b80f9cc44a260411a1a7d1c6357a9d3e562577e803e7a82945226c0d9`；`vendor_boot_a.stock.img` 100663296 B，SHA256 `493ca426964adabb195a00ded4ff49793bc7efd5d7bea2a567bcfd0c970a8dad`。这是记录引用，本轮未重算对应镜像；正式依赖之前先确认文件存在、长度及 hash。此后设备写过启动载荷，不能把原厂备份称为当前 live；r9 写入当时 bootloader 无 fetch，只有写确认、无设备回读（见 `docs/nuwa-launchd-reached-20261115.md`）。其他槽及原像不默认存在。

## 执行清单：人工受控，不自动操作设备

1. 主控确认本次确实在 recovery、采集范围、输出盘容量及可用权限；识别时先 `adb devices -l` 和 `fastboot devices`，每台分别使用 `adb -s <serial> shell getprop ro.product.device`/`ro.boot.hardware` 或 `fastboot -s <serial> getvar product`。只命中一台 nuwa 才继续；无匹配或多个同型号立即停止。固定 serial，不写入记录；模式变化须重新识别。设备可能不是 recovery，不主动 reboot。
2. 在主机私有受限目录新建唯一 run，检查空余空间并保留模式/UTC/命令 ID/退出码/字节数，标准错误可能含 serial 需先脱敏。逐条使用经二进制/退出码/stderr 探针验证的 `adb -s <serial> shell -T -n`（WSL 原生 Linux 客户端，`shell_v2`）；下方 `exec-out` 是历史基础文本命令，不可将其用于新二进制采集或把其返回值当远程退出码。不要把未知输入拼进 shell，不执行 `su` 提权、写节点、mount、dd 到设备、触发 sysfs 操作。权限不足原样记 `DENIED`，不存在记 `UNAVAILABLE`，超时/非零记失败，不要用空文件当成功。先确认 `id` 判断已有权限；只采已允许读取的项目。
3. 示例（每条各写入以 item 命名的主机文件，shell 重定向目标必须是上述私有目录内的普通新文件，绝不能是设备路径；禁止覆盖原件）：

```text
adb -s <serial> exec-out getprop ro.product.device
adb -s <serial> exec-out getprop ro.boot.hardware
adb -s <serial> exec-out getprop ro.boot.slot_suffix
adb -s <serial> exec-out uname -r
adb -s <serial> exec-out id
adb -s <serial> exec-out cat /proc/cpuinfo
adb -s <serial> exec-out cat /proc/interrupts
adb -s <serial> exec-out cat /proc/iomem
adb -s <serial> exec-out cat /proc/partitions
adb -s <serial> exec-out cat /proc/self/mountinfo
adb -s <serial> exec-out ls -l /dev/block/by-name
adb -s <serial> exec-out cat /sys/devices/system/cpu/online
adb -s <serial> exec-out cat /sys/devices/system/cpu/possible
```

FDT 新读使用与 GPT 相同的经验证通道和有界长度，检查实际大小与 `totalsize`、magic 一致，见实测记录。

4. 以下是固定只读遍历模板，分别保存为 `block.txt`、`bindings.txt`、`display-input.txt`、`ufs-gpu-usb.txt`；匹配为空或某个属性不可读记对应缺项。不要在不同 shell 中改写为任意路径，审计输出后再公开。

```sh
adb -s <serial> shell 'for d in /sys/class/block/*; do echo "BLOCK $d"; for p in size ro queue/logical_block_size; do test -r "$d/$p" && { echo "$p"; cat "$d/$p"; }; done; done'
adb -s <serial> shell 'for d in /sys/bus/platform/devices/*; do case "$d" in *ufs*|*smmu*|*gpu*|*kgsl*|*display*|*dsi*|*mdss*|*usb*|*dsp*) echo "DEVICE $d"; readlink -f "$d/driver"; readlink -f "$d/of_node";; esac; done'
adb -s <serial> shell 'for d in /sys/class/drm/* /sys/class/graphics/fb* /sys/class/input/input*; do test -e "$d" || continue; echo "DEVICE $d"; for p in name modes status enabled virtual_size bits_per_pixel; do test -r "$d/$p" && { echo "$p"; cat "$d/$p"; }; done; readlink -f "$d/device/driver"; done'
adb -s <serial> shell 'for p in /sys/class/scsi_device/*/device/vendor /sys/class/scsi_device/*/device/model /sys/class/scsi_device/*/device/rev /sys/class/kgsl/kgsl-3d0/gpu_model /sys/class/kgsl/kgsl-3d0/gpu_available_frequencies /sys/class/udc/*/state /sys/devices/system/clocksource/clocksource0/current_clocksource /sys/devices/system/clocksource/clocksource0/available_clocksource; do test -r "$p" && { echo "$p"; cat "$p"; }; done'
```

这些命令只构成基础集，不保证 manifest 全项自动完成：剩余 GPIO/IRQ、clocks、电源、PHY、ICE、触摸/GPU/DSP/外围拓扑离线从 live DT 提取，缺字段逐项登记；需要额外 sysfs 属性时先审查该属性是纯读取、不会触发操作且不含秘密。若仅采目录链接已够，不读取属性内容。原始 FDT 可能含 seed/标识，私有存储后仅导出审过的具体属性。禁止泛采 `getprop`、`dmesg`、pstore、日志、`/data` 或系统文件；历史材料亦先检查敏感数据。

5. GPT 主备及拟修改分区原像属于单独受控步骤：现有工具能力、逐 LUN 映射、设备可读性、准确字节范围、传输截断检测与本机空间没有事先证实，**本方案不提供裸盘读命令**。先由主控批准具体只读采集器及限定目标并主机验证；失败时止步报告，不能盲用 `dd` 或改用其他接口。无完整 readback 时不作可恢复原像声明。不得在设备上暂存，也不从用户 data 或受保护区域取原像。

## 完整性与预算

- 每项登记 `item, priority, stage, source, UTC, result(ok/denied/unavailable/blocked), exit, byte_count, sha256, sensitivity, provenance, limitation`；一次 run 每项必须有记录，成功需非空且格式可解析，失败不得伪造哈希。文本采集逐命令单独执行，部分失败逐属性登记，避免 shell 循环末尾 exit 0 掩盖内部失败。
- FDT 检查 magic、声明长度与实际字节一致，`dtc` 可用时解析并核查预期节点；GPT 检查逻辑块大小、头/条目 CRC、主备互指、容量范围和分区重叠，失败记录缺陷、不推断有效。原像分别比较精确分区长度、设备两次读取 hash 与主机 hash；任何不一致禁止声称可恢复。采后计算 SHA256 清单并复算、人工检查去标识结果；只将脱敏结论和 hash 放入仓库，原始受限材料留本地。
- 空间：文本及 FDT 给 100 MiB；GPT 读回上限按实际 LUN 数及表头长度预估，预留 64 MiB；单个批准原像以实时容量计算，至少预留原像总和两倍及 1 GiB 余量。仅参照历史 boot_a 192 MiB + vendor_boot_a 96 MiB，两倍加余量约 1.57 GiB，建议空闲至少 2 GiB；不包括其他镜像、Apple 产物或 userdata，不能预断所有分区完整备份大小。
- **离开 TWRP 前逐项结账**：按 manifest 每行及拆开的子项建立 `status.tsv`，状态必须恰为 `captured`（本轮实际采集并通过相应完整性检查）、`reused`（历史证据，列来源日期/hash，不能代替同轮必需项）、`unavailable`（本轮尝试受权限、缺节点或失败阻断，记原因）或 `deferred`（未尝试、当前阶段不可见或待专门实验，记原因及后续条件）。一行部分成功时拆成多个子项，不用整体成功掩盖缺项；所有条目均有状态后才能做离开前清单核对，P0 缺项须向主控报告并决定，不自动将缺口视为放行。
- 同一 run 私有目录保留 `SHA256SUMS`（每个本轮成功产物的相对路径和 SHA256；复用项在 `status.tsv` 引用原始路径、日期及原 hash，不能冒充同轮产物）与 `failures.tsv`（逐项列退出码、权限/缺失/超时/完整性错误、脱敏后诊断、是否重试及剩余缺口）；无失败时也保留明确写 `none` 的清单。重新计算并比对索引，记录 recovery 与 Android/UEFI/XNU 的阶段分界；原始材料不入库。主机 verifier 应重算本文件列出的本地 SHA、审查命令无设备写入、核对失败项不被误判；独立设备采集尚未发生。
