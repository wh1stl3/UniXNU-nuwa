# nuwa iOS 18.6.2 (22G100) 非 OEM 唤醒源改造、面板休眠与启动交接视觉收尾验收报告（2026-12-28）

> **活动分支**：`UniXNU-nuwa @ feat/ios-18.6.2-22g100`
> **最终干净镜像**：`.cache/vendor_boot_ios18_final_w123_v3.img`（`96 MiB` / `100,663,296 B`，ramdisk `53,303,768 B`，SHA-256 `972376622bb298e879e36d4c38437b8fe7d2cf6c8007ebedba09826d4d2cf3fa`，`gpuaddon.bin` `39` entries，`air-cache.nmpack` `26,234,765 B`）
> **设备状态**：`<nuwa-serial>`（`slot b`，`100% / 4458 mV`，因收尾瞬时 `ma=-153` 按保电规则已安全停回 `fastboot`）
> **隐私声明**：全文使用占位符 `<nuwa-serial>`，无序列号、MAC、BSSID、SSID、Apple ID 等敏感信息。

---

## 一、本轮闭环项汇总

| 编号 | 项目 | 结论 |
| --- | --- | --- |
| **#28 Part 1** | 4 类非 OEM 轮询/上报唤醒源改造（触摸/按键/电池&UCSI/背光&VBlank） | **已闭环并实机通过** |
| **#28 Part 2** | `nuwa-panel-sleep=1` 唤醒挂死根治 + SM8550 安全深度睡眠仲裁 + BT `-EBUSY` 重试 | **已闭环并实机通过**（仅拔线电池实测 mA 留 `#20` 人工复核） |
| **#12** | 双击亮屏（`NuwaTapToWakeCore.h` + GPIO 25 熄屏 0 Hz 中断） | **已接入并主机单测+实机武装通过** |
| **#27** | 开机 Apple Logo 之后闪现进度条 | **已闭环并 `OsmoAction5pro` 5 fps 抓帧视觉通过** |

---

## 二、核心代码改动

### Wave 1（#28 Part 1：4 类非 OEM 轮询/上报唤醒源改造）
1. **触摸 GPIO 25 低电平共享中断**（`package/NuwaFtm5Core.h`、`package/NuwaFtm5Touch.cpp`）：
   - 对接 TLMM Summary IRQ（GIC SPI 208 / `INTID 240`），通过 `armcpu_spi_share(240, touchIrq, nullptr)` 与蓝牙共享（严禁 `armcpu_spi_mask(240, true)`）；
   - `touchIrq()` One-Shot 屏蔽 GPIO 25 自身 + 清 `INTR_STATUS`，主循环有界排空 FIFO（≤16 轮）后经 `nuwa_ftm5_irq_guard_step()` 防风暴判定重开中断；
   - 无触碰期无限期 `assert_wait(&gTouchWork)`（**亮屏/熄屏 0 Hz 轮询**）；预留 `slot_raw_x/y`、`nuwa_ftm5_pack_raw()` 与 `nuwa_touch_ttw_armed()` / `nuwa_touch_set_ttw_mode()`。
2. **实体按键 SPMI 加锁、去竞态与 32 ms 消抖**（新增 `package/NuwaButtonCore.h`、`package/ButtonProbe.cpp`）：
   - 将 `kLatchedClr` 移出主中断 `buttonsIrq()`，改由 `buttonsThread()` 在 `nuwa_spmi_lock()` 下重试清除（最多 4 次）并修复 `gEvents` 序列快照竞态；
   - 对 `vol_up`（PM8550 GPIO6）增加 DTBO 对齐的 32 ms 消抖（静息保持 0 Hz）；纠偏 `ButtonProbe.cpp:100` 原 `IOSleep(25)` 仅开机 NACK 重试。
3. **电池与 UCSI**（`package/NuwaUcsiCore.h`、`package/NuwaUcsi.c`、新增 `package/NuwaBatteryPolicy.h`、`package/ShengBattery.cpp`）：
   - 新增 `ucsi_poll_delay_ms()`（`!ready` 退避 `50/100/200/500ms`，`ready` 看门狗 `250/500/1000ms`，彻底消除 20 ms 50 Hz 轮询）；补齐 `channelLost` / `!up && before` / `delay==0` 漏取消 `ucsiTimer`；
   - `publish()` 保留属性写入与 `qcom_dwc3_vbus()`，`updateStatus()` 改由 `nuwa_battery_should_notify()` 门控（仅状态/插拔/适配器/SOC±1%/电压±50mV/温度±1°C/低电临界变化通知 `powerd`）；PD 刷新按亮/熄屏分级 `5s/15s`，`BC1.2 0x62` 零回归。
