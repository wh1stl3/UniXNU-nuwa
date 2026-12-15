# nuwa 会话交接与阶段进度 — 2026-12-16

- **设备**：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa` / SM8550，iOS 16.7.16 `20H392`，XNU `8796.141.3`，`slot a`）。
- **最新实机里程碑**：
  - `3089fc1`（`107612c7…`）：Adreno 740 硬件 Metal 锁屏与桌面实机通过（`z=0/0`、`rbbm=1`、`flt=0`）。
  - `2d99b76`（`4D339BE9…`）：SM8550 3+4+1+L3 EPSS 逐核动态 DVFS + 开机 Boost + Adreno 740 GMU HFI DCVS 实机通过。
  - `3e2c06a`（`2E21EC39…` / `993B530E…`）：**全自动 USB 调试闭环实机打通**（`COM3` 免驱双向日志 + `reboot-fastboot` 零触碰直达 `<nuwa-serial> fastboot`），默认切换 `diag_banner: false` + `diag_sb: false`。
  - `be5f500`（`71F3553C…`）：**DPU 9.2 硬件零拷贝直出实机通过**（`flips=1246 lat=1246 dir=1246 cpy=0 d2=0 d7=0 dpu=80000003`）、**面板 120Hz DCS 切换通过**（`hz120=0`）、**三星 E6 OLED 背光凹曲线 LUT**、**边缘手势 `kEdgeY=180px` 实机顺手**。
  - 本轮（`EAD799D7…`）：**Phase D-1 实机通过** —— `mobileactivationd sig5` 彻底清零（写入 `disabled.plist`）、**单包持久化**（`unixnu.toml` `id="install"` + 默认 `id="xnu"`）、`mediaserverd sig11` 空 `NSDictionary` 崩溃已消除（推进至 `sig=6` 待进一步定位）、`vy=0` 确认 `d22ap` `QuartzCore` 未注册 VSync 客户端。

## 新阶段接入/适配清单进度

| 项目 | 状态 | 当前说明 / 证据 |
|---|---|---|
| 智能调频（含开机 Boost） | **已实机通过** | `NuwaCpuFreq.cpp`（EPSS 3+4+1+L3 逐核 96ms 滑动窗口 + 45s 开机 Boost + UI 就绪触摸 Boost）+ `NuwaGpuProbe.cpp`（GMU HFI DCVS 348–680 MHz），`4D339BE9…` 实机验证。 |
| 音量键 | **底层已通，待 HUD 收尾** | `NuwaButtons.cpp` + `NuwaHidStandin.cpp` 已实机通过（`c7659c05…`），用户态音量条被 `mediaserverd sig11`（`NativeBridgeMetalFrontend.mm` 空 `NSDictionary`）阻塞。 |
| 全自动调试（USB + `reboot-fastboot`） | **已实机通过** | `NuwaUsbDebug.cpp` + `scripts/nuwa-usb-ctl.py`：`VID 1209:PID 316D` Windows 免驱 `COM3` 实时日志与 `ping`/`status`/`reboot-fastboot`（`SDAM apid=565 a=04` + `PSCI_SYSTEM_RESET2` `0xc4000012` 实机直达 `<nuwa-serial> fastboot`）。 |
| 撤掉 Banner + 编译宏控制埋点/Hook | **已实机通过** | `variant.json` 默认 `diag_banner: false` + `diag_sb: false`（`NUWA_DIAG_BANNER=0` 零帧缓冲绘制，编译期裁掉 `nuwa_fault_probe`/`NuwaWaitchain`/`NUWA_SB_THREADS`），`993B530E…` 实机通过。 |
| DPU 零拷贝 | **已实机通过** | SM8550 DPU 9.2 (`0x0ae01000`) `sheng-dpu-scanout=2` + `kBootStride=0x1680` + `kickOnce()` 懒初始化 `startDirect()`：`71F3553C…` 实机 `1246/1246` 帧 100% 硬件直出（`dir=1246 cpy=0 d2=0 d7=0 dpu=80000003`）。 |
| 120Hz（实测接近/达到 120fps） | **面板 120Hz 已通，冲刺 120fps 进行中** | `NuwaBacklight` 32 包 `timing@wqhd_120hz_index_01` 切换 `hz120=0` + `Mode::Fixed 120Hz` + `sheng-vsync-fixed=1` + `native_legacy_vsync_notify` 已落；当前实测峰值 `pk=47.7 fps`，待排查 `QuartzCore` 心跳频率与 DPU 直出流水线。 |
| 壁纸 | **基础设施已落，待 USB 抓日志定位黑底** | `8796-zzy-native-gpu-addon-mount.patch` 第 3 个 bindfs 挂载 + `7400.WWDC_2022-480w-1067h@3x~iphone.wallpaper` PNG overlay 已入包；桌面背景已由洋红转为黑底，待 USB 拉 `PosterBoard` 日志收尾。 |
| 图标 | **待 USB 抓 `iconservicesagent` 堆栈收尾** | `CoreUI` `09,375dc00` 已在 GPU 模式下移除；暂保持 `nuwa-lite=2`，待 USB 抓日志定位 `iconservicesagent` 阻塞后放开。 |
| 真实电量与充电状态 | **基础设施已落（Phase D-2a，LUN 4 实机通过）** | `ShengUfs` LUN 4 (`modem_a`) 只读接口 + `NuwaModemFat.h`（实机 `BBA12B13…` `ADSP st=1` 一次挂载通过，零影响 LUN 0 持久化）+ `NuwaAdsp.cpp`（PAS `SubsysID=36/1` + AOP QMP + SMEM + GLINK + `qcom_battmgr`，已加固 `ScmRes` 与 `nuwa-adsp=0/1/2` 分阶段开关，默认 `0` 保主线启动）；待设备回 `fastboot` 后分阶段验 `nuwa-adsp=1`（`adsp_dtb`+QMP）→ `nuwa-adsp=2`（完整 `qcom_battmgr`）。 |
| 快充 | **就绪待 ADSP 通后收尾（Phase D-2b）** | 安全挡 USB-PD/PPS（ADSP `pmic_glink` 18–33W，不做小米私有 120W 双电荷泵）；依赖 `nuwa-adsp=2` 通 `PMIC_RTR_ADSP_APPS`。 |
| 单包持久化 | **已实机通过** | `profiles/nuwa/payload.py` 在 `unixnu.toml` 内置 `id="xnu"`（默认持久日常启动）+ `id="install"`（`UniXNU (Reset Data)` 携带 `sheng-data-reset=1` 单次初始化），一套镜像免双刷，`EAD799D7…` 实机验证。 |
| Wi-Fi | **待实施（跨仓盘点已完成）** | SM8550 WCN7850 (`17cb:1107`, PCIe0 `0x01c00000`, SMMU `0x1400`)，复用 `UniXNU/Ath12kWifi` + 对齐 `20H392` `IO80211Family`。 |
| 外放 | **待实施（跨仓盘点已完成）** | 双 CS35L41（`0x40`/`0x42`, QUPv3_2 SE0 I2C, Sec TDM）复用 `enuma` `Cs35l41Amp` + `EnumaGeniI2c`，依赖 ADSP GPR/AudioReach 与 `mediaserverd` 修复。 |
| `text-fixup` 收敛为 plist 等更优方案 | **进行中（已移除 1 条，审计已完成）** | 已在 GPU 模式下移除 `CoreUI` `09,375dc00`；`madgate_fixup`（2 条）待 `mobileactivationd` 禁用后移除；`ls_fixup`（2 条）+ `sb_fixup`（1 条）经反汇编确认无 plist 开关，暂保留。 |
| 手机厂商级调频（`tsens` / `work_interval` / AMP / IFPC） | **排期最后** | 按用户要求留待全部功能清单完成后收尾。 |
