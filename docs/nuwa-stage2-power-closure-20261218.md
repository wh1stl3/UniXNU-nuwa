# 阶段 2 观测报告：高 ROI 剩余降功耗闭环 — 2026-12-18

- **基线**：`UniXNU-nuwa@3ad8ae9`（阶段 1 `Ath12kWifi@a1f9737`）。
- **代码审查**：独立 **Scheme B 审查（方案 B 审查，未经 deep_reviewer）— `PASS`**；`BOOT_ARGS` 仍维持 **`602 B < 608 B`**（零新增默认参数）。

## 实现与评估结论
1. **>250 ms 亮屏空闲秒降最低 OPP + 600 ms 触摸 boost（[`package/nuwa-gpu/NuwaCpuFreq.cpp`](../package/nuwa-gpu/NuwaCpuFreq.cpp)）**：
   - 默认触摸 boost 由 `1000 ms` 缩短至 `600 ms`（仍支持 `nuwa-cpufreq-boost-ms=` 覆盖）；
   - 新增 `dispFlips` 帧时间戳 `lastFlipNs`：在 `uiReady && !bootBoost && !touchBoost && !gpuFloor` 且无新帧 `>= 250 ms` 时触发 `fastDropIdle`，将 Silver/Gold/Prime + L3 一步直降最低 OPP（`307 / 499 / 595 / 307 MHz`）；一旦有触摸或新帧提交立即在下一 16 ms 节拍拉升。
2. **默认关闭基带空转（[`package/baseband/NuwaBaseband.cpp`](../package/baseband/NuwaBaseband.cpp)）**：
   - `nuwa-bb` 默认值由 `1` 改为 `0`，消除无蜂窝时的 `cx.lvl`/`mss.lvl`/`mx.lvl` ARC 投票、AOP QMP `load_state=modem ON` 与 LUN 4 读盘开销；保留显式 `nuwa-bb=1` 开关。
3. **A740 GPU IFPC 评估结论（默认保持关闭）**：
   - 核查只读上游 `UniXNU/drivers/Adreno740/NativeAdrenoService.cpp:404-406`：上游硬编码 `inputs.enable_ifpc = 0;`，明确注释 *"IFPC stays off: the power-up list carries no IFPC restore registers and WPTR writes are not fenced, so a collapse between frames loses CP state."*
   - 因 `UniXNU/` 须保持只读且无 IFPC 恢复寄存器表与 WPTR fence 会导致帧间 GX 掉电丢 CP 状态，本轮维持 IFPC 默认关闭（`nuwa-gpu-ifpc=0`），待上游 `Adreno740` 补齐 IFPC 恢复表后再开启。
4. **`sheng-edge-prime-cpu.patch` 与深睡准备评估结论**：
   - `UniXNU-sheng/patches/xnu-12377/sheng-edge-prime-cpu.patch`（1,076 行）强依赖 XNU 12377 `CONFIG_SCHED_EDGE`；`nuwa` XNU `8796` 使用 `CONFIG_SCHED_CLUTCH`，不适用该补丁；阶段 2.1 的 `>250 ms` 直降 Prime X3 至 `595 MHz` + PSCI `CPU_SUSPEND`（`pd_cpu[7]=199`）已覆盖 Prime 核空闲省电。
   - 深睡就绪核查：`NuwaHaltRestart.cpp` 已通过 `PE_halt_restart` 接入 PSCI `SYSTEM_OFF`/`SYSTEM_RESET`，`KPDPWR_N` 已通过 SPMI PON + `FuxiButtonsCore.h` 消抖接入，为后续 `platform-sleep=1` 做好准备。

## 实机验收（`<nuwa-serial> slot b`，同 SDP `450 mA` 口径）
| 场景 | 阶段 1 基线 (`3ad8ae9`) | 阶段 2 优化后 | 变化 |
| --- | --- | --- | --- |
| 亮屏静置频率 (`bl=1/200`) | `d0:1017 d1:729 d2:998 L3:940` | **`d0:307 d1:499 d2:595 L3:307 gpu:220(L1)`** | 全域秒降最低 OPP |
| 基带状态 (`BB`) | `st=3 arc=7 qmp=0` | **`st=0 arc=0 qmp=-1`** | 消除空转 |
| 亮屏静置电池电流 (SDP 450 mA) | `+190..256 mA` | **`+83 mA`** (`CPU 40.2 °C`) | **再省 ~170 mA (~750 mW)** |
| 熄屏静置电池电流 (`bl 0`, SDP 450 mA) | — | **`+29 mA`** (`CPU 38.9 °C`, `PSCI att=730 pd=730 err=0`) | 10s 命中 602 次真掉电 |
| 10× 连续滑动 (`DISP / VB`) | `60.1–60.3 FPS` | **`59.0 FPS`**（每段 20–23 帧、`cpy=0`、`VB irq=333 sp=0 flt=0`） | 触摸瞬时回弹，零崩溃 |
| Wi-Fi / 内存 | `ctl=sess:1/conn:1/disc:0` / `9214 MB` | `ctl=sess:1/conn:1/disc:0 dma_fail=0` / `9214 MB` | 零回归 |
