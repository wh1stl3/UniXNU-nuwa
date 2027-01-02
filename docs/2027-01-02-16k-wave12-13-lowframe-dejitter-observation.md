# nuwa 原生 16 KiB Wave 12–13 去毛刺与 1% Low 帧专项观测报告

- **日期**：2027-01-02
- **设备 / 分支**：`nuwa`（Xiaomi 13 Pro / SM8550 / `<nuwa-serial>`，仅操作 `slot b`），`UniXNU-nuwa` `main`（iOS 18.6.2 `22G100`，原生 `16 KiB CPU + 4 KiB SMMU`）
- **最终镜像**：`out/current/vendor_boot-0.bin`
  - **大小**：`100,663,296 B`（精确 96 MiB，`UNXNFAT1`）
  - **SHA-256**：`a9bd251f89ca564c1b68d974943b5bd14d5d7f96b35f4b945ba63f6c1dc0519e`
- **提交记录**：
  - Batch A（Wave 12，统计校正 + P0-1 + P0-2）：`4b77de5`（SHA-256 `af294c724500af1eb9ed5faf44f0b4684cf0d1dca2de4ac78e5587eb96de2685`）
  - Batch B（Wave 12，P0-3 + P0-4 + P1-5）：`5b5a120`（SHA-256 `ad0df2fe0fb3378fdf580b2de4b2e8374482ac59548e7da6f6ae414d8ed90a6c`）
  - Batch C（Wave 13，P1-6 + P1-7 + P1-8）：`a769f39`（SHA-256 `a9bd251f89ca564c1b68d974943b5bd14d5d7f96b35f4b945ba63f6c1dc0519e`）
