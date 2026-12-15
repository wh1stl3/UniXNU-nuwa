# nuwa 会话交接与阶段进度 — 2026-12-16

- **设备**：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa` / SM8550，iOS 16.7.16 `20H392`，XNU `8796.141.3`，`slot a`）。
- **最新实机里程碑**：
  - `3089fc1`（`107612c7…`）：Adreno 740 硬件 Metal 锁屏与桌面实机通过（`z=0/0`、`rbbm=1`、`flt=0`）。
  - 本轮（`4D339BE9…`）：SM8550 3+4+1+L3 EPSS **逐核动态 DVFS + 45s 开机 Boost** + Adreno 740 GMU HFI DCVS 实机通过（`CPU m4 d0:441 d1:1056 d2:1478 L3:729 gpu:348(L3,c36,t60)`）；同步增加 UI 就绪守卫（`native_gop_gpu_completions >= 3` 前不触发触摸 boost）。

## 新阶段接入/适配清单进度

| 项目 | 状态 | 当前说明 / 证据 |
|---|---|---|
| 智能调频（含开机 Boost） | **已实机通过** | `NuwaCpuFreq.cpp`（EPSS 3+4+1+L3 逐核 96ms 滑动窗口 + 45s 开机 Boost + UI 就绪触摸 Boost）+ `NuwaGpuProbe.cpp`（GMU HFI DCVS 348–680 MHz），`4D339BE9…` 实机验证。 |
| 音量键 | **底层已通，待 HUD 收尾** | `NuwaButtons.cpp` + `NuwaHidStandin.cpp` 已实机通过（`c7659c05…`），用户态音量条被 `mediaserverd sig11`（`NativeBridgeMetalFrontend.mm` 空 `NSDictionary`）阻塞。 |
| 全自动调试（USB + `reboot-fastboot`） | **进行中（下一项）** | SM8550 USB 2.0 HS DWC3 (`0x0a600000`) + eUSB2 PHY (`0x088e3000`) + PM8550B repeater + CDC-ACM (`1209:316d`) + EP0 Vendor `0x40/0xFB/wValue=2` 写 SPMI `SID 0 0x7148` + PSCI `0x84000009` 进 fastboot。 |
| 撤掉 Banner + 编译宏控制埋点/Hook | **待全自动调试完成后立即执行** | 闭环打通后默认关闭 banner，并用编译宏/variant 开关控制诊断埋点与 hook 编入/启用。 |
| DPU 零拷贝 | **待实施（方案已就绪）** | SM8550 DPU 9.2 (`0x0ae01000`) 直扫 `sheng-dpu-scanout=2`。 |
| 120Hz（实测接近/达到 120fps） | **待实施（方案已就绪）** | `Panel_M2_38_0c_0a_dsc_cmd` 120Hz DCS + `NuwaDisplayRefresh.h` + `native_legacy_vsync_notify`。 |
| 壁纸 | **基础设施已落，待 USB 抓日志定位黑底** | `8796-zzy-native-gpu-addon-mount.patch` 第 3 个 bindfs 挂载 + `7400.WWDC_2022-480w-1067h@3x~iphone.wallpaper` PNG overlay 已入包；桌面背景已由洋红转为黑底，待 USB 拉 `PosterBoard` 日志收尾。 |
| 图标 | **待 USB 抓 `iconservicesagent` 堆栈收尾** | `CoreUI` `09,375dc00` 已在 GPU 模式下移除；暂保持 `nuwa-lite=2`，待 USB 抓日志定位 `iconservicesagent` 阻塞后放开。 |
| 真实电量与充电状态 | **待实施（与快充共用 ADSP 基座）** | SM8550 ADSP PAS+SMEM+GLINK + `qcom_battmgr`。 |
| 快充 | **待实施（与电量/外放共用 ADSP 基座）** | 安全挡 USB-PD/PPS（ADSP `pmic_glink` 18–33W，不做小米私有 120W 双电荷泵）。 |
| 单包持久化 | **待实施（方案已就绪）** | `unixnu.toml` `[payload.install]` + `PersistOverlay::open()` 空尾安全自动初始化。 |
| Wi-Fi | **待实施（跨仓盘点已完成）** | SM8550 WCN7850 (`17cb:1107`, PCIe0 `0x01c00000`, SMMU `0x1400`)，复用 `UniXNU/Ath12kWifi` + 对齐 `20H392` `IO80211Family`。 |
| 外放 | **待实施（跨仓盘点已完成）** | 双 CS35L41（`0x40`/`0x42`, QUPv3_2 SE0 I2C, Sec TDM）复用 `enuma` `Cs35l41Amp` + `EnumaGeniI2c`，依赖 ADSP GPR/AudioReach 与 `mediaserverd` 修复。 |
| `text-fixup` 收敛为 plist 等更优方案 | **进行中（已移除 1 条，审计已完成）** | 已在 GPU 模式下移除 `CoreUI` `09,375dc00`；`madgate_fixup`（2 条）待 `mobileactivationd` XPC 根因收尾后移除；`ls_fixup`（2 条）+ `sb_fixup`（1 条）经反汇编确认无 plist 开关，暂保留。 |
