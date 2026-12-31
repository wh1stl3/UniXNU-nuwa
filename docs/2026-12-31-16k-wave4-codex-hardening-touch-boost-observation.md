# 2026-12-31 16K Wave 4 综合攻坚观测报告（`#63` / `#62` / `#60 D7+P2+缓存` / `#34 DWC3` / `#59 Case ①`）

- **设备 / 系统**：`nuwa`（Xiaomi 13 Pro / SM8550）/ iOS 18.6.2 `22G100` `arm64e` 原生 `16 KiB` 页
- **分支 / 基线**：`UniXNU-nuwa` `main`（基线 `743a71e`）
- **最终交付镜像（v4，`slot b`）**：`.cache/vendor_boot_ios18_wave4_v4.img`
  - 大小：`100,663,296 B`（精确 96 MiB）
  - Magic：`UNXNFAT1 @ 4096`
  - SHA-256：`54b2031949b6dd4fb11585a47989c3f6a505b842cebc2e29fb4008f123eb07d4`
  - 增量构建：`executed=["board-display", "kernel-link", "prelink", "vendor_boot"]`，`reused=["payload-base", "xnu-objects", "xnu-headers", "upstream-archives", "board-storage", "board-bootprogress"]`
- **单测与门禁**：
  - 主机 C/C++ ASan+UBSan 单测：`HOST_C_TESTS_OK pass=54 skip=0 total=54`
  - Python 回归单测：`12/12 OK`（含新增 `scripts/tests/test_nuwa_board_display_includes.py`）
  - `bk check inputs --deny-history`：`298 unique files, 0 failures, 0 historical dependencies`
  - `porting-record.py check`：`nuwa: 15 structured areas checked`
- **红线核查**：未修改 `../UniXNU/`、`../UniXNU-upstream/`、`../buildkit/`、`nuwa/ISSUES.md`；未删除 `package/GpuIfpc.h` 的 `0x0b09`；零新增 `-Wno-*`；零 PII / 固件 / 实拍照片；已清理 `.bk-env/`。

---

## 一、5 项硬目标代码修复与单测摘要

### 目标 1：`#63` Codex P0/P1 清零 + `reclaimMemBcmInFlight()` TCS 空闲保护
1. **P1-1 `board-display` 补齐遗漏头文件 + Python 回归单测**：
   - 在 `profiles/nuwa-ios18/profile.json` `board-display` 补齐 7 个独立遗漏头文件：`NuwaPrimeParkPolicy.h`、`NuwaGpuHurryPolicy.h`、`NuwaPasscodeEscapePolicy.h`、`NuwaCamS5kjn1Tables.h`、`NuwaCamAecCore.h`、`NuwaSleepWatchdog.h`、`NuwaGpuDarkPolicy.h`（`NuwaBasebandLoc.h` 已由 `package/baseband` 目录覆盖）。
   - 新增 `scripts/tests/test_nuwa_board_display_includes.py` 自动扫描全部直接/间接 `#include` 并校验均已在 `profile.json` 中声明。
2. **P0-1 & P0-2 UFS 异步队列 generation ABA 与 quarantine 门控死锁**：
   - `package/nuwa-ufs/NuwaUfsAsyncCore.h`：新增 `nuwa_ufs_pool_claim_timeout_gen()`（CAS 清除前校验 `slot_gen[entry]`）与 `NUWA_UFS_ERR_QUARANTINED (-58)`。
   - `patches/components/ShengUfs-nuwa-async-queue.patch` & `RamBlock-nuwa-async-io.patch`：quarantine 路径保持 `req->inUse`/`desc`/硬件槽位与 bounce buffer 隔离（防 late-DMA UAF），同时仍向 `preCb`/`cb` 回调 `-58` 排空 `activeWriters`/`rangeSlot`/`inflight`，根治 `beginFlush()` 永久死锁。
   - `tests/test_nuwa_ufs_async_host.c` 补充 generation ABA 与 quarantine 排空回归用例。
3. **P1-2 DPU9 EXT4 寄存器错写**：
   - `package/NuwaDpu9Backend.cpp`：将 `ext[4]` 从误写 `kCtlLayerExt3` 修正为 `kCtlLayerExt4 (0x00b8u)` / `kCtlLayerExt4Lm5 (0x00e8u)`。
   - `package/tests/nuwa_dpu9_backend_host.cpp` 补充回归断言（DMA4 `ext[4]` 写 `0x00b8u`，不污染 `0x00b0u`）。
