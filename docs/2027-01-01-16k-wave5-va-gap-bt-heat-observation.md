# 2027-01-01 nuwa 16K Wave 5：`#69` 连续内核 VA 封闭与 `#68` 蓝牙关断烤机根治观测报告

- **目标机型**：`nuwa`（Xiaomi 13 Pro / SM8550 / `<nuwa-serial>`，iOS 18.6.2 `22G100`，`16 KiB CPU + 4 KiB SMMU`）
- **刷写槽位**：仅 `slot b`（`vendor_boot_b`），未触碰 `slot a` 及红线分区
- **构建产物**：`.cache/vendor_boot_ios18_wave5_v1.img`（`out/current/vendor_boot-0.bin`）
  - **精确大小**：`100,663,296 B`（96 MiB）
  - **SHA-256**：`e9a04609cf60b3f8be10b5b5cd3e543327cf874253c506115a555bfa40231566`
  - **构建方式**：`bk build`（`xnu-headers`、`payload-base`、`upstream-archives`、`board-storage`、`board-bootprogress` 全命中缓存；仅增量重建 `xnu-objects`、`board-display`、`kernel-link`、`prelink`、`vendor_boot`）

---

## 一、根因与改动文件清单

### 1. `#69`：16K 内核极早期 `___vm_map_delete_gap_panic`（64 MiB VA 空洞）
- **根因**：`LOW_GLOBAL_BASE_ADDRESS`（`0xfffffff000000000 + 32 MiB = 0xfffffff002000000`）与静态内核映射起点 `gVirtBase`（`0xfffffff006000000`）之间存在 **64 MiB 未保留 VA 空洞**。在 `nuwa-4k-zone-va-budget.patch` 将 16K `ZONE_MAP_VA_SIZE` 从 24 GiB 降至 16 GiB 后，`kmem_readjust_ranges()` 受限重排偶发将 `zones` 计划地址放入该空洞，触发 `vm_map_delete(...): no map entry at 0xfffffff00301c000`。
- **修复**：
  - 新增 `patches/xnu-11417/nuwa-16k-contiguous-kernel-va.patch` 并加入 `patches/xnu-11417/series`（保留 `nuwa-4k-zone-va-budget.patch` 16 GiB 预算与 `nuwa-16k-kmem-meta-front-same-page.patch`，未关闭 gap 检查、未禁用随机化）：
    - `osfmk/arm/pmap/pmap.c` `region_select == 2`（严格限定 `#if defined(BCM2837) && __ARM_16K_PG__`）将 low globals 的 VA reservation 扩展至 `gVirtBase & low_global_vr_mask`（零额外物理内存消耗）；
    - `osfmk/vm/vm_kern.c` `kmem_range_init()` 在 `vm_map_find_space()` 成功后增加 `entry->vme_start != sp.kc_range->min_address` 一致性 `panic` 诊断断言。
  - 更新 `package/NuwaKmemMetaPolicy.h`：新增 `nuwa_low_global_vr_size_16k()` 与 `nuwa_kmem_claim_aligned()`；
  - 新增 `tests/test_nuwa_16k_va_gap_host.c` 并注册到 `scripts/run_host_c_tests.sh`。

### 2. `#68`：`BT off (st=0)` 时 `bluetoothd` + `audiomxd` 后台死循环烤机
- **实机复现抓获的双重根因**（修复前 `COM5` `klog` + `stall`）：
  1. **IBS 时钟门控状态失同步**：`package/BluetoothProbe.cpp` 的 `sleep_quiesced` 在 `qbt_core` 不知情的情况下直接调用 `clockVote(nullptr, false)` 门控 UART14（`bt.gated = true` 而 `qbt_core` 仍认为 `q->clock_on = true`），导致休眠/唤醒期间 HCI 命令超时 20.7 s、`bluetoothd` 每 ~21.15 s 以 `status=0x100` 反复退出重连（`pid 364 -> 365 -> 366 -> 367 -> 370 -> 371 -> 372`），连带触发 `audiomxd` XPC 抖动。
  2. **`closeAt` 过期定时器竞态**：`closeAt`（原 500 ms）在 `command == 1`（`powerOn()`）命中已上电芯片或新 `bt_sk_connect()` 到达时未清零，导致 `TIOCSETA` 后仅 **110 ms**（`729.444 -> 729.554`）即误触发 `[bluetooth] power=0 result=0`，随后 `SK[4]: __channel_sync bluetoothd(372): EIO: TX kring->ckr_na_sync()` 4 连击，触发 **`bluetoothd[372]` 线程 `tid 8687` (`0x21ef`) `TH_RUN` 99% 纯用户态死循环**（`90.073166 s user, 0.000000 s sys`）。
