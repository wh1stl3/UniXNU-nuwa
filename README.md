# UniXNU-nuwa

**2026-12-28 iOS 18.6.2 (`22G100`) P0 缺陷清零与手感/曲面屏/4K 内存逻辑专项验收（`feat/ios-18.6.2-22g100`）：最终干净镜像 `.cache/vendor_boot_ios18_p0_ux_final.img`（`96 MiB`，SHA-256 `8114ce39dd1d9138a72a2b20336b86f34bf31f505589ce5a3191d7df7532e23b`）；闭环 **`#38` 多任务卡片全透明**（Round 3 恢复 `420v`/`420f` ARM64 NEON BT.709 YCbCr→`BGRA8Unorm`，`CDHash=2546b2ef…`，`snap_w1_r3_switcher.png` 卡片完全不透明清晰）、**`#2` 冷启首次调亮度音量跳回**（`MediaExperience` `1d2ea88 → mov w0, #0`，高低记忆音量双冷启 0 px 跳变）、**`#33` 线性马达手感精调**（`4 ms` 短击、`VMAX=3600 mV` 6 档钳制、`AUTORES_EN=0`，`HAPTICS st=3 err=0 flt=0`）、**`#35` 曲面屏边缘防误触与键盘 `10.0 pt` 对称内缩**（10 指状态机 + `FTS_TOUCH_PALM` + `UIKitCore` `0a90641e`，`HID poll=0 irq=1 cid=3640 ttw=2`）、**`#39` 4 KiB 内核内存逻辑**（`validation_disables=0x11060`，`MEM pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0`）；4 轨 `NUWABIN1` `home_first avg=104.35fps p50=8.27ms`、`settings_first avg=116.64fps p50=8.26ms`、`settings_repeat avg=115.41fps p50=8.26ms`；`crashes=0`、`LAST_HANG none`、`BAT 100% / +18mA`；8/8 主机 C ASan+UBSan 单测全 `PASS`。详见 [验收报告](docs/nuwa-ios18-goal-p0-ux-20261228.md)。**

**2026-12-28 iOS 18.6.2 (`22G100`) Wave 1–4 专项验收（`feat/ios-18.6.2-22g100`）：最终干净镜像 `.cache/vendor_boot_ios18_w4a_clean.img`（`96 MiB`，SHA-256 `1f6cbc8cf07dbfeced6535bf9784b611ad520670da061f18f23f9712d057908d`）；闭环 **`#37` 设置/App 内滑动卡顿**（`SETTINGS ALL avg=109.74fps p50=8.26ms 1x=93.7% LONG_GAPS=0`、`HOME REPEAT avg=108.90fps 1%low=60.20fps`）、**`#36` 联网系统 App**（地图 / 播客 / Apple Music / 天气城市预报 / App Store Today 实况全通，`crashes=0`）、**Wave 4A UFS 4.0 零拷贝 16 槽读 / 8 槽写**（`zc=19978/32279`、`poison=0/0/0`、`coh=1/1`、`DATA er=0`、冷启 `79.3s`）与 **Wave 4B.1 E6 LTPO 策略**（`slp_err=0`）；`#9` `.csstore` 持久化复现仅剩设置/电话后已安全回退（50+ App 完整恢复），Wave 4B.2 DPU 9.0 4 层直扫因 `22G100` `IOMFBSwapIORequest` 偏移未推导暂缓；120s 深度睡眠零重启（`asleep_ms=152420`、`THERM 40.4°C`）、`crashes=0`。详见 [验收报告](docs/nuwa-ios18-goal-20261228.md)。**

**2026-12-28 追加：`.cache/vendor_boot_ios18_audio_bypass_fix.img`（`96 MiB`，SHA-256 `4f80deec05a43efdbfab444bbe43a79103bd2ffc123c14bb21f9f24e9e724590`）默认关闭未校准 Halo DSP（`nuwa-halo=1` opt-in），切回纯净 DSP-bypass + `NuwaAudioGuard.h`（`-7/-2 dBFS`）并修复 `cs35_power_up_program()` 漏恢复 `SP_ENABLES`/`DAC_PCM1_SRC=0x08`/`AMP_DIG_VOL_CTRL=1u`；`#2` 已用 `COM5 snap` A/B 实图锁死为冷启默认 `~32%` → 首次 `Speaker` 激活对齐记忆音量（保留 `ISSUES.md`）；详见 [验收报告 §5](docs/nuwa-ios18-120hz-audio-bypass-bt-20261228.md)。**

**2026-12-28 iOS 18.6.2 (`22G100`) 120 Hz 桌面滑动 / 音频与功放全闭环 / 旁路供电 / 蓝牙音频专项收口（`feat/ios-18.6.2-22g100`）：最终镜像 `.cache/vendor_boot_ios18_final_20261228.img`（`96 MiB`，SHA-256 `83fc09a6684dea624a7a6db8711f5e2710a67ac07d29712e6d57e75763a8b52a`）；实机通过 ① `#29` 亮屏解锁 10 段 `HOME_SWIPE10X` **`REPEAT avg=110.01fps p50=8.28ms p99=16.61ms 1%low=60.21fps 1x=91.0%`**、`Notes` **`REPEAT avg=98.42fps p50=8.27ms 1x=94.3%`**（真 `arm64e` `NativeAdrenoMetal` `d541a7b9…`、`vsync=121`、`latchCoarseWake` 修正）；② `#1`/`#26`/`#2` `NuwaAudioGuard.h`（Q30 200/120 Hz HPF + `-6 dBFS` DRC + `-0.5 dBFS` 限幅 + `audio_spin`）、`NuwaCs35l41.h`、`NuwaAudioShutdownCore.h` 重启软关断（`COM5 reboot` 冷重启 `LAST_HANG none`、`crashes=0`）与 `MediaExperience` `vcen==0` 音量定时器补丁（`SPK amps=3 err=0 halo=1/10101/0/0`、`AUDIO st=60 rc=0 mic=1 ioa2=1/1 vol=100 pk=815`）；③ `#10` 旁路供电与充电上限（`chg-limit 80` → `rb=0x2 wr=1/0 susp=0`、`chg-limit 0` → `rb=0x0 wr=2/0`、BC1.2 `0x62` 完整恢复）；④ `#14` 蓝牙音频与扩展广播遥测（`BT st=2 lext=847 drop=0 ibs=10/9`、`SLEEP phase=2 bt_g=1`）；⑤ `#28` 120s 深度睡眠（`37.3/37.3/37.0°C`、`PANEL slp_err=0`、`DISP cpy=0`、`HID poll=0`、`UCSI poll=5/0ms`、`IFPC fail` 增量 `+0`）与 3× 唤醒全通；8/8 主机 C 单测（ASan+UBSan）与 3/3 Python 单测全 `PASS`；详见 [验收报告](docs/nuwa-ios18-120hz-audio-bypass-bt-20261228.md)（含人工实耳/实体耳机复核清单）。**

