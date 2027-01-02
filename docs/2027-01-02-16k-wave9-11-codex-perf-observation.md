# nuwa 原生 16 KiB Wave 9–11 Codex 性能审计 11 项优化观测报告

- **日期**：2027-01-02
- **设备 / 分支**：`nuwa`（Xiaomi 13 Pro / SM8550 / `<nuwa-serial>`，仅操作 `slot b`），`UniXNU-nuwa` `main`（iOS 18.6.2 `22G100`，原生 `16 KiB CPU + 4 KiB SMMU`）
- **最终镜像**：`out/current/vendor_boot-0.bin`
  - **大小**：`100,663,296 B`（精确 96 MiB，`UNXNFAT1`）
  - **SHA-256**：`2c7d3a80029200e5de69cac77e4fc2636d244032e22519504e3ead3eed63280d`
- **提交记录**：
  - Batch A（Wave 9，#1–#5）：`a1537f8`（`vendor_boot` SHA-256 `5b6ad018379645d7e11f990be16dd90a7bdeba9880aa0a88a44c72085724ab45`）
  - Batch B（Wave 10，#6–#9）：`db18732`（`vendor_boot` SHA-256 `4baa0cc05164895a309b2d4c71d82bf52d5d1bd4859a5bec343ffd0d9b17b7d3`）
  - Batch C（Wave 11，#10–#11）：`20a05b5`（`vendor_boot` SHA-256 `2c7d3a80029200e5de69cac77e4fc2636d244032e22519504e3ead3eed63280d`）