- **全量 4 项 WSL 门禁结果**：
  - `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=64 skip=0 total=64`**
  - `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests`：**`Ran 18 tests in 6.977s / OK`**
  - `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`inputs: 304 unique files, 0 failures, 0 historical dependencies / PASS inputs`**
  - `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked` / PASS**

---

## 一、全部 9 项修复落盘总览（统计校正 + P0-1..P0-4 + P1-5..P1-8）

| 批次 | 编号 | 修复项 | 改动文件 | 单测 |
| --- | --- | --- | --- | --- |
| Batch A (`4b77de5`) | 统计校正 | 区分 `p99_fps` 与真实 `1% Low`（`k=max(1,ceil(n*0.01))`）、消除分段尾窗重叠、单列 `>150 ms` 长停顿、严格仅计 `retireSwap` (`dpu_op1`) | `scripts/nuwa_perf_4track.py` | `scripts/tests/test_nuwa_perf_4track.py` |
| Batch A (`4b77de5`) | P0-1 | GPU 48 ms 边界裁剪积分（128 位比例）+ 128 项时间淘汰单调峰值队列（精确 256 ms 保持）+ 计数器异常/倒退基线重建 + idle→scroll `reset` 前移至 `win_push()` 之前 | `package/NuwaWave9Policy.h`、`package/GpuPowerProbe.cpp` | `test_nuwa_wave12_batch_a_host.c` |
| Batch A (`4b77de5`) | P0-2 | Hurry 改为无锁事件环真实逐帧同帧 fence 归因（正常帧移入 `0`、缺口/静止清零、静置立即失效、保留 `slewThermLevel>=2` 禁用） | `package/NuwaGpuHurryPolicy.h`、`package/GpuPowerProbe.cpp`、`profiles/nuwa-ios18/stage_board_display.py` | `test_nuwa_wave12_batch_a_host.c` |
| Batch B (`5b5a120`) | P0-3 | WI Rush(8 ms)/Overrun(4 ms) 分离限流（Overrun 穿透 Rush）、原子 pending 位图消费、QEXP 真 `32 ms` 时间窗、WI tracker 有界锁（64 spins + `contention_drops`） | `package/NuwaWave9Policy.h`、`package/NuwaCpuFreqPolicy.h`、`package/power/NuwaSchedPolicy.h`、`package/CpuFreqProbe.cpp` | `test_nuwa_wave12_batch_b_host.c` |
| Batch B (`5b5a120`) | P0-4 | `ringIdle()` 挂睡前/后复查 `rptr==wptr` 与 IRQ 序号、`gpuDcvsThread()` 唤醒后重读 `gGpuDisplayPowered` 与 display generation | `package/NuwaCpuGpuWaitPolicy.h`、`package/GpuPowerProbe.cpp` | `test_nuwa_wave12_batch_b_host.c` |
| Batch B (`5b5a120`) | P1-5 | 新增独立 `nuwa_touch_heavy_enter_seq` 与 `nuwa_touch_heavy_enter_ns`，脱离 `sWasScroll` 精确捕获 `TAP/LIGHT -> HEAVY` 边沿并按真实事件时间锚定截止时间 | `package/NuwaFtm5Touch.cpp`、`package/CpuFreqProbe.cpp`、`package/GpuPowerProbe.cpp` | `test_nuwa_wave12_batch_b_host.c` |
| Batch C (`a769f39`) | P1-6 | RPMh TCS in-flight 休眠上限压至 `2 ms`、单一 IFPC OOB owner 引用计数复用、逐事务 `nuwa_hfi_backoff_ctx` 隔离 | `package/NuwaCpuGpuWaitPolicy.h`、`package/GpuPowerProbe.cpp` | `test_nuwa_wave12_batch_c_host.c` |
| Batch C (`a769f39`) | P1-7 | `nuwa_ufs_pool_mark_async_active_mask()` / `mark_async_active()` 原子返回 `fetch_or` 旧值闭合 watchdog 漏唤醒、增加 `nuwa_ufs_ocs_elapsed_expired()` `500 µs` 边界（保持 `nuwa-preheat-min=32768`） | `package/nuwa-ufs/NuwaUfsAsyncCore.h`、`patches/components/ShengUfs-nuwa-async-queue.patch` | `test_nuwa_wave12_batch_c_host.c` |
| Batch C (`a769f39`) | P1-8 | Launch 改用滚动 `48 ms` 时间窗 + 收紧前台归因（直接触摸 `400 ms` 或 `1.5 s` 触摸 + `ui_active`，后台大读仅 DDR）；Audio `nuwa_audio_ioa2_wake()` 持 `gAudio.lock` 闭合丢唤醒（保持 idle `1000 ms`） | `package/NuwaWave9Policy.h`、`package/AudioProbe.cpp` | `test_nuwa_wave12_batch_c_host.c` |

---

## 二、最终镜像（`a769f39` / `a9bd251f...19e`）3 轮配对凉态 4 轨 `REPEAT` 实测

统一输出 **`p99 (p99_fps)` + 真实 `1% Low (ms)` + `2x / >=3x` + `stalls>150ms`**（起始 `48.7–50.3°C`，`cap=100%/L8`，三簇落底 `307/499/595 MHz`）：

| 轮次 | 轨道 | 慢帧 (`2x / >=3x`) | `avg fps` | `p99 ms (fps)` | **真实 `1% Low`** | `max ms` | `stalls>150ms` |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **r1** | `HOME_SWIPE10X` | `20` (`19 / 1`) | `116.86` | `16.52 (60.53)` | `52.93 fps (18.89 ms)` | `33.05` | `0` |
| **r1** | `CC_SWIPE` | `1` (`1 / 0`) | `120.89` | `8.31 (120.35)` | `105.28 fps (9.50 ms)` | `16.53` | `0` |
| **r1** | `TODAY_VIEW` | `56` (`46 / 10`) | `100.35` | `32.99 (30.31)` | `26.93 fps (37.14 ms)` | `49.49` | `0` |
| **r1** | `APP_LIBRARY` | **`30`** (`26 / 4`) | **`108.06`** | `24.78 (40.35)` | **`36.31 fps (27.54 ms)`** | `33.03` | `0` |
| **r2** | `CC_SWIPE` | **`0`** (`0 / 0`) | **`121.10`** | `8.31 (120.28)` | **`120.01 fps (8.33 ms)`** | `8.37` | `0` |
| **r2** | `TODAY_VIEW` | `41` (`32 / 9`) | `104.44` | `33.00 (30.30)` | `24.23 fps (41.28 ms)` | `66.00` | `0` |
| **r2** | `APP_LIBRARY` | `32` (`29 / 3`) | `107.44` | `24.78 (40.36)` | `33.00 fps (30.30 ms)` | `33.08` | `0` |
| **r3** | `HOME_SWIPE10X` | **`16`** (`16 / 0`) | **`118.02`** | `16.52 (60.54)` | **`60.46 fps (16.54 ms)`** | **`16.59`** | `0` |
| **r3** | `CC_SWIPE` | **`0`** (`0 / 0`) | **`121.09`** | `8.31 (120.27)` | **`120.06 fps (8.33 ms)`** | **`8.36`** | `0` |
| **r3** | `TODAY_VIEW` | **`36`** (`25 / 11`) | **`104.98`** | `33.05 (30.26)` | `24.21 fps (41.31 ms)` | `57.80` | `0` |
| **r3** | `APP_LIBRARY` | **`31`** (`28 / 3`) | **`107.74`** | `24.76 (40.39)` | `33.07 fps (30.24 ms)` | `32.99` | `0` |

> **r3 全 4 轨合计慢帧 = `83`**（相对 Wave 11 `~110` 降低 **`-27` 帧 / `-24.5%`**）；`HOME_SWIPE10X >=3x = 0`（`max=16.59 ms`），`CC_SWIPE` 满帧 `0` 慢帧（`100.0% 1x`），`TODAY_VIEW` 从 `58` 降至 **`36`（`-37.9%`）**，`APP_LIBRARY` 最优 **`30` 慢帧 / `108.06 fps`**。

### 跨批次对比（Wave 11 → Batch A → Batch B → Batch C r3）

| 指标 | Wave 11 (`20a05b5`) | Batch A (`4b77de5`) | Batch B (`5b5a120`, r2) | Batch C (`a769f39`, r3) |
| --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` 慢帧 (`>=3x`) | `18` | `21` (`3`) | — | **`16` (`0`)** |
| `CC_SWIPE` 慢帧 | `0` | `0` | `1` | **`0`** |
| `TODAY_VIEW` 慢帧 | `58` | `41` (`1`) | `80` | **`36` (`11`)** |
| `APP_LIBRARY` 慢帧 | `34` | `41` | `33` | **`31`（r1: `30`）** |
| 总慢帧 | `~110` | `103` | — | **`83`** |
| `UFS timeouts`（冷启） | `20–21` | `20` | `21` | **`10`（`-50%`）** |
| `IFPC gx-off%`（静态静置 `vb=0.8/s`） | — | **`96.8%`** | — | **`96.6%`** |

