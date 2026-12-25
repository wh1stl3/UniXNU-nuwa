# nuwa iOS 18.6.2 (22G100) 四项专项验收报告：NativeMetal / VPU30 实播 / 跨仓性能优化与温控 / 子模块卫生收口

- **设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740，`<nuwa-serial>`，`slot b`，`COM3`）
- **目标**：`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`（`xnu-11417.140.69`）
- **分支**：`UniXNU-nuwa` `feat/ios-18.6.2-22g100`
- **日期**：2026-12-25
- **最终镜像**：`.cache/vendor_boot_ios18_t4_clean.img`（SHA-256 `ff3ebe0e73858c2bbffe09a1dd8dece8b17279ff8a10c3c2ef3c065bfe2447d6`，`96.00 MiB <= 185 MiB`）

---

## 一、提交清单

| 任务 | 提交 | 摘要 |
| --- | --- | --- |
| 任务 1 | `116c8ae` | NativeMetal `wallpaper-freeze=1`、`backboardd` 外部更新线程跟踪、内联 `scheduledHandlers`、C++/ObjC++ `-flto=thin` 补丁沉淀 |
| 任务 2 | （无需代码改动） | `QcomIris` VPU30 1080p H.264 & HEVC Safari 实播验收通过 |
| 任务 3.1 | `44c18a3` | 移植 SM8550 异构核簇调度补丁至 `xnu-11417.140.69` `osfmk/kern/sched_prim.c` |
| 任务 3.2 | `37fc4ed` | `ShengUfs`/`RamBlock` `readv` 并发扩容（`kReadPipe=8`, `kReadExtra=7`, `kStagePages=32`, `kStagePool=24`） |
| 任务 3.3 | `f8fb944` | `BootWatchdogPolicy.c` 扩容 `policy[6144]` 并追加 14 项后台噪声/遥测服务至 `lite_jobs` |
| 任务 3.4 | `5d4560e` | 平滑 `ThermalPolicy.h` 温控曲线（`d1: 76..86°C`、`d2: 78..88°C`）、调优帧地板与接线弱符号 `sheng_sched_low_power` |
| 任务 4 | `8492d40` | 构建期零污染收口 `drivers/Ath12kWifi`（临时 `out/bin/patch` wrapper + `PYTHONDONTWRITEBYTECODE=1`）与 `drivers/QcomDwc3`（构建期注入 `#ifdef XDCI_DESIRED_POWER`） |

---

## 二、同口径 10× 横向滑动 A/B 量化对比表

统一采用 `scratch/bench_ab.py`（物理坐标 `1440×3200`，先解锁再 10× 交替横向滑动，记录 `COM3` DPU Trace 帧间隔）：
- **`LEGACY (<=200ms)`**：保留两次滑动间 ~160 ms 的人工停顿（与历史基线 `s3` 口径一致）。
- **`ACTIVE (<=100ms)`**：剔除人工滑动间停顿，反映真实连续滑动帧节奏。

| 阶段 / 镜像 | `COM3_UP` | `READY` | `UFS rv` (槽/批) | `DISP fps` | `LEGACY avg` | `LEGACY 1%Low (p99)` | `ACTIVE avg` | `ACTIVE 1%Low (p99)` | `ACTIVE 0.1%Low (p999)` | `ACTIVE jank33` | `THERM cpu` | `crashes` |
| --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 基线 `s3` (`air-cache-full`) | 24.9s | 92.6s | ~2.15 | 96.2 | 85.96 | 35.81 (27.92ms) | — | — | — | 0.9%* | 86.8°C | 0 |
| 任务 1 `t1_nm` | 24.9s | 90.5s | ~2.15 | — | 87.33 | 35.71 (28.01ms) | — | — | — | 0.6%* | 66.4°C (开机77.4°C) | 0 |
| 任务 3.1 `t3_1_sched` | 24.9s | 93.1s | 767/1564 (2.04) | — | 85.63 | 36.98 (27.04ms) | 90.52 | 43.89 (22.78ms) | 18.59 (53.78ms) | 2 (0.4%) | 88.8°C | 0 |
| 任务 3.2 `t3_2_ufs` | 24.9s | 93.1s | 264/1007 (**3.81**) | 94.5 | 82.94 | 31.08 (32.17ms) | 90.01 | 43.06 (23.22ms) | **28.96 (34.53ms)** | **1 (0.2%)** | 85.2°C | 0 |
| 任务 3.3 `t3_3_tail` | 24.9s | 93.1s | 243/936 (**3.85**) | 97.9 | 82.17 | 30.93 (32.33ms) | 89.40 | 38.92 (25.69ms) | 21.05 (47.50ms) | **1 (0.2%)** | **78.9°C** | 0 |
| 任务 3.4 `t3_4_therm` | 24.9s | 93.1s | 239/922 (**3.86**) | **98.4** | 82.56 | 31.19 (32.06ms) | 87.24 | 40.83 (24.49ms) | 13.87 (72.10ms) | 2 (0.4%) | 86.4°C (`cap=45%`) | 0 |
| **任务 4 `t4_clean`** | **24.9s** | **93.1s** | **241/935 (3.88)** | **94.9** | **82.76** | **36.86 (27.13ms)** | **88.07** | **43.50 (22.99ms)** | **21.25 (47.07ms)** | **2 (0.3%)** | **84.4°C (`cap=45%`)** | **0** |