**2026-12-28 iOS 18.6.2 (`22G100`) 非 OEM 唤醒源改造、`nuwa-panel-sleep=1`、双击亮屏与启动交接视觉收尾（`feat/ios-18.6.2-22g100`）：最终干净镜像 `.cache/vendor_boot_ios18_final_w123_v3.img`（`96 MiB`，SHA-256 `972376622bb298e879e36d4c38437b8fe7d2cf6c8007ebedba09826d4d2cf3fa`）；实机通过 ① 4 类唤醒源 0 Hz 改造（`#28 Part 1`：触摸 GPIO 25 共享中断 `poll=0`、按键 `nuwa_spmi_lock()` + `vol_up` 32 ms 消抖、UCSI 退避 `poll=5/0ms`、电池变化驱动通知 `powerd`、背光 `copyDisplayTimestamp()` 只读化 + VBlank 预映射 `gDsi0Va` + 熄屏阻断 122 Hz 软件定时）；② `nuwa-panel-sleep=1` + `NuwaRestPolicy.h` + BT `-EBUSY` 重试（`#28 Part 2`：3× 熄/亮屏 `slp_err=0`、`cpy=0`、120s 深度睡眠 `37.8/38.1/37.8°C`、`IFPC fail=0 ito=0`、`crashes=0`）；③ 双击亮屏（`#12` 已闭环，`ttw=2`）；④ Apple Logo 后零闪现进度条（`#27` 已闭环，`OsmoAction5pro` 5 fps 抓拍通过）；详见 [验收报告](docs/nuwa-ios18-wakeup-sleep-splash-20261228.md)。**

**2026-12-27 iOS 18.6.2 (`22G100`) 无人值守专项收口（`feat/ios-18.6.2-22g100`）：① 第 0 步抹除旧历史残留路由器 BSSID/SSID 并强推远端（`6807da3`）；② 闭环 `#19`（自动锁屏 `2111c87`）、`#25`（进度条→Apple logo 交接 `2111c87`）、`#7`（Adreno 740 GPU IFPC `1c2aa2f`，`fail=0 ito=0`，120s 熄屏 **`39.6/39.2/39.0°C`**）及 `#3`（3 轮熄屏/亮屏唤醒 **`HID cid=3640 irq=1`** 零回归）；③ `#5` 升级真 **`arm64e`（`0x80000002`）`NativeMetal 6e484f5` + `v13` `air-cache.nmpack`（`7225` 着色器）**，`s1_lockscreen` `22.82→47.38 (+108%)`、`s2_unlock` `23.48→119.86 (+410%)`、`s3_app_launch` `21.22→120.64 (+469%)`、`s4_multitask` `9.29→28.51 (+207%)`、`s6_swipe10x` `30.95→52.47 (+70%)`；④ `#11`（`d5208e9` `QcomQshSensors`）实机打通 **`SENS st=5 err=0 q190=1 fnd=0x7 str=0x7`**，经 120s 熄屏 A/B 隔离实证 `PSCI mode=2` 下引发硬复位后设为 `sensors=0` 默认关闭（`opt-in` 保留 `sensors=2`）；⑤ 新增加固刷机脚本 `scripts/flash_nuwa_slotb.ps1`；最终镜像 `.cache/vendor_boot_ios18_goal_final.img`（`a31504e4…1bf`）120s 熄屏零重启、`crashes=0`、`LAST_HANG none`；详见 [验收报告](docs/nuwa-ios18-goal-20261227.md)。**

**2026-12-27 iOS 18.6.2 (`22G100`) Wave A/B 专项 + 仓库全历史脱敏收口（`feat/ios-18.6.2-22g100`）：① `git-filter-repo` 彻底抹除全历史 631 提交 + 22 分支（含受保护 `main`）+ 2 标签中的真实序列号（USB 描述符改为 `"NUWA-SM8550"`，枚举为 `COM5`，全历史 0 命中）；② `waveab3` 实机验收通过（`.cache/vendor_boot_ios18_waveab3.img`，`c5b0438f…f359`）：`LOCKSCREEN_READY` **`90.95s → 39.12–58.33s`（-35.9% ~ -57.0%）**、`MEM max` **`9,198 → 10,170 MB`（+972 MB）**、`-Os`/`-Oz` **`-1.46 MiB`**、`THERM` 亮屏静置 60s **`41.2/40.8/41.0°C (2.43 W)`**、熄屏待机 60s **`40.4/40.4/40.6°C (2.427 W)`**、`latchTick` 真实 `p50=8.27 ms`（真 121 Hz，`s1` `1%Low` `4.34→22.82`、`s5_cc` `1%Low=60.29 / j16=1`、`diag_3swipe` `avg=112.53 / j16=0 / j33=0`）、`crashes=0`、`GPU5 f0`、`UFS rv=349/1323 (3.79 槽/批)`、`HID syn=3680/0 res=0/0`；详见 [验收报告](docs/nuwa-ios18-goal-wave-ab-20261227.md)。**

**2026-12-21 iOS 27.0.1（24A446 / D94AP）：lto7 越过 IIG PAC 停点进入 `bsd_init`/NativeUfs，panic `NATIVE_UFS smmu: conflicting UFS stream mapping slot=2 smr=80000060 s2cr=2`；ShengUfs adopt 补丁已进 lto9/lto10。静态审查发现设备 userdata 仍是 iOS16 根镜像、Data store 缺首启重置、ADT 缺 `persistent_data`；已补 `[payload.install]`（`data-reset=1`）与 `persistent_data = true`，同步 defconfig Data UUID `0BAA9208…`，重建 lto10（`vendor_boot_lto10.img` sha256 `18d94beb…`，payload kernel `e82201e2…`）。已在 macos-vm 生成 iOS27 SHNGROOT v2 根镜像（sha256 `61f1af11…`，manifest `9e7d341d…`，含 `OS.vroot`/`SystemOS.vroot`）并以 64 个 sparse 分片刷入 userdata、刷入 `vendor_boot_b`（lto10）。已加入 `RamBlock-nuwa-auto-init.patch` 使 `data-persist=2` 空白 store 在普通 Boot 自动初始化，并移除 `nuwa-boot-probes.patch` 色块探针（保留 panic screen）；lto11 已刷入设备并首启到内核 stage 2 色块（右下绿/蓝/品红），停留数小时无 panic screen/用户态后手动回 fastboot。已接入 iOS27 `BootProgress`（`CONFIG_XNU_BOOT_PROGRESS=y`、`build-boot-progress.py`、显示桩去重、source-storage 门禁与 XnuPrelink `__DATA` 空洞布局补丁），构建 lto12 候选 `vendor_boot_lto12.img` sha256 `38487f18…` 并刷入首启：COM3 显示已进入 iOS 27 用户态（launchd/SpringBoard/backboardd、APFS disk2s1 24A446 读写、`DATA st=2` 持久 store Resumed），但 `boot-progress=1` 缺失导致 BootProgress 未启用；已补 boot-progress=1 重打 lto13 `vendor_boot_lto13.img` sha256 `d5865cac…`，刷入后确认 BootProgress 已接管但字体过小（scale=1），且运行 >120 s 后 panic `DebuggerXCallEnter>Debugger synch pending on cpu 5`。已参照 iOS16 r12 将缩放改为默认 scale=3（`boot-progress-scale` 可覆盖），构建 lto14 `vendor_boot_lto14.img` sha256 `8ba614cf…`，待设备回 fastboot 后刷入。详见 [lto12 BootProgress 与 lto12/lto13/lto14 观察](docs/nuwa-ios27-lto12-bootprogress-20261221.md)、[lto11 自动初始化](docs/nuwa-ios27-lto11-autoinit-20261221.md)、[lto10 观察](docs/nuwa-ios27-lto10-userdata-flash-observation-20261221.md)、[lto5/lto6 观察](docs/nuwa-ios27-lto5-lto6-panic-observation-20261221.md) 与 [lto7 SMMU 观察](docs/nuwa-ios27-lto7-smmu-observation-20261221.md)。以下为 iOS 16 历史记录归档。**