- **全量 4 项 WSL 门禁结果**（均在最终代码态全绿通过）：
  - `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=61 skip=0 total=61`**
  - `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests`：**`Ran 14 tests in 7.067s / OK`**
  - `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`inputs: 304 unique files, 0 failures, 0 historical dependencies / PASS inputs`**
  - `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked` / PASS**

---

## 一、11 项优化落地总览

| 批次 | 序号 | 优化项 | 关键改动文件与策略头 | 主机单测 | 实机结论 |
| --- | --- | --- | --- | --- | --- |
| Batch A (`a1537f8`) | #1 | 消除 IOA2 音频空闲态 5 ms 周期唤醒 | `package/AudioProbe.cpp`、`profiles/nuwa-ios18/stage_board_display.py`（注入 `nuwa_audio_ioa2_wake`）、`package/NuwaWave9Policy.h` | `test_nuwa_wave9_batch_a_host.c` | `tmr` 空闲大幅下降，`AUDIO st=60 rc=0` 零异常 |
| Batch A (`a1537f8`) | #2 | CPU governor boost 期支持 WI Rush/Overrun 抢先唤醒 | `package/CpuFreqProbe.cpp`、`package/NuwaWave9Policy.h` | `test_nuwa_wave9_batch_a_host.c` | 可中断 deadline/event wait，分离唤醒原因并保留防自旋 |
| Batch A (`a1537f8`) | #3 | GPU DCVS 负载历史与峰值保持改为真实时间窗口 | `package/GpuPowerProbe.cpp`、`package/NuwaWave9Policy.h` | `test_nuwa_wave9_batch_a_host.c` | 消除高频提前唤醒导致保持时间缩水 |
| Batch A (`a1537f8`) | #4 | 冷启 2 s `LAUNCH` Boost 前台归因与固定时间窗 I/O 统计 | `package/CpuFreqProbe.cpp`、`package/NuwaCpuFreqPolicy.h`、`package/NuwaWave9Policy.h` | `test_nuwa_wave9_batch_a_host.c` | 降低后台大读误触全链路升频 |
| Batch A (`a1537f8`) | #5 | 收敛 HID 轻触对 GPU governor 无效唤醒并修复发布顺序 | `package/HidInputProbe.cpp`、`package/NuwaFtm5Touch.cpp`、`package/GpuPowerProbe.cpp` | `test_nuwa_wave9_batch_a_host.c` | 先写 gesture/heavy 再 release 发布 `seq` |
| Batch B (`db18732`) | #6 | XNU 调度器 `nuwa_sched_diag` 改为 per-CPU 64 B 缓存行对齐 | `patches/xnu-11417/nuwa-x3-dual-gate-sched.patch`、`package/NuwaWave10Policy.h` | `test_nuwa_wave10_batch_b_host.c` | 消除高并发跨核原子缓存行争抢 |
| Batch B (`db18732`) | #7 | DPU9 `dpu9Present()` 复用 `dpu9CanScanout()` 资源分配 `Plan` | `package/NuwaDpu9Backend.cpp`、`package/tests/nuwa_dpu9_backend_host.cpp` | `nuwa_dpu9_backend_host` | `DPU9 reg=1 hbb=16 uerr=0`，零花屏 |
| Batch B (`db18732`) | #8 | UFS watchdog 按在途请求激活 + OCS 未就绪短暂探测后让出 | `patches/components/ShengUfs-nuwa-async-queue.patch`、`package/NuwaWave10Policy.h` | `test_nuwa_wave10_batch_b_host.c` | `UFS aq=36950/36950 aq_e=0x0` 零错 |
| Batch B (`db18732`) | #9 | Metal 缓存检查负路径无锁非目录快速拒绝 | `patches/xnu-11417/nuwa-metal-cache-access.patch`、`package/NuwaWave10Policy.h` | `test_nuwa_wave10_batch_b_host.c` | `METAL_CACHE_DENY_KLOG_HITS=0` |
| Batch C (`20a05b5`) | #10 | FTM5 触摸从 GPIO 软件 bit-bang SPI 迁至硬件 QUP1_SE4 GENI SPI | `package/NuwaFtm5HwSpiPolicy.h`、`package/NuwaFtm5Touch.cpp`、`stage_board_display.py`、`build-nuwa-legacy-display-27.py` | `test_nuwa_wave11_batch_c_host.c` | 一次点亮 `spi=hw-dma`，休眠唤醒后零回退 |
| Batch C (`20a05b5`) | #11 | 原生 16 KiB VM 预读 `32K / 64K / 128K` 三点单变量 A/B 定标 | `patches/xnu-11417/nuwa-vm-preheat-64k.patch`（保持 `32768` 默认） | `test_nuwa_wave11_batch_c_host.c` | `32 KiB` 为实测最优默认，已保留证据 |

---

## 二、改造前后实机量化对比（`slot b`）

### 2.1 30 s 亮屏静置（唤醒 / 频率 / IFPC / 温控 / 电流）

| 指标 | Wave 9 前基线 | Batch A (`a1537f8`) | Batch B (`db18732`) | Batch C (`20a05b5`, 稳定静置) | 相对基线变化 |
| --- | --- | --- | --- | --- | --- |
| `tmr` 中断 (`/s`) | `795.6` | `506.9` | `638.5` | **`502.5`** | **`-36.8%`** |
| `sgi` 中断 (`/s`) | `948.8` | `781.9` | `789.9` | **`811.7`** | **`-14.4%`** |
| `CPU` 底频 (`MHz`) | `307 / 499 / 595` | `307 / 499 / 595` | `307 / 499 / 595` | `787 / 499 / 595`（采前瞬间 `307/499/595`） | 大/超大核完全落底 |
| `cpu_busy_pct` | — | `[2.24%, ...]` | — | `[2.07%, 26.36%, 0.65%]` | E/P 极低负载 |
| `ifpc_gx_off_pct` | — | — | `79.1%` | `78.9%` | 稳定 |
| `BAT` 电流 (`mA`) | — | — | `+412` | **`+462`** | 正向充电 |
| `THERM` (`cpu/gpu/ddr`) | — | — | — | `47.9 / 47.1 / 47.7°C` (`cap=100%/L8`) | 零热限频 |

### 2.2 60 s 高频连滑温升 & 42 s 深度休眠唤醒

| 阶段 | Batch A (`a1537f8`) | Batch B (`db18732`) | Batch C (`20a05b5`, `hw-dma`) |
| --- | --- | --- | --- |
| 60 s 连滑（93 swipes） | `47.5 → 56.9°C`, `cap=100%/L8` | `47.5 → 57.3°C`, `cap=100%/L8` | `55.8 → 64.0°C`（起始温高 `8.3°C`，温升 **`+8.2°C`**）, `cap=100%/L8` |
| 42 s 深度休眠 `SLEEP` | `spur=0 rc=0`, `+41,452 ms` | `spur=0 rc=0`, `+41,479 ms` | `spur=0 rc=0`, `asleep_ms=41,471`, `pwr_wakes=1`, `usb_inh=1` |
| 休眠后 `USB_REC` | `l1=0 l2=0` | `l1=0 l2=0` | `l1=0 l2=0` |
| 休眠后 `BAT mA` | `0` | `+37` | **`+733`** |
| 休眠后 `FTS` 模式 | 软件 SPI | 软件 SPI | **`spi=hw-dma`（零回退）** |

### 2.3 全外设冷启基线（Batch C `20a05b5`）

- `MEM pg=16384/16384/16384 comp=2 kf=0x11060 cwp=0`
- `DPU9 reg=1 hbb=16 uerr=0 mix=0x102`
- `UFS aq=17120/17120/361/0 aq_r=12293/12293 aq_w=4827/4827 aq_e=0x0`
- `FTS active id=36:40 hwfw=17:00 fw=0017 cfg=0020 irq=1 spi=hw-dma`
- `AUDIO st=60 rc=0 ioa2=1/0`、`WIFI st=17 mhi=21`、`BT st=2 ibs=1/1`、`SENS st=5 err=0`
- `USB_REC l1=0 l2=0`、`IFPC req=1 st=1 fail=0`（冷启态）、`ACM st=1`、`IOKIT busy=0 (quiet)`

---

## 三、第 10 项：FTM5 硬件 QUP1_SE4 GENI SPI 详情

- **硬件配置**：QUP1_SE4（`0x00a90000`），Wrapper `0x00ac0000`，SMMU bypass `SID 0xa3`（复用 `smmu_plan_bypass_scan` + `smmu_configure_bypass` + `AppsSmmuLock`），GPIO 44..47 切换至 `TB_FUNC_QUP1_SE4`（仅在 `geni_spi_setup` 成功后切复用）。
- **传输模式与回退保护**：
  - 自动探测 `info.fifo_disabled`：本机为 `1`，因此走 **SE-DMA**（8 KiB 连续 DMA 缓冲区 + 显式 `dc cvac/civac/ivac` 缓存维护）；若 FIFO 可用则走 FIFO 模式。
  - 保留 `nuwa-touch-swspi=1` 启动参数强制回退，以及初始化失败 / 芯片 ID 不为 `0x36` / 连续 3 次传输错误（`NUWA_FTM5_HWSPI_ERR_FALLBACK=3`）自动恢复 GPIO 软件 bit-bang SPI 并标为 `sw-fb`。
- **实机表现**：冷启直接输出 `FTS active id=36:40 hwfw=17:00 fw=0017 cfg=0020 irq=1 spi=hw-dma`；经历 93 次连滑与 42 s 深度休眠唤醒后仍保持 `spi=hw-dma`，零回退。

---

## 四、第 11 项：原生 16 KiB VM 预读三点单变量 A/B 实测

使用 `profiles/nuwa-ios18/boot_args.json` 的 `nuwa-preheat-min=<val>` 仅重打包 `vendor_boot`（单次 16–17 s），对比 `32768` / `65536` / `131072`：

| `nuwa-preheat-min` | 冷启 `DATA ld` | 冷启 `UFS aq_r` | 冷启 `UFS win` | `UFS timeouts` | `HOME_SWIPE10X` | `CC_SWIPE` | `TODAY_VIEW` | `APP_LIBRARY` | 4 轨总慢帧 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **`32768`（32 KiB / 2 页，默认）** | **`77,739`** | **`12,127`** | **`5,711 ms`（1,291 MB）** | **`18`** | `18`（Batch B） | **`0`**（`121.07 fps`） | **`58`**（`100.37 fps`） | `34`（`106.27 fps`） | **`~110`** |
| `65536`（64 KiB / 4 页） | `156,320`* | `22,190`* | `9,545 ms`* | `88`* | `20`（`116.96 fps`） | **`0`**（`121.03 fps`） | `65`（`99.31 fps`） | **`33`**（`107.40 fps`） | `118` |
| `131072`（128 KiB / 8 页） | `110,146`（+41.7%） | `12,644`（+4.3%） | `5,984 ms`（1,322 MB） | `33` | `68`（`101.30 fps`） | `3`（`120.51 fps`） | `68`（`95.13 fps`） | `78`（`91.15 fps`） | **`217`** |

> 注：`65536` 的冷启 `UFS/DATA` 快照采于启动后约 5 分钟（含后台同步读写），仅作参考；其 4 轨 `REPEAT` 为凉态完整采集。

**定标结论**：**保留 `32768`（32 KiB = 2×16 KiB 页）为默认预读阈值**。`128 KiB` 造成显著读放大（`DATA ld +41.7%`、`UFS win +273 ms`），并使 4 轨总慢帧翻倍至 `217`（甚至令 `CC_SWIPE` 从 `0` 跌至 `3`）；`64 KiB` 亦未带来净收益。`profiles/nuwa-ios18/boot_args.json` 已还原，最终镜像已切回并刷入干净的 `32 KiB` 默认版本。
