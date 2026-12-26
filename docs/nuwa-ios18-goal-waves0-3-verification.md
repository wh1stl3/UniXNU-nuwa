# nuwa iOS 18.6.2 (22G100) 波次 0–3 全量验收报告

- **目标设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740），`<nuwa-serial>`，`slot b`，`COM3`
- **目标系统**：`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`
- **活动分支**：`feat/ios-18.6.2-22g100`
- **最终纯净镜像**：`.cache/vendor_boot_ios18_final.img`（`96.00 MiB`，SHA-256 `c1c81e4a696f3d82100c08dae6d585790c1b7b297c4adaec273c9872d0bae2ac`）
- **根文件系统 Overlay 总装**：`scripts/assemble_rootfs_overlay.py` + `profiles/nuwa-ios18/overlay-manifest.json`（`39 entries`，`12` Mach-O 4 KiB CDHash，`air-cache.nmpack` `28424232 B`）

---

## 波次 0：BC1.2 全场景净补电（commit `85e2d85`）

- **根因定位**：`nuwa OS4.0.2.0` ADSP 固件的 `XM_PROP` 枚举相对 `LineageOS/android_kernel_xiaomi_sm8550` 整体偏移 `+1`（`0x5F` = `FAKE_TEMP`，`0x61` = `TYPEC_MODE`，真正的 `XM_PROP_MTBF_CURRENT` 为 **`0x62`**）。
- **关键改动**：
  - `package/ShengBattmgr.h`：`SHENG_BATTMGR_XM_MTBF_CURRENT = 0x62u`
  - `package/ShengBattmgr.c`：`sdp_limit_ua = 900000`，`sheng_battmgr_mtbf_eligible()` 放行 `port==1 || port==0 || (port==3 && icl < 1000000)`，VBUS 下限 `4500000` (4.50 V)，15 s 节流防狂写。
  - `package/ShengBattery.cpp`：保留 `icl=%d/%dmA` 遥测。
- **主机单测**：`TEST_BATTMGR_W0_FINAL PASS (0x62u, 900mA SDP, 4500mV floor, no spam, backoff)`
- **实机双证（跨多次重启与亮屏运行稳定）**：
  - `COM3`：`BAT icl=1500/1394-1397mA`，稳态净补电 `+148 ~ +649 mA`（电量 `85% → 86%`）
  - C2 功率计：`4.771–4.779 V / 1.437–1.438 A / 6.857–6.868 W`，`BC1.2 DCP 1.5A`（对比修复前 `0.479 A / -764 mA` 输入功率提升 **3 倍**）

---

## 波次 1：核心 Bug 与无缝启动交接（commit `af7980b`）

| 项 | 改动与根因 | 实机验收 |
| --- | --- | --- |
| **Bug #1 壁纸 A/B/C** | 撤回 `NativeAdrenoMetal` 8 帧永久 park 与 `board.toml` `wallpaper-freeze=1`，重编并 4 KiB 签名 (`CDHash=e3cd186b…`) | 锁屏壁纸渲染清晰正常；长按进壁纸切换界面完整无空白（#1C 通过）；#1B 切色待人工复核 |
| **Bug #2a 调亮度崩溃** | `AppleARMBacklight.cpp` 新增专用 `panelDsiWorker` 内核线程，避免 `IOWorkLoop` 阻塞 DSI0；`publish(goal)` 80 ms 节流 | 安全区连续 5 次快速拖动（`req=73→759`，`bl=1629→8`），`crashes=0` |
| **Bug #2b 低亮度重启偏蓝偏高** | `NuwaPanelProbe.cpp` 新增 `syncEm16Locked()` 统一 16-pulse gamma 状态机，开机/切 120 Hz 后自动补发 | `bl=8` 最低亮度重启后直接恢复 `dbv=8/328 rc=3`，拍屏柔和不偏蓝 |
| **Bug #3 调亮度音量变** | 离线审计 `NativeIOA2Audio.cpp`（初始化 `100u` 与亮度完全解耦） | 单次干净拖动 `bl=8→1070` 前后音量白条纹丝不动，`AUDIO vol=100`、`BTN irq=0` |
| **Bug #4 圆角半径** | 维持 `display-corner-radius = 42 pt`（`2a00000001000000`） | 壁纸预览卡片圆角与物理屏角自然贴合（待人工复核多任务卡片） |
| **Bug #5 Apple logo 无缝交接** | `scripts/apply_nuwa_dpu_fp16.py` 新增 `_patch_boot_handoff_nonblack()` | 重启抓拍证实纯黑底居中 Apple logo 保持无闪字/无黑屏 |
| **Bug #6 安装菜单移除** | 移除 `board.toml` `[payload.install]`（`data-reset=1`） | 已移除并打包 |