**2026-12-16 Phase D-2：SM8550 ADSP 全链路（UFS LUN 4 `modem_a` 只读 FAT16 加载 `adsp_dtb`/`adsp` + TZ PAS `SubsysID=36/1` + SMEM 48B `$TOC` + GLINK-SMEM `PMIC_RTR_ADSP_APPS` + `qcom_battmgr` 实时电池/充电/USB 遥测）实机验收通过（`<nuwa-serial>` 实机 `50D672DB…C107`：`ADSP st=5 bat=6% 3345mV 880mA bst=1 usb=1/4944mV/356mA(max500) n=62`，iOS 状态栏同步显示真实电量 `6%` 与充电状态；同步验证 `flips=248 dir=248 cpy=0` 零拷贝与 `mobileactivationd` 零崩溃；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-16 Phase D-1：`mobileactivationd sig5` 彻底清零（`nuwa_watchdog_policy.c` `nuwa_lite_jobs` 写入 `disabled.plist`）+ 单包持久化（`unixnu.toml` 新增 `id="install"` 一键重置项，默认 `id="xnu"` 日常持久）+ `mediaserverd sig11` 空 `NSDictionary` 崩溃修复（`NativeAdrenoMetal` `0x21d88` 单指令修复并更新 CodeDirectory/`trustcache`/`gpuaddon`）+ `vy` VSync 计数遥测实机验证（`<nuwa-serial>` 实机 `EAD799D7…0D80`：`t=105s` 零 `mobileactivationd` 崩溃、`mediaserverd` 越过 `sig=11` 推进至 `sig=6`、确认 `vy=0` 揭示 `d22ap` `QuartzCore` 未注册 VSync 客户端、`dir=33 cpy=0 dpu=80000003 hz120=0`，测完自动 `reboot-fastboot`；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-16 Phase C：DPU 9.2 硬件零拷贝直出（`sheng-dpu-scanout=2` + `kBootStride=0x1680` + 懒初始化 `startDirect()`）+ 面板 120Hz DCS 切换（`timing@wqhd_120hz_index_01` 32 包 `hz120=0`）+ 三星 E6 OLED 背光感知曲线 LUT（`kMinLevel=48` + 50% 开机保底）+ 边缘手势优化（`kEdgeY=180px`）实机验收通过（`<nuwa-serial>` 实机 `71F3553C…3D3B`：`flips=1246 lat=1246 dir=1246 cpy=0 d2=0 d7=0 dpu=80000003 hz120=0`、`DPU v0/v1=0c8002d0` 确认硬件严格 `720×3200×2`、`pk=47.7/47.7` 峰值帧率遥测、`bl=727/987`、解锁与控制中心下拉顺畅；120fps 实测冲刺待下一阶段排查 `QuartzCore` 心跳与直出流水线；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-16 全自动 USB 调试闭环（SM8550 DWC3 HS CDC-ACM `VID 1209:PID 316D` + Windows 免驱 `COM3` + 一键 `reboot-fastboot` 经 `BootResetCore.h` `SDAM 0x7148` + `PSCI_SYSTEM_RESET2` `0xc4000012` 热复位直达 `fastboot`）实机验收通过，并已完成撤掉屏幕 Banner 与编译期性能开关收敛（`variant.json` 切换 `diag_banner: false` + `diag_sb: false` + `usb_debug: true`，`993B530E…` 实机 `COM3` 实时回传完整开机日志与 `status`，`SCHED mean_late_us=557 >50ms=0`；同步将 UI 就绪/开机 Boost 守卫改为后端无关的 `native_legacy_swapstat[9] > 3`；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-16 智能调频（SM8550 3+4+1+L3 EPSS 逐核动态 DVFS + 45s 开机 Boost + Adreno 740 GMU HFI DCVS）实机验收通过（`<nuwa-serial>` 实机 `4D339BE9…`：Adreno 740 Metal 桌面稳定运行、`CPU m4 d0:441 d1:1056 d2:1478 L3:729 gpu:348(L3,c36,t60)`、`flt=0`、开机 Boost 进锁屏后自动释放；同步补上 `native_gop_gpu_completions >= 3` 触摸 Boost 守卫，并已完成 WWDC 2022 壁纸 bindfs 挂载基础设施与 `CoreUI` `09,375dc00` GPU 模式下移除；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-15 Adreno 740 GPU Phase 3 Step 5 硬件 Metal 锁屏与桌面实机通过（`<nuwa-serial>` 实机 `107612c7…` / 提交 `3089fc1`：ZAP 鉴权 `z=0/0`、MMU-500 `ACTLR=0x301`、`NativeGOPPresenter` 接线、`NativeAdrenoMetal` `supportsFeatureSet:11/15 -> Apple5` 补丁、视频实证锁屏/桌面硬件 Metal 流畅运行、`rbbm=1 flt=0`；方案 B 审查 PASS，未经 `deep_reviewer`）。**

**2026-12-15 真 8 核全核在线（`ticks 800`，`t=119s` 进锁屏）+ AMOLED MIPI DSI0 亮度调节实机可用（`NuwaBacklight` + 控制中心实时调光）+ GPU Phase 3 Step 1–2 全量内核链接与实机预检全绿（`<nuwa-serial>` 实机 `dcc48c03…`：`cmdb v=1 db=0 vs=0`、`smmu cr0=2e0406 smr=24/24 cb=22/22`、`gmu rst=1 ret=0 rsc=0 hfi=0`；方案 B 审查 PASS，未经 `deep_reviewer`）：** [观察](docs/nuwa-gpu-step2-backlight-8core-20261215.md)。

**2026-12-15 多核 SMP（`cpus=2` `ticks 197` 进锁屏，`cpus=8` `ticks 402` 四核在线）+ `RetainedPersist` SMP 持久化修复（`DATA st=2 wr=37745 er=0`）+ `display` 329 修复 + 桌面首次出现 App 图标格/Dock 并打开「设置 → 通用」（`<nuwa-serial>` 实机 `eb6d7207…` / `3df06e12…`，点「关于本机」后 `SpringBoard` 重启回锁屏，另 4 核未起待查；方案 B 审查 PASS，未经 `deep_reviewer`）：** [观察](docs/nuwa-smp-homescreen-20261215.md)。

**2026-12-15 真实手指上滑解锁进桌面 + 三颗硬按键（电源/音量加减）SPMI/HID 打通 + `work_interval` 修复（`<nuwa-serial>` 实机 `c7659c05…`：`edge::install` `0x800` 上滑解锁成功且 `SpringBoard p25` 全程存活无崩溃、`btn1/0/6` 三键 6 事件送达 `IOHIDEventDriver`、`ok=225 err=0`；方案 B 审查 PASS，未经 `deep_reviewer`）：** [观察](docs/nuwa-touch-bringup-20261215.md)。

**2026-12-15 真实手指触控打通并可下拉控制中心（ST FTM5 `36 40` / `fw0017` + `C0 21 01` 关 THP + `NuwaHidStandin` `IOHIDEventDriver` 抬手修复；`<nuwa-serial>` 实机 `6ad83540…` 下拉控制中心生效、随后触发 `SpringBoard` `Failed to create work interval` 崩溃；边缘手势 `0x800` 与硬按键待下一轮；方案 B 审查 PASS，未经 `deep_reviewer`）：** [观察](docs/nuwa-touch-bringup-20261215.md)。

**2026-12-15 到达锁屏并验证重启回锁屏（seed skip-setup 属主修复 + `sb_fixup` + waitchain/诊断 + battery 集成；`fastboot reboot` 后仍回同一锁屏；`mobileactivationd` 仍 sig5；真实触控/显示官方验收/认证未达；compact-r2 候选已构建未上机；Reviewer 复评 PASS WITH CONDITIONS，方案 B 审查，未经 deep_reviewer，提交前条件已关闭）：** [观察](docs/nuwa-seed-ownerfix-20261214.md)。