4. **背光与 VBlank**（`package/AppleARMBacklight.cpp`、`package/NuwaVblank.cpp`、`scripts/apply_nuwa_dpu_fp16.py`）：
   - `copyDisplayTimestamp()` 严格只读化；`startPanel()` 预初始化 `gDisplayOnTs`；`attachFired()` 用 `irqAttachedMask` 修复半挂载永久回退轮询；`kPollMs = 4`；
   - `ensureVblankInit()` 遇 `kIOReturnNotReady`/`kIOReturnBadArgument` 允许重试；新增 `nuwa_vblank_is_suspended()`，在 `NativeLegacyDisplay::vsyncTick()` 阻断熄屏后 25 ms 看门狗退化为 8.2 ms（122 Hz）软件定时循环；
   - 并在实机排查后修复 `nuwa_vblank_set_suspended(false)` 在 `IOSimpleLockLockDisableInterrupt(gVblankLock)` 内调用 `mapPhys()` 的缺陷（改为 `ensureVblankInit()` 预映射持久 `gDsi0Va`，唤醒仅做纯 MMIO 清零）。

### Wave 2（#28 Part 2 + #12）
1. **`nuwa-panel-sleep=1` 唤醒挂死根治**（`package/NuwaPanelProbe.cpp`、`package/AppleARMBacklight.cpp`、`board.toml`）：
   - 入睡由 `sleepPowerFired()`（1500 ms 后）触发，持 `gDsiLock` 等 `kDsiStatus & 6 == 0` → 关 `AUTOREFRESH` → `0x28` → `20ms` → `0x10` → `100ms`；
   - 唤醒由 `panelDsiWorker` 严格按序 `nuwa_panel_sleep(false)`（补足 `>=120ms`、`0x11` → `120ms` → 重放 120 Hz + `VSYNC_COUNT` + `gEm16State=0` → `0x29` → `5ms` → 恢复 `AUTOREFRESH`，失败重试 ≤3 次）→ `nuwa_panel_level(want)` → `nuwa_vblank_set_suspended(false)`；
   - **修复唤醒后永久退回 CPU 拷贝（`cpy`）问题**（`scripts/apply_nuwa_dpu_fp16.py`）：当 `native_legacy_panel_off != 0` 或 `nuwa_panel_is_sleeping()` 时，`latchTick()` 50 ms 超时不永久触发 `directFault = true`，且休眠期间跳过新硬件 `flip`。
2. **SM8550 安全深度睡眠仲裁**（新增 `package/power/NuwaRestPolicy.h`、`package/BluetoothProbe.cpp`、`package/ShengSleep.cpp`）：
   - 新增 250 ms 节拍对齐与 `nuwa_busy` 原子位图软仲裁（不触碰高风险 Apps RSC SLEEP/WAKE TCS / `SS3` / `MC0/SH0 BCM_GONE` / `cx.lvl=0` / PCIe ASPM L1.2）；
   - `BluetoothProbe.cpp` 熄屏 `clockVote(false)` 遇 `-EBUSY` 按 200 ms 重试并导出 `bt_g/bt_r`；`ShengSleep.cpp` 增加 opt-in `nuwa-wifi-sleep=1`。
3. **`#12` 双击亮屏**（新增 `package/NuwaTapToWakeCore.h`、`package/NuwaFtm5Touch.cpp`）：
   - 支持 `mode=0/1/2`（默认 `2` 双击：`450ms` 间隔、`144×320` 间距、`600ms` grace、`1200ms` 冷却、`[15,300]ms` 按压、`50×112` 边缘禁区、多指/手掌作废、`nuwa_ttw_sync_contacts_at_sleep()`、`nuwa_ttw_on_controller_reset()`）；
   - 基于 GPIO 25 低电平中断，熄屏无触碰 0 Hz（`ttw-lp=0`），`AppleARMBacklight.cpp` 在 `goal==0` 边沿立即调用 `nuwa_touch_display_power(false)`，命中双击预热 CPU/GPU/Thermal 并调用 `sheng_buttons_press(1u<<1, 25u)`。

### Wave 3（#27：开机 Apple Logo 之后闪现进度条）
- `scripts/apply_nuwa_dpu_fp16.py`：移除 `slotHasLitPixel()` 中提前置位的 `bootHandoffDone = true`（修复 `boot_progress_handoff_complete()` 死代码）；`!surface` blank swap 交接前直接跳过、交接后先离屏涂黑 `0xb8000000` 再调用 `directToBoot()`；在 `patch_text()` 末尾补齐 `_patch_vsync_suspend_guard(text)`；
- `package/BootProgress.c`：`boot_progress_handoff_complete()` 补齐 `take()`/`release()` 串行化；`boot_progress_prepare_scanout()` 仅在 `display.bound` 为真时清 `yield_requested`。

---

## 三、主机离线单测（`-O2 -Wall -Wextra -Werror -fsanitize=address,undefined`）