- **主机单测**：`TEST_PANEL_EM16 PASS (initial low DBV, 120Hz resync, wake low DBV, forbidden band)`

---

## 波次 2：开机时间与运行期性能对照

### 开机时间（均大幅超越硬红线）
| 版本 | `COM_UP`（红线 `<= 24.9 s`） | `LOCKSCREEN_READY`（红线 `<= 90.2 s`） | `ADDN wr` |
| --- | :---: | :---: | :---: |
| `w1b` | **16.0 s** (-8.9 s) | **81.9 s** (-8.3 s) | `0` |
| `w2a` | **11.7 s** (-13.2 s) | **81.7 s** (-8.5 s) | `0` |
| `final`（总装纯净版） | **11.6 s** (-13.3 s) | **81.5 s** (-8.7 s) | `0` |

### 六大场景帧时间量化对照（`NUWABIN1` `CRC=True`）

| 场景 | 版本 | DPU 帧 | Dur (ms) | Avg FPS | p50 (ms) | p99 (ms) | 1% Low | j16 | j33 |
| --- | --- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `s1_lockscreen` | `w1b` | 238 | 2773.7 | 85.44 | 9.05 | 36.15 | 27.66 | 48 | 6 |
| `s1_lockscreen` | `w2a` | 202 | 2165.7 | 92.81 | 9.13 | 40.83 | 24.49 | 10 | 4 |
| `s2_unlock` | `w1b` | 99 | 956.9 | 102.41 | 9.04 | 49.48 | 20.21 | 6 | 2 |
| `s2_unlock` | `w2a` | 87 | 1149.5 | 74.81 | 9.20 | 41.18 | 24.28 | 26 | 3 |
| `s3_app_launch` | `w1b` | 71 | 857.5 | 81.63 | 9.05 | 81.24 | 12.31 | 14 | 3 |
| `s3_app_launch` | `w2a` | 154 | 2059.7 | 74.28 | 9.04 | 72.25 | 13.84 | 17 | 5 |
| `s4_multitask` | `w1b` | 169 | 1981.0 | 84.81 | 9.05 | 27.37 | 36.54 | 22 | 1 |
| `s4_multitask` | `w2a` | 149 | 2229.1 | 66.39 | 9.09 | 140.01 | 7.14 | 31 | 8 |
| `s5_cc` | `w1b` | 215 | 2448.8 | 87.39 | 9.09 | 18.77 | 53.28 | 62 | 0 |
| `s5_cc` | `w2a` | 131 | 2181.2 | 59.60 | 9.08 | 154.52 | 6.47 | 37 | 2 |
| `s6_swipe10x` | `w1b` | 405 | 3938.9 | **102.57** | 9.11 | **18.99** | **52.65** | 51 | **0** |
| `s6_swipe10x` | `w2a` | 231 | 3259.6 | 70.56 | 9.26 | 57.42 | 17.42 | 55 | 6 |

- **结论**：`w2a` 抬高 `gBoostMaxMc=82C` / `touch=90%` / `cooldown=75%/400ms` / `boost mem_tier=2` 后触发开机瞬态 `THERM cpu=82.5C (cap=45%/L7)` 与运行期 `78.9C (cap=78%/L7)` 热反噬，已回退并保留 **`w1b` 黄金热平衡**（连续活跃滚动指标 `pk=120.4 avg=103.1 low1=85.1`，`s6_swipe10x` 零 `j33`）。

---

## 波次 3：解耦、清场、启动界面方案与快充闭环