**2026-12-14 V1-NODUR 跨重启持久化实机闭环（`reset-hold` `st=3`/`wr=43177`/`er=0` -> `daily-hold` `st=2`/`pres=43846`/`er=0`，默认 `daily-nohold` `d834f5cf…` Reviewer PASS，主控转录）：** [观察](docs/nuwa-retained-persist-20261214-observation.md)。

**2026-12-14 buildkit@ee6beb2 适配与清洁版实机恢复 `launchd`（outer `6dd91cbc…`，`UFS published=2`/`IRQ=8426`/`SYSOS st=6 err=0`，`nprocs=1` 待查；Candidate Image Reviewer PASS，主控转录）：** [观察](docs/nuwa-buildkit-launchd-20261214-observation.md)。

**2026-12-02 halt/restart、keychain seed 与首启停滞；写入分析更正（主控转述 / self-checked）：** [记录](docs/nuwa-halt-20261202.md)。

**2026-12-01 crash-log package3 单次刷写后 reboot 请求被拒，设备状态未复查（device/self-checked）：** [记录](docs/nuwa-crashlog-probe-20261201.md)。

**2026-12-01 ARK6 启动观察与 SpringBoard/`homed` 新阻塞（主控转述 / self-checked）：** [观察](docs/nuwa-ark6-activation-passes-20261201-observation.md)。

**2026-11-30 MADF 候选单次刷写、未启动（主控转述 / self-checked）：** [记录](docs/nuwa-madf-candidate-20261130.md)。

**2026-11-28 retained v1 与 V1-NODUR 失败观察（主控转述 vision / self-checked）：** [观察](docs/nuwa-v1-nodur-failure-20261128-observation.md)。

**2026-11-28 A 槽恢复后 reset r2 单次 reboot（device/self-checked；屏幕与 reset 结果未知）：** [观察](docs/nuwa-v1-nodur-reset-slot-restored-reboot-20261128-observation.md)。

**2026-11-28 A 槽状态与单次 set_active（device/self-checked）：** [观察](docs/nuwa-v1-nodur-slot-reenable-20261128-observation.md)。

**2026-11-28 V1-NODUR reset r2 单次刷写与 reboot（device/self-checked；reset 运行结果未知）：** [观察](docs/nuwa-v1-nodur-reset-boot-20261128-observation.md)。

**2026-11-28 V1-NODUR daily r2 单次刷写与 reboot（device/self-checked；屏幕及运行结果未知）：** [观察](docs/nuwa-v1-nodur-daily-boot-20261128-observation.md)。

**2026-11-28 retained v1 reset r3 单次 reboot（device/self-checked；reset 与目标离开 fastboot 均未知）：** [观察](docs/nuwa-v1-retained-reset-reboot-20261128-observation.md)。

**2026-11-28 retained v1 reset r3 单次刷写、未重启（device/self-checked）：** [观察](docs/nuwa-v1-retained-reset-flash-20261128-observation.md)。

**2026-11-28 无字形示例 FUA 包单次刷写与 reboot（device/self-checked；屏幕待照片）：** [观察](docs/nuwa-no-glyph-flash-20261128-observation.md)。

**2026-11-27 SpringBoard banner r2 outer `7211a988…e4495` 已刷入 `vendor_boot_a`（Sending/Writing OKAY、exit 0），随后单次 `fastboot reboot` 的 120 s 采样内 nuwa 未回 fastboot、完全离开主机 USB、adb 全程无设备；只证 bootloader 接受镜像。** [观察](docs/nuwa-sb-banner-20261127-observation.md)。

**2026-11-27 FUA-permissive 实验 outer `b5d1b9f1…`（`NUWA_DISPOSABLE_FUA_PERMISSIVE`，
接受 FUA 位、不承诺耐久；默认构建仍拒绝）在「拔 USB + 长按电源进菜单」启动下出现
Apple logo、运行到 ≥692 s、Data 挂载 `pub=1`，采样中 tzinit 未再以 45 退出；锁屏/桌面、
文件级持久、断电耐久与认证（NOT REACHED）未证。** [观察](docs/nuwa-fua-trial-20261127-observation.md)。

**2026-11-27 诊断增量 outer `b9103e97…` 已刷入 `vendor_boot_a`（Sending/Writing OKAY、exit 0），未重启、未启动，设备留在 fastboot；deep_reviewer 终审 PASS WITH CONDITIONS。** [观察](docs/nuwa-postevent-20261127-observation.md)。

**2026-11-26 disposable Data 主机候选（self-checked，未上机，待终审）：** [记录](docs/nuwa-disposable-data-20261126.md)。

**2026-11-26 UFS 只读采样画面（主控转述 vision / self-checked 记录）：**[观察](docs/nuwa-ufs-neon-20261126-observation.md)。

**2026-11-25 显示验收方案（INSUFFICIENT EVIDENCE，reviewer 转述 / self-checked）：**[记录](docs/nuwa-display-acceptance-20261125.md)。

**显示适配尚未通过官方验收**（主控转述 / self-checked）；完整验收口径及当前证据缺口见 [机型记录](AGENTS.md) 和 `porting.toml` 的 display 区域，依据 `UniXNU/docs/zh/porting/display.md:30–56`；`bk/so/PIX` 仅为诊断拆分。

**2026-11-25 方向切换：冻结 lsd 崩溃分析，转显示接线与 pixsig 区分清屏/真实 surface（self-checked）。** [PC/LR](docs/nuwa-lsd-crash-pc-20261125.md)；[横向对比](docs/nuwa-beyond-seed-comparison-20261125.md)；[pixsig](docs/nuwa-pixsig-20261125.md)。

**2026-11-25 线程名阶段通道已出包，默认关闭，未刷写（self-checked）。**[记录](docs/nuwa-stage-channel-20261125.md)。

**2026-11-25 PIX 源像素签名候选，仅主机 self-checked，未刷写。**[记录](docs/nuwa-pixsig-20261125.md)。

**2026-11-26 Data v3 双 Bank 日志接入主机候选；生产写门关闭，未上机（self-checked）。** [记录](docs/nuwa-dualbank-integration-20261126.md)。

**2026-11-26 UFS MODE SENSE 与 live GPT 摘要，只读候选（self-checked）。** [记录](docs/nuwa-ufs-modeprobe-20261126.md)。

卡点优先查 [已知差异与跨项目关停手段清单](docs/nuwa-open-deltas-20261125.md)。

**2026-11-25 lsd 异常帧链候选，仅主机 self-checked，未刷写：**[记录](docs/nuwa-crashframes-20261125.md)。

**2026-11-25 DSP 回调计数候选，仅主机 self-checked，未刷写：**[记录](docs/nuwa-dspcount-20261125.md)。

**2026-11-25 lsd 900 秒采样候选：仅主机 self-checked，未刷写、待深审：**[记录](docs/nuwa-stack900-20261125.md)。

**2026-11-25 lsd 异常寄存器采集候选：仅主机 self-checked，未刷写、待深审：**[记录](docs/nuwa-crashcap-20261125.md)。

**2026-11-25 IconServices 禁用项后 lsd 观察（主控转述 / self-checked）：**[记录](docs/nuwa-icondisabled-20261125-observation.md)。

**2026-11-25 explicit IconServices job-disable package, host self-checked; deep review pending:** [package](docs/nuwa-icondisabled-20261125.md), [observation](docs/nuwa-icondisabled-20261125-observation.md).

**2026-11-25 full seed + candidate disable + PEER, host self-checked; not flashed, deep review pending:** [record](docs/nuwa-final-20261125.md).

