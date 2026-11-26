# nuwa recovery 只读采集（2026-11-26）

状态：self-checked，采集不完整；独立 verifier 尚未复核。受限原始材料在本机忽略目录 `out/20261126-recovery-readonly/`，不入 Git；其中 `SHA256SUMS`、`status.tsv` 和 `failures.tsv` 记录实际产物与缺口。原始文本、FDT 和启动参数未作公开脱敏，不得上传。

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

重新确认唯一 nuwa recovery 和 root 后，六个 LU 均在首个 LBA1 读取返回短于 4096 B；每个 LU 随即停止，未接受任何 GPT 头、未读备头或条目。首个失败在 `host/gpt-collector.py:104`，短读的实际长度和原因未记录，不能判断设备表有效性。未重试或扩大范围；同轮几何与分项结果留在受限 `recovery/gpt/report.json`。

离线 `dtc` 已生成受限 DTS，但产生校验警告；`fdtget` 的 `/chosen` 子节点枚举另报 `Unknown tag`，因此完整 DT 拓扑、overlay 选择及逐项清单结账仍未完成。原始 DTS 含敏感内容，不入 Git；不能据此声称全部解析完成。索引复算 18 项匹配，self-checked。
