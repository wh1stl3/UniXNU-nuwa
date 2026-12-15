# Xiaomi 13 Pro (`nuwa` / SM8550) iOS 16.7.16 (`20H392`) 日用化路线图与子系统调研

- **目标设备**：Xiaomi 13 Pro（`nuwa`，Qualcomm SM8550，实机序列号 `<nuwa-serial>`，slot `a`）
- **目标系统**：iOS 16.7.16（`20H392`），XNU `8796.141.3`，4 KiB 页内核
- **基线日期**：2026-12-15
- **文档定位**：综合 GPU/显示、电源/音频/传感器、连接性/USB、用户态/App、UFS 性能五个专项调研以及 `mediaserverd` / `mobileactivationd` 崩溃根因定位结果，形成面向“日常主力可用（Daily Driver）”的分阶段实施路线图。

---

## 1. 现状与已验证基线

截至 2026-12-15（`<nuwa-serial>` 实机基线，`fda00a0` 及 GPU Phase 3 Step 1–3 实机验证），`nuwa` 已完成从内核冷启到 iOS 桌面交互的核心链路打通：

### 1.1 已实机验证能力（`<nuwa-serial>`）
1. **真 8 核 SMP 与调度基线**：
   - 修复 `ccache 4.5.1` 缓存小写 `.s`（`osfmk/arm64/start.s`）未预处理 `MAX_CPUS=8` 导致 `_reset_vector` 停留在 `add x3, x1, #64` 的问题（`profiles/nuwa/xnu-objects.py` 对 `*.s` 绕过 `ccache` 直编，更新为 `#128`）。
   - `sheng-smp=1 armcpu-spi-ipi=1 cpus=8` 下实测 8 核全部上线，`t=119s` 进入锁屏，紧凑 banner 常驻 `LOAD` 行观测到 `ticks 800`（`user=6% sys=7% idle=86%`），`SCHED >50ms=0`。
2. **UI、触控与实体按键**：
   - 到达 **iOS 16.7.16 锁屏、主屏桌面（圆角图标占位格 + Dock）**，触控解锁（`0x800` 边缘手势）与 **「设置 → 通用」（`Settings -> General`）** 可正常点击渲染。
   - **ST FTM5 单指触控**（`nuwa-touch=4`，`NuwaTouchProbe.cpp` + `NuwaHidStandin.cpp` `nuwa-hid-kf=1`）与 **PMK8550 SPMI v7 电源/音量键**（`NuwaButtons.cpp`）工作正常。
3. **AMOLED MIPI DSI0 背光控制**：
   - `package/power/NuwaBacklight.cpp`（`libNuwaBacklight.a`，`nuwa-backlight=1`）通过 SM8550 `DSI0`（`0x0ae94000`）TPG 命令 DMA FIFO 发送 12-bit DCS `0x51`（高字节在前、`0..2047`、下限钳位 `8`），伪装 `AppleARMBacklight` 并向 `backboardd` 授权。
   - 实机下拉控制中心亮度滑块实时调节生效。
4. **UFS Data 持久化**：
   - `RetainedPersist.inc`（`V1-NODUR`）在多核 SMP 下正常读写 UFS `userdata` 分区后段 `8 GiB` 稀疏覆盖窗口（热重启持久化正常，`DATA st=2`、`er=0`）。
5. **GPU Phase 3 Step 1–3 内核与硬件预检全绿**：
   - 全部 6 个 XNU 8796 GPU 补丁（`patches/gpu/xnu/series`，含 `_task_get_gpu_role`）与 Phase 2 静态库（`libArmSmmu4K.a`、`libAdrenoPM4.a`、`libAdrenoFirmware.a`、`libSm8550Platform.a`、`libAdreno740.a`、`libNativeGOPPresenter.a`、`libNuwaGpuProbe.a`）已合入并链接。
   - **Step 1–2 实机预检 PASS**：`aop-cmd-db`（`0x81c60000`, `v=1`）与 `NuwaGmuVotes`（`SH0`/`MC0`/`ACV`/`CN0` 与 `gfx/mx/cx` 电压档）校验通过；`kgsl-smmu@3da0000` 全部 **24/24 SMR** 与 **22/22 CB** 空闲无冲突；`GMU/RSCC/CX_MISC` 满足冷启 4/4 硬复位前置条件。
   - **Step 3 GPU SMMU 上下文 PASS**：已验证 GPU SMMU 上下文映射（`bank=0, ias=48, sp=11`）。
6. **电池 SPMI v7 基线修复**：
   - `NuwaBattery.h` 已修正为真实 SM8550 SPMI v7 stride（`0x8000`/`0x20`/`1024`），`profiles/nuwa/variant.json` 恢复 `battery: true`（`nuwa-battery=1`），但目前仍为 Phase 1 模拟遥测（固定 `80%` / `4000 mV` + USBIN 轮询）。

### 1.2 当前距离“日用可用”的核心缺口
- **图形与显示**：仍跑纯 CPU/GOP 帧缓冲（`--cpu-only --no-software-vsync`）；无硬件 Metal 渲染（壁纸/模糊/动效/Photos/Safari 不可用或崩溃）、固定 60 Hz 无真实 Vsync、**无电源键息屏/亮屏**（`sleep-disabled=1` 下甚至未关闭面板显示，存在 OLED 烧屏与耗电风险）。
- **核心系统稳定性与基础设施**：
  - `mediaserverd` 持续 `sig11`（`CI::GLContext::init` 空指针调用）；
  - `mobileactivationd` 持续 `sig5`（`UserName=mobile` 写 `0:0` 容器 xattr `EPERM`）；
  - **`Settings -> General -> About` 触发 `SpringBoard` 重启**；
  - `nuwa-lite=2` 禁用 `iconservicesagent` 导致**所有桌面图标为空白白块**；
  - **无持久化系统时钟（RTC）**（每次重启归零至 `12月31日 4:02`，阻塞 TLS/HTTPS/激活）；
  - **无网络连接（无 Wi-Fi / 无 USB 网络）**、无串口/USB 控制台日志通道；
  - `8 GiB` Data 窗口在安装应用与缓存后很快耗尽。
- **高阶外设与用户态生态**：无多指触控/软键盘实测、无 ADSP（从而无真实 QBG 电量/音频/震动/传感器）、`installd` 容器注册与 `/private/var/staged_system_apps` 未打通（`Calculator` 等可卸载系统 App 缺失）、Safari 受 Cryptex OS 与 Launch Constraints 阻塞、第三方 IPA 无运行期安装/签名路径。

---

## 2. 分阶段路线图（优先级排序 + 依赖关系 + 预估工作量）

### 2.1 子系统依赖关系总览

```mermaid
flowchart LR
    P0["已验证基线: 真8核 + DSI0背光 + GPU Step1-3 SMMU"] --> A1["A1: nuwa-lite=1 恢复图标 + About修复"]
    P0 --> A2["A2: PMK8550 RTC (IORTC) + 持久时间"]
    P0 --> A3["A3: 软件Vsync + 120Hz刷新率"]
    P0 --> A4["A4: DSI0 息屏/亮屏 (28+10 / 11+29)"]
    P0 --> A5["A5: EPSS CPUfreq + TSENS 温控"]
    P0 --> A6["A6: mobileactivationd sig5修复 + Data扩容(64G)"]

    P0 --> B1["B1: Adreno 740 GMU/SQE/ZAP + NativeGOPPresenter"]
    B1 --> B2["B2: 20H392 NativeAdrenoMetal 插件 + 着色器预热"]
    B2 --> B3["B3: 自动消除 mediaserverd sig11 + 壁纸/模糊"]
    B2 --> B4["B4: DPU VIG0/1 零拷贝直出 (可选性能项)"]

    P0 --> C1["C1: USB DWC3 CDC-ACM 调试控制台"]
    P0 --> C2["C2: WCN7850 Wi-Fi (Ath12kWifi + 20H392 Apple80211)"]
    A2 --> C2
    C1 --> D1["D1: ADSP PAS + SMEM + GLINK/QRTR 基座"]
    D1 --> D2["D2: 真实电量 qcom_battmgr + PM8550B 震动"]
    D1 --> D3["D3: 音频 (CS35L41 + WCD938x + FSA4480)"]
    B3 --> D3
    D1 --> D4["D4: ADSP SSC/SEE 传感器"]

    A1 --> E1["E1: 多指触控 + 软键盘 + installd/staged_system_apps"]
    B2 --> E2["E2: Safari (Cryptex OS zzyb + zzyc) + Photos"]
    C2 --> E2
    E1 --> E3["E3: Owner Trustcache / AppSync / 蓝牙 (QcaBluetooth)"]
```