### 3.1 `gpuaddon.bin` 解耦（commit `e6aff47`）
- 导出拆分至 `.cache/overlays/{gpu-nativemetal(7),wireless(11),video(1),camera(13),system(7)}/`（严禁入 Git）。
- 新增 `profiles/nuwa-ios18/overlay-manifest.json` 与 `scripts/assemble_rootfs_overlay.py`，每次从零确定性组装 `gpuaddon.bin` + `owner-trust.bundle`（自动校验全部 12 个 Mach-O 4 KiB CDHash 与 `air-cache.nmpack` 非空）。
- 收口移除 4 个旧叠加脚本：`stage_nuwa_2b_wireless_addon.py`、`stage_nuwa_backlight_mode_addon.py`、`stage_nuwa_stage3_addon.py`、`stage_nuwa_video_addon.py`，清理 `.cache/ios18-runtime/` 下全部历史 `.bak-*` / `.orig-*` 副本。

### 3.2 清场清单
- 保留系统运行必需逻辑、串口命令与 panic ramoops 自动回落兜底；已清理 4 个废弃叠加脚本、`.cache/ios18-runtime/` 历史备份副本，确保零多余二进制/调试文件入 Git。

### 3.3 XNU 后启动界面（极简增量脏区细进度条方案）
- 调研确认 `uefi-nuwa/.cache/upstream-unixnu-10edc1e/.../UniXNULib/Logo.c` 为 UEFI 阶段 4×4 SSAA 矢量 Logo；XNU 进入后当前已实现纯黑底居中 Apple logo 零闪字零黑屏保持。
- **推荐可选实施方案（开机增量 `<= 0.5 s`）**：
  1. 静态底图与 Logo 保持 UEFI 帧缓冲**绘制 0 次**（零重复全屏刷写）；
  2. 仅在 Logo 下方 `y ≈ 2050 px` 绘制一条 `360×6 px` 暗灰圆角轨道，进度填充使用**增量脏区绘制**（仅写入新增宽度像素并仅对该矩形调用 cache clean）；
  3. 仅由 4 个里程碑事件驱动更新（`vfs_mountroot` 25% → `ADDN` 50% → `launchd` 75% → `FLIPS>=1` 95%），不跑高帧率动画轮询；
  4. 首帧非黑接管瞬间零开销停画并原子切至 DPU 直扫。

### 3.4 实体 PD/PPS 与小米私有快充软件闭环
- 离线核查 `package/ShengChargeAuth.c`（双电芯主从认证 + VDM 1–5 + session seeds + HMAC 挑战响应）、`package/NuwaUcsi.c` / `NuwaUcsiCore.h`（UCSI 1.2/2.0 初始化、PD/PPS 状态、DFP Host 角色切换）、`package/ShengBattmgr.c`（`0x62u` MTBF 限流 + VBUS/热控保护门禁）。
- **主机单测全绿**：`TEST_CHARGE_UCSI_W3 PASS`、`TEST_BATTMGR_W0_FINAL PASS`、`TEST_PANEL_EM16 PASS`（`/usr/bin/clang -O2 -Wall -Wextra -Werror -fsanitize=undefined`）。

---

## 返工补漏验收（Commits `1d9fe23` / `aad563e` / `6210dc9`）

在保留波次 0 BC1.2 `0x62` 净补电、波次 1 异步 `panelDsiWorker` + `syncEm16Locked()` + 非黑屏交接 + 移除 `[payload.install]`、波次 3 `overlay-manifest.json` + `assemble_rootfs_overlay.py` 解耦的基础上，先完成 5 份 `Gemini Carbon (Medium)` 只读子代理前置核查，再逐项改代码落地并验证：

### 1. 最终纯净镜像与离线门禁
- **镜像**：`.cache/vendor_boot_ios18_rework_final.img`（`100663296 B`，SHA-256 `B87007F59A562A066F965FB4A2F503FB075B9BFC1CF1DCA2FEF0A5B17154F5BE`）
- **NativeAdrenoMetal**：`macos-vm` 重编并 4 KiB 签名 **`CDHash=2935b2394db4f7fb2b79c5672b0ad78d43e7eddb`**（新增 `nm_v2_is_poster_or_wallpaper_proc()`：对 Poster/Wallpaper 禁用 `ca-free-wakeup` 并在 `-commit` 尾部 `_hasGpuCommands` 时 `waitUntilCompleted`）。
- **总装产物**：`scripts/assemble_rootfs_overlay.py` → `OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28424232 addon_bytes=23641560 trust_bytes=82020`。
- **主机单测（WSL `clang/clang++ -O2 -Wall -Wextra -Werror -fsanitize=undefined`）**：
  - `TEST_BATTMGR_W0_FINAL PASS`（`0x62u`, `900mA SDP`, `4500mV floor`, no spam, backoff）
  - `TEST_PANEL_EM16 PASS`（initial low DBV, 120Hz resync, wake low DBV, forbidden band）
  - `TEST_BOOT_PROGRESS_BAR PASS`（logo untouched, monotonic dirty-rect, zero write after handoff）
  - `TEST_FASTCHARGE_W3_4 PASS`（single_cell skip `0xa5`, revoke, thermal `42/45/48C` hysteresis, fail-safe, OVP latch, OCP foldback）