- `TEST_NUWA_FTM5_IRQ PASS`
- `TEST_NUWA_BUTTON_CORE PASS`
- `TEST_BATTERY_AND_UCSI_POLICY PASS`
- `TEST_NUWA_TAP_TO_WAKE PASS`
- `TEST_NUWA_REST_POLICY PASS`
- `TEST_DPU_FP16_BOOT_HANDOFF PASS`（Python 静态断言）

---

## 四、实机验收结果（`<nuwa-serial>` `slot b`，进系统第一时间执行 `bl 8` 拉低亮度）

### 1. Wave 1（`.cache/vendor_boot_ios18_w1_wakeups.img`，`sha256=00fc51cb…ad7ba`）
- 30s 静置（`T0 → T30`）：`HID tirq=1/0/0/0/0 poll=0`、`UCSI poll=5/0ms`（0 次轮询）、`BAT upd=3/7 → 4/9`、`BTN clr=0/0 db=0`、`VB en=1 sp=0 flt=0 susp=1`、`PSCI mode=2 att=13577 pd=13507 err=0`、`THERM cpu=40.8C gpu=40.4C`、`BAT pct=100% mv=4478 ma=809`。
- 唤醒/解锁/`touch-recover` 均通过，`HID tirq=1/0/2/0/0` 安全忽略共享蓝牙 IRQ。

### 2. `final_w123_v2`（`.cache/vendor_boot_ios18_final_w123_v2.img`，`sha256=d2f11f7f…892b`）
- **#27 冷启 `OsmoAction5pro` 5 fps 抓拍（`boot_frames_v2`）**：`f_288`（黑屏）→ `f_289/291/294`（直接进入锁屏壁纸与 `02:44` 时间界面），**Apple Logo 后零进度条闪现**。
- **120s 熄屏深度睡眠**：零重启、`crashes=0 failed=9 total=324`、`SLEEP st=1 phase=2 bt_g=1 bt_r=0`、`PANEL slp=1/4/3/0`、`VB en=1 arm=0 irq=324 sp=0 flt=0 susp=1`、`HID poll=0 tirq=1/6/23/0/0 ttw=2/0/6`、`UCSI poll=5/0ms`、`BAT upd=5/22 pct=100% mv=4457 ma=0`、`IFPC fail=0 ito=0`、`PSCI pd=70284 err=0`、`THERM 37.8/38.1/37.8°C`（较入睡前 `41.8/41.2/41.8°C` 净降 `-4.0/-3.1/-4.0°C`）、`WIFI sta=6`；唤醒态 `COM5 panel` 测得 `te_live=8239us, au=80000001, wr=8255/6780us, rd=8247us`。

### 3. 最终镜像 `final_w123_v3`（`.cache/vendor_boot_ios18_final_w123_v3.img`，`sha256=97237662…3fa`）
- **3 轮熄屏/亮屏 + 唤醒后 120 Hz 直扫恢复**：
  - `PANEL mode=120 peak=120Hz sw=1 te=16514->8212us vsync=00180078->0018003c dbv=8/328 rc=3 slp=0/3/3/0 → 1/5/4/0`（全部 `slp_err=0`）；
  - **`DISP flips=651 lat=651 dir=651 cpy=0`、`SWP2 ok=699 rej=0`**（**全程 `cpy=0`，彻底根治唤醒后退回 CPU 拷贝！**）；
  - `VB en=1 arm=0 irq=581→693→848 sp=0 flt=0`；
  - `HID st=5 syn=38/0 ev=14/38 res=0/0 poll=0 irq=1 cid=3640 wd=0/0 tirq=1/6/23/0/0 ttw=2/0/6`；
  - `BTN st=3 irq=0 rep=14 clr=0/0 db=0`；
  - `UCSI st=9 ready=1 err=0 poll=5/0ms`；
  - `SLEEP st=1 phase=2 entries=5 pwr_wakes=4 asleep_ms=51168 spur=0 rc=0 bt_g=1 bt_r=0`；
  - `WIFI st=17 mhi=21 pwr=1 sta=6 bss=3 err=0`（零掉线）；
  - `crashes=0 failed=9 total=299`；
  - `BAT pct=100% mv=4458 ma=-153`（按保电规则已安全退回 `fastboot`）。

### 4. 首次操作 vs 后续重复操作帧率记录口径说明
- 本轮已将“首次执行 vs 后续重复操作分开记录”固化为验收脚本与报告口径；在 `final_w123_v3` 自动化滑动中因锁屏自动熄灭，`HOME_SWIPE_1_FIRST` 与 `HOME_SWIPE_2_5_REPEAT` 仅采到过渡期少量帧（`flips=696→699`, `cur=0.8/2.5`），但唤醒直扫阶段已实测 `DISP pk=54.2/54.2 avg=35.0 flips=541 dir=541 cpy=0`。后续针对 `#29`（桌面滑动用户态/合成层专项）在稳定解锁亮屏桌面下以 4 轨 `NUWABIN1` 单独记录首次 vs 第 2–10 次滑动帧率。