### 2.2 分阶段实施计划与工作量评估

| 阶段 | 优先级 | 任务项 | 核心依赖 | 预估工作量 | 里程碑/验收判据 |
| --- | --- | --- | --- | --- | --- |
| **Phase A：日用基础与低成本速赢** | **P0** | **A1. 图标恢复 & `Settings -> About` 修复** | 无（已有 `.09 0x375dc00` 绕过） | **低（0.5–1 天）** | 切 `nuwa-lite=2 -> 1`；补充 ADT `product-id`/`artwork-device-subtype`；图标正常渲染、`About` 不再闪退。 |
| | **P0** | **A2. PMK8550 RTC (`IORTC`)** | SPMI v7 已通 | **低–中（1–2 天）** | 移植 `asteroids` `QcomPmicRtc` + `/private/var/db/unixnu-rtc-offset`；重启后时间保持、TLS 校验不因 1970/2019 失败。 |
| | **P0** | **A3. 软件 Vsync 与 120 Hz 刷新率** | 无 | **低–中（1–2 天）** | 修复 `native_legacy_vsync_notify`（`0x5c1b838`）参数顺序与 `IOWorkLoop::runAction` 串行域；移除 `--no-software-vsync`、解除 `NuwaDisplayRefresh.h` 60 Hz 硬限制。 |
| | **P0** | **A4. DSI0 面板息屏/亮屏（保留 `sleep-disabled=1`）** | `NuwaBacklight` + 电源键 HID 已通 | **中（2–3 天）** | 参照 `asteroids` T37：在保持 `sleep-disabled=1` 下，电源键/熄屏触发 DCS `0x28+0x10`，唤醒触发 `0x11+0x29`，防烧屏省电。 |
| | **P0** | **A5. `mobileactivationd` `sig5` 修复 + Data 扩容 + 电池 SPMI v7 电压校准** | 无 | **低（1 天）** | Option A（补 xattr）或 Option B（`4f9b8` NOP）消除 `sig5`；`seed-data-grow.py --gib 64` 扩容 `V1-NODUR`；读 PM8550B VADC `0x78f` 估算电量与真实充电图标。 |
| | **P1** | **A6. EPSS CPUfreq + TSENS 温控** | 8 核 SMP 已通 | **低–中（2–3 天）** | 直写 `0x17d91000..3000` EPSS LUT + 读取 `tsens0..2`（`0xc271000..3000`），防止 8 核 + GPU 持续高负载过热降频/死机。 |
| | **P1** | **A7. UFS 存储诊断与低风险提速（ARMv8 SHA-256 + `C1` + `P1`）** | 无（非 `lsd` 卡点，先做 `D1`/`Q1` 度量） | **低–中（1–3 天）** | 完成连续 warm 启动与 `D1` 拆解；解除 `corecrypto` `-DCC_USE_ASM=0`（预期 3–4× 哈希提速）、收窄 `CombinedRead::issue` `dc civac`，视 `D1` 数据补 `IODelay(2)` 前有界自旋。 |
| **Phase B：GPU 硬件加速与视觉核心** | **P0** | **B1. Adreno 740 内核收尾（GMU/SQE/ZAP + `NativeGOPPresenter`）** | GPU Step 1–3 已 PASS | **高（3–5 天）** | 实现 GPUCC/RPMh 上电与 `a740_zap.mbn` PIL 加载、GMU 冷启与 SQE 微码加载；移除 `--cpu-only`，链接 `NativeGOPPresenter.cpp` 并在 `sheng-fb-gpu=1` 下完成帧缓冲接管。 |
| | **P0** | **B2. 20H392 `NativeAdrenoMetal` 插件与着色器预热** | B1 | **中–高（3–5 天）** | 适配 20H392 `_MTLDevice` **528 B** 尺寸（已含在 `0001` 补丁），构建 20H392 `prime-list.txt` 与 `make-gpu-addon.py` 包，加全 `NativeSandboxGrantProcess`；验证 `MTLCompiler` DAG 拼接与壁纸/毛玻璃模糊，移除 CoreUI `ls_fixup`（`0x375dc00`），自动消除 `mediaserverd` `sig11`。 |
| | **P2** | **B3. DPU `VIG0/1` 零拷贝直出（`apps-smmu`）** | B2 | **中–高（3–4 天）** | 移植 `apps-smmu` 显示 CB + `DisplayTimingProbe`（`0xae01000`）适配命令模式 DSC 面板 TE 同步，消除 GPU→GOP 拷贝瓶颈。 |
| **Phase C：调试通道与网络连接** | **P1** | **C1. USB DWC3 CDC-ACM 串口控制台** | 无 | **中（2–4 天）** | 移植 `QcomXnuUsbDebug` + SM8550 PM8550B `eusb2-repeater@fd00` + `apps-smmu` SID `0x40` + UEFI `StopController` 接管，实现高速实时内核/用户态日志采集（加速后续所有调试）。 |
| | **P1** | **C2. WCN7850 Wi-Fi（`Ath12kWifi`）** | A2（RTC 助益 HTTPS） | **中–高（4–7 天）** | 从 `nuwa` 恢复模式 FDT 提取 PCIe0/WCN7850 电源轨、GPIO 与固件（`amss.bin`/`m3.bin`/`board-2.bin`），移植 `WifiNet.cpp` `Apple80211` ABI 至 **20H392** 并部署 `wpa_supplicant` overlay。获得真实 IP、SSH、联网能力。 |
| **Phase D：ADSP 生态（真电量、音频、震动、传感器）** | **P1** | **D1. ADSP 子系统基座（PAS + SMEM + IPCC + GLINK/QRTR）** | C1（日志） | **高（5–8 天）** | 加载并 TZ 鉴权 `.mdt/.bNN` ADSP 固件，打通 SMEM、SMP2P、IPCC 与 GLINK/QRTR 环形队列（参考 `sheng` `AdspProbe` + `oneplus13t` `PaganiAdsp`）。 |
| | **P1** | **D2. 真实电量（`qcom_battmgr`）与 HV-Haptics 震动** | D1（SPMI 简版震动可独立先行） | **中（2–3 天）** | 移植 `ShengBattmgr` 对接 `PMIC_RTR_ADSP_APPS` 获取库仑计真实 %/mA/温度；先用 SPMI `0xf000` 实现基础马达点击反馈，音频就绪后再接 `rx_swr_master` CoreHaptics。 |
| | **P2** | **D3. 完整音频通路（CS35L41 + WCD938x + FSA4480）** | D1 + B2（`mediaserverd` 不再 `sig11`） | **高（5–7 天）** | 复用 `enuma` `Cs35l41Amp.c` + `EnumaGeniI2c.c` 驱动双 `cs35l41@40/42`，接入 `wcd938x` SoundWire 与 `fsa4480@42`，移植 `sheng` GPR/Q6AFE/Q6ASM 与 CoreAudio HAL 插件（19.2 MHz 时钟补丁）。 |
| | **P2** | **D4. ADSP SSC / SEE 传感器** | D1 | **高（5–8 天）** | 对接 `IPCRTR` QRTR + Qualcomm SEE protobuf/QMI 客户端与传感器校准文件，发布 AppleSPU/IOHID 事件（自动旋转、亮度自适应）。 |
| **Phase E：完整应用生态与长远项** | **P1** | **E1. 多指触控（5–10 点）+ 软键盘 + `installd` / `staged_system_apps`** | A1 | **中（2–4 天）** | 扩展 `NuwaHidStandin` 支持多点触控以实现打字/双指缩放/多任务；实测 `InputUI`；定位 `installd` 阻塞点并移植 `zzy-staged-system-apps.patch` 恢复 `Calculator` 等系统应用，撤除 `1bfb074` 与 `2cda72c`。 |
| | **P1** | **E2. Safari（Cryptex OS）与 Photos** | B2 + C2 | **中–高（3–5 天）** | 移植 `zzyb-native-cryptex-os-view.patch` + `zzyc-owner-skip-launch-constraints.patch`（`nuwa-no-lc=1`）解锁 Safari WebKit 扩展；修复 Photos Tungsten `PXCreateContext` 零尺寸与 ASTC 路径。 |
| | **P2** | **E3. 第三方 IPA 安装、蓝牙（`QcaBluetooth`）与 `usbmuxd`** | C1/C2 + E1 | **高（各 4–7 天）** | 预装 IPA 走 `make-owner-trust-bundle.py` + 4K `ldid` + `zzyc`；运行期装包需 `appsync` XNU exec 钩子；蓝牙需逆向适配 20H392 `bluetoothd`；`usbmuxd` 参考 `pong`（SM8475）。 |
| | **P3** | **E4. 完整 SoC S2R 休眠唤醒（移除 `sleep-disabled=1`）** | 全外设驱动 | **极高 / 暂缓** | `UniXNU` 全系无先例；需完整 `ApplePMGR` 簇休眠、PSCI suspend、全外设掉电恢复与 PDC 唤醒路由，短期以 **A4 面板息屏** 替代。 |