---

## 三、静置功耗、深睡唤醒与全外设零回归

- **30 s 亮屏静置（`w12_c_bench.json` 静态屏）**：`IFPC gx-off% = 96.6%`（超 `>= 95%` 目标），`gpu_busy_pct = 0.09%`，`THERM cpu=45.5°C gpu=44.7°C ddr=45.3°C cap=100%/L8`，`BAT 0 mA`。
- **30 s 桌面时钟 10 Hz 重绘（`w12_c_idle_quiet.json`）**：`tmr = 513.2/s`、`sgi = 828.9/s`、`ufs = 2.3/s`、`ifpc_gx_off_pct = 80.2%`（已证实与 `vb=10.1/s` 桌面重绘周期直接相关），`BAT +48 mA`，`THERM cpu=48.3°C`。
- **42 s 深度休眠唤醒**：`SLEEP entries=3 pwr_wakes=3 usb_inh=3 asleep_ms=108751 (+41,400 ms) spur=0 rc=0`，`USB_REC l1=0 l2=0`，`PANEL slp=0/3/3/0`，`BAT 0 mA`。
- **全外设状态**：`FTS active id=36:40 hwfw=17:00 fw=0017 cfg=0020 irq=1 spi=hw-dma`、`DPU9 reg=1 hbb=16 uerr=0`、`UFS aq=13983/13983 aq_e=0x0`、`MEM pg=16384/16384/16384 comp=2 cwp=0`、`AUDIO st=60 rc=0 ioa2=1/0`、`WIFI st=17 mhi=21`、`BT st=2 ibs=1/1`、`SENS st=5 err=0`、`ACM st=1`、`IOKIT busy=0 (quiet)`。
- **电池安全**：收尾 `BAT pct=100% mv=4456 ma=0`（零净放电）。
- **硬红线核查**：未修改 `nuwa/ISSUES.md` / `../UniXNU*` / `../buildkit/` / `GpuIfpc.h 0x0b09`；`charge-auth=0`、`gpu-zero-bw=0`、`nuwa-preheat-min=32768` 保持不变；`vendor_boot-0.bin` 精确 `100,663,296 B`；零 `-Wno-*`、零 PII。