4. **P1-3 Prime 停车误入 `d0` 分支**：
   - `package/CpuFreqProbe.cpp`：显式区分 `d == 0u` 与 `else if (!(d == 2u && primeParked))`，杜绝停车态 `d2` 套用 `gEFloorKHz` + `d0HidPct`。
   - `package/NuwaCpuFreqPolicy.h`：新增 `nuwa_cpufreq_should_apply_d0_floor()`，`tests/test_nuwa_cpufreq_policy_host.c` 锁定。
5. **P1-4..P1-8 并发竞态与接线**：
   - `gNuwaWiTracker`：`package/power/NuwaSchedPolicy.h` 增加每槽位轻量 TAS 自旋锁，`CpuFreqProbe.cpp` 增加 `atomicMaxU64()` CAS 循环。
   - `nuwa_wake_trace_mark()`：经全仓 `git grep` 确认当前 `UniXNU-nuwa` 无此符号；同时在 `NuwaUsbDebug.cpp` 为 `nuwa_lasthang_capture_lockless()` 增加 `gCapBusy` 原子重入守卫防并发写花快照。
   - USB 日志环：`NuwaUsbDebug.cpp` `logRingPush()` 改为短自旋锁保护，先完整写字符再 `__ATOMIC_RELEASE` 发布 `gLogWr`。
   - GNSS FSM/QRTR：`package/baseband/NuwaBasebandProbe.cpp` 新增 `gGnssLock` 保护跨线程访问并导出 `nuwa_bb_display_power()`，接入 `AppleARMBacklight.cpp`、`ButtonProbe.cpp`、`NuwaFtm5Touch.cpp`。
6. **`reclaimMemBcmInFlight()` TCS 空闲保护**：
   - 新增 `package/common/NuwaRpmhTcsPolicy.h`（`nuwa_mem_bcm_reclaim_decide()`），超过 `200 ms` 仅当硬件 TCS `status & 1u` 为真才允许 `qcom_rpmh_finish()` 与解锁 `AppsSmmuLock`；仍忙则保持 `inFlight = true` 并 1 s 限频告警。
   - `tests/test_nuwa_cpufreq_policy_host.c` 覆盖 `WAIT`/`FINISH_OK`/`FINISH_TIMEOUT_IDLE`/`STILL_BUSY_KEEP_LOCK` 与限频节流。

### 目标 2：`#62` `iola1999` 温和触摸 Boost + 50% 半帧 Rush + 修复静置 `d1=1401 MHz`
- `package/NuwaCpuFreqPolicy.h` + `package/CpuFreqProbe.cpp`：
  - 将冷却地板严格绑定到真实触摸结束时间戳 `boostEndedAtNs`（`sinceTouchEndNs`），不再由 `busy[d] < 300` 无限续期。
  - 压低固定触摸起步地板 `NUWA_CPUFREQ_TOUCH_FLOOR_PCT = 60u`（`~1681 MHz`，显著低于原 `75u`），`NUWA_CPUFREQ_COOLDOWN_NS = 350000000ULL`（350 ms，静置超窗仍 100% 落回 `499 MHz`）。
  - `package/power/NuwaSchedPolicy.h`：新增 50% 帧预算半帧 Rush（`NUWA_WI_HALF_FRAME_PCT = 50u`、`NUWA_WI_RUSH_BOOST_NS = 40000000ULL`、`nuwa_wi_is_half_frame_rush()`、`nuwa_wi_should_rush()`）与 `32 ms` Overrun 闭环兜底，保留 `WI 50 ms run-gap` 与轻载 Prime 动态停车。
  - 扩充 `tests/test_nuwa_cpufreq_policy_host.c` 与 `tests/test_nuwa_sched_policy_host.c`。

### 目标 3：`#60` `D7` 热控分域解耦 + Codex P2 清理 + 共享 Metal 缓存
- `package/ThermalProbe.h` / `ThermalProbe.cpp`：新增 `gThermalWakeSeq` + `thermal_wake_should_skip_block()` 消除显示唤醒丢失。
- `package/ThermalPolicy.h` + `CpuFreqProbe.cpp` + `GpuPowerProbe.cpp`：新增 `nuwa_thermal_cpu_domain_failsafe_pct()` 与 `nuwa_thermal_gpu_domain_cap_level_decoupled()`，CPU/GPU 独立评估与单域 failsafe（仅 L3+ 板级压力接管 GPU）。
- `package/ButtonProbe.cpp`：修正 `PON` 偏移 `0x10`（IRQ `RT_STS`）标注冲突 `s3=` → `rt=`。
- `package/NuwaCamSensorProbe.cpp`：补齐 `startStream` 中 `gdsc`/`mclk` `waitBits` 超时失败时的电源轨/GPIO/映射清理路径。
- 扩充 `tests/test_nuwa_perf_thermal_policy_host.c` 与 `tests/test_nuwa_thermal_probe_host.c`。

