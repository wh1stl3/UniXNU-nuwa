# nuwa 真实触控 bring-up 核查与方案（2026-12-15，只读）

状态：`touch-scout`（task-5）完成，报告要点沉淀于此；P0 主机侧预检另见 task-7。未改仓库、未刷设备、未复制 enuma/Apple 资产。当前阶段只推进触控与 GPU，其余时间/电量/UFS 等暂缓。

## 1. 结论

- **真实控制器**：高置信为 **ST FingerTip/FTM5（预期 DCHIP_ID `36 40`）**，走 **QUPv3_1 SE4 GENI SPI**，节点 `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0`，`compatible="st,spi"`。不是 Goodix I2C（`i2c@a90000` disabled，`uinput-goodix` 无绑定）。
- **关键参数**（recovery/DT 证据）：SE base `0xa90000`，wrapper `0xac0000`，GIC SPI 357，TLMM 汇总 SPI 208（fuxi 用 32+208），GPIO44–47 SPI、GPIO24 reset、GPIO25 IRQ，x-max `0x3840`=14400、y-max `0x7d00`=32000，`support-super-resolution=1`，`spi-max-frequency=12 MHz`；供电 `pm_humu_l12`（ldob12 1.8V）/`pm8010m_l6`（ldom6 3.2V）。
- **固件**：ODM `st_fts_m2.ftb` 138,416 B，SHA-256 `24f7e43c…18d389`，头 target `0x36 0x40`；在 `out/gpu-inputs-20261214/scratch/odm_fw/`（out 忽略目录，非稳定输入）。芯片内是否保有固件、是否需主机下载仍待实测。
- **当前输入**：`nuwa-hid-standin=1` 仅 identity-only，无 `handleReport`/sink，不产生真实触摸；`porting.toml` 的 `input` 区域仍 `planned`；XNU ADT 无 FTS 节点。
- **最大不确定性**：20H392 的 `IOHIDDevice::handleReport` ABI 与 `IOHIDEventDriver`/backboardd 对 digitizer 的匹配/消费；这是 P0 主机侧要先核清的。

## 2. 跨仓可复用件

| 来源 | 内容 | 许可/结论 |
|---|---|---|
| fuxi（同 SM8550）`docs/vendor/arm64e-fuxi/device/drivers/FuxiFtsTouch/` | `FtsProtocol`/`FtsTouchCore`：STM5 协议（0xFA/0xFB、0x87 FIFO、0xA0 sensing；chip ID `0x20000000` 等）与 10 槽触点核心 | BSD-2-Clause-Patent；板级无关，最接近可用参考；**nuwa 必须另写板级常量**（面板/x-y/firmware 与 fuxi 不同） |
| fuxi `device/package/FuxiTouchProbe.cpp` | stage1–4 探测/上电/时钟/SPI/reset/FIFO 方法；`fuxi-touch=1..4`、poll、HID 参数 | 参考流程；不能整体照搬（iOS17/arm64e/面板不同） |
| fuxi `NativeHidInput` | 10 指 Touch Screen 描述符（report ID 3、每指 6B、10 指 62B）与 `handleReport` 调用经验 | 结构参考；21H16 ABI 不能直接用于 20H392 |
| UniXNU `QcomGeniSpi` | GENI SPI 引擎操作 | BSD-2-Clause-Patent；nuwa 当前未选，需编译/ABI 审计 |
| UniXNU `ArmCpu` | `armcpu_spi_attach`（TLMM 汇总 IRQ） | nuwa 已 include；IRQ 可后置，先 polling |
| enuma | NT36523 真机成功（固件/IRQ/HID 流程） | 仅方法参考；芯片/SoC/OS 不同，不跨用资产/固件 |

注意：fuxi 的 `Ftm5Touch.cpp` 不在其可见构建脚本中；不要当已验证实现。`tp-vendor 0x38` 是 cfg 属性，不是芯片 ID。11-07 与 11-26 recovery FDT 不是同一原件，仅触摸节点关键值一致。

## 3. 推荐实现架构

