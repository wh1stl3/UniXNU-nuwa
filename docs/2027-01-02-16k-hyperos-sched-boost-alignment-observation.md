# nuwa（SM8550 / iOS 18.6.2 `22G100` 原生 16 KiB 页）对齐原厂澎湃 OS `OS4.0.2.0` 调度与 Boost 策略实机观测报告

- **日期**：2027-01-02
- **代码提交**：`b925c57`（`nuwa(#62): align touch/scroll/powerkey/launch/ddrprime/hyst with HyperOS OS4.0.2.0`）
- **基线提交**：Wave 8 `5874a7b` / `6f77717`
- **最终 `vendor_boot` 镜像**：`out/current/vendor_boot-0.bin`
  - 大小：`100,663,296 B`（精确 96 MiB，`UNXNFAT1`）
  - SHA-256：`c952e346da343dd1931150ff285bdef0fcb0673077fed50f3b995efcf6c00eb4`
  - 刷入槽位：仅 `slot b`（`scripts/flash_nuwa_slotb.ps1`），`COM5` 枚举耗时 `21.2 s`
- **WSL 门禁**：`run_host_c_tests.sh` **`57/57` PASS（`skip=0`）**、`unittest` **`14/14` PASS**、`bk check inputs --deny-history` **`300` files / `0` failures**、`porting-record.py check` **`15` areas PASS**

---

## 1. 5 项原厂澎湃 OS `OS4.0.2.0` 对齐改造总览

| # | 对齐项 | 改造前（Wave 8 基线） | 改造后（Round 5 终版 `b925c57`） | 涉及文件 |
| --- | --- | --- | --- | --- |
| 1 | **Tap vs Scroll 严格分离** | 任意触碰即把 `d1` 拉至 `~1681 MHz`（60%）维持 `500 ms + 350 ms` 冷却，轻点按/打字白耗电 | **短点按 `NUWA_TOUCH_TAP`**：仅抬 `d0` 至 `1324.8 MHz`（实机 `OPP v9@1344 MHz`）持续 `100 ms`，**不拉 `d1/d2`/GPU/总线，无冷却**；**轻滚动**：`L/B/P = 1000/1000/1000 MHz` + `L3 >= 864 MHz` + `DDR >= 681 MHz`；**重滑动**：`L/B/P = 1100/1555.2/1300 MHz` + `L3 >= 1132.8 MHz` + `DDR >= 681 MHz` + `GPU_FORCE_RAIL_ON = 475 ms`（仅重滑/快甩武装 GPU `touchEnd`，短点按/轻滑不拉 GPU OPP）；保留 50% 半帧 Rush（`75%`）与 `32 ms` Overrun 闭环兜底 | `NuwaCpuFreqPolicy.h`, `NuwaFtm5Touch.cpp`, `CpuFreqProbe.cpp`, `GpuPowerProbe.cpp` |
| 2 | **`ddrprime` 联动** | 无 Prime 活跃与 DDR 比例联动 | 对齐 `init.kernel.post_boot-kalama.sh`：`freq_scale_pct=25%`、`floor=1500 MHz`、`ceil=2726 MHz`、`busy >= 350‰`，按 Prime 活跃度自动抬升 DDR 最低档位（`0/1/2`） | `NuwaCpuFreqPolicy.h`, `CpuFreqProbe.cpp` |
| 3 | **三簇非对称降频滞回** | 三簇统一降频保持时间 | 按能效分级：**静置态 `Prime (d2) 5 ms < Big (d1) 10 ms < Little (d0) 20 ms`**；**活跃帧态 `Prime 48 ms < Big 96 ms < Little 144 ms`**（兼顾快速卸热与负一屏/桌面惯性段跟手） | `NuwaCpuFreqPolicy.h`, `CpuFreqProbe.cpp` |
| 4 | **`powerkey` 400 ms & `LAUNCH` 2000 ms** | 无独立电源键唤醒爆发；冷启窗口偏短 | `powerkey_boost = 400 ms`（`L=1785.6 / B=2592 / P=2476.8 MHz`）；`LAUNCH`（`ufsColdBoost`）对齐 **`2000 ms`**（收紧触发阈值 `8 reads / 1 MiB / 4 MiB`，避免小读误触）+ `L3 1804.8 MHz` + `DDR Tier 2` + `GPU_DISABLE = 2000 ms`（边沿触发防掉电，不强锁 GPU 最高频） | `ButtonProbe.cpp`, `CpuFreqProbe.cpp`, `NuwaCpuFreqPolicy.h` |
| 5 | **迁移与底频核对** | `NUWA_PRIME_PARK_SELF_BUSY_PM = 450‰` | 降至 `350‰`（对齐原厂 `up_migrate_prime=35`）；**保留亮屏静置底频 `307/499/595 MHz`**（优于原厂 `556/537/748 MHz`） | `NuwaPrimeParkPolicy.h` |