### 目标 4：`#34` USB DWC3 两级自愈接入
- 新增 `package/nuwa-usb-debug/NuwaDwc3RecoveryCore.h`（参考 `enuma` `EnumaDwc3RecoveryCore.h`，3 s 卡死判定 / 5 s 退避 / L1×2 → L2×2 上限封顶）。
- 新增 `tests/test_nuwa_dwc3_recovery_host.c` 并接入 `scripts/run_host_c_tests.sh`。
- `package/nuwa-usb-debug/NuwaUsbDebug.cpp`：接入 `nuwa_dwc3_recovery_eval()`、`dwc3ReinitController()` 并在 `COM5 status` 输出 `USB_REC l1=.. l2=.. ok=.. exh=.. rst=.. susp=..`。

---

## 二、`slot b` 真机 5 项硬验收

### 2.1 验收 1：冷启全外设基线
- **v1**（`.cache/vendor_boot_ios18_wave4.img`，SHA-256 `8b13d36c…e2a9`）：`COM5 21.4s` 上线。
- **v4 最终版**（`.cache/vendor_boot_ios18_wave4_v4.img`，SHA-256 `54b20319…07d4`）：`COM5 21.4s` 上线。
- 关键遥测全绿：`MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`、`ADDN files=40 wr=0 same=40 fail=0 err=0`、`DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`WIFI st=17 err=0`、`BT st=2 rc=0`、`AUDIO st=60 rc=0`、`SENS st=5 err=0`、`ACM st=1 kb=1/2 pw=0`、`USB_REC l1=0 l2=0 ok=0 exh=0 rst=1 susp=0`、`UFS aq=43320/43320/18/5 aq_e=0x0`、`PON r=00 wr=c4 poff=00 flt=00/00 rt=10`、`BAT 100%/4469mV/ma=+148`、`LAST_HANG none`、`crashes=0`。
- **`IFPC` fail-closed 原文取证**（未删 `GpuIfpc.h` `0x0b09`）：
  ```text
  [  321.265725]: [adreno ifpc] fail-closed R reg=0x8a0 rc=-3 gx=0 ahb=0 fc=0
  ```

### 2.2 验收 2：亮屏静置 `d1` 落底 + 功耗验证
- 静置 18 s 后实测：`d1` 从历史卡住的 `1401 MHz` 干净落回最低 OPP **`499 MHz`**（`d2=595 MHz`），回凉后三簇全部落底 `d0=307 / d1=499 / d2=595 MHz`。
- `THERM cpu=45.5C gpu=45.1C ddr=45.7C cap=100%/L8`、`IFPC fail=0`（`gx-off=83.3%`）、`BAT 100%/4477mV/ma=+480`。

### 2.3 验收 3：桌面连滑 60 s 温升 + 凉态 4 轨 `NUWABIN1 REPEAT`
- **60 s 高频连滑（118 次滑动）**：
  - 起始：`THERM cpu=47.3C gpu=44.4C ddr=45.3C`、`BAT +520 mA`、`d1=499 MHz`
  - 结束：`THERM cpu=62.8C (+15.5C) gpu=59.3C (+14.9C) ddr=60.5C (+15.2C)`、`BAT -176 mA`、`cap=100%/L8`（未触发热限频）、`IFPC fail=0`、`USB_REC l1=0 l2=0`
- **4 轨 `NUWABIN1 REPEAT` 迭代调优对比（24 MHz timebase，基线 `743a71e` 总慢帧 `88`）**：

| 版本 | `TOUCH_FLOOR` / `COOLDOWN` / `RUSH` | `HOME_SWIPE10X` | `CC_SWIPE` | `TODAY_VIEW` | `APP_LIBRARY` | 合计慢帧 |
| --- | --- | --- | --- | --- | --- | --- |
| 基线 `743a71e` | `75%` / `250 ms`（续期） / 无 | `116.20 fps` / `slow=35` | `121.02 fps` / `100.0%` / `slow=0` | `117.01 fps` / `slow=16` | `106.71 fps` / `slow=37` | `88` |
| v1 (`8b13d36c`) | `55%` / `250 ms` / `24 ms` | `116.79 fps` / `slow=19` | `120.99 fps` / `100.0%` / `slow=0` | `99.85 fps` / `slow=69` | `109.18 fps` / `slow=31` | `119` |
| v2 (`7828978a`) | `55%` / `250 ms` / `40 ms` | `113.67 fps` / `slow=13` | `120.98 fps` / `100.0%` / `slow=0` | `95.54 fps` / `slow=72` | `99.23 fps` / `slow=64`（撞 `85.2C/cap=45%`） | `149` |
| v3 (`bd76d881`) | `60%` / `250 ms` / `40 ms` | `116.30 fps` / `slow=21` | `121.01 fps` / `100.0%` / `slow=0` | `107.35 fps` / `slow=34` | `105.40 fps` / `slow=37` | `92` |
| **v4 (`54b20319`)** | **`60%` / `350 ms` / `40 ms`** | **`116.30 fps` / `1x=96.6%` / `slow=21`** | **`120.98 fps` / `1x=100.0%` / `slow=0`** | **`109.43 fps` / `1x=92.7%` / `slow=29`** | **`106.97 fps` / `1x=88.2%` / `slow=34`** | **`84`（历史新低，`-41.3%`）** |

- 测试结束保电状态：`BAT 100%/4475mV/ma=+37`（净补电），`THERM cpu=59.3C gpu=54.2C ddr=54.1C cap=100%/L8`，`USB_REC l1=0 l2=0`。

### 2.4 验收 4：共享 Metal 缓存跨启命中率验证（`#60` 收口）
- **重启前**：打开系统 Settings App，`PRE_AIR_V3_SHARDS=237`、`PRE_PSO_V1_SHARDS=204`、`VIEW c=1266 n=675 hit=591`（命中率 **`46.68%`**）。
- **重启后**：`POST_AIR_V3_SHARDS=237`、`POST_PSO_V1_SHARDS=204`（100% 持久保留），确认实体文件 `/private/var/mobile/Library/Caches/com.nativeadreno.metal/air-v3/61/2e/612e952d...d6794d.nmir3`（`5,821 B`）；再次打开 Settings App 后 **`VIEW c=173 n=101 hit=72`（跨启命中率 `41.62% > 0%`）**，**`METAL_CACHE_DENY_KLOG_HITS=0`**。
- 重启后 `BAT 100%/4476mV/ma=+720`、`LAST_HANG none`、`crashes=0`、`USB_REC l1=0 l2=0`。