- **修复**：
  - 新增 `package/NuwaBtLifecyclePolicy.h`：
    - `NUWA_BT_CLOSE_GRACE_NS = 1.5 s`；`nuwa_bt_close_on_power_cmd()` 在 `cmd == 1`（即使已上电）或 `!powered` 时强制清零 `close_at_ns`；`nuwa_bt_close_step()` 在连接计数 `qbt_transport_activity[2]` 变化时清零定时器、且在存在 `pending_cmd` 时禁止提前关断；
    - `nuwa_bt_sleep_deadline_step()` 严禁绕过 `qbt_core` 直接门控 UART14，仅在 `!powered || bt.gated`（IBS 自行门控后）时进入 `sleep_quiesced`（0 Hz `UINT64_MAX`）。
  - 更新 `package/BluetoothProbe.cpp` 接入上述纯 C 状态机；
  - 在 `profiles/nuwa-ios18/profile.json` 与 `scripts/build-nuwa-legacy-display-27.py` 登记 `package/NuwaBtLifecyclePolicy.h`；
  - 重写 `tests/test_nuwa_bt_sleep_policy_host.c` 覆盖 IBS 一致性休眠与 `closeAt` 竞态防回归。

---

## 二、`#69` 连续冷重启验证（累计 9/9 零早期 panic，完整明细 5/5）

> 注：本轮共执行 9 次连续冷启（刷机后首次启动 + 4 次自动重启 + 4 次明细补采；在第 8 次触发 Android/QBL 正常 `slot-retry-count:b` 7 次耗尽回落 `fastboot`，核实 `slot-unbootable:b: yes` 后按 2026-12-12 规则重置 `set_active b` 至 `retry-count=7` 继续完成第 8、9 次）。所有启动均零早期 panic、稳定进桌面、`MEM max=10154MB out=0MB ref=0` 无回归。

| 序号 | `MEM` | `BT` | `AUDIO` | `DISP flips` | `LAST_HANG` | `CRASH` |
| --- | --- | --- | --- | --- | --- | --- |
| Boot #5 | `max=10154MB out=0MB ref=0` | `st=2 rc=0` | `st=60 rc=0` | `3` | `none` | `crashes=0 failed=7 total=212` |
| Boot #6 | `max=10154MB out=0MB ref=0` | `st=2 rc=0` | `st=60 rc=0` | `2` | `none` | `crashes=0 failed=7 total=206` |
| Boot #7 | `max=10154MB out=0MB ref=0` | `st=2 rc=0` | `st=60 rc=0` | `2` | `none` | `crashes=0 failed=7 total=202` |
| Boot #8 | `max=10154MB out=0MB ref=0` | `st=2 rc=0` | `st=60 rc=0` | `2` | `none` | `crashes=0 failed=7 total=207` |
| Boot #9 | `max=10154MB out=0MB ref=0` | `st=2 rc=0` | `st=60 rc=0` | `2` | `none` | `crashes=0 failed=7 total=208` |

---

## 三、`#68` 修复前后对比与三场景实机量化验收

### 修复前后核心指标对比