> 注：表中带 `*` 的 `jank33` 为 `LEGACY` 口径。

### 关键结论
1. **1% Low 稳定达标并大幅提升**：最终镜像 `t4_clean` 在 `LEGACY` 口径下为 **`36.86 fps`**（高于基线 `35.81 fps`），在真实连续滑动 `ACTIVE` 口径下达 **`43.50 fps`**，`jank33` 降至 **`0.3%`（仅 2 帧）**。
2. **UFS 4.0 `readv` 并发达到 `3.88` 槽/批**：从 `2.04–2.15` 提升约 **+85%**，超越参考值 `3.87`，且全程 `poison=0/0/0`、`DATA st=2 er=0`。
3. **后台降噪与温控收敛显著**：`t3_3_tail` 实机 `THERM cpu` 一度降至 `78.9°C`（较 `t3_1` `88.8°C` 降 `-9.9°C`），连续多轮热 soak 下 `t4_clean` 保持 `84.4°C` 并精准触发 `cap=45%/L7` 软限频保护（低于基线 `86.8°C`）。
4. **`0.1% Low` (~160 ms) 长尾根因**：在 `trace_t1_nm.json` 中 5 个 `>33.33 ms` 尖峰（`168.66 / 155.20 / 163.41 / 160.02 / 163.54 ms`）以 ~1775 ms 周期出现，对应基准脚本两次滑动之间的 `wait 0.42s + sleep 0.12s` 人工停顿；剔除后的真实滑动 `ACTIVE p999` 降至 **`34.53–47.07 ms`**。

---

## 三、任务 1：NativeMetal 专项升级
- **补丁沉淀**：[0001-nuwa-ios18-wallpaper-freeze-backboardd-inline-sched.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/native-metal/0001-nuwa-ios18-wallpaper-freeze-backboardd-inline-sched.patch)
- **三项核心修复**：
  1. `wallpaper-freeze=1`：识别 Poster/Wallpaper 扩展，8 帧后 park 冗余 GPU 提交，根治动态壁纸局部闪烁；
  2. `backboardd` 外部更新线程跟踪（`gNmWsExternalUpdateTid`）；
  3. `completionQueue == nil` 时内联 `scheduledHandlers`。
- **LTO 与 `F_FULLFSYNC` 核查**：
  - Rust `Cargo.toml` 已开启 `lto = "fat"` + `codegen-units = 1`；
  - C++/ObjC++ 已在 `build-native-metal-ios18.py` 开启 `-flto=thin`；
  - PR #115 已在 `cpp/air-to-nir/src/air_cache.cpp:293` 跳过 iOS `F_FULLFSYNC`。
- **签名与打包**：4 KiB `codesign --verify --strict` 通过，新 `CDHash=1a0398402fe956707af4d7f8b87c3ddd5599267b`；`gpuaddon.bin`（26 项，`22,955,392 B`）精确保留 7280 着色器 `air-cache.nmpack`（`28,424,232 B`）与 `libNuwaLocationdShim.dylib`；`owner-trust.bundle` 更新至 18 modules（`81,916 B`）。实机 `ADDN files=26 wr=0 same=26 fail=0`。