---

## 3. 各子系统详细调研

### 3.1 GPU 与显示子系统（Adreno 740 / Metal / Vsync / 亮度与息屏唤醒 / DPU）

#### 1. Adreno 740 / `NativeAdrenoMetal` 现状与剩余步骤
- **当前已实现与已验证**：
  - 当前显示链路仍运行在 CPU/GOP 模式（`NativeLegacyDisplay.cpp` 使用 `--cpu-only --no-software-vsync`，`native_legacy_gpu_offer()` 返回 `false`，`NativeGOPPresenter` 未启用），`IOMobileFramebufferLegacy`（338 slots, `0x1660` B）与 7 个 `IOSurface` 字段读取器已绑定，`CoreUI` 临时以 `ls_fixup`（`.09,375dc00`）跳过 `+[CUIShapeEffectStack sharedCIContext]`。
  - **Phase 0–2 离线成果已完备**：20H392 `IOAcceleratorES`（136 B / 168 slots）、`IOGPU`（704 B / 214 slots）、`IOGPUDeviceUserClient`（304 B / 189 slots）、`_MTLDevice`（**528 B**，区别于 iOS 17 的 536 B）及 `QuartzCore` 偏移均已对齐；`metal2vulkan` 覆盖 **996 / 1,017** 条 `air.*` 指令（`QuartzCore` 120/120、`RenderBox` 66/66、`CoreUI` 12/12、`PridePoster` 21/21 均为 100%）；3 个 iOS 16 用户态补丁（`patches/gpu/0001..0003`）已在 macOS VM 编出 4K 签名的 `libvulkan_freedreno.dylib`、`NativeAdrenoMetal.bundle`、`adrenoprobed`（`out/gpu-ios16-20261214/`，当前为 `--no-replay` 与 stub `spirv-val`）。
  - **Phase 3 Step 1–3 已实机验证（`<nuwa-serial>`）**：6 个 XNU GPU 补丁与 7 个静态库已合入 `profiles/nuwa/`；实机完成 `aop-cmd-db`（`0x81c60000`, `v=1`）校验、`NuwaGmuVotes` 参数验证、`kgsl-smmu@3da0000` 全 24/24 SMR 与 22/22 CB 空闲扫描、GMU/RSCC/CX_MISC 4/4 硬复位条件检测，并跑通 **Step 3 GPU SMMU 上下文（`bank=0, ias=48, sp=11`）**。
- **剩余精确步骤**：
  1. **GMU 冷启与固件加载（Step 4+）**：补齐 GPUCC/RPMh 电压/时钟上电（`vdd_cx`/`vdd_mx`/`vdd_mxc`、GDSC）与 `a740_zap.mbn`（`12,088` B）SCM/PIL 加载至 `gpu-micro-code-region`（`0x9b09a000/0x2000`），加载 `gmu_gen70200.bin`（`66,844` B）与 `a740_sqe.fw`（`75,380` B），跑通 `ShengGmuColdStart`、CP/SQE 初始化与 `Adreno740` 内核提交。
  2. **显示→GPU 帧缓冲接管（`NativeGOPPresenter`）**：编译 `NativeLegacyDisplay.cpp` 时移除 `--cpu-only`，启用 `UniXNU/drivers/GopFramebuffer/NativeGOPPresenter.cpp`（解析 `_native_gop_handoff_call` / `_native_gop_handoff_memory`），带 `sheng-fb-gpu=1` 启动并验证 `RGhA` / `BGRA8` 拷贝路径（`CA_FORCE_FP16_FRAMEBUFFER=0` / `CA_DISPLAY_EDR_HEADROOM=1`）。
  3. **20H392 用户态 GPU Addon 与着色器预热**：构建 20H392 专属 `prime-list.txt`（剔除 `agx_runtime_blob` 与 `macho_applegpu`），在 macOS VM 使用真 `spirv-val` 与 `--replay` 校验后打包 `make-gpu-addon.py`（`nuwa-gpu-addon=1`，必要时 `nuwa-no-lc=1`）；为 `backboardd`、`SpringBoard`、`iconservicesagent` 及壁纸扩展加上 `NativeSandboxGrantProcess` 授权，验证 `MTLCompiler.framework` DAG 拼接与 `CoreImage` 模糊（需留意 `CoreImage.metallib` 是否调用 `MTLLibraryTypeDynamic`），随后移除 `.09,375dc00` `CoreUI` 绕过。
  4. **DPU 零拷贝直出（性能收尾）**：移植 `apps-smmu`（`0x15000000`）显示 CB（`native_ufs_dpu_map` `TCR2 SEP=7`）与 `DisplayTimingProbe`（DPU `0xae01000` `VIG0/1` + `CTL0`），在 `nuwa` 命令模式 DSC 面板上验证 TE 与 GPU fence 同步（`sheng-dpu-scanout=2`）。

#### 2. 背光、息屏/亮屏与 Vsync / 120 Hz 刷新率
- **背光（已解决）**：`nuwa` 采用三星 LTPO AMOLED 命令模式 DSC 面板（`samsung,amb673cp01-m2`）挂接 `DSI0`（`0xae94000`，`qcom,dsi-ctrl-hw-v2.7`），`pm8550` PWM 禁用。`NuwaBacklight.cpp` 已实机实现 DCS `0x51` 调光；后续可补齐 DCS `0x52` 回读校验与熄屏态联动。
- **息屏/亮屏（`sleep-disabled=1` 下可用方案）**：
  - `profiles/nuwa/adt.py:62` 设置 `/defaults/sleep-disabled = 1`（同 `enuma`、`sheng`、`sirius`、`ishtar`），且 `NuwaPlatformPower.cpp` 对 CPU/簇休眠槽位均 `panic`。全系统 S2R 在 `UniXNU` 全系尚未实现。
  - **可行替代方案（`asteroids` T37 模式）**：继续保留 `sleep-disabled=1`，利用已验证的电源键 HID（`NuwaButtons.cpp` PMK8550 `PPID 0x013` → `Power 0x30`）与 `NuwaBacklight` / `NativeLegacyDisplay` PM 状态回调：当 iOS 熄屏/亮度降至 0 时向 DSI0 下发 DCS **`0x28 + 0x10`**（Display Off / Sleep In），按电源键唤醒时下发 **`0x11 + 0x29`**（Sleep Out / Display On），不贸然关断面板 PMIC 供电轨以避免 Gunyah/TZ 冲突。
- **Vsync 与 120 Hz 刷新率**：
  - 当前 `NuwaDisplayRefresh.h` 发布固定 60 Hz（`0x04444444`）回退字典且 `native_legacy_vsync_notify()` 为空桩。
  - 根因与路径已在 `nuwa-display-abi-20261120.md` §13–14 明确：按 `0x5c0dc28-34` 匹配供体 `native_legacy_vsync_notify`（`0x5c1b838`）的 `(count, timestamp, interval)` 参数序，并用单一 `IOWorkLoop::runAction` 包裹 `armVsync`/`stopVsync`/`kickSwapQueue`，移除 `--no-software-vsync`、解除 `NuwaDisplayRefresh.h` 60 Hz 限制，对齐 `sheng`（`sheng-vsync=120`）与 `asteroids`（T51 120 Hz）。