**2026-11-24 8-directory seed + lsd probe package, host self-checked; not flashed, deep review pending:** [record](docs/nuwa-seed-containers-20261124.md).

**2026-11-24 lsd deep-frame priority revision, host self-checked; not flashed:** [record](docs/nuwa-lsd-deep-20261124.md).

**2026-11-23：SpringBoard 重启后仍无新帧，原因未证（主控转述 / self-checked 记录）。** [记录](docs/nuwa-sb-stall-20261123.md)。

**2026-11-22 SystemGroup seed: mobileactivationd crashes=0 at 754s; SpringBoard makes no observed frame progress (parent-reported / self-checked record).** [Result](docs/nuwa-systemgroup-fix-result-20261122.md).

**2026-11-22 mobileactivationd migration：六进程在场，迁移失败候选待查；交互未达（主控转述 / self-checked）。** [观察](docs/nuwa-mobileactivation-migration-20261122.md)。

**2026-11-22 Apple logo 里程碑（主控转述 / self-checked；持久交互未达成）：** [记录](docs/nuwa-logo-milestone-20261122.md)。

**2026-11-22 本轮结论（主控转述 / self-checked）：** [记录](docs/nuwa-session-20261122-findings.md)。

**显示分支（2026-11-20）：**[FAT 计数更正：ON 通过、原 r35 OFF 低于门槛](docs/nuwa-r35-display-fat-correction-20261120-observation.md)（主机 self-checked，未上机）。

**r35h PID 退出布局（仅主机 self-checked，待深审与独立验证）：** [记录](docs/nuwa-r35h-layout-20261121.md)。

**r35f 首次实机观察（用户录像及 vision 转录，非独立 verifier）：** [本轮记录](docs/nuwa-r35f-first-boot-20261121-observation.md)；[主机构建与深审记录](docs/nuwa-r35f-thread-ready-20261121-observation.md)。

**r35e IRQ 绘制门禁（仅主机，未上机，待复审）：** [本轮记录](docs/nuwa-r35e-irqguard-20261120-observation.md)。

**r35d 快照修复（仅主机，未上机，待复审）：** [本轮记录](docs/nuwa-r35d-snapshot-20261120-observation.md)。

**r35c 退出诊断候选（仅主机，未上机，复审待完成）：** [本轮记录](docs/nuwa-r35c-exit-detail-20261120-observation.md)。

**r35b 瘦身候选（仅主机，未上机）：** [构建与审计记录](docs/nuwa-r35b-compact-20261120-observation.md)。

**Recovery 只读采集（2026-11-26）：**[六 LU 主备 GPT、FDT 与缺项结账](docs/nuwa-recovery-readonly-20261126-observation.md)；[触控能力、显示及 pstore 补充](docs/nuwa-recovery-final-fields-20261126.md)（self-checked）。

**UFS 事实汇总（2026-11-25）：**[GPT/LUN/OSS 平台/provider/未知项](docs/nuwa-ufs-info-20261125.md)（self-checked，未上机；写授权前须 live 重读 GPT）。

**当前（2026-11-15）：原生 UFS 根卷挂载成功，launchd 进入用户态；交互目标未达成。**
`userdata` 前 8446279680 B 写入并整镜像回读 `sha256=da429da6…68d7`；根卷
`boot-uuid=DADD93F8-DBBF-4B17-A1DF-0F11E64172F7`、`native-ufs-root=1`、无 ramdisk。
三处启动链绕过（root auth 跳过 / trust cache 在 lockdown 前初始化 / initproc exec
策略跳过）与实机观测带（青 3 = exec 完成，橙 15 = initproc 回到内核）见
[里程碑记录](docs/nuwa-launchd-reached-20261115.md)。启动载荷已写入 `boot_a`
（`692cfcca…`）与 `vendor_boot_a`（r7 `24258f44…`、r8 `8e09fae2…`、r9 `37b665da…`）。
认证仍为 NOT REACHED（未认证 CHMH）；launchd 之后的一切、显示服务、以及
「断电重启仍回到同系统」均未验证。主机侧产物一律 self-checked，设备侧为
主控转述的用户观测。

**用户态推进（2026-11-17 – 11-19，r16–r35）：**SpringBoard 与 mobileactivationd 在 r34 上以 SIGTRAP 退出，
这是当前第一阻塞；显示服务未接、SMP 未开启、认证仍 NOT REACHED，r35（异常退出环）已构建**未上机**。
逐轮载荷哈希、设备读数与关键发现见
[用户态观察记录](docs/nuwa-userspace-20261119-observation.md)。

**本页读数（2026-11-20）：**r34 页面 CLK 行 `cntfrq=19200000 dt=19200000 dv=6143960ms cv=6143960ms`，`cntfrq_readback` 时基缺口已闭合（仅 boot CPU、6144 s 零漂移）；r35 主机复现逐字节一致，r35 仍未上机。见 [时基与 EX 环记录](docs/nuwa-r34-page-evidence-20261120.md)。

**PMGR checkpoint (2026-11-13):** root-parent kernel built, SHA256
`81b85228316574782f9d5390956c3ce3d8c97e4b345a9ea1631feacf3280b5d1`,
55451648 B; 8 bindings / 325 final slots / 10 bounded real-code checks self-checked.
[Evidence and commands](docs/nuwa-platform-power-kernel-20261113.md).
Directed deep review and independent verifier pending; full IOKit lifecycle and
pthread runtime unproven. Future CHMH rebind required; prior restore has independent host PASS.