| 指标 | 修复前现场记录 (`ISSUES.md`) | 修复前本轮复现 (`COM5` 唤醒后) | 修复后 **场景 A (`BT off`, 67.46 s)** | 修复后 **场景 B (`BT on` 恢复, 7.02 s)** |
| --- | --- | --- | --- | --- |
| `BT` 状态 | `BT off (st=0)` | `BT off (st=0)`（21s 循环） | `BT off (st=0)` | **`BT st=2 rc=0`**（`inq=32 lext=2477`） |
| `bluetoothd` ticks 增量 | `+107.3M / 4.4s`（`24.4M/s`） | `+168.45M / 7.04s`（`23.9M/s`） | **`+251,618 / 67.46s`（`3.7k/s`，降 `>6,400×`）** | `+1.85M / 7.02s`（重连扫描） |
| `audiomxd` ticks 增量 | `+104.7M / 4.4s`（`23.8M/s`） | `+66,416 / 7.04s` | **`+772,030 / 67.46s`（`11.4k/s`，降 `>2,000×`）** | `+37,014 / 7.02s` |
| `bluetoothd` / `audiomxd` 线程 | `tid 8687` `TH_RUN 99% user` | `8` 线程（`tid 0x21ef` `st=0x4`） | `2` 线程全睡（`st=0x1`）/ `16` 线程全睡 | 稳定 `pid 338`，无重启 |
| 三簇 CPU 频率 | `902/2592/2956 MHz` | `2016/2707/2956 MHz` | **`307/499/595 MHz`**（起点静置） | `787/2054/2476 MHz`（切回瞬间） |
| `THERM cpu` / `gpu` / `ddr` | `87.6 / 66.8 / 68.0°C` | `64.0 / 51.0 / 50.5°C` | **`42.8→43.6 / 42.4 / 43.0→43.4°C`**（`< 55°C` ✅） | `45.5 / 44.7 / 45.3°C` |
| `THERM cap` | `45%/L8` | `100%/L8` | **`100%/L8`** ✅ | **`100%/L8`** ✅ |
| 电池温度 / 电流 | `41.9°C / -509 mA (-2.23 W)` | `30.8°C / -29 mA` | **`33.2°C / +27 mA`**（`< 36°C` ✅） | **`33.2°C / +36 mA`** ✅ |

### 三场景验收明细
- **场景 A（`BT off` 亮屏静置 `67.46 s`）**：通过设置确认框彻底关闭蓝牙后回桌面静置，`BT off (st=0)`、`bluetoothd`/`audiomxd` 均趋近 0 空转、所有线程 `st=0x1` 睡眠、CPU 落底 `307/499/595 MHz`、`THERM cpu=42.8→43.6°C`、`batt=33.2°C`、`cap=100%/L8`。**PASS**。
- **场景 B（`BT on -> off -> on` 切换）**：`klog` 完整链路干净利落（零 `EIO`、零 `burning`、`pid 338` 全程未重启）：
  - `[418.900080]: [bluetooth sk] disconnect unit=1 rx_dropped=0`
  - `[420.523129]: [bluetooth] power=0 result=0 baud=3200000`
  - `[505.587188]: [bluetooth] power=1 result=0 baud=3200000`
  - `[505.591837]: [bluetooth sk] connect unit=1 pid=338`
  - `[505.592652]: [bluetooth sk] TIOCSETA cflag=0x38b00 speed=3200000/3200000 accepted`
  - 恢复 `BT st=2 rc=0`、`inq=32 lext=2477`；`AUDIO st=60 rc=0 amps=3/0/0 mic=1 ioa2=1/2` 零回归。**PASS**。
- **场景 C（40 s 深度休眠唤醒零回归抽验）**：`SLEEP st=1 phase=1 entries=1 pwr_wakes=1 asleep_ms=22234 spur=0 rc=0`、`USB_REC l1=0 l2=0 ok=0 exh=0 rst=1 susp=0`、`LAST_HANG none`、`crashes=0`；唤醒后保持 `BT st=2 rc=0`（`lext=615`），`bluetoothd` 增量仅 `494,836 / 7.03s`（较修复前降 **`99.7%`**），`audiomxd` 仅 `65,701 / 7.03s`，`klog` 零 `EIO`/零 `burning`。**PASS**。
- **收尾保电状态**：`STAY_IN_OS_SAFE pct=100% mv=4470 ma=+239 mA t=32.7°C`。

---

## 四、门禁验证输出

1. `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=55 skip=0 total=55`**（含新增 `test_nuwa_16k_va_gap_host` 与升级 `test_nuwa_bt_sleep_policy_host`）
2. `python3 -m unittest discover -s scripts/tests`：**`Ran 12 tests in 7.437s — OK`**
3. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`inputs: 299 unique files, 0 failures, 0 historical dependencies — PASS inputs`**
4. `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked`（PASS）**
5. `vendor_boot` 体积：**`100,663,296 B`**（精确 96 MiB）