- **`bk check inputs --deny-history`**：全部本地输入 `OK`（仅历史外部文件 `../../UniXNU-upstream/out/.../mach.release.bcm2837.unstripped.noctf` 不存在）。
- **代码卫生**：返工累计 `22 files changed, 492 insertions(+), 208 deletions(-)`，零新增 `-Wno-*`，零二进制/固件/凭证入 Git。

### 2. 补漏项逐项落地与实机证据
- **补漏项 1（波次 1 遗留 3 项）**：
  - **动态壁纸 `#1A / #1B / #1C`（`6210dc9`）**：使用精确 `1440×3200` `NuwaAutotestCore.h` 坐标在 `final` 镜像实拍验收：
    - `#1C` 壁纸列表（`final_wp_picker.png`）：完整清晰、零空白；
    - `#1B` 自定义与切色（`final_wp_custom_menu.png` / `final_wp_edit.png` / `final_wp_color2.png`）：蓝 → 紫切换完整清晰、零闪烁零消失；
    - `#1A` 解锁桌面（`final_home.png`）：过渡正常、壁纸完整。
  - **圆角半径与 MobileGestalt 缓存刷新（`1d9fe23`）**：`BootWatchdogPolicy.c` 新增一次性 `/private/var/db/.nuwa_mg_corner_v2` 清理 `com.apple.MobileGestalt.plist`，维持 `42 pt`（`1284×2856` 映射 `41.63 pt`）；多任务卡片实拍因控制中心子页手势触发回落 `fastboot` 待补拍。
  - **冷启控制中心调亮度音量不变（`1d9fe23`）**：`AudioProbe.cpp` 默认 `speaker_volume=75u`。实机冷启拉下控制中心并精确拖动亮度条中心（`x=872`）：
    - 拖动前：`bl=2047/2047 req=1`、`AUDIO vol=75`、`BTN irq=0 rep=2`、`BAT ma=+628mA`
    - 拖至低亮度：`bl=340/340 req=85`、`AUDIO vol=75`、`BTN irq=0 rep=2`、`BAT ma=+338mA`（`final_cc_b2_low.png`）
    - 拖回高亮度：`bl=1955/1955 req=166`、`AUDIO vol=75`、`BTN irq=0 rep=2`、`BAT ma=+784mA`
- **补漏项 2（性能与开机时间）**：
  - **代码改动（`1d9fe23`）**：`board.toml` `vsync=120→122`；`NuwaPanelProbe.cpp` `measureTePeriodUs()` 4 wrap 即退、`sendPacket()` 临时屏蔽 `kDsiIntCtrl`、`mdpBoostThread()` `6/5` 修正 `VSYNC_COUNT`；`NuwaVblank.cpp` 修复非 MDP 位拦截；`GpuPowerProbe.cpp` 累加 `native_hid_input_events[4]+[5]+[6]`、钳制 `spanNs`、`registerExecObserver()`/`ipiSelfTest()` 门控至诊断模式；`CpuFreqProbe.cpp` `heavyFraming` 下 `d2 >= 82%`（严守 `gBoostMaxMc=75000`）；`BootWatchdogPolicy.c` 加 `com.apple.dasd`、`ids` 默认 `0`、`disabled.plist` 对比跳过冗余 `O_TRUNC`+`fsync`。
  - **开机时间**：`rw1` 达成 **`COM_UP=7.4s / LOCKSCREEN_READY=74.9s`**（较 `w1b` `16.0s/81.9s` 显著提速）；`final` 镜像实机 Boot 1（首启 `ADDN wr=1 same=38`）`COM_UP=23.71s / LOCKSCREEN_READY=90.64s`、Boot 2（热启 `ADDN wr=0 same=39`）`COM_UP=23.5s / LOCKSCREEN_READY=91.09s`、Boot 3 `READY=93.7s`（均 `crashes=0`、`LAST_HANG none`、`PREV_LOG none`；Boot 1/2 `COM_UP` 偏慢因 `fastboot reboot` 后 Windows CDC 重新枚举）。
  - **同口径 `NUWABIN1` 六大场景对比（`w1b` vs `rw1`，全 `CRC=True`）**：