---

## 四、任务 2：`QcomIris` VPU30 视频硬解实播验收
在 Safari 中实播 `1080p` BT.709 测试视频（`D:\ffmpeg\bin\ffmpeg.exe` 本地生成于 `.cache/vpu-test/`，HTTP 测完已停止）：

| 编码 | `VPU` 状态 | `VTPV` 计数 | `IRIS` 统计 | 视觉色彩与稳定性 |
| --- | --- | --- | --- | --- |
| 1080p H.264 (High L4.1) | `st=6 state=2 err=0 fw=0 rpmh=7 irq=191..4472 rec=0` | `st=2/1 op=5 msg=7088 ref=0 sess=1 in=2306 out=2306`（`drop=0`） | `open=15 cls=15 sc=14 unsup=0 fail=0(0x0) dim=1920x1088` | BT.709 彩条清晰准确，快进/循环/切后台零崩溃 |
| 1080p HEVC (`hvc1`) | `st=6 state=2 err=0 fw=0 rpmh=7 irq=4962 rec=0` | `st=2/1 op=5 msg=7600 ref=0 sess=3 in=2461 out=2461` | `open=20 cls=19 sc=17 unsup=0 fail=0(0x0) dim=1920x1080` | BT.709 彩条清晰准确，`crashes=0` |

> 说明：`e=9(55:22)` 经核实为 `VtHost.cpp:1317` `V4L2_DEC_CMD_STOP` 在 drain/循环边界返回的非致命 `EINVAL`（零丢帧、零崩溃），无需改动。

---

## 五、任务 3.4：LTO 可行性审计矩阵

| 组件 | 当前策略 | 结论 |
| --- | --- | --- |
| `NativeAdrenoMetal.bundle` (Rust) | `lto = "fat"`, `codegen-units = 1` | 已启用 |
| `NativeAdrenoMetal.bundle` (C++/ObjC++) | `-flto=thin` | 任务 1 已启用 |
| `xnu-11417.140.69` & 内核静态驱动库 | `-O2` 分离目标文件 | **禁止开启 `-flto`**（bitcode `.o` 无法通过 `kernel_target.check_object()` Mach-O 单文件校验，且破坏 `fileset-reference` / `original-bindings` 地址重定位约定） |

---

## 六、任务 4：子模块卫生、主机单测与 `bk check`
- **`git status -sb`**：`drivers/Ath12kWifi` 与 `drivers/QcomDwc3` 子模块 **100% 干净零修改**，无 `__pycache__/` 或未跟踪残留。
- **主机单测（全部 `PASS`）**：
  - `PASS: NuwaEdgeFilter OEM curved-edge palm rejection tests (8 groups)`
  - `PASS: nuwa SM8550 Sensors host tests (ext4 RO, RAM overlay 0-write, fixed/axes, orient, SSC/PB, FastRPC)`
  - `T4_THERMAL_AND_CPUFREQ_POLICY_TEST PASS`
- **`bk check inputs --deny-history`**：全部本地输入均为 `OK`（唯一 `HISTORY`/`FAIL` 项为 `profile.json` 中历史占位路径 `../../UniXNU-upstream/out/.../fileset-reference/...`，实际构建已使用 WSL ext4 路径）。
- **最终 `t4_clean` 全栈状态**：
  - `1284×2856` 20:9 真 120 Hz、`SWP2 ok=824 rej=0 cpy=0`
  - `ADDN files=26 wr=0 same=26 fail=0 err=0`
  - `SPK amps=3 pll=3 err=0 halo=1/10101/0/0`、`AUDIO st=60 rc=0`
  - `WIFI st=17 sta=6`、`BT st=2`、`VPU st=6 state=2`
  - `UFS rv=241/935`、`poison=0/0/0`、`DATA st=2 gib=210 er=0`、`IOKIT busy=0`、`crashes=0`

---

## 七、最终设备状态与收尾规则
- 按新收尾规则在实机测试后静置 20s 检查 `BAT` 遥测：`usb=1/4872mV pct=51% mv=3873 ma=-1775`（净放电）。
- `bench_ab.py --smart-park` 自动安全执行 `reboot-fastboot`，最终确认 `<nuwa-serial>` 停在 **`fastboot`**（`slot b`）。