---

### 3.2 功耗、散热、电池、RTC、音频、震动与传感器子系统

#### 1. 电池与充电（`NuwaBattery` → VADC → `qcom_battmgr`）
- **当前状态**：`NuwaBattery.cpp`（`nuwa-battery=1`）已修正 SPMI v7 stride（`0x8000`/`0x20`/`1024`）并随 `fda00a0` 恢复启用，但遥测仍为硬编码（`M2_4820mah_120w`、`80%`、`4000 mV`、`0 mA`、`24.85 °C`），仅轮询 PM8550B `SID 7` `0x1310` bit 4 判断 USBIN。
- **硬件拓扑（`live.dts`）**：与 `enuma`（APSS I2C 双 `bq27z561` 电量计）不同，`nuwa` **无 APSS I2C 电量计**；真实电量计（`pm8550b_vbat_sns_qbg` ADC `0x78f`）、快充（`pm8550b@7`、`smb1394@9/@b`、`smb1398@d`）、无线充（`idt9418.bin`）及 Type-C PD 全部位于 **`remoteproc-adsp@03000000`** 内的 **`qcom,pmic_glink`**（`PMIC_RTR_ADSP_APPS`）。
- **两步演进**：
  1. **短期（无 ADSP）**：实机验证 `SID 7 0x1310` USBIN 与 Type-C 状态，读取 PM8550B SPMI VADC `0x78f` 做电压曲线估算（无库仑计无法精确读电流 mA 与精确百分比）。
  2. **终极（需 ADSP）**：参考 `sheng` `AdspProbe.cpp` + `ShengBattmgr.c`（owner `32778`, opcode `0x50`），校验小米 13 Pro 4820 mAh 电芯串并联结构与无线充状态。

#### 2. CPU 调频（EPSS）与温控（TSENS）
- **硬件拓扑**：
  - **EPSS（`qcom,cpufreq-epss`）**：3 个独立硬件频域：`0x17d91000`（`freq-domain0` A510）、`0x17d92000`（`freq-domain1` A715+A710）、`0x17d93000`（`freq-domain2` X3），伴随 `dcvsh0..2_int`（SPI `0x1e, 0x1f, 0x13`）。
  - **TSENS（`qcom,tsens-v2`）**：`tsens0@c271000`（16 通道）、`tsens1@c272000`（16 通道）、`tsens2@c273000`（9 通道）及 PM8550/PM8550B 热敏电阻。
- **可行性（高 / 无 ADSP 依赖）**：`NuwaPlatformPower.cpp` 当前为空桩（`nuwa-pmgr=2`）。参考 `sirius_cpufreq.c` 与 `sheng`/`asteroids` `CpuFreqProbe.cpp`，可直接对 `0x17d91000..3000` 读写 EPSS LUT 与 OPP 索引，配合 16 ms 轮询/触摸提频（touch boost）及 `tsens0..2` 温控限频，无需等待 ADSP；若需完整 XNU 调度器 AMP/idle 提示（`sheng` `zzye`/`zzyf`），则需从 XNU 10063/12377 回移至 XNU 8796。

#### 3. 系统时间 / RTC（`QcomPmicRtc`）
- **现状问题**：`8796-nuwa-boot-time.patch` 的 `nuwa_boot_time` 仅是单调计时器（测 `bsd_init` 到 `keybagd` 耗时）。XNU 无 `IORTC` 驱动，导致每次重启日期重置为 **12 月 31 日 4:02**（仅单次开机内依靠 19.2 MHz 时钟递增），直接影响 HTTPS/TLS 证书校验与激活。
- **可行性（高 / 低工作量）**：`asteroids`（同用 PMK8550 + SPMI v7.1）已实机验证 `QcomPmicRtc`——通过 SPMI 读 PMK8550 只读秒计数器（APID 94 需在 `nuwa` FDT 核验）并发布 `IORTC`，结合 `/private/var/db/unixnu-rtc-offset` 持久化时间偏移量。`nuwa` SPMI v7 MMIO 已工作，移植成本极低。

#### 4. 音频（CS35L41 + WCD938x + FSA4480）与震动（HV-Haptics）
- **音频硬件真相（`live.dts`）**：`wsa-macro`/`wsa884x` 在 `nuwa` 上均 `status = "disabled"`。真实链路为：
  - 双 **Cirrus Logic `cs35l41`** 功放（`cs35l41@40` B 右声道、`cs35l41@42` T）挂于 `qupv3_2_geni_se@8c0000 / i2c@880000` + Secondary TDM；
  - **`wcd938x-codec`** 挂于 VA/RX SoundWire（`rx-macro@6AC0000`、`tx-macro@6AE0000`）；
  - **`fsa4480@42`** USB-C 模拟音频切换开关挂于 `i2c@988000`；
  - 后端依赖 **`remoteproc-adsp@03000000`**（`q6prm`/`gpr`）。
  - **可复用资源**：`UniXNU-enuma/package/audio/` 的 `Cs35l41Amp.c` 与 `EnumaGeniI2c.c`（已主机测试）可直接大幅减少 `cs35l41` 与 GENI I2C 开发量；其余需移植 `sheng` ADSP PAS/SMEM/GLINK/GPR、`AudioProbe`、`ShengAudioPlugIn.c` 与 19.2 MHz CoreAudio 时钟补丁，并依赖 `mediaserverd` 脱离 `sig11`。
- **震动硬件真相**：非 I2C AW869x，而是 **`pm8550b@7 / qcom,hv-haptics@f000`**（SPMI SID 7）+ **`swr_haptics@f0170220`**（`rx_swr_master`）。SPMI `0xf000` 预设波形/FIFO 触发可**脱离 ADSP 独立实现**；完整 iOS CoreHaptics 波形流则需等 `rx_swr_master`（音频）与 `d22ap` VirtualAudio 配置（需避开 `oneplus13t` 的 `Invalid Product Type` 坑）。

#### 5. 传感器（ADSP SSC / SEE）
- **硬件真相**：`live.dts` APSS 侧**无任何 I2C/SPI 传感器**（QUPv3 仅 `fts@0`、`nq@28`、`cs35l41`、`ir-spi@0`、`fsa4480@42`、`rtc6226@64`）。全部 IMU、光感、距感、气压、磁力计均位于 **ADSP SSC**（`adspslpi_region@9ea00000`、`qcom,fastrpc-adsp-sensors-pdr`、`qcom,adsp_qrtr` `"IPCRTR"`）。
- **阻塞**：硬依赖 ADSP PAS + SMEM + GLINK + QRTR (`IPCRTR`) + Qualcomm SEE (`SNS_CLIENT_API` protobuf/QMI) + 校准/registry 文件。参考仅 `oneplus13t`（`PaganiSensors`，尚仅主机测试，无实机验证先例）。

---

### 3.3 连接性、USB、Wi-Fi、蓝牙与激活/后台服务

#### 1. USB 状态与可行路径
- **硬件资源**：`ssusb@a600000 / dwc3@a600000`（IRQ SPI `0x85`、`apps-smmu@15000000` SID `0x40`、`dr_mode=otg`）、SM8550 特有 `hsphy@88e3000` + **PM8550B SPMI `eusb2-repeater@fd00`**、以及 `ssphy@88e8000`。Recovery UDC 已驱动 `dwc3`，意味着 UEFI/ABL 交接时控制器处于激活状态。
- **跨机型对比**：
  - `UniXNU` 上游**无** `AppleUSBNCM` / `IOEthernetController` USB 网卡驱动，也无现成 `IOUSBDeviceFamily` / `AppleUSBDeviceMux` prelink 根。
  - `alioth` / `sirius` 已验证 **`QcomXnuUsbDebug`（DWC3 CDC-ACM `1209:316d`）** 串口调试控制台（需注意 `dwc3_poll()` 出错后永久锁死 `d->failed` 的问题）。
  - `pong`（SM8475）实现了树外自定义的 DWC3 `usbmuxd ↔ lockdownd`（TCP `62078`）桥接与 eUSB2 repeater 初始化，但尚未合入 `UniXNU/drivers/`。
- **结论**：**USB CDC-ACM** 是最快落地的实时日志/控制通道；而 **Wi-Fi（`Ath12kWifi`）** 才是日用 IP 联网与 SSH 最现实的路径。