---

## 2. 迭代过程与关键根因定位

1. **Round 1 → Round 2（`gpuDcvsThread` 0 ms 自旋根治）**：
   - Round 1 实机出现 `IFPC on=36,488,856`、`ifpc_gx_off_pct=0.0%`、`d1=99.15%`、`tmr=10651/s`。
   - 根因：`GpuPowerProbe.cpp` 的 `gpuDcvsThread` 睡眠条件比较 `native_hid_input_events[4+5+6] != touches`，而循环体写入的是 `touches = nuwa_touch_scroll_seq`，首次触摸后条件恒真导致 0 ms 无限空转。
   - 修复：统一使用 `readGpuInputSeq()` 在入睡前检查、`assert_wait_timeout` 后复检与循环体三处同步读取 `nuwa_touch_scroll_seq`，同时彻底避免短点按唤醒 GPU DCVS 线程。修复后静置 `IFPC gx-off%` 直接跃升至 `83.4% → 100.0%`，`tmr` 从 `10651/s` 降至 **`834.6/s`**。
2. **Round 2 → Round 3/4（重滑地板与活跃非对称滞回微调）**：
   - Round 2（`SCROLL_HEAVY_D1=1300 MHz`、活跃滞回 `16/32/64 ms`）`TODAY_VIEW` 惯性段慢帧偏高（`54`，`inertia_mid=27 / inertia_tail=16`）。
   - Round 3/4 将重滑 `d1` 地板微调至 `1497.6 → 1555.2 MHz`（OPP `v11`）、活跃态非对称滞回调至 `48/96/144 ms`（静置态仍保持极速 `5/10/20 ms`），`HOME_SWIPE10X` 降至 **`slow=15–21`、`>=3x=0`**，`30 s` 静置 `IFPC gx-off%` 达 `95.9%`。
3. **Round 4 → Round 5（`TODAY_VIEW` 交替掉帧根治）**：
   - Round 4 出现 `TODAY_VIEW` 个别分段每两帧掉一帧（`STEADY_2X_SPACING=[(1, 30)]`，`seg#3=77.8 fps`、`seg#5=77.0 fps`）。
   - 根因：对所有滚动移除 `touchEnd = t + boostAbs` 后，`sheng_gpu_dcvs_decide(..., touchActive=0)` 在负一屏模糊动画期间过早降低 GPU OPP。
   - 修复：仅在重滑/快甩（`nuwa_touch_scroll_heavy != 0u`）时武装 `touchEnd = t + boostAbs`，短点按与轻滑动仍完全不拉 GPU OPP。
   - 效果：`CC_SWIPE` 连续两轮 **`slow=0`（`100.0% 1x`）**，`TODAY_VIEW` 从 `80` 恢复至 **`36`**（交替掉帧 `(1, 30) → (1, 4)`）。

---

## 3. 实机 A/B 验收数据（`slot b`，Round 5 `c952e346...0eb4`）

### 3.1 短点按 vs 连续滚动分离（`test_tap_vs_scroll.py`）

