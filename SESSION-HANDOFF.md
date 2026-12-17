# nuwa 会话交接与阶段进度 — 2026-12-17

- **设备与槽位**：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa` / SM8550，iOS 16.7.16 `20H392`，XNU `8796.141.3`）。**双槽隔离**：`slot a` 永久保留原厂 HyperOS（`OS4.0.0.44`），**`slot b` 运行 UniXNU iOS**（`boot_b = firmware-2.bin`、`vendor_boot_b = vendor-boot-0.bin`、`userdata = userdata-root.simg`）。**强制刷机/重启规则**：每次 `fastboot -s <nuwa-serial> reboot` 前必须先执行 `fastboot -s <nuwa-serial> set_active b`；每轮上机先核查确认越过 Apple Logo 且 `flips > 3`，采齐 `COM3` 日志后第一时间 `reboot-fastboot` 退回 `fastboot` 待机；每次刷机前必须先通过独立 Scheme B 静态复核（`PASS`）。
- **最新实机里程碑（`main`）**：
  - `3089fc1`（`107612c7…`）：Adreno 740 硬件 Metal 锁屏与桌面实机通过（`z=0/0`、`rbbm=1`、`flt=0`）。
  - `2d99b76`（`4D339BE9…`）：SM8550 3+4+1+L3 EPSS 逐核动态 DVFS + 开机 Boost + Adreno 740 GMU HFI DCVS 实机通过。
  - `3e2c06a`（`2E21EC39…` / `993B530E…`）：**全自动 USB 调试闭环实机打通**（`COM3` 免驱双向日志 + `reboot-fastboot` 零触碰直达 `<nuwa-serial> fastboot`），默认切换 `diag_banner: false` + `diag_sb: false`。
  - `be5f500`（`71F3553C…`）：**DPU 9.2 硬件零拷贝直出实机通过**（`flips=1246 dir=1246 cpy=0`）、**面板 120Hz DCS 切换通过**（`hz120=0`）、OLED 凹曲线背光 LUT、边缘手势 `kEdgeY=180px`。
  - `20b2b85`（`EAD799D7…`）：`mobileactivationd sig5` 清零、`mediaserverd sig11` 修复、`vy=0` 遥测。
  - `c911cf0` / `3d4d9be` / `dfeebb9`：**ADSP 真实电量与温度全通 + `t=7s` 欠压复位根治 + `mediaserverd` 0 崩溃**（`ADSP st=5 bat=6% 3350mV 1417mA 29.6C ... n=31`，`IOSleep(6000)` 错峰 + SMEM 预清零，`CMCapture` 绕过后 `t=114s crashes=0`）。
  - `fdd6b89` / `7658099` / `723387f`：**零菜单自动持久化（`timeout=1`）+ `NuwaUsbDebug` `stopEp0()` 拔插/软重连修复 + 独立 `package/NuwaBootPrefs.c`**（一次性清理壁纸黑缓存 + 写入 `com.apple.purplebuddy.plist` 跳过引导）。
  - `ef88000` / `80ed778` / `fea0f99` / `5c62308` / `d4f7ef1`（`19555E23…`）：**峰值帧率翻倍至 `86.5 FPS`（`w8` 腰斩至 5.1%）**、`madgate_fixup` 移除、**SM8550 `tsens-v2` 测温 + 主动迟滞温控护栏实机通过**（CPU 从 `86.4°C` 稳压至 `54.2°C`，`cap=100%/L8`）。
  - `1d3e644`（`D686F47B…`）：**满血 120Hz 实机突破（`pk=119.7 FPS`、`avg=65.0 FPS`、`w8=0/3781`、`t=307s crashes=0`）** — AMP 2-cluster 大小核调度 + `adt.py` 8 核 `cluster-type` 构建后硬断言、`DEVELOPMENT` 热点裁剪、`NuwaAudio.driver` 第四路 `bindfs` 挂载实机通过（`au=5/0`）、平滑 PI 温控（稳态 `44.7°C`）、默认开启 36 KiB 预映射零分配 `nuwa-panic-fastboot`、WCN7850 8 路投票时钟、`NuwaSpeaker` `ldob15` 上电 + I2C 总线扫描、`timeout=3`、酷态科 10 号实测 9–13W。`display-scale=2` 已实测否决并撤回 `3`。
  - **2026-12-16 晚（`fc74dc6` / `2b1e128` / `79a9e11`）**：`udid-version = 2` 根治 `data_reset` 后 20 分钟 `lsd` 建库卡死（缩至 ~25s 直进锁屏，0 崩溃）；落地 `uiReady` 防欠压门控、开机 320 DBV 压暗与 `backboardd` 记忆亮度自动恢复。
  - **2026-12-17 无人值守全栈迭代 R51–R58（`35baba6` → `HEAD`，全部 Scheme B `PASS`，18/18 单测通过，`<nuwa-serial> slot b` 实机 `crashes=0`，安全停在 `fastboot 4162 mV`）**：
    - **双 CS35L41 外放 + `NuwaAudioService` / `NuwaAudio.driver` HAL 联调（`35baba6`, `152a496`, R51b–R58）**：
      - 新增内核 `IOService "NuwaAudio"` + `NuwaAudioUserClient`（`NuwaAudioAbi.h`/`NuwaAudioService.cpp`）与用户态 `NuwaAudio.driver`（`NuwaAudioDriver.c` + `scripts/build_nuwa_audio_hal.py` 0.5 s WSL 离线重编签名），实机打通 **`AUD svc=1/1/0/3 ld=1 vol=1000/1 m=1`**；
      - 在 `profiles/nuwa/payload.py` 加入与 `DarwinBoot.c` 完全一致的 **`NGPUADD2` + `ValidTrustCaches` 构建期硬门禁**（杜绝畸形 payload 入包）；
      - 加入 `VirtualAudio.plugin` non-PAC arm64 dyld rebind（禁用 `siri_ducking_for_speaker`、捕获 2 处 C++ throw、新增 `fopen`/`IORegistryEntryFromPath`/`AudioGetHostClockFrequency` 24 insn+1-level 扫描）并在 `profiles/nuwa/adt.py` 补齐 donor `d22ap` `/product/builtin-mics=4` 与 `/product/audio`（待 R58 实机采回 throw 偏移与缺失路径以解锁 `StartIO`、控制中心音量条与 Settings -> Ringtone 真出声）。
    - **WCD938x 麦克风 Stage 2b 实机采到非零 48 kHz 真实模拟语音流（`35baba6`, R51b）**：
      - 修正 `SWRM_DP2_PORT_CTRL_2_BANK (0x1228)` Lane 2 配置与 Route B `AMIC3/ADC2` 通道匹配 → 实机返回 **`mic=7/100/95328/19~22/1759~1824`**（100/100 周期 = 95,328 B，约 1,800 个非零 16-bit 采样）；已在 `NuwaAudioDriver.c` 补齐 `kObjStreamIn` 环读，待接入 `NuwaAdsp.cpp` 持续全双工录音服务。
    - **WCN7850 Wi-Fi Stage 2a 突破 `MHI_STATE_M0 (0x201)` + `EE=1` SBL 零错（`5462e4f`, `dc72fba`, R51b–R56b）**：
      - BHI `BHI_IMGTXDB` 前预编程 MHI 上下文、补齐 `0x3008` 后 EP BAR0/ASPM/MSI/RC+EP `BUS_MASTER` 恢复与 `MHICTRL=2`、`erdb <= 0x200000 - 16`、`eventAck()` ER0/ER1 排空、128 KiB BHIe 向量表及 `WLAN_EN` 冷复位，彻底消除 `0xEF0E0003` 与 `SYSERR` → 实机稳定达成 **`WIFI st=14 ... mhi=1000000/201 bhi=100/224 ee=1 err=0`**；下步移植 `FuxiWifiMhi.cpp` 转换型 Stage-1 SMMU CB（`0x80000000`）+ DWC iMSI（SPI 141）攻破 `BHIE_TXVECSTATUS == 0` 进 `EE=2` AMSS，再对接 `Ath12kWifi`/`en0` 上网。
    - **前摄 `OV32C` 电源修复（`152a496`, R56b）**：修正 `NuwaCamera.cpp` `rpmhSetVrm()` 对 `mode == 0` 仅发 2 条 VRM 命令（`ldom3`），仍 `front=0000`，下步核查 `gpio104`/`gpio208`/`gpio209` TLMM 回读。
    - **基带 MPSS Stage 1b（R50–R57）**：`modem_dtb`（PAS `0x26`）与 `modem.mdt`（PAS `4`, `span=264MB`）均返回 TZ `0xFFCFFFBB`；实测证实直接 EL1 读 `tz-log@0x146AA720` 会触发 XPU 复位（已回退），下步按 Linux 主线接入 TZ SHM Bridge（`SMC 0x42000C1C`）+ `cx.lvl`/`mss.lvl` ARC + AOP QMP `modem: on`。
  - **2026-12-17 无人值守全栈迭代 R37–R50（`f66e763` → `1308793`，全部 Scheme B `PASS`，18/18 单测通过，`<nuwa-serial> slot b` 实机 `flips=88, crashes=0`，安全停在 `fastboot 4198 mV`）**：
    - **双 CS35L41 外放 Stage 2 实机出声打通（`90ca73f`, R43–R46）**：
      - 打通 AudioReach `adsp_apps` `SPF READY`（`spf=1/2001007`）、5/5 `PRM` 投票（`prm=1f`，含 `SEC_MI2S_IBIT 0x102 @ 1.536 MHz`）及 4 KiB GLINK 远端意图；
      - 按 SM8550 双图拓扑（`SG 0x4005` `I2S_SINK 0x6051` + `SG 0x4001` `WR_SHMEM -> PCM_DEC -> PCM_CNV -> 0x6051`，`CONTAINER_GC=0x0B001001`，`LPAIF=0, I2S_SD1=2`，`0xD0000000` 64 KiB 低位 WC DRAM + `apps-smmu` EXIDS-aware 共享 bypass CB `banks-1`）与双 CS35L41 I2S 16-bit 48 kHz（`-12 dB`，`PWR_CTRL2=0x21`, `PWR_CTRL1=0x01`）实机播通 1.5 s 750 Hz 立体声测试音：**`tone=10/150/150/0`**、**`SPK st=3 id0=00035a40/b2 id1=00035a40/b2 act=1->0 irq=400000/400000`**（150/150 周期零错返回、双功放 `PLL_LOCK_EINT1` 锁定且故障位 `0x800000C6 == 0`）。下步接通 `NuwaAudio.driver` 共享环实现 iOS 系统音频实时播放。
    - **WCD938x 麦克风 Stage 1 枚举 + Stage 2a 48 kHz 录音通路打通（`90ca73f` + R47–R49）**：
      - 补齐 `bobb1`/`ldob15` 供电、LPI TLMM `0/1/2/14` + LPI Slew `0x0725A000`、VA/TX 宏完整时钟复位脉冲、`TX_CORE_CLK (0x30c) @ 19.2 MHz COUPLE_NO` 与 `va_swr_master@0x06D30000` v2.0.0 `SWRM_V2_0_CLK_CTRL (0x5060)` 启动 → 实机成功枚举 **`swr=2000000/2081 wcd=4/1170223/d`**（Qualcomm `0x0217` / WCD938x `0x010d` 设备 1 在线）；
      - 接入 WCD938x SoundWire 命令 FIFO + `AR_SG_MIC (0x4007)` / `AR_SG_CAPTURE (0x4003)` Codec DMA TX3 录音双图 → 实机稳定返回 **`mic=7/100/95328/0/0`**（100/100 周期、95,328 B = 99.3% 满帧率 48 kHz 单声道流；模拟麦输入全零待核查 `nuwa` 实际 AMIC/DMIC 物理走线及补 `kObjStreamIn`）。
    - **WCN7850 Wi-Fi Stage 2b 推进（R47–R49）**：补齐 `gcc_pcie_0_cnoc_sf_axi_clk`（`0x52008` bit 6）、EP ASPM 禁用、将 BAR0 移入 `sm8550.dtsi` MEM 窗口 `0x60400000`、加入 `ath12k_pci_sw_reset()` 预初始化并将 512 KiB SBL 切换至已验真的低位 WC DRAM `0xD0100000` + EXIDS-aware 共享 bypass CB；实测 **`WIFI st=13 err=ef0e0003/d0100000/0/0 dbg=0/80000`**（PBL 识别整段 `0x80000` SBL，待攻关 `0xEF0E0003` 进 `EE=1` SBL → `EE=2` AMSS → `en0`）。
    - **基带 MPSS Stage 1b 元数据与 `modem_dtb` PAS 探测（R50）**：在 `NuwaBaseband.cpp` 接入 `q6_mpss_dtb_region@9b000000`（PAS `0x26`）与 `modem.mdt`（PAS `4`）探测，实测解析出精确 **`span=264MB`**（`0x8A800000..0x9B000000`），两路 TZ `PAS_INIT_IMAGE` 返回 `-3145797`（`0xFFD000BB`，待补 `cx.lvl`/`mss.lvl` RPMh ARC 投票与 `VMID_MSS_MSA` 内存归属）。
  - **2026-12-17 无人值守全栈迭代 R23–R36（`b9d7bca` → `5b237d6`，全部 Scheme B `PASS`，18/18 单测通过，`<nuwa-serial> slot b` 实机 `crashes=0`，安全停在 `fastboot 4254 mV`）**：
    - **ADSP 真实电量完全恢复（`68a65ed`, R31）**：补齐 `PAS_AUTH_AND_RESET` 前 RPMh ARC `lcx.lvl`/`lmx.lvl` 电源域投票、`kAdspSize = 72.5 MiB` 对齐、只读 SMEM item `429`（`smp2p-adsp` `slave-kernel` `ready` 等待）及 GLINK `VERSION`-before-`OPEN` 时序 → 实机恢复 **`ADSP st=5 bat=91% 4257mV 677mA 31.5C bst=1 usb=1/4999mV/353mA(max500) n=22`**，零欠压复位。
    - **熄屏加速充电与 USB SDP 输入限流实机验真（`b391e4f`, `39e05fe`, R32–R34）**：接入 `pmic_glink` `kOpUsbPropSet (0x33)`（默认 `nuwa-usb-sdp-ma=900`）+ 熄屏（`blReq == 0`）提速限流，COM3 `bl 0` 实测硬件充电限流由 `max500` → **`max3000/lim3000`** 且 `ADSP` 连续轮询稳定不断链。
    - **AudioReach GPR 通道 `adsp_apps` 打通（`b391e4f`, `39e05fe`, `16cc7a6`, R32–R36）**：复用 SMEM `0<->2` GLINK 环打开 `lcid=2` `"adsp_apps"`，实机 **`gpr=5/121` → `gpr=5/8`**（32 槽意图队列 + 异步 `pollOnce()` 捕获，`crashes=0`）；下步通过 PRM `TX_CORE_CLK (0x30c)` 枚举 WCD938x 麦克风并推送双 CS35L41 Secondary TDM1 测试音。
    - **后置三摄 Sensor Chip ID 实机全通（`b9d7bca`, R25–R28）**：按 Linux 主线 `i2c-qcom-cci.c` 修复 CCI 队列寄存器偏移/操作码与 NACK 复位恢复 → 实机一次读出 **3/4 颗真实传感器 Chip ID**：**`CAM st=4 cci=10070000/10070000 r=8 wide=102109 tele=5b38 ultra=3d7b38 err=0`**（广角 IMX989 `0x10`、长焦 S5KJN1 `0x2D`、超广角 S5KJN1 `0x3D`）；前摄 `OV32C`（`gpio208/209` `aon_cci`）待核查 `aon_cci` 路由。
    - **基带 MPSS Stage 1 固件与 SMEM 盘点实机通过（`b9300e7`, R28）**：新增 `package/baseband/NuwaBaseband.{h,cpp}`，实机 **`BB st=3 dtb=4044 mdm=6364 smem01=507904`**（`modem_dtb.mdt`、`modem.mdt` 与 SMEM `0<->1` 496 KiB 分区均就绪）。
    - **WCN7850 Wi-Fi Stage 2b 深度排查（`5b237d6`, R29–R36）**：补齐 Linux `pcie-qcom.c` `PARF_SYS_CTRL` Master AXI 唤醒位（`BIT 10/12/13`）、`PARF_AXI_MSTR_WR_ADDR_HALT_V2 = 0x1F`、`PARF_Q2A_FLUSH = 0`、`PARF_BDF_TO_SID BYPASS=1`、RC `BAR1 = 4 GiB` 及 `BHI_ERRDBG2/3` 诊断；实测 **`err=ef0e0003/a0000000/400/0 dbg=0/8000`**（证实 PBL 首笔 32 KiB 入向 DMA 读失败且 SMMU 零 fault，后续需重点排查 PCIe0 入向 iATU/PCIE QTB 或对接上游 `Ath12kWifi`）。
  - **2026-12-17 无人值守全栈迭代（R1–R22：`624f64a` → `7c74219`，全部 Scheme B `PASS`，18/18 单测通过，`<nuwa-serial> slot b` 实机 `flips=179, pk=59.3 FPS, crashes=0`，安全停在 `fastboot 4318 mV`）**：
    - **GPU 每进程硬件 TTBR0 (`tableMode=2`) + 稳定性根治（`624f64a`, `263b5b8`）**：`qcom_scm_set_gpu_smmu_aperture` (`cp_ap=1/0/0/2`) 实机生效，解锁滑动实测峰值 `59.3 FPS`、`avg=31.2~47.0 FPS`、`low1=30.6 FPS`、`MTL op=7 c=2170 r=P4 e0`；新增 `/private/var/ngpu/debug/no-surface-flush` 消除 `backboardd sig=10`；修正 Audio HAL 挂载点 `/System/Library/Audio/Plug-Ins/HAL` 与 Apple `CFPlugInCOM.h` `E_NOINTERFACE`/`E_POINTER`（`au=5/0`）；背光底限调至 `200 DBV`。
    - **真实硬件 RTC（`39e7d8e`, `a7e7daf`）**：读取 `PMK8550` SPMI RTC（`SID=0, PPID=0x061, 0x6148..0x614B`）并同步 `clock_set_calendar_microtime`（`rtc=41048/2`），无网冷启/重启均显示真实时间（实拍截图 `Wednesday, December 16 11:59`）。
    - **COM3 全自动测试基础设施（`0848374`）**：落地非阻塞 `tap`/`swipe`/`key` 合成注入、workloop 串行化 `snap [preview|full]`（IEEE CRC32 + `NUWABIN1` 帧头）、严格白名单只读 VFS `ls`/`cat`/`klog`/`crash`、零热路径开销 `NuwaFrameTrace`（导出 Perfetto JSON）、主机端 `scripts/nuwa_autotest.py` 及 ASan+UBSan 单测（全通）。
    - **桌面空白 `Waiting...` 小组件根治（`45d3e1a`）**：移植 `UniXNU` `zzy-staged-system-apps.patch` 至 XNU 8796（`patches/gpu/xnu/8796-zzy-staged-system-apps.patch`），实机首次启动 `sa=2/3840/0/0`（3840 个文件零错迁入 Data 卷），次启 `sa=3/0/0/0` 标记秒跳。
    - **曲面屏边缘防误触（`f1a55fc`）**：`NuwaTouchProbe.cpp` 增加左右 28px 曲面边缘防误触（`ry < 30000 && (rx < 280 || rx > 14120)`，向内移动 `>= 24px` 放行，不拦截底部 Home 条）。
    - **双 CS35L41 外放 Stage 1 完成（`659a84d`, `f1a55fc`）**：修复 SM8550 TLMM `EGPIO_ENABLE` bit 12（释放 GPIO 182/183）及 6 处 CS35L41 寄存器地址，实机 **`SPK st=3 fw=303 id0=00035a40/b2 id1=00035a40/b2 rc=0/0`**（两颗 Rev B2 芯片 ID 读取与寄存器初始化全通；Stage 2 ADSP AudioReach 出声待推进）。
    - **ADSP AOP QMP 握手修复（`cb402f7`, `7c74219`）**：修正 `qcom_aoss.c` `qmp_open()` 写反的 UCORE/MCORE ACK 寄存器（`0x10/0x18` vs `0x28/0x30`），实机 **`qmp=0 qmpst=ffffffff adsp=0`**（消除 ADSP 启动复位；`ring=0/40/0/0` 待继续排查以恢复 `st=5` 真实电量与酷态科快充）。
    - **WCN7850 Wi-Fi Stage 2b 进展（`2b07e54`）**：补齐 SM8550 `PARF V2`、`PARF_BDF_TO_SID_TABLE`（CRC-8 索引 `0x15`）、`DBI RC` 窗口、RPMh BCM `"SN7"`（`sn7=1`）、`gcc_cfg_noc_pcie_anoc_ahb_clk` 及独立 Stage-1 SMMU CB（`banks-2`, 32-bit IOVA `0xA0000000`, `CB_FSR=0x400, GFSR=0` 零 fault），成功读取 LUN 4 `/image/kiwi/amss.bin`（`mag=464c457f`）；当前停在 `WIFI st=13 err=ef0e0003/a0000000/400/0`（PBL BHI 报 `0xEF0E0003`，Stage 2c/3 待继续攻关）。
    - **前/后四摄 CCI0/CCI1 硬件点亮（`cb402f7`, `7c74219`）**：新增 `package/camera/NuwaCamera.{h,cpp}`，实机 **`CAM st=4 cci=10070000/10070000 r=7 irq=80000000 err=0`**（GCC → `CAM_CC_TITAN_TOP_GDSC` → CCI0/CCI1 HW `1.7.0` 与 7 路 RPMh 供电全通；当前 CCI 读超时待核对 CCI v1.7.0 队列寄存器以读出 OV32C/IMX989/S5KJN1 Chip ID）。
    - **底部黑/花条 & 壁纸根因收敛**：`snap_home1.png` 证实 IOSurface 满高 3200 行无黑/花条，`DPU` 实测 `v0/v1=3200×720, xy=0/720, str=1700/1700, fsr=00000400`；`PosterBoard` 反汇编定位至 `-[PBFHomeScreenPreviewImageBuilder _imageForView:] + 428`（`[MTLCreateSystemDefaultDevice() newCommandQueue]` 返回 `nil`）。
  - **2026-12-17 凌晨无人值守迭代（`5b171b4` / `14e890e` / `2b081aa` / `e6da6b3` / `0e7f4ef`，最新镜像 `36a7b07b…`，Scheme B `PASS`，18/18 单测通过，`<nuwa-serial> slot b` 实机 `flips=18, crashes=0`，安全停在 `fastboot 4392 mV`）**：
    - **WCN7850 Wi-Fi PCIe0 Stage 1 全通**：`NuwaWifi.cpp` 加 `uiReady + 8s` 门控、补 `TCSR_PCIE_0_CLKREF_EN (0x01FD5100)`、修 `kGccPcie0PipeMux = 0x6B070u` 并前置 `pipe_clk` 至 `PCS_STATUS` 轮询前 → 实机 `WIFI st=5 rails=8/8 phy=1 ltssm=11 lnk=30220008 id=110717cb`（Gen3 x2 建链 + `17cb:1107` 枚举，0 欠压重启；Stage 2 BHI/AMSS/`IO80211Family` 待推进）。
    - **桌面图标双层修复安全过锁屏**：`payload.py` 切 `nuwa-lite=1`（GPU 模式下放行 `iconservicesagent`）、`nuwa_watchdog_policy.c` 放开 `iconscache` 5 级目录 `0777`（含 `EEXIST` `fchmod`）、`NuwaBootPrefs.c` 一次性 `rename()` 挪走旧坏 `com.apple.IconsCache` → 实机不卡苹果 Logo、`flips=19, crashes=0`（待人工目视验收图标显示）。
    - **`NuwaAudio.driver` CoreAudio 全面修复**：修正 8 个 FourCC 拼写、补齐 10 个路由属性 + `Info.plist` (`iPhoneOS`/`16.0`)、修复 6 处 `EnumaAudioPlugIn.c` 差异（拆分各对象 `HasProperty`、移除假 `'slay'`、补 `kScopeInput` 过滤、`'sact'` 可写、短缓冲 `*outSz`、`-64..0 dB`、`mach_timebase_info` ZTS、`pthread_mutex_t`），已重编签名并更新 `gpuaddon`/`trustcache`（`au=5/0`，待人工实测控制中心音量条拖动）。
    - **GPU DCVS + 背光 `170` DBV + DPU/ADSP/CS35L41 诊断**：修 GMU 计数索引 `(1u<<5)->5u` + 缓降 + L3 温控封顶（活跃滑动实测 `109.3 FPS, low1=10.4, w8=0`）；CIE $L^*$ OLED 背光底限微调至 `170` DBV（`kBootDimUi=482`）；DPU 实测 `iova=14000000 str=1700 slen=18841600`（证实 IOSurface 为满高 `5888×3200`，排除 DPU/SMMU 截断）；ADSP 实测 `ipcc=10700 qmpst=c0ffff ring=0/48/8/8`（IPCC v1.7.0 可访问、ADSP 活并写 `rxHead=8`，待查 `slot b` 下 `txTail=0`）；CS35L41 实测 `func=2u`（`pinctrl-sm8550.c` 确认为 `qup2_se0_l0/l1_mirb`）+ `ldob15`/`ldob10` HPM `mode=7` + `clk_div=31` 下 `ios=7 pin=3 ack=0/00`。

## 接入/适配清单进度

| 项目 | 状态 | 当前说明 / 证据 |
|---|---|---|
| 智能调频（含开机 Boost） | **已实机通过** | `NuwaCpuFreq.cpp` + `NuwaGpuProbe.cpp`，`4D339BE9…` 实机验证。 |
| 轻量温控护栏（`tsens-v2`） | **已实机通过** | `5c62308` + `d4f7ef1`：只读 `tsens0/1/2` `TM` 窗口 + `80°C/88°C/95°C` 迟滞限频联动 CPU/GPU，`19555E23…` 实测 `THERM cpu=54.2C gpu=47.9C ddr=48.5C cap=100%/L8`。 |
| 全自动调试（USB + `reboot-fastboot`） | **已实机通过** | `3e2c06a` + `fdd6b89`：`stopEp0()` + `DCTL.RunStop` 自动软重连 + `DPU/FENCE/THERM` 遥测。 |
| 撤掉 Banner + 编译宏控制埋点/Hook | **已实机通过** | `3e2c06a`：`NUWA_DIAG_BANNER=0` + `NUWA_DIAG_HOOKS=0`。 |
| DPU 零拷贝 | **已实机通过** | `be5f500`：`1514/1514` 帧 100% 硬件直出（`cpy=0 map=3/0`）。 |
| 120Hz / 120fps | **峰值已达 `86.5 FPS`，待补 avg/1% low 与 P0 收尾** | `ef88000`（`ringIdle 50µs`）将峰值从 `47.7` 提至 `86.5 FPS`、`w8` 降至 5.1%；待补 `avg`/`low1` 统计、裁剪 `DEVELOPMENT` 调度/UPL 调试热点（+ 待用户目视验收 `display-scale=2` 底部黑带）。 |
| 零菜单自动持久化 | **已实机通过** | `fdd6b89`：`timeout=1` 单默认项，`RetainedPersist.inc` + `NativeRamBlock.cpp` 自动区分新建/续用，18/18 单测通过。 |
| 真实电量与温度 | **已实机恢复（`ADSP st=5`）** | `68a65ed`（RPMh `lcx`/`lmx` ARC 投票 + `kAdspSize=72.5 MiB` + SMP2P `429` + GLINK `VERSION`-before-`OPEN`）在 `slot b` 实测 **`ADSP st=5 bat=91% 4257mV 677mA 31.5C bst=1 usb=1/4999mV/353mA n=22`**。 |
| 快充与熄屏限流 | **USB SDP 900mA / 熄屏 3000mA 限流已实机验真，酷态科快充待人工实测** | `39e05fe`：`pmic_glink` `kOpUsbPropSet` 实测 `bl 0` 后输入限流由 `max500` → **`max3000/lim3000`**；接酷态科 PD/PPS 充电宝功率待人工复测。 |
| 壁纸 | **待继续排查 `PosterBoard`** | `wp=5/0` 已覆盖 20H392 原版 `430w-932h` PNG；反汇编定位 `-[PBFHomeScreenPreviewImageBuilder _imageForView:] + 428`（`newCommandQueue == nil`），当前冷启 `crashes=0`，解锁后壁纸显示待人工目视复查。 |
| 音量键 UI HUD | **HAL 已连内核 `NuwaAudioService`（待解锁 `VirtualAudio` 路由与真拖动）** | `35baba6` + `152a496` 实机 **`AUD svc=1/1/0/3 ld=1 vol=1000/1 m=1`**；已加入 `VirtualAudio.plugin` dyld hooks 与 donor `/product/audio`，待解开 2 处 C++ throw 解锁控制中心拖动与 Ringtone 出声。 |
| 外放（双 CS35L41） | **Stage 2 实机 750 Hz 立体声测试音全通 + HAL 已连通内核（iOS `StartIO` 待解锁）** | `90ca73f` 实机 **`tone=10/150/150/0`** + **`SPK st=3 id0=00035a40/b2 id1=00035a40/b2 irq=400000/400000`**；`35baba6` 已连通 `NuwaAudioService` ↔ `NuwaAudio.driver`，待 `VirtualAudio` 解锁后用 Settings -> Ringtone 实机验收。 |
| Wi-Fi（WCN7850 `17cb:1107`） | **Stage 2a BHI SBL (`EE=1`) + `MHI_STATE_M0 (0x201)` 实机全通（未上网）** | `5462e4f` + `dc72fba` 实机 **`WIFI st=14 ... mhi=1000000/201 bhi=100/224 ee=1 err=0`**（`0xEF0E0003`/`SYSERR` 已清零）；下步补 Stage-1 SMMU CB + DWC iMSI 进 `EE=2` AMSS → `Ath12kWifi`/`en0` 上网。 |
| 桌面图标 & 空白小组件 | **已实机通过，待人工目视复核** | 桌面图标（`nuwa-lite=1` + `iconscache 0777`）已目视确认；空白小组件（`45d3e1a` `8796-zzy-staged-system-apps.patch`）实机 `sa=2/3840/0/0` → `sa=3/0/0/0`，待人工目视确认小组件内容。 |
| 底部黑条/花条 & 状态栏右缘 | **已证实非 IOSurface/SMMU 截断，待做 A/B 对比** | `snap_home1.png` 与 `DPU slen=18841600` 证实 IOSurface 满高 3200 行无黑/花条；下步做 `sheng-dpu-scanout=0` A/B 对比。 |
| 麦克风（WCD938x） | **Stage 2b 实机采到非零 48 kHz 模拟 PCM + `kObjStreamIn` 已就位（未接入 iOS 录音）** | `35baba6` 修复 Lane 2 + `AMIC3/ADC2` → 实机 **`mic=7/100/95328/19~22/1759~1824`**（100/100 周期 = 95,328 B，~1,800 非零采样）；待补 `NuwaAdsp.cpp` 持续录音服务接通 iOS 录音。 |
| 前/后置摄像头（SM8550 CCI） | **Stage 1 后置三摄 3/4 实机读出真实 Chip ID（未预览成像）** | R50/R56b 复测 **`CAM st=4 cci=10070000/10070000 r=8 wide=102109 tele=5b38 ultra=3d7b38 err=0`**；前摄 `OV32C` 已修 2-cmd `ldom3`，待查 `gpio104`/`gpio208`/`gpio209` 与 Stage 2 CSIPHY/CAMSS。 |
| 基带（SM8550 MPSS） | **Stage 1 + Stage 1b 元数据探测实机通过（未识卡/通信）** | R50 实机 **`BB st=3 dtb=4044(rc=-3145797) mdm=6364(rc=-3145797,span=264MB) smem01=507904`**；下步补 TZ SHM Bridge (`0x42000C1C`) + `cx.lvl`/`mss.lvl` ARC + AOP QMP `modem: on` → GLINK/QRTR/QMI → IPA/CommCenter。 |
| 同步上游代码并验证功能等价 | **最终验收目标** | 所有清单项完成后同步上游 `UniXNU`（含 `NativeLatchSchedule.h` 等）并做全项功能等价验收。 |

## 官方固件参考源（只读核查记录）

- **HyperOS 4 正式版完整包（2026-12-16 核查）**：`D:\AndroidPhoneStuff\nuwa-ota_full-OS4.0.2.0.XMBCNXM-user-17.0-181df98945`
  - **版本信息**：`Xiaomi/nuwa/nuwa:17/CP2A.260605.016/OS4.0.2.0.XMBCNXM`（Android 17 正式版，安全补丁 `2026-11-01`）；对比 `OS4.0.0.44.WMBCNXM`（Beta），共 37 个分区中有 27 个底层固件分区哈希变化（仅 `multiimgqti` 一致）。
  - **ADSP / Modem / DSP**：
    - `modem.img`（`374,517,760 B` → `376,664,064 B`）：562 个文件更新（含大量 `adsp.b*` 段）+ 新增 19 个海外运营商 `mcfg_sw.mbn`。
    - `dsp.img`（`67,108,864 B`）：79 个文件中 2 个更新（`adsp/aac_enc_etsi_module.so.1`、`adsp/sns_tppe.so`）。
    - **强约束**：`NuwaAdsp.cpp` 运行时从手机 UFS `modem_a` 分区读取并由 TZ 验签，**严禁单独 `fastboot flash modem` 混刷**；仅当 Android 侧整包 OTA 升级到 `OS4.0.2.0` 同步更新 `tz`/`hyp`/`modem` 后，再同步更新 `.cache/firmware/nuwa-ota/`。
  - **GPU 微码**：`vendor/firmware/a740_sqe.fw` 更新（`75,380 B` `6d3804665433…` → `76,724 B` `96fee336424b…`），`gmu_gen70200.bin`（`66,844 B`，`1a2a419c3904…`）完全一致；暂不替换现有已校验缓存，留作后续 GPU/SQE 排查备选。
  - **后续外设适配参考源**：`bluetooth.img`（`1,257,472 B`，WCN7850 蓝牙固件已更新）、`dtbo.img`（`16 MB`）、`vendor.img`（`760 MB`）、`odm.img`（`1.48 GB`）可作为后续排查双 CS35L41 外放（`ios=7 ack=0/00`）、WCN7850 Wi-Fi/BT、麦克风与相机 CCI 的最新原厂设备树与 `/vendor/etc`、`/vendor/firmware` 只读参考源。