#### 2. Wi-Fi（`Ath12kWifi`）与蓝牙（`QcaBluetooth`）
- **Wi-Fi（SM8550 WCN7850 已在 `sheng` 实机验证）**：
  - `sheng` / `fuxi` 已跑通 Linux `ath12k` + `mac80211` + `cfg80211`（MHI + QRTR + QMI）+ `wpa_supplicant 2.12`（overlay + `launchd` 缓存合并），支持 WPA2-Personal、DHCP 与正常收发（约 12 Mbps 下 / 24 Mbps 上；暂不支持密码持久化记忆）。
  - **`nuwa` 缺口**：(1) 从 `nuwa` FDT 补采 PCIe0/WCN7850 节点、6 路 RPMh 电源轨、GPIO 及固件（`amss.bin`/`m3.bin`/`board-2.bin`）；(2) 配置 PCIe0 Gen2 x1、MSI SPI 与 128 MiB `apps-smmu` DMA 窗口；(3) **`WifiNet.cpp` `Apple80211` ABI 适配**：`sheng` 针对 `24A446`/`21H461`，`nuwa` 须针对 **iOS 16.7.16 (`20H392`)** 重建 `IO80211Family` / `Apple80211` 结构体并匹配 `wifid` ADT `/arm-io/wlan` 节点。
- **蓝牙（`QcaBluetooth`）**：
  - 虽已在 `sheng` 上实现 A2DP/AirPods 并发，但其原生 `bluetoothd` 与 `QcaBTType0.dylib` 适配器硬锁死在 **`ipados-27.0.1-24A446`**（`components.toml:505`），且 `bluetoothd` 被 `nuwa-lite` 禁用。移植到 `20H392` 需逆向适配 20H392 `bluetoothd`/`BlueTool`、补齐 GENI UART 与共享 `WcnPower`，优先级放在 Wi-Fi 之后。

#### 3. `nuwa-lite=2` 禁用服务对日用性的影响
- `package/nuwa-watchdog/nuwa_watchdog_policy.c` 中：
  - **`nuwa-lite=2` 独占禁用**：`com.apple.iconservices.iconservicesagent` → **直接导致桌面 App 图标空白**。由于 `adt.py:90` 已有 `CoreUI` `.09,375dc00` 绕过，`nuwa-lite=2 -> 1` 立即可测图标恢复。
  - **`nuwa-lite=1` 禁用的 30 个守护进程**：含 `bluetoothd`、`identityservicesd`（Apple ID/iMessage）、`fairplayd.A2`（FairPlay DRM/激活关联）、`locationd`（定位/时区）、`CommCenter`、`maild`、`passd`、`photoanalysisd`、`mediaanalysisd`、`mstreamd` 等。
  - **持久化陷阱**：`launchd` 将禁用列表写入 Data 卷 `/private/var/db/com.apple.xpc.launchd/disabled.plist`；修改启动参数后必须显式重写策略或重置 Data，单纯删去参数不会解禁旧项。

---

### 3.4 用户态、应用生态、数据容量扩展与高频崩溃根因清理

#### 1. 两个高频常驻崩溃的新增根因定位（`20H392`）

##### (1) `mediaserverd` `sig11`（`PC = 0`）
- **符号化调用链**（`dyld-cache-20261124`，slide `+0x43dcc000`）：
  `___FigPreloadShadersInternal_block_invoke_2` (`0x1a2061ab4`) → `+[BWCoreImageFilterRenderer _prewarmCoreImagePortraitFilterV1]` (`0x1a2166128`) → `+[BWCoreImageFilterRenderer context:err:]` → `-[CIContext initWithOptions:]` (`0x1949a3114`) → `+[CIContext(Internal) internalContextWithEAGLContext:options:]` → `CI::GLContext::init() + 0xcc`（`0x194b38588: blr x8`，由于无 OpenGL ES 驱动，GL 函数分发表全 0 跳空 `PC=0`）。
- **根因**：`_prewarmCoreImagePortraitFilterV1` 构建未禁用 Metal 的 `CIContext`，`-[CIContext initWithOptions:]` 通过 `MTLCreateSystemDefaultDevice()` 与 `[device supportsFamily:1002]`（`MTLGPUFamilyApple2`）探测 Metal 设备；当前返回 `nil` 因而回落至已废弃的 `GLContext`。
- **解决机制**：
  - **GPU 上线后自动消除**：`AdrenoMetal`（`NativeMetalObjects.rs`）已对 `MTLGPUFamilyApple2 (1002)` 返回 `YES`，一旦 `MTLCreateSystemDefaultDevice()` 非空，`cbnz x23` 将跳过 `GLContext` 走 `CI::MetalContext::init`。但需注意 `NativeBridgeMetalFrontend.mm:4578` 须适配 `20H392` 的 **528 B `_MTLDevice`**（否则继续返回 `nil`），且后续执行人像滤镜编译时需留意 `MTLCompiler.framework` `codeGenRequest(14)` 与 `CoreImage.metallib` 的 `MTLLibraryTypeDynamic` 接口。
  - **CPU-only 临时 4 字节修复（可选）**：`dyld_shared_cache_arm64.09,6a0dc44,e923b96d,c0035fd6` 将 `void +[BWCoreImageFilterRenderer _prewarmCoreImagePortraitFilterV1]`（`0x1a2165c44`）入口替换为 `ret`（调用方不依赖返回值）。

##### (2) `mobileactivationd` `sig5`（`SIGTRAP`）
- **符号化调用链**（`mobileactivationd`，slide `+0xc78000`）：
  `main` (`0x100050624`) → `0x1001bf4a4`（`__os_crash` → `0x1001bf504: brk #0x1`），错误消息 `"Failed to set backup exclusion on container path."`。
- **根因**：`main()` 启动检查 `com.apple.mobileactivationd` 及 3 个 `systemgroup.com.apple.{regulatory_images,mobileactivationd,pisco.suinfo}` 容器的 `NSURLIsExcludedFromBackupKey` 属性；若未设置，则通过 `CoreServicesInternal` 调用 `setxattr(path, "com.apple.metadata:com_apple_backup_excludeItem", "com.apple.MobileBackup", 22, 0, XATTR_NOFOLLOW)`。
  - 在 **`20H392`** 上，`com.apple.mobileactivationd.plist` 以 **`UserName = mobile`（UID 501）** 运行，而 `containermanagerd` 携带 `--system-container-owner=root` 且 Data 种子中 `systemgroup.com.apple.*` 目录属主为 **`0:0 0755`**、**`xattrs=[]`**，导致 UID 501 调用 `setxattr` 触发 `EPERM` 致命崩溃。
  - 交叉核验 `enuma`（`21H461`）：苹果在 `21H461` 将 `com.apple.mobileactivationd.plist` 的 `UserName` 改为 **`root`**，因此得以绕过该 `EPERM`（`e=1 x=0 c=0`）。
- **最小修复方案**：
  - **方案 A（Seed/容器 xattr 修复，无二进制补丁）**：在 Data 种子与目录补齐逻辑中为上述 3 个 `systemgroup` 根目录和 `com.apple.mobileactivationd` 容器预设 `com.apple.metadata:com_apple_backup_excludeItem = "com.apple.MobileBackup"`（22 B），使 `getResourceValue:` 直接返回 `@YES` 跳过 `setxattr`（或调整属主为 `501:501`）。
  - **方案 B（4 字节 `text_fixup`）**：`mobileactivationd,4f9b8,37630036,1f2003d5`（将 `0x4f9b8` 处 `tbz w23, #0, 0x10005061c` 替换为 `nop`，跳过 `setResourceValue:` 失败后的 `_os_crash`；若 `getResourceValue:` 失败则为 `0x4f944`: `9b660036 -> 1f2003d5`）。

#### 2. `installd` 阻塞 `lsd`（`1bfb074`）根因与去绕过路径
- **精确调用链（20H392 `.01 CoreServices` + `InstalledContentLibrary`）**：
  `1c779c4`（NOP `ls.prefs` 等待，等效 `enuma fde9a4`）与 `1bfb074`（NOP `dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER)`，等效 `enuma f5ea30`）位于 `LSEnumerateAndRegisterAllBundles`。在 `0x1bfb074` 之前，`CoreServices` 通过 `NSXPCConnection("com.apple.mobile.installd")` 调用 `-[MIInstallerClient triggerRegistrationForContainerizedContentForOptions:withCompletion:]`；即使出错 `completion` 也应唤醒信号量，唯有 `installd` 接包后未回调才导致 `lsd` 死锁。