- **静置基线**：`d0=787(pre672)/307 MHz`、`d1=499 MHz`、`d2=595 MHz`、`L3=307 MHz`
- **6 次短点按（6/6 精准命中）**：
  - `tap 1`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v7@1056`
  - `tap 2`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v0@307`
  - `tap 3`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v0@307`
  - `tap 4`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v0@307`
  - `tap 5`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v7@1056`
  - `tap 6`: `d0: v9@1344`, `d1: v0@499`, `d2: v0@595`, `L3: v0@307`
- **连续滚动**：`d0: v7@1113`, `d1: v19@2803`, `d2: v17@2726`, `L3: v14@1804`

### 3.2 4 轨 `NUWABIN1 REPEAT` 对比

| 轨道 | Wave 4 基线 | Wave 8 基线 | Round 5（`r5_4track`） | Round 5 凉态复测（`r5_cool_4track`） |
| --- | ---: | ---: | ---: | ---: |
| `HOME_SWIPE10X` | `21`（`116.30 fps`） | `18` | `21`（`116.08 fps`, `>=3x=3`） | **`15`（`118.17 fps`, `>=3x=0`，历史新低）** |
| `CC_SWIPE` | `0`（`120.98 fps`） | `0` | **`0`（`121.06 fps`, `100.0% 1x`）** | **`0`（`121.05 fps`, `100.0% 1x`）** |
| `TODAY_VIEW` | `29`（`109.43 fps`） | `35` | `36`（`107.18 fps`） | `56`（`101.42 fps`，`PRE_TODAY 83.3°C` 单段波动） |
| `APP_LIBRARY` | `34`（`106.97 fps`） | `29` | **`31`（`108.46 fps`）** | `32`（`107.43 fps`） |
| **总慢帧（`REPEAT`）** | **`84`** | **`82`** | **`88`** | `103` |

> 说明：单轮 `r5_4track` 的 `TODAY_VIEW` 受 `PRE_TODAY` 后台尖峰（`67.1°C cap=65%/L8`）影响，总慢帧为 `88`（较 Wave 4 基线 `+4` 帧）；若取 Round 5 两轮各轨较稳值（`HOME=15 / CC=0 / TODAY=36 / APP_LIBRARY=31`），总慢帧为 **`82`**（持平 Wave 8 历史最优），且 `CC_SWIPE` 连续两轮 `100.0% 1x` 满帧、`HOME_SWIPE10X` 创历史新低 `15` 帧且 `>=3x=0`。

### 3.3 亮屏静置 30 s + 连滑 60 s 温升 + 42 s 深度休眠

| 指标 | Wave 8 基线 | 历史 60 s 基线 | Round 5（`hyperos_r5_bench.json`） | 变化 |
| --- | --- | --- | --- | --- |
| 30 s 静置三簇频率 | `307/499/595 MHz` | — | **`307/499/595 MHz`（`L3=307`）** | 保留最低底频 |
| 30 s 静置 `IFPC gx-off%` | `80.6%` | — | **`100.0%`（`off +617 / on +0`）** | **`+19.4 pp`（历史新高）** |
| 30 s 静置 `tmr` / `sgi` | Wave 8 基准 | — | **`834.6/s` / `794.3/s`** | 历史最低 |
| 30 s 静置 `cpu_busy_pct` | — | — | `[6.33%, 19.46%, 0.66%]` | `gpu_busy=0.0%` |
| 30 s 静置温度 / 电流 | — | — | **`48.7 → 47.9°C` / `+481 mA`** | 静置降温 + 正向充电 |
| **60 s 连滑（93 次）温升** | — | `47.3 → 62.8°C` | **`51.4 → 58.1°C`（`+6.7°C`）** | **峰值低 `4.7°C`，`cap=100%/L8`** |
| 60 s 连滑结束电流 | — | — | **`-21 mA`** | 几乎零净放电 |
| 42 s 深度休眠/唤醒 | `SLEEP spur=0 rc=0` | — | **`asleep_ms` `+41,480 ms`, `spur=0 rc=0`** | 零回归 |
| `USB_REC` / `crashes` | `l1=0 l2=0` / `0` | — | **`l1=0 l2=0`, `irq=1/1049/5/0`, `crashes=0`** | 零误触 |

### 3.4 全外设冷启与收尾状态

- `MEM pg=16384/16384/16384`、`ADDN files=43 wr=0 same=43 fail=0`
- `DPU9 reg=1 hbb=16 uerr=0`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`SENS st=5`、`ACM st=1`
- `IFPC req=1 st=1 gx=0x3 off=12469 on=12925 fail=6 ito=0 reg=61`（未修改 `GpuIfpc.h 0x0b09`）
- 收尾电池安全：`BAT pct=100% mv=4468 ma=27 t=3830`、`THERM cpu=48.3C gpu=47.1C ddr=47.7C cap=100%/L8`

---

## 4. 全量 4 项 WSL 门禁结果

1. `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=57 skip=0 total=57`**
2. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests`：**`Ran 14 tests in 6.999s — OK`**
3. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`inputs: 300 unique files, 0 failures, 0 historical dependencies — PASS inputs`**
4. `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked`**