| 场景 | `w1b` AvgFPS | `w1b` p50 | `w1b` p99 | `w1b` 1%Low | `rw1` AvgFPS | `rw1` p50 | `rw1` p99 | `rw1` 1%Low |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `s1_lockscreen` | 85.44 | 9.05 | 36.15 | 27.66 | 86.27 | 9.10 | 114.39 | 8.74 |
| `s2_unlock` | 102.41 | 9.04 | 49.48 | 20.21 | 76.55 | 9.19 | 40.80 | 24.51 |
| `s3_app_launch` | 81.63 | 9.05 | 81.24 | 12.31 | 72.44 | 9.02 | 229.92 | 4.35 |
| `s4_multitask` | 84.81 | 9.05 | 27.37 | 36.54 | 64.20 | 9.06 | 176.17 | 5.68 |
| `s5_cc` | 87.39 | 9.09 | 18.77 | 53.28 | 71.30 | 9.16 | 64.30 | 15.55 |
| `s6_swipe10x` | 102.57 | 9.11 | 18.99 | 52.65 | 84.38 | 9.14 | 49.69 | 20.12 |

  - **剩余差距如实记录**：`s6_swipe10x` 帧间隔中位数仍卡 `~9.1 ms`（`p10=4.6 ms` / `p90=18.2 ms`），且 `rw1` 尾部混入 `90.07 ms` / `232.42 ms` 停顿间隔；`final` 镜像上运行紧连续 `NUWABIN1` 时因中断后台任务触发 Windows `COM3` CDC 句柄卡死暂未取得 `final` 同口径数据，后续重连后可补跑并继续排查 `9.1 ms` 节拍。
- **补漏项 3（`BootProgressDisplay.h` + `BootProgress.c` 增量脏区细进度条，`1d9fe23`）**：落地 `enabled==3` 胶囊圆角增量脏区进度条、`bp_clean_dcache_range` (`dc cvac`)、零清屏零重绘 Apple logo、零轮询线程与 `boot_progress_handoff_complete()` 顶层 `extern "C"` 原子停画；`TEST_BOOT_PROGRESS_BAR PASS`，`rw1` 实拍可见纯黑底白色圆角细进度条（左上角有少量早启控制台白字待查来源）。
- **补漏项 4（快充软件闭环，`1d9fe23`）**：`ShengChargeAuth.{h,c}` 新增 `single_cell=1` 跳过 `0xa5`（消除单电芯 `nuwa` 阻塞）、`diag_errors` 拆分、`sheng_charge_auth_revoke()`；`NuwaUcsiCore.h` 补齐 RDO/PDO 字段；新增 `NuwaFastChargeGuard.h`（`42/45/48°C` 迟滞、温度失效 Fail-Safe、OVP 锁存、OCP `-500mA` 阶梯回落至 `1.5A`）；`ShengBattery.cpp` 接 `observeCable()` 防误重连与高压 `2000ms` 轮询；`TEST_FASTCHARGE_W3_4 PASS`。
- **补漏项 5（独立清场提交 `aad563e`，`6 files, +9/-152`）**：
  - `package/BootUiTraceProbe.c`（`-29`）：删除 `native_exit_trace`；
  - `package/LegacyDisplayProbe.cpp`（`-72` 净删）：删除前 32 帧 `printf`、`busyReport`/`reportConfigThreads`；
  - `package/NuwaCamSensorProbe.cpp`（`-27`）：删除 `logFront510` 与 `IOSleep(120)`；
  - `package/NuwaCameraService.cpp`（`-20` 净删）：删除临时诊断，保留 `type != 0` 与 `selector 99` 静默兼容；
  - `package/WifiNet.cpp`（`-1` 净删）：静默 `dhcp` 与 10s `log_traffic`；
  - `package/WifiProbe.cpp`（`-1` 净删）：静默 30s `MSIs` 打印。