- **为什么 `sirius`（`21H461`）无需 `LS_CONTAINER_WAIT` 而 `nuwa`/`enuma` 卡住**：
  `nuwa` 上 `/usr/libexec/installd` 在 `StaticTrustCache` 内且未被 `nuwa-lite` 禁用，但存在两处关键阻塞嫌疑：
  1. `lsd` 在重建数据库期间同步发起 `triggerRegistration...`，同时 `lsd` 又耗时执行大量同步 `MobileGestalt` XPC（`_MGCopyAnswerWithError`），而 `installd`（`_installd`）在注册中又可能反向等待 `com.apple.lsd`、`MobileInstallationHelperService`、`containermanagerd` 或缺失 `mobile/Library/Caches/com.apple.mobile.installd.staging`；
  2. 缺少 `/private/var/staged_system_apps` 迁移（`UniXNU/patches/xnu/zzy-staged-system-apps.patch` `sheng-staged-apps=1`），导致 `installd` / `SystemAppMigrator` 仅见到空的 `/System/Library/AppPlaceholders`。
- **结论**：桌面内置系统应用图标与 Dock 暂不强制移除 `1bfb074`；但**恢复 `Calculator` 等可删系统 App 与实现真实 IPA 安装**必须先加入 `installd` 栈/日志采样定位其 `mach_msg` 阻塞点，并移植 `zzy-staged-system-apps.patch`，随后才能安全移除 `1bfb074`（`LS_CONTAINER_WAIT`）与 `sb_fixup`（`2cda72c`）。

#### 3. 逐应用可用性评估
| 应用 / 组件 | 当前状态 | 阻塞项与解决方案 |
| --- | --- | --- |
| **桌面图标与 Dock** | 白色占位框 | `nuwa-lite=2 -> 1` 恢复 `iconservicesagent`（保留 `.09,375dc00` CoreUI 绕过直到 GPU 上线）。 |
| **设置（`Preferences.app`）** | `通用` 正常；`关于本机` 闪退 | 补 ADT 20B `product-id` 与 `artwork-device-subtype`（`profile.toml:89`）、定位 `About` 等待链及清理 `mobileactivationd` `sig5`；各子页面分别随 Wi-Fi/电池/`zzwb` 权限解锁。 |
| **计算器（`Calculator.app`）** | 缺失 | 纯 UIKit 应用（无强 GPU 依赖），移植 `zzy-staged-system-apps.patch` 并打通 `installd` 注册即可用。 |
| **多指触控与软键盘（`InputUI`）** | 仅单指、键盘未测 | 扩展 `NuwaHidStandin.cpp` 从 1 指至 5–10 指触点；`InputUI` 在 CPU/GOP 下可工作，GPU 上线后 `TextInputUI.metallib` 更流畅。 |
| **Safari（`MobileSafari.app`）** | 不可用 | 4 层硬阻塞：(1) `/System/Cryptexes/OS` 缺失（需移植 `zzyb-native-cryptex-os-view.patch` + 重建 `lsd`）；(2) Launch Constraints（需 `zzyc` `sheng-no-lc=1`）；(3) Metal GPU；(4) `en0` 网络（`WCN7850` Wi-Fi）。 |
| **照片（`MobileSlideShow.app`）** | 不可用 | 依赖 Metal GPU（无 GPU 时 Tungsten `PXCreateContext` `sig6`）、`zizhan` 式零尺寸/ASTC 适配、`mediaserverd` 稳定及解除 `photoanalysisd` 等禁用。 |
| **侧载 / IPA / TrollStore** | 不可用 | `20H392` **已修补 TrollStore 2 依赖的 CoreTrust2 漏洞**；4K 内核下，预装应用走 `make-owner-trust-bundle.py` + 4K `ldid` + `zzyc`（放 Data 卷而非 96 MiB `vendor_boot_a`）；运行期装 IPA 需 `installd` + `appsync` XNU AMFI/MIS 绕过 + 传输通道。 |

#### 4. Data 分区容量升级（`8 GiB` → `64–128 GiB`）
- **存储余量**：`nuwa` UFS LUN0 `userdata`（`sda32`）总计 `~224.07 GiB`；扣除 OS+SystemOS（`~7.87 GiB`）、4 MiB 保护带与 `sheng-log-reserve=1024`（`1 GiB`）后，尚余 **`~215.2 GiB` 自由空间**。
- **扩容路径**：当前 `8 GiB` 稀疏种子在安装系统应用与缓存后会迅速 `ENOSPC`。`RetainedPersist.inc`（`V1-NODUR`）动态按 `pages` 分配内存位图（`64 GiB` 仅占 `2 MiB` RAM、`128 GiB` 仅占 `4 MiB`），可直接通过 **`UniXNU/scripts/seed-data-grow.py --gib 64`** 配合一次 `sheng-data-reset=1` 扩容（packed 镜像仍约 `3.5 MiB`）；若未来切换回具备 FUA 掉电持久化的 `DualBankLogOverlay.h`（`v3`），则需将硬编码的 `Pages = 2097152`（8 GiB）参数化（例如 64 GiB 逻辑容量对应 128 GiB 双 bank 物理空间）。

---

### 3.5 UFS 存储与校验性能优化（`ShengUfs@99d8bcd3` 审计与交叉核验）

交叉核验 `docs/nuwa-ufs-perf-review-20261215.md` 与底层源码审计结果，明确 **UFS 带宽并非当前 `lsd` 停滞或 `SpringBoard` 闪退的主因**（冷启 `verify` 总计仅约 `5.7–6.0 s`、暖启首帧约 `4.9 s`），因此 UFS 改造不抢占 GPU/显示/RTC/Wi-Fi 的 P0 位置；但源码级审计揭示了若干**低风险、确定性的 CPU 与锁持有时间浪费**，直接影响开机速度、`LOAD sys` 占用与多核并发下的 `gHost.lock` 争用。

#### 1. 当前架构与底层瓶颈根因
- **传输与锁结构**：`nuwa` 使用上游 `ShengUfs@99d8bcd3` + retained `V1-NODUR` 拼接（`profiles/nuwa/archives.py:27, 160-748`），与 `fuxi` / `sheng` 同源：单槽（slot 0，掩码中断）、128 KiB 单 PRDT（`kDataMax = 131072`，最多 `32×4K`）、全局 `gHost.lock` 串行化全部 OS/SystemOS 读与 Data 覆写，叠加每窗口 `windowLock`（包住 `read + verify + copy`）以及 `hostRead4k -> bounce -> IOMemoryDescriptor` 双次 CPU 拷贝。
- **关键发现 1 — `corecrypto` 退化为标量 C SHA-256**：`profiles/nuwa/xnu-objects.py:176` 开启 `-DXNU_NATIVE_CS_HASH_CACHE=1`，4K 内核每次加载 16K 签名二进制（含约 `3 GB` dyld 共享缓存）时，`cs_native4k_prepare()` 必须分 1 MiB 块预读并计算 16K+4K SHA-256；同时 `NativeUfsBlock` 对每次读逐 4K 调用 `vr_verify_block()`。然而 `profiles/nuwa/archives.py:1650-1652` 以 **`-DCC_USE_ASM=0 -fno-vectorize`** 编译 `source-corecrypto14-bootstrap`，迫使 `ccsha256_di()` 落回纯标量 C `ccsha256_ltc_di`（约 `6.6–7.1 µs/4K` ≈ `580–620 MB/s`，远低于 ARMv8 Crypto Extensions 的 ~`2–3 GB/s`），同时拉长 `windowLock` 持有时间。
- **关键发现 2 — `IODelay(2)` 每次轮询触发 `thread_block()` 睡眠切换**：`HardwareTransferPort::delay()`（`archives.py:368`）调用 `IODelay(2)`。但 XNU 8796（`osfmk/arm64/cpu.c:802`）中 **`cpu_idle_latency = 0`**，导致 `ml_delay_should_spin()` 恒返回 `FALSE`，`_clock_delay_until_deadline_with_leeway()` 在**每一次** UFS 轮询迭代都执行 `assert_wait_deadline + thread_block()`——带着 `windowLock` 与 `gHost.lock` 进入定时中断与调度器上下文切换。这直接解释了稳态小块读（1–1.5 blocks/req）高达 `209–2,685 µs/req` 的表观延迟。
- **关键发现 3 — 过宽的 `CombinedRead::issue` Cache Maintenance 与 MMIO**：`archives.py:557, 585` 对整块 `[0, kDataOffset + dataBytes)` 执行 `dc civac`（`cacheCivac`），冲刷了未使用的 `[64, 4096)` / `[5120, 8192)` 间隙以及读方向的 `dataBytes`；且发射前调用两次 `guard()`（每条命令 **32 次** MMIO 读）。

