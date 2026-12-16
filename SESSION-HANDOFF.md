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
| 真实电量与温度 | **`slot a` 曾通，当前 `slot b` `glink=-2` 排查中** | `c911cf0`/`dfeebb9` 在 `slot a` 实测 `ADSP st=5 bat=6% 3350mV 29.6C`；当前 `slot b` 实测 `ipcc=10700 qmpst=c0ffff ring=0/48/8/8`（ADSP 活并写 `rxHead=8` 但 `txTail=0`），待查 `slot b` 跨槽 `modem_b`/AOP/IPCC 差异。 |
| 快充 | **待 `slot b` ADSP `st=5` 恢复后实测** | 接酷态科充电宝目前默认 5V 档约 7W；待 ADSP `st=5` 恢复后验证 PD/PPS 协商与熄屏提速。 |
| 壁纸 | **已补齐原版 `430w-932h` PNG 覆盖，待查 `PosterBoard sig=6`** | `wp=5/0` 已覆盖 20H392 原版真实目录 `7400.WWDC_2022-430w-932h@3x~iphone.wallpaper`；有值守抓到 `CRASH PosterBoard sig=6`（与 `backboardd sig=10`），待结合 `nuwa-lite=1` 复测并抓崩溃日志。 |
| 音量键 UI HUD | **6 处路由/控件缺陷已修并入包，待人工实测拖动** | `2b081aa` 修复 8 个 FourCC、10 个路由属性与 6 处 `EnumaAudioPlugIn.c` 差异，`au=5/0` 挂载正常；`NuwaButtons.cpp` 已就位，待人工实测控制中心音量条拖动与实体键联动。 |
| 外放（双 CS35L41） | **Stage 1 I2C 排查中（未出声）** | `0e7f4ef` 已确认 `gpio0/1 func=2u` 为 `qup2_se0_l0/l1_mirb`、`ldob15`/`ldob10` HPM `mode=7`、`clk_div=31`，实测 `fw=303 ios=7 pin=3 ack=0/00`；待查原厂 `dtbo` 核对功放其余供电/复位电平回读，读出 `0x40`/`0x42` 后接 ADSP AudioReach 出声。 |
| Wi-Fi（WCN7850 `17cb:1107`） | **Stage 1 PCIe0 枚举已实机通过，Stage 2 上网待推进** | `e6da6b3` 实测 `WIFI st=5 rails=8/8 phy=1 ltssm=11 lnk=30220008 id=110717cb`（Gen3 x2，`uiReady+8s` 门控）；需继续推进 BHI/BHIE 固件加载、QMI 与 `IO80211Family` 直到可连接可上网。 |
| 桌面图标双层修复 | **已入包且安全过锁屏，待人工目视验收** | `2b081aa` 落地 `nuwa-lite=1` + `iconscache 0777`（含 `EEXIST` `fchmod`）+ 一次性 `rename()` 清理旧缓存，实测 `flips=19 crashes=0` 不卡苹果 Logo，待人工目视确认图标恢复与翻页流畅度。 |
| 底部黑条/花条 & 状态栏右缘 | **已排除 DPU/SMMU 截断，待查渲染内容** | `0e7f4ef` 实测 `DPU str=1700 slen=18841600`（满高 `5888×3200`）；下步做 `sheng-dpu-scanout=0` A/B 对比定位 `'&BGA'`/Metal 渲染尾部；状态栏右缘已定位为 `artwork-device-subtype=2436`（`375pt` vs `480pt`），切 `2688`/`2778` 需先查 20H392 dyld cache 避免崩溃（禁直接切 `2796` 灵动岛）。 |
| 麦克风 / 相机 CCI / 基带 | **只读前置评估已完成** | 麦克风需 ADSP PRM + `tx/va-macro` SoundWire/WCD938x；相机需从 `OS4.0.2.0` `dtbo` 提 CCI 节点做只读 Chip ID 探测；基带需 SM8550 MPSS/rmtfs/新版 IPA（上游 `QcomBaseband` 仅含 SC7180 IPA v4.2）。 |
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