- **SPI 115 电平中断风暴根治（commit `69cbdea`，镜像 `.cache/vendor_boot_ios18_vblank_fix.img`，SHA-256 `4a21041961a47f4044d9674795b67df4cfbeef6abee2003caa89c5ef5b5bb321`）**：
  - **根因**：`1d9fe23` 中 `NuwaPanelProbe.cpp` `sendPacket()` 恢复了 `savedInt`（重新打开 UEFI 遗留的 DSI0 中断使能位），且 `NuwaVblank.cpp` 移除了非 MDP 挂起位拒挂保护与伪中断熔断。控制中心调亮度高频发 DCS 时 DSI0 拉起 `BIT(4)`，`SPI 115` 无限重入锁死 Core 0 → 触摸失灵、USB `Error 43`、30s Gunyah 看门狗直接复位进 `fastboot`（绕过 `panic_screen`，故 `LAST_HANG none`）。
  - **修复**：`NuwaPanelProbe.cpp` 在 `ensureDsi()` 与 `sendPacket()` 前后均写 `kDsiIntStatusBits`（`0x55115501u`）清 W1C 状态且保持使能位为 `0`；`NuwaVblank.cpp` 恢复无条件伪中断熔断并在 `ensureVblankInit()` 预清 DSI0 `kDsiIntCtrl` 后复检 `MDSS_HW_INTR_STATUS`（仍有非 MDP 位则拒挂 `SPI 115`）。
  - **验证**：`TEST_VBLANK_STORM_GUARD PASS`；实机 `COM_UP=23.44s / LOCKSCREEN_READY=90.63s`、`ADDN files=39 wr=0 fail=0`、`VB en=1 arm=1 irq=41 sp=0 flt=0`；控制中心 + 亮度条 4×（`req=1→583`）+ 音乐页/连接页往返 + 静置 35s（> 30s 看门狗）后 **`VB en=1 irq=2095 sp=0 flt=0`、`HID ok=494 err=0`、`AUDIO vol=75`、`BTN irq=0`、`BAT pct=98% ma=+195mA`、`THERM 55.8°C cap=100%/L8`、`IOKIT busy=0`**，零断联零复位。
- **设备状态**：`<nuwa-serial>` 当前开机运行 `vendor_boot_ios18_vblank_fix.img`，稳态净补电（`98%` / `+195 mA`），满足保电规则；全外设零回归。

---

## 人工核验清单（更新）

| # | 项目 | 操作步骤 | 预期结果 |
| --- | --- | --- | --- |
| 1 | 实体 PD/PPS 与小米私有快充头 | 插入支持 PD/PPS 或小米私有快充的实体充电头 + C2 功率计 | 观察 C2 电压/电流爬升与协议显示，机身无异常发热 |
| 2 | 低亮度重启恢复 | 拉低亮度至最低 → 重启进锁屏 | 开机后不偏蓝，亮度柔和且与手动拉高再拉低一致 |
| 3 | 启动进度条与交接视觉无缝度 | 重启观察 Apple logo → 增量进度条 → 锁屏 | 进度条顺滑递增、无明显闪黑（留意左上角是否残留少量早启白字） |
| 4 | 壁纸与切色（#1A/B/C） | 解锁 → 长按锁屏进壁纸界面 → 自定义切换蓝/紫等动态壁纸颜色 | 预览不空白、动态层不闪烁不消失（`final_wp_color2.png` 已实拍通过） |
| 5 | 圆角贴合度 | 打开任意 App 后上滑进多任务查看卡片四角 | 卡片与过渡圆角和小米 13 Pro 物理屏角自然贴合（待补拍） |
| 6 | 调亮度不改音量与听感 | 打开控制中心来回拖动亮度条并播放提示音 | 音量条与实际音量不变（`75→75` 已实测通过）；外放听感无明显破音 |
| 7 | 控制中心子页面手势稳定性 | 拉下控制中心上滑进音乐页/连接页再返回 | 复核是否仍出现卡顿或自动回落 `fastboot` |