1. `NuwaTouchBoard.h`：只放 nuwa 实测常量（SE/GPIO/IRQ/电源/时钟/x-y/固件名）。
2. 引入/适配 ST FTS 协议与触点核心（若获准复用 fuxi BSD 代码，保留归属；不引入 Xiaomi GPL 代码或 Apple/enuma 固件）。
3. 新增 `NuwaTouchProbe.cpp`：`nuwa-touch=1..4` 分阶段，默认关闭；先 polling，再 IRQ。
4. 复用 `QcomGeniSpi`；`ArmCpu` 挂 IRQ。
5. 扩展现有 `NuwaHidStandin`（或新 `NuwaTouchHid`）：加 seqlock/sink/`handleReport`；**先保持 1-finger 描述符验证上滑解锁**，多点后再换 10 指；默认仍 identity-only，只有显式 boot arg 才发报告。
6. 接入点：扩展 `8796-offline-legacy-display-late.patch` 的 bsd_autoconf 后调用，或独立 patch；HID probe 注意避免 fuxi 曾遇到的 boot handoff 卡住。
7. 暂不需要先改 DTS/ADT；推荐硬编码板级常量。

## 4. 分阶段与判据

- **P0 主机**：派生 20H392 `handleReport` ABI、IOHIDEventDriver/backboardd 属性与差异；确认 HID 拓扑；恢复 offline-sources；确认 `armcpu_spi_attach` 链接。判据：ABI 审计通过、默认关闭构建可复现，无设备动作。
- **P1 可选只读采集**：Android/recovery 下读 chip/fw、`getevent`、IRQ、regulator/时钟/pinctrl、面板方向；需用户授权，不能为采集擅自重启。
- **P2 `nuwa-touch=1`**：只读 snapshot（GCC/TLMM/cmd-db/引脚/时钟），不写电源/时钟。
- **P3 `nuwa-touch=2`**：RPMh 上电 + QUP 时钟 + 引脚 + GENI 身份；失败即停。注意 `ldob12` mode 4 与 fuxi mode 7 不同，先以 nuwa 读数/Android 为准。
- **P4 `nuwa-touch=3`**：reset（GPIO24）+ 读 DCHIP_ID（预期 `36 40`）+ sysinfo；必要时 DMA/SMMU（SID 0xa3，先查与 UFS/显示冲突）。
- **P5 `nuwa-touch=4` + poll**：`fts_start_sensing`，FIFO 解码/坐标/方向；真手指 ENTER/MOTION/LEAVE；IRQ 后置。
- **P6 `nuwa-touch-hid=1`**：真实报告到 IOHIDDevice；先 1 指解锁/点击，再 10 指。
- **P7 验收**：真实触摸上滑解锁到桌面、点击/拖动、抬起、多指（后置）、重启复验；任何 stand-in/synthetic 不计验收。
- **P8 可选**：多点、Home/控制中心边缘手势；20H392 edge-tip/vtable 需另派生，不阻塞首次解锁。

## 5. 需要用户确认/授权

1. 用户已明确“尽量复用、不重复造轮子”：按 **复用 fuxi BSD-2-Clause-Patent FTS 协议/触点核心（保留归属、板级常量按 nuwa 重写）+ 官方 `QcomGeniSpi`/`ArmCpu` + 现有 `NuwaHidStandin`/20H392 ABI** 推进；不重写协议。合入前保留许可/来源与 diff/ABI 审查。
2. **构建输入已正常**：`offline-sources/` 在 WSL 中是 ext4 bind mount，来源 `/home/wh1stl3/fast-build/nuwa/offline-sources`（`findmnt` 可见；`.bk-cache`/`.bk-work` 同样来自 fast-build）；Windows 资源管理器看到的是 D: 上被挂载遮住的空目录，因此误报为空。`offline-sources.bak/` 是 Windows 侧完整备份（apple、nuwa-core、xnu-1b191cb5、buildkit、toolchain 等），不是当前构建输入来源。只要 WSL bind mount 在，构建正常；若挂载丢失，优先恢复 bind mount，其次再从 backup 恢复。
3. 每轮构建/刷写/重启、P1 只读采集、P5–P7 真手指测试均需当轮授权；当前未执行任何设备写入。
4. 先做单指解锁、10 指/边缘手势后置（默认按此推进，用户可随时调整）。
5. 如芯片内无可用固件，是否允许使用 nuwa 自己的 ODM `st_fts_m2.ftb` 做下载/恢复实验（默认不下载）。

## 6. 主要风险

- P4：芯片内固件缺失/不匹配、SMMU/DMA 与现有归属冲突。
- P6：20H392 IOHIDEventDriver/backboardd digitizer 匹配/消费（最高不确定性）；`HIDDefaultBehavior` 可能导向 DriverKit；现有 1-finger 描述符可能需要调整。
- 坐标方向/镜像、GPIO25 IRQ/TLMM 208 路径、电源 mode 语义、boot handoff 卡住。
- 显示官方验收未闭、`mobileactivationd` sig5 与 SpringBoard 状态可能混淆 UI 触控结果，需分开归因。