**历史（2026-11-14）：官方第 7 步，交接暂停。** 真实 UFS 持久交互当时未达成；NOP 曾实机成功并恢复。r5 只读 root kernel 和 r2 CHMH 包的主机审查/验证边界、产物 pin 及操作步骤见[userdata 交接](docs/handoff-userdata-20261114.md)。用户已授权无备份安装指定 userdata 前缀，不包括 root 启动或启动分区写；所有本轮尝试均在写前停止，写入 0 字节，无有效备份。最终 CRLF 安装器修复的 10 项定向测试仅 self-checked，独立复跑尚未完成；新会话按最新规则裁定并完成必要验证。目标是真实 UFS 持久可交互并断电重启；[机型进度](../AGENTS.md)。以下旧进度、授权与下一步均为历史快照。
旧 stage5 `998d284a…` 已测：照片确认 AppleImage4 panic `failed to get mix-n-match policy: 2`，
未自动复位；panic 显示后 park 符合预期，不证明 stage5。设备历史：用户手动 TWRP 非 root 卡刷，59/60 回读匹配但 super 不符；知悉后内置 Format Data（userdata F2FS/关联 metadata RC0）再观察进入 Launcher，随后锁屏反复重启，不能称稳定恢复。旧 exec-in 写 super 出现 remote stdin EIO，退出未知；首次完整回读 9663676416 B SHA256 `c1d974966eccdf8eba6685b03833c0635ddf2fa402bcf6e9da498aa8ee25f8b5`，不符目标 `1afda55e0395157ba643070944b7df2c5e504ece48ee89b0edda4e0375ffca7b`。未定案尾部截断，AOSP exec-in 关闭语义仅机制解释。`.cache/super-window-v1` 原144×64MiB local25tests/manifest独立PASS，新兼容修正尚未完成；当前0 byte停于bootmode unknown，general无后台writer、工具修复进行中，非分窗写进行中。用户本轮RAM smoke→super-only分窗写回读授权仍有效，身份/回读门禁不变。userdata已清Android，iOS UFS根不在；未来iOS恢复需新授权，boot_completed/实际版本未机器确认。
此前本地提交 `f660735b72e84331f4ea932b8f4002b745815412` 仅新增 `/chosen/mix-n-match-prevention-status` u32=0（AMNM=true，非 Apple 启动链 bring-up 软件策略，非 donor/熔丝事实；放宽反重放令牌/chained-manifest-hash 约束，不关闭 AMFI、不宣称 Apple secure boot）。
该候选保持既有 stage5/panic/kernel/prelink/crypto/trust，仅组装一次 payload/vendor_boot，增量自检 exit 0，**self-checked，未独立验证、未上机**。本轮本地主机里程碑一次提交三个离线研究脚本及记录，无新镜像构建/设备操作，不 push/merge。
**当前证据不足以批准任何 BNCH 运行候选，AMNM-only 禁止设备放行。** BNCH 缺失且当前 secure-boot-level=0 会触发下一 panic。用户要求的 Deep 复核已完成：此前“必须取得 AppleImage4 源码/等待外部 provider”的绝对裁定已撤回，仅作历史；完整 Apple 生产安全链不是官方 bring-up 阶段 5 前提。可研究明确实验软件域，以受限消费者闭环及充分认证负例证据解除门禁，不一定需闭源源码。不将任意值称真实硬件/donor nonce，不把初始化成功当认证成功；不改 level、不替换指针或跳 init。无新证据时不重复 BNCH 猜值、无效候选构建和上机；本地修复/分析/主机验证继续，适用审查门禁不变，上机前须用户确认。
离线 BNCH 四矩阵+26 evidence robustness 独立 verifier PASS，静态 review 仅认可构造初态；consumer-parse 静态 review/独立 verifier PASS：实际注册一次 version18→index1/apin→畸形 manifest parser3→mapper92→wrapper92，仅三纯 log stub。firmware 构造/execute/auth callback/PMAP install 及 nonce/认证 NOT REACHED；trst 非 apin 阳性，无签名正例。见[证据](docs/image4-bnch-offline-20261110.md)。
最新本地主机 checkpoint：`63769f208783769f7fa4ec5cffc14d3eba37b21a` 已记录 UFS 审计脚本/文档及 ledger 主控静态审查，未 push/merge。[UFS 独立 verifier](docs/nuwa-ufs-input-audit-20261110.md#independent-verification-2026-11-10) self-test 7、audit 32 nodes/59 refs/0 issues、py_compile/diff 均 exit0，输出 `out/verifier-ufs-20261110`；`driver_readiness=BLOCKED`，未启用驱动，区域等级不变。
最新[firmware-evaluate/ledger 证据](docs/image4-firmware-evaluate-20261110.md)：helper/issuer 及 ledger/OOM/13 模型负例已独立机械复跑/schema 核验；首2584 bzero/clear/free闭合，后5152来源 BLOCKED，OOM原-13→evaluate80，无成功alloc/free。主控静态 PASS WITH CONDITIONS 仅限 SHA256 `94d09c6b…` 单脚本的 harness 安全/模型一致性，不是完整依赖或原生 ABI 独立审查；研究脚本仍未集成，不称认证 PASS，不笼统关闭适用门禁。
下一本地主机动作：只读明确完整消费者契约及 apin/IM4M 输入边界；本地基座完整 HEAD/path/行号、单文件 clean 限定及同期搜索范围以[2026-11-11 只读补核](docs/ios-handoff-20261110.md#local-base-readonly-20261111)为准。原 reviewer revision 未记录；本次确认的空 manifest-properties 行段不是全仓无 producer 或最新远端结论。nuwa 已设置 AMNM-only，但 native-trust-cache-runtime/AMFI 属性不能替代缺失契约。资产核查仅覆盖基座 `out/ipsw/20H392` 十二文件、未见 apin/IM4M，其他缓存未查、另行定位中，不推断全机无资产。并行准备 UFS iOS16/8796 ABI 与固件资源/队列交接的只读输入 brief；不扩张 DMA/SMMU 或设备门禁。公开仅只读不外发。
主控已接受主机 checkpoint（2026-11-11）：[owner-defined boot-artifact BNCH](docs/owner-boot-artifact-bnch-plan-20261111.md#independent-host-acceptance) 获 reviewer 主机静态 PASS WITH CONDITIONS；verifier 11项、启用/record复用、原initializer及缺失2/超长84独立失败控制通过，py_compile/record14/diff各0。新独立 ADT `out/owner-bnch-verifier-final-20261111/final.adt`（13256B）SHA256 `269170758882aa3b58c1de9f803a0563e774742ea7d1056ed3d9ff90299ce147`，fresh原始输入checker exit0；fresh报告无failure_controls，沿用独立测试报告控制，不称fresh重跑。仅主机生成及原initializer构造态独立验证，未接入正式payload，不是认证/runtime/stage5/device；固定kernel/base不变，无新设备候选。test08新ignored fixture的init/HEAD/alternates例外获主控批准，无commit/项目仓Git写入，非“零Git写入”；传递依赖新增绑定而非历史hash匹配，详见说明。下一步单独reviewer受限诊断设计→deep→实现/包装/独立核验→申请设备授权；阶段等级不提升。
主控已接受[显式payload窄wrapper](docs/owner-payload-host-20261111.md)：三脚本/board静态review PASS无整改；verifier5测试、追加后新record的实际CLI/FAT回读、正常禁用/旧record拒绝均exit0。独立payload `out/owner-payload-verifier-final-20261111/` 内64MiB SHA256 `cebc736cc8d5f248c7e57887dda94f904a13e0a29b4d45adb664c55235b2a5c3`，提取kernel仍固定`fb1e796d…`；data/addon/root-policy非全组合实测。[固定r4 loader](docs/loader-r4-binding-20261111.md)静态路径review及镜像→FD→PE→PDB→源码独立机器来源链PASS，原commit/blob错误比较FAIL撤回；独立gzip实际exit2（trailing garbage），完整FD比较通过，非exit0或历史review exit1。来源绑定不等于全部语义重新独立执行。新native/prelink/诊断最终布局尚未交付，wrapper新hash消费未完成，不称新诊断候选/认证/stage5/device通过；当前等待单独任务交付及后续layout/新hash门禁，不轮询，阶段等级不升。
最新[冻结PMAP profile离线包装](docs/owner-pmap-ret-package-20261111.md)（**self-checked，待独立review/verifier**）覆盖上述前轮“尚未交付/新hash未完成”快照：仅显式`pmap-ret-stop-20261111-r1`接受final `6671eafeab4e1ad73ba73f8c85728f6f7f2fc78a7db9398721b911e1b613f269`/55386112B，默认仍旧baseline门禁；schema2实际kernel/profile绑定，新artifact仅抽一次BNCH48，旧initializer未改/未验证新kernel。新FAT SHA256 `640830e458b17dc1f554253d776297b34f143bb75de216802e0997a80999c877`，真实回读及5项新增测试exit0。相对布局Used `0x4408000`<=`0x3fe00000`，实际window PA/live栈/回收生命周期仍缺；memory-map/DeviceTree实际缺失不伪造，2MiB非stack证明。无native/renderer再修改、bootimg/vendor_boot/设备release，不称device-ready、不申请上机；外层包装及独立门禁另行安排，阶段等级不升。
最新[冻结主机候选验收完毕](docs/owner-vendor-boot-20261111.md)：外层review PASS WITH CONDITIONS仅状态文字整改，独立verifier official/helper各exit0、两产物及ramdisk cmp0，`out/owner-vendor-boot-verifier-20261111/vendor_boot.img` 100663296B SHA256 `a4d789f06d74d2b8ea1aa9dff3b25556fcfae894454b766d7bf92f072567bfd0`；唯一FAT `500a639b…789797`、kernel `6671…`、r4 `692cfcca…`不变。**最终静态范围PASS**：[更正边界+native-flow A–E](docs/owner-pmap-ret-range-acceptance-20261111.md)闭合，原引用错误FAIL撤回，历史报告/pending文字保留并解释；helper未来记录改用稳定独立证据指引，不重包。当前无设备授权，待当轮授权及设备身份/槽位门禁；实时W/SP/GOP未测、EFI map/GOP条件保留，不称runtime/认证/stage5/设备通过或已设备ready实测。另reviewer准备操作方案，本任务不发起授权，阶段等级不升。
PR187 核查：open 未 merged，3 文件 +5/-2，仅将 typed manifest properties 传入 ADT，无 producer/认证实现；NX769J / 20F66 报告未披露 BNCH 来源与准确配置，与 nuwa / 20H392 不同。公开 profile 缺字段不能否定作者陈述；仅传输线索，不解除运行门禁，初始化成功不等于认证成功。完整 revision/边界见下方证据。
固件独立提交 `719afa67e3aebbf058c2a8beff4c801057fb2b20` 仅修 `nuwa.dsc` DEBUG 组件 mask `0x8007EE4F`，静态 review+机械检查 PASS；隔离环境已取得固定 Mu_Basecore/edksetup，但 brotli fetch rc128 后停止（self-checked），不是仍运行；未执行 BaseTools/EDK 解析、AutoGen 或编译，设备未验证，3 个脏子模块保留。终态见设备仓 `.cache/fw-mask-719afa67-20261110/RESULT.md`；下一步只读核对现有结果，下载重试预算已耗尽，不自行重跑准备。本次记录整改仅 self-checked，未运行研究/设备命令、未改脚本或恢复工具。
菜单自动下移仍仅用户观察；OEM SDAM/Reset 只是候选机制，不能把日志 mask 修复视为已证明该症状因果。多设备规则见根 AGENTS，身份/定向/回读门禁不变。
见 [本轮证据、完整 hash 与增量验证命令](docs/mix-n-match-host-20261110.md)。阶段验收等级不提升。
**最新设备里程碑（2026-11-11）**：冻结候选 `pmap-ret-stop-20261111-r1`（`vendor_boot` 100663296 B SHA256 `a4d789f06d74d2b8ea1aa9dff3b25556fcfae894454b766d7bf92f072567bfd0`，固定 r4 loader `692cfcca51af81230fecbba15425cf598182fbe53abb362b6046dec0f24dc2e5`）经主机验收（外层静态 review PASS WITH CONDITIONS、独立 verifier PASS）后，按当轮授权用 `scripts/run-pmap-ret-once.py` 执行一次三阶段（run `pmap-ret-20261111-r4`）：阶段 2 命令复核 PASS（A→B 实际读回 B；唯一 `fastboot boot` 固定 r4，exit 0），阶段 3 复核 PASS 并经独立重算主机回读（切回 A 读回 A、Android `boot_completed=1`/`_a`/root；B 槽已还原本轮原厂备份 100663296 B SHA256 `493ca426964adabb195a00ded4ff49793bc7efd5d7bea2a567bcfd0c970a8dad`，设备整分区 SHA 与 `restore-readback.img` 一致，r4 暂存已清理，原备份与证据保留）。用户观察到上述 `DIAG` 行后设备 STOP；无录像，故不做 RET/认证/stage5 结论，阶段等级不变。本地证据 `out/pmap-ret-run-pmap-ret-20261111-r4/`（`boot-complete.json`、`restore-complete.json`、`restore-readback.img`、`event-0041..0122`）只留本地、不含序列号。
**下一主机候选（2026-11-11，self-checked）**：新增独立显式 profile `pmap-ret-continue-20261111-r1`，从已验 diagnostic `6671…` 仅两处 8B 逆差分恢复原 PMAP RET（`0x19acf00`→`d65f03c0`）并把 observer slot 还回自环（`0x98d340`→`14000000`），renderer 保持；目标 kernel 固定 `7fd3d933…750b6f4`/55386112 B。有效 bootargs 仅 `-v serial=3`（去掉旧 stage5 主动 reset），只做运行态覆盖并记录，正式 board/旧 profile 未改。新 FAT `3e98ba12…21f1`（64 MiB）、ADT `a296706d…6aab7a`（13256B）、schema2 记录 `fb326d34…2c97a5`，5 项增量测试/CLI/新 profile-aware 审计均 exit0；独立 verifier 的 5 项测试/CLI/FAT/layout 也已 exit0（verifier 包 FAT `9ff5c272…d04c`、ADT `885094de…27a4`、record `a7ca5cc8…0b57`）。continuation 外层已主机冻结：`out/owner-continuation-vendor-boot-20261111-final/vendor_boot.img` 100663296 B SHA256 `4a52ddbc…a05618`，ramdisk 精确等于 verifier FAT，DTB/bootconfig/vbmeta/footer 按已审允许集保留，4 项外层增量测试/全链回读 exit0；仍无设备授权/执行器，认证未验证，旧 diag/旧 profile 继续拒绝。上游 pins 不动，影响待定。判读合同见[profile 说明](docs/owner-pmap-ret-continuation-20261111.md)与[外层说明](docs/owner-continuation-vendor-boot-20261111.md)。

Crypto 更正：`nuwa_defconfig` 为 `CRYPTO_BOOTSTRAP="prelinked"`，`prng_random.o` 最终
`-U XNU_SOURCE_CORECRYPTO14`，当前 prelink 无 `_source_corecrypto14_bootstrap`；不能声称 console 后必经
source corecrypto EARLY_BOOT。不切换 crypto 模式。PAN/volatile fallback 事实见 [b 轮证据](docs/panic-fallback-host-20261110.md)。

## 历史快照（以下进度、未完成项与“下一步”仅代表当日，不是当前状态）

**最新探针（2026-11-09）**：用户观察到 `07e176761020d3d7f01fb086d9a89af3e3531eb9` 的 `_ml_parse_cpu_topology` 后置探针约 6 秒复位，说明该调用已返回。下一候选改为 `_arm_init` 内第一次 `_arm_vm_init` 返回后复位（delay 6，panic_screen=false）；复位表示该调用已返回，不复位不能区分未到达、未返回或探针失败。主机检查仅 self-checked；新候选尚未上机。旧进度段保留作历史，最新配置与产物以 `porting.toml` 为准。

Xiaomi 13 Pro（nuwa，SM8550）的 UniXNU 设备仓。目标：iOS 16.7.16 / 20H392，donor 身份 iPhone10,3（D22AP）。

**最新进展（2026-11-07）**：官方 bring-up **阶段 1（UEFI）已通过、阶段 2（UniXNU 菜单）菜单已出现**。四次 `fastboot boot`（不写分区）：header v1 未交接；header v4 后固件跑起来；清空 `uefipil.cfg` 的 `[AUTO]` 消除 PIL panic；DXE Heap 改为 `0xBAB00000+0x0D1C0000`（`uefi-nuwa` `d7c97a7`）后 `DxeMain.c(581)` 断言消失，UniXNU 内置配置菜单出现（倒计时 10 s，默认 `Return to firmware`）。Tools → Advanced Logger 以 24 个 OneSend 二维码导出日志，主机已解码（179 行）：RamManager 映射了高 9 GiB，UniXNURamDisk 发布了 initrd 块设备。所有区域仍为 `planned`。详见 `docs/step5-firmware.md` 的 "First hardware runs" 与 "Run 4"。**第 7 步（内核）进展（2026-11-08，仅主机构建）**：8796 内核已能在 Linux 工具链上完整编译并链接（`patches/xnu/series` 26 项：13 个 arch 引用 + 本地 8796 移植/修补；归档只留阶段 5 所需的 4 项）。预链接已通过规划器（`board.toml` 的 `[kernel.prelink] roots` 去掉 `apfs` 和 `Libm`），现停在 `emit_prelink.py` 的 `External PC-relative encoding at 0xfffffff005b8c1cc`；尚无预链接内核、payload、DarwinBoot 与内核入口证据。分支 `feat/step7-kernel-patches-8796`（未合并 main）。详见 `porting.toml` 的 packaging 区域与 `../../docs/context-brief.md`。

**阶段 3（负载）进展（2026-11-08）**：payload 必须随 `vendor_boot` 送入 ABL 的 initrd（GKI 布局，官方 `guide/boot`）。已用空闲的 B 槽 `vendor_boot_b` 验证：菜单读到 `\EFI\UniXNU\unixnu.toml` 并列出 `xnu` 项（占位文件，无内核），A 槽与 TWRP 未动；原厂 vendor_boot 备份在 `.cache/stock/`。详见 `docs/step5-firmware.md` 的 "Payload delivery through vendor_boot"。**下一步**：构建内核（阶段 3 另一半——payload 哈希与 ADT 需要真内核；先清点 8796 补丁与 profile TODO），并把 payload 卷缩到 `vendor_boot` 分区（96 MiB）能容纳的大小；每次写设备或上机前须用户当轮授权并检查槽位。

**此前阶段**：官方 `porting/steps` **第 5 步（准备硬件描述与固件）的固件配置已能构建，并由独立 Verifier 复跑（PASS）**。第 4 步已完成并留证：`defconfig` → `fetch` → `status --json` → `tree` 对本地 iOS 16.7.16-20H392 profile 解析通过，`unixnu.lock` 已提交。OS profile 在本地基座 `UniXNU` 的 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`（xnu 8796.141.3 / `1b191cb58250d0705d8a51287127505aa4bc0789`）；本仓记录基线 `279c990a0c7a238aa0a5818493c6cd6a46528749`。第 5 步 `uefi-nuwa` 的 `nuwaPkg` DSC/FDF 集成（UniXNU、UniXNUDxe、UniXNURamDiskDxe、DarwinBoot、AdvancedLogDxe）构建退出码 0，产出 `SILICIUM_UEFI.fd` 3145728 字节（= `0x300000`，与 `nuwa.toml` 的 `uefi_fd.size` 一致），构建步骤见 `docs/step5-firmware.md`。**Advanced Logger 已接线**（`uefi-nuwa` `e494c01b`：DXE_CORE 用 DxeCore 版 `AdvancedLoggerLib` 安装 `gAdvancedLoggerProtocolGuid`，驱动用 Dxe/Runtime 实例，构建通过），但**仍未上机**。ADT 身份已定：`chip_id = 4acab8db` 已写入 `board.toml`；`unique-chip-id` 种子只存在于基座检出里被 git 忽略的 `unixnu.local.toml`（每次构建沿用同一值，需用户自行备份）；`root_match_volume_uuid` 已注释掉，待 userdata 镜像构建后、阶段 6 前补。仍缺：运行时验证（Tools→Advanced Logger 页与 dispatch）、内存所有权证据（`0xbe000000-0xd4c00000` 的现行所有者、`0xafffff000-0xb00000000` 尾部）。启动链常规审查已出结论——**APPROVE WITH CONDITIONS**（仅针对首次 `fastboot boot`；未升级 Deep Reviewer，因无候选满足 `../../docs/routing.md` 的升级门槛）。静态对账另有两条约束：`MemoryMapLib` 未描述 6 个 live `no-map` 保留区；不要调小 `owned_memory_size`（低于约 925 MiB 窗口会落到 ADT `dram-base` 之外）。**下一步**：首次 `fastboot boot` 的放行条件还剩 RamPartition 协议生产者确认、SEC HOB 写入确认与用户当轮明确授权（**尚未放行**）；上机验证 Tools→Advanced Logger 与运行时 dispatch，内存门禁取证，root UUID 补齐后再进入第 6 步驱动选型。

## 三仓关系

| 仓 | 作用 | 位置 |
| --- | --- | --- |
| `UniXNU-nuwa`（本仓） | 板级连接、组件选择、镜像与分区策略、记录 | 本目录 |
| `UniXNU-sm8550-common` | SM8550 共享资源、DTSI、SoC 配置与补丁 | `../UniXNU-sm8550-common`（上游 `UniXNU/` 检出，HEAD = `a9f45dc6…`，与 `feeds.toml` 同一 commit） |
| `uefi-nuwa` | Mu-Silicium 固件（nuwaPkg、`Resources/Configs/nuwa.toml`） | `../uefi-nuwa` |
| `UniXNU`（基座） | 解析器、package、DarwinBoot、组件 | `../../UniXNU` |

## 前置条件

- 基座检出：`D:/Code/PortingiOS/UniXNU`（`[package] unixnu` 指向它）。
- Python 3.11+、git、`dtc`、`mtools`；内核与 payload 在 Linux/WSL 构建（`scripts/linux/setup-toolchain.py`）。
- 网络：`unixnu fetch` 需要拉取 feeds 与 Apple 源码参考。

## 构建

在基座检出目录执行：

```sh
./unixnu defconfig nuwa_defconfig -D ../nuwa/UniXNU-nuwa
./unixnu fetch -D ../nuwa/UniXNU-nuwa
./unixnu status --json -D ../nuwa/UniXNU-nuwa
./unixnu tree -D ../nuwa/UniXNU-nuwa
```

或使用设备打包脚本（所有取值来自 `board.toml`）：

```sh
scripts/package.sh --check --os ios-16.7.16-20H392
scripts/package.sh --os ios-16.7.16-20H392 --uefi ../uefi-nuwa
```

第 4 步的 `defconfig` / `fetch` / `status --json` / `tree` 已对 `board.os_profile = ios-16.7.16-20H392` 解析通过，不再停在解析阶段；镜像组装属第 7 步。仍缺：donor `KernelCache` 成员在 `[ipsw.sha256]` 的哈希、`[userdata]` 几何与 `[bootimg]` 实测值——待办见 `porting.toml` 的 `configuration`、`packaging` 区域。

## 记录

`porting.toml` 是唯一权威记录（14 个区域，完成等级 `planned` → `device-verified`）。改动代码后同步对应区域的 findings/evidence，并运行：

```sh
python3 scripts/porting-record.py check --device .
```

## 文档

- Data retained r8 候选：接入单块 WRITE(10) FUA 后端，生产写门关闭，仅主机 self-checked：[设计与结果](docs/nuwa-data-write-design-20261125.md)。
- UFS re-init 仅通过主机模型，候选不执行硬件 re-init：[寄存器盘点与结果](docs/nuwa-ufs-reinit-20261125.md)。
- UFS 只读 READ_DESC opt-in 候选，写门关闭、仅主机 self-checked：[记录](docs/nuwa-ufs-desc-20261125.md)。
- 移植流程：<https://unixnu.com/zh/porting/steps>
- 设备仓规范：<https://unixnu.com/zh/porting/device-repository>
- 迁移指南：<https://unixnu.com/zh/porting/migration>
- 组件目录：<https://unixnu.com/zh/reference/components>
- 启动验证：<https://unixnu.com/zh/porting/bring-up>

## 约定

治理规则见 `../../docs/context-brief.md`。Apple 派生产物（`kernel.macho`、`boot.img`、IPSW 组件）只留本地 `out/`，不上传 GitHub；ECID 等设备种子只经命令行或 Git 忽略的 `unixnu.local.toml` 传入。