#### 2. 分级优化清单（严格“先度量、再按低风险到高门控实施”）
| 优先级 | 优化项 | 代码锚点与改动要点 | 预期收益与风险控制 |
| :--- | :--- | :--- | :--- |
| **Priority 0（零风险归因）** | **连续 warm 启动 A/B + `D1` 诊断拆分** | (1) 连续跑第二次 `data_reset=false` 并对比 `banner=0` / `diag_sb=false`，确认 ~`3.06 GB` 暖启读量是否每次重建 LS DB 以及诊断绘制对 `LOAD sys` 的贡献；<br>(2) 在 `BootProgress.c:1100`（解除 80 列对 `total` 截断）拆分 `native_ufs_read_ticks` 为 `gHost.lock` 等待 / `issue()` 服务 / `polls` 次数，增加 `blocks` 直方图与重读计数。 | **零 I/O 风险**：为后续所有 P2 项提供决定性门控数据；注意**切勿**将 `sheng-log=1` 与持久化验证同开（会强制 `RetainedPersist.inc` 退回 `mode=0`）。 |
| **Priority 1（低风险确定性收益）** | **启用 ARMv8 SHA-256 硬件加速（去除 `-DCC_USE_ASM=0`）** | `profiles/nuwa/archives.py:1646-1652`、`UniXNU/kits/VerifiedRoot/adapters/xnu_crypto.c:7-13`。开启 ARMv8 Crypto Extensions / NEON SHA-256 替代标量 `ccsha256_ltc_di`。 | **预计 3×–4× 哈希提速**（`vr_verify_block` 冷启 ~`5.7–6.0 s` → ~`1.5–2.0 s`，并同步加速 `cs_native4k_prepare` 共享缓存预校验与缩短 `windowLock`）。需在 `-mno-implicit-float` / `-mgeneral-regs-only` 编译前提下核验内核 FPSIMD/NEON 保护并通过 `test-corecrypto14-post.py`。 |
| **Priority 1（低风险）** | **收窄 `CombinedRead::issue` cache maintenance（`C1`）与削减 `guard()`** | `archives.py:557, 585`、对比 `enuma` `RootCommands.h:87-108`：clean 仅覆盖 UTRD（64 B）+ UCD/PRDT + 写方向 `dataBytes`；完成后 invalidate 仅覆盖 response UPIU（512 B）+ 读方向 `dataBytes`（按 64 B cacheline `& ~uintptr_t(63)` 对齐）；视 `D1` 结果将二次 `guard()` 从 32 次 MMIO 读减半至 16 次。 | 每次读省去约 `8 KiB` 间隙 + 至多 `128 KiB` 无效 `dc civac`，对 1-block 小读收益尤显；保持 `failures/integrity=0`。 |
| **Priority 2（由 `D1` 数据门控）** | **有界自旋轮询先于 `IODelay(2)`（`P1`）** | `archives.py:368`、`TransferPoll.h:11-28`、`osfmk/arm64/cpu.c:802`。在回退 `IODelay(2)`（`thread_block`）之前，加入前 `50–150 µs` 有界自旋（`cntpct_el0` / `WFE` / `IOPause`）。 | 将小请求 `read` 延迟从 `200+ µs` 压回真实 UFS 闪存服务时间（~`50–80 µs`），消除持锁睡眠与 `SCHED` 唤醒抖动；必须严格有界以防饿死同核可运行线程/IRQ。 |
| **Priority 2（由 `D1` 数据门控）** | **Opt-in `verifiedBits` 位图（`V1`）** | `NativeUfs.cpp:1643-1664, 1884-1905`（参考 `enuma` `NativeUfs.cpp`）。每 4K 块 1 bit（8 GiB 仅约 `256 KiB`，分配失败 fail-closed），`VR_OK` 后置位跳过重读校验。 | 仅在 `D1` 证明重读率高时启用（一次性冷读无收益）；改变只读介质校验契约，须经 reviewer 签署确认。 |
| **Priority 2（由 `D1` 数据门控）** | **128 → 256/512 KiB 单次传输（`M1`）+ `DirectPageCache` + 去双拷贝** | (1) `RootTransportLayout.h` / `archives.py:473` 扩大 `kDataMax`（减少 `cs_native4k_prepare` 1 MiB 顺序读命令数 2×–4×）；<br>(2) `RetainedPersist.inc` / `NativeRamBlock` 增加 `DirectPageCache`（16 MiB LRU）与 `kStagePages`（32→128）；<br>(3) 在保证“未校验 DMA 不外泄、校验期间缓冲不被篡改”下合并 `bounce`→`IOMemoryDescriptor` 拷贝。 | `M1` 仅在 `D1` 显示 32-block 截断占比高时启用；`DirectPageCache` 降低 `sheng-data-persist=2` 写阶段锁争用；去双拷贝省去每 128 KiB 一次 `memcpy`。 |
| **Priority 3（明确暂缓）** | **高风险结构改造（禁止盲改）** | 多槽位/中断驱动完成、修改 UFS HS-Gear / lanes / Auto-Hibern8 / GCC 时钟 / HC 复位（`GccUfs.h:26-29`）、SMMU 旁路下直接 DMA 至调用方页、关闭 `XNU_NATIVE_CS_HASH_CACHE`。 | 前两项未取证且易致链路挂死或引入跨槽超时孤儿；后两项分别破坏 SMMU 校验安全边界与 4K 内核运行 16K 二进制前提。 |

---

## 4. 关键硬件资源与代码锚点汇总表

### 4.1 `nuwa`（SM8550）核心硬件资源映射

| 子系统 | DT 节点 / 设备 | 基址 / ID / 参数 | 实机状态与备注 |
| --- | --- | --- | --- |
| **CPU 调频 (EPSS)** | `qcom,cpufreq-epss` | `0x17d91000` (A510), `0x17d92000` (A715+A710), `0x17d93000` (X3); SPI `0x1e/0x1f/0x13` | 待实现；无 ADSP 依赖 |
| **温控 (TSENS)** | `qcom,tsens-v2` | `tsens0@c271000` (16ch), `tsens1@c272000` (16ch), `tsens2@c273000` (9ch) | 待实现；无 ADSP 依赖 |
| **GPU / GMU / SMMU** | `a740` (`0x43050a01`) | GPU `0x3d00000`, GMU `0x3d6a000`, GPUCC `0x3d90000`, SMMU `0x3da0000` (SID `0,1`, GMU `5`), `aop-cmd-db` `0x81c60000`, microcode `0x9b09a000` | **Step 1–3 已 PASS**（24 SMR/22 CB 空闲，`bank=0, ias=48, sp=11`） |
| **显示控制器 / DSI0** | `mdss_dsi0` / `samsung,amb673cp01-m2` | DPU `0xae01000` (`VIG0/1`, `CTL0`), DSI0 `0xae94000` (`v2.7`), `apps-smmu@15000000` | **背光 DCS `0x51` 已验证**；息屏/Vsync/DPU 直出待做 |
| **SPMI v7 / 电源键 / 电池 / 震动 / RTC** | `qcom,spmi@c42d000` / `pm8550b@7` / `pmk8550` | Observer `0x0C440000` (stride `0x8000/0x20`, 1024 APIDs), cnfg `0x0C42D000`; 按键 `PPID 0x013`; USBIN `SID 7 0x1310`; VADC `0x78f`; Haptics `0xf000..0xf200` + `swr_haptics@f0170220`; RTC PMK8550 | **按键已验证**；电池 stride 已修（模拟态）；RTC/Haptics 待做 |
| **ADSP (电量/音频/传感器)** | `remoteproc-adsp@03000000` | `qcom,kalama-adsp-pas`, `adspslpi_region@9ea00000`, `PMIC_RTR_ADSP_APPS`, `qcom,adsp_qrtr` `"IPCRTR"` | 未开始；为 QBG 真电量、音频、SSC 传感器共同前置 |
| **音频** | `cs35l41` / `wcd938x` / `fsa4480` | `i2c@880000` (`cs35l41@40/42` + Sec TDM), `rx-macro@6AC0000` (`rx_swr_master`), `tx-macro@6AE0000`, `i2c@988000` (`fsa4480@42`) | 未开始（`wsa884x` 在 `live.dts` 为 `disabled`） |
| **USB (DWC3 + eUSB2)** | `ssusb@a600000` / `dwc3@a600000` | IRQ SPI `0x85`, `apps-smmu` SID `0x40`, HS PHY `0x88e3000`, SS PHY `0x88e8000`, PM8550B `eusb2-repeater@fd00` | Recovery UDC 激活；XNU 侧未接入 |
| **Wi-Fi / 蓝牙** | WCN7850 (`17cb:1107`) | PCIe0 + GENI UART | FDT PCIe/WCN 电源与 GPIO 节点待提取 |
| **UFS 主存储与 `userdata`** | `ShengUfs@99d8bcd3` / LUN0 `sda32` | `kDataMax=131072` (1 PRDT, 32×4K), 单槽轮询 (`IODelay(2)` / `cpu_idle_latency=0`); `userdata` 总计 `~224.07 GiB`，自由 `~215.2 GiB`（Data 窗口 `8 GiB`） | `V1-NODUR` 多核持久化正常；可扩至 `64–128 GiB`；待解 `-DCC_USE_ASM=0`、`C1`/`P1` 优化 |