### 2.5 验收 5：休眠唤醒零回归抽验（`>= 35 s`）
- `SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=38360 spur=0 rc=0 bt_g=1 bt_r=0`
- `PANEL mode=120 peak=120Hz sw=1 dbv=104/328 rc=3 slp=0/1/1/0`
- `USB_REC l1=0 l2=0 ok=0 exh=0 rst=1 susp=0`、`BAT 100%/4472mV/ma=0`、`LAST_HANG none`、`crashes=0`。

---

## 三、目标 5：`#59` Case ① 单行 `.c` XNU 补丁增量构建离线缓存实测

- **基准提交**：`5092e3b`
- **目标补丁**：`patches/xnu-11417/native-priv-work-interval.patch`（`xnu_header_patches.py` 分类中的纯 `.c` 补丁，仅修改 `bsd/kern/kern_priv.c`；临时追加 1 行 C 注释并同步 hunk header 行数）
- **构建命令**：`bk build --profile profiles/nuwa-ios18/profile.json --cache-root /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-cache --work-root /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-work --to vendor_boot`
- **实测结果**：
  - **退出码 / 状态**：`rc=0`，`partial=false`
  - **总耗时**：**`714 s`**（11m54s）
  - **实际执行节点**：`executed=["xnu-objects", "kernel-link", "prelink", "vendor_boot"]`
  - **复用节点**：`reused=["payload-base", "xnu-headers", "upstream-archives", "board-storage", "board-bootprogress", "board-display"]`
  - **离线缓存结论**：成功命中 **`xnu-headers` 离线缓存**（以及全部上游与板级节点缓存），未触发全量头重编或 `board-display` 重编。
- **还原与设备状态核验**：
  - 退出时 `trap` 立即执行 `git checkout -- patches/xnu-11417/native-priv-work-interval.patch`，`git diff` 为空（`RESTORED_CLEAN=1`）。
  - `slot b` 设备当前仍保持 v4 最终交付镜像（SHA-256 `54b2031949b6dd4fb11585a47989c3f6a505b842cebc2e29fb4008f123eb07d4`），未被本次只读基准测试刷写覆盖。