### 4.2 代码与参考仓库锚点汇总

| 领域 | `UniXNU-nuwa` 现有位置 | `UniXNU` / `UniXNU-enuma` 可复用参考 |
| --- | --- | --- |
| **GPU 内核与用户态** | `patches/gpu/xnu/series`, `patches/gpu/0001..0003`, `package/nuwa-gpu/*`, `out/gpu-ios16-20261214/` | `UniXNU`: `sheng` (`ShengGmuVotes.c`, `Adreno740`, `NativeGOPPresenter.cpp`, `make-gpu-addon.py`, `prime-list.txt`); `asteroids` (`T40d`, `T64`/`T65`); `alioth` (`NativeSandboxGrantProcess`) |
| **显示背光 / 息屏 / Vsync** | `package/power/NuwaBacklight.cpp`, `package/NuwaLegacyDisplay.cpp`, `scripts/host/NuwaDisplayRefresh.h` | `UniXNU`: `asteroids` (`PanelProbe.cpp`, `AsteroidsBacklight.cpp` T37/T51); `alioth` (`BacklightProbe.cpp`); `sheng` (`DisplayTimingProbe.cpp`, `sheng-vsync=120`, `sheng-dpu-scanout=2`) |
| **CPUfreq / 温控 / RTC** | `package/power/NuwaPlatformPower.cpp`, `package/power/BootResetCore.h`, `patches/xnu/8796-nuwa-boot-time.patch` | `UniXNU`: `sheng` (`CpuFreqProbe.cpp`); `sirius` (`sirius_cpufreq.c`); `asteroids` (`QcomPmicRtc` + `CpuFreqProbe.cpp`) |
| **ADSP / 电池 / 音频 / 震动 / 传感器** | `package/power/NuwaBattery.{h,cpp}`, `package/power/NuwaButtons.cpp` | `UniXNU`: `sheng` (`AdspProbe.cpp`, `ShengBattmgr.c`, `AudioProbe.cpp`, `ShengAudioPlugIn.c`); `oneplus13t` (`PaganiAdsp`, `PaganiHaptics`, `PaganiSensors`); `UniXNU-enuma`: `Cs35l41Amp.c`, `EnumaGeniI2c.c` |
| **USB / Wi-Fi / 蓝牙** | `dts/nuwa.dts`, `docs/nuwa-fdt-resources-20261126.md` | `UniXNU`: `alioth` (`QcomXnuUsbDebug`); `pong` (`services129..142` eUSB2+`usbmuxd`); `sheng` (`Ath12kWifi`, `QcaBluetooth`) |
| **UFS 性能与核校验** | `profiles/nuwa/archives.py` (`99d8bcd3` splice, `-DCC_USE_ASM=0`, `cacheCivac`, `IODelay(2)`), `xnu-objects.py` (`XNU_NATIVE_CS_HASH_CACHE=1`), `package/boot-progress-r12/BootProgress.c`, `package/nuwa-data-write/RetainedPersist.inc` | `UniXNU`: `kits/VerifiedRoot/adapters/xnu_crypto.c`; `osfmk/arm64/cpu.c:802` (`cpu_idle_latency=0`); `UniXNU-enuma`: `RootCommands.h:87-108`, `NativeUfs.cpp` (`verifiedBits`), `DirectPageCache.h` |
| **用户态 / 扩容 / 系统补丁** | `profiles/nuwa/{adt.py,payload.py,variant.json}`, `package/nuwa-watchdog/nuwa_watchdog_policy.c`, `package/nuwa-data-write/RetainedPersist.inc` | `UniXNU`: `scripts/seed-data-grow.py`, `scripts/make-owner-trust-bundle.py`, `patches/xnu/zzy-staged-system-apps.patch`, `zzyb-native-cryptex-os-view.patch`, `zzyc-owner-skip-launch-constraints.patch` |

### 4.3 `20H392` 关键二进制偏移与补丁状态汇总

| 目标二进制 / 模块 | 偏移 / 符号 | 用途与状态 |
| --- | --- | --- |
| `dyld_shared_cache_arm64.01` (`CoreServices`) | `0x1c779c4` (`VA 0x181cd39c4`) | **现役 (`ls_fixup`)**：跳过 `com.apple.launchservices.prefs` 阻塞 |
| `dyld_shared_cache_arm64.01` (`CoreServices`) | `0x1bfb074` (`VA 0x181c57074`) | **现役 (`ls_fixup`)**：跳过 `dispatch_semaphore_wait(installd)`（装容器应用/恢复系统应用前待移除） |
| `dyld_shared_cache_arm64.09` (`CoreUI`) | `0x375dc00` | **现役 (`ls_fixup`)**：跳过 `+[CUIShapeEffectStack sharedCIContext]` 防无 GPU 时 `CI::GLContext::init` 崩溃（`AdrenoMetal` 上线后移除） |
| `dyld_shared_cache_arm64.09` (`CMCapture`) | `0x6a0dc44` (`0x1a2165c44`) | **待用可选 CPU 补丁**：`+[BWCoreImageFilterRenderer _prewarmCoreImagePortraitFilterV1]` 改 `ret`（绕过 `mediaserverd` `sig11`；GPU 上线后自愈） |
| `dyld_shared_cache_arm64.21` (`MadGate`) | `0x637dd04`, `0x637dd14` | **现役 (`madgate_fixup`)**：防止 `SpringBoard`/`lsd` 在 `copyActivationRecord:` 卡死 |
| `SpringBoard` | `0x2cda72c` | **现役 (`sb_fixup`)**：NOP `SBApplicationController` `removeObject:`（待与 `1bfb074` 一并清理） |
| `/usr/libexec/mobileactivationd` | `0x4f9b8` (`0x10004f9b8`) | **待应用修复（Option B）**：`37630036 -> 1f2003d5` 绕过 `setResourceValue:@YES` 失败崩溃（或 Option A 在种子预设 22 B `com.apple.MobileBackup` xattr） |
| `QuartzCore` / `Metal` (`20H392`) | `_MTLDevice` = **528 B** | 已编入 `patches/gpu/0001`，`NativeBridgeMetalFrontend.mm:4578` 不可误用 iOS 17 的 536 B 检查 |
| 供体 `IOMobileFramebufferLegacy` | `0x5c1b838` (`native_legacy_vsync_notify`) | **待绑定**：修复 `(count, timestamp, interval)` 参数序与 `IOWorkLoop::runAction` 串行域以启用 Vsync/120 Hz |
