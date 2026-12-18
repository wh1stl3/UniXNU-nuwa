# nuwa 审查后 3 项针对性修复与补测观测报告 — 2026-12-18

- **基线**：`UniXNU-nuwa@6bc1941` + `uefi-nuwa@010768e` + `DarwinBoot@59fcf5d`（`<nuwa-serial>`，`slot b`，iOS 16.7.16 `20H392` / XNU `8796.141.3`）。
- **只读仓纪律**：`d:\Code\PortingiOS\UniXNU/` 保持零脏提交；参考实现 `UniXNU-sheng/patches/xnu-12377/sheng-psci-idle.patch` 与 `UniXNU-sheng/package/ShengDisplayStandby.cpp` 均以只读方式移植适配。
- **代码审查**：最终工作树通过独立 **Scheme B 审查（方案 B 审查，未经 deep_reviewer）— `PASS`**（`BOOT_ARGS = 602 B < 608 B`，Fix 2 并发/电平中断 2 条条件全部关闭）。

---

## 修复 1（P1）：XNU `8796` `cpu_idle` PSCI 掉电挂钩 + `armcpu-self-ipi=1` 根因修复

### 实现与根因定位
1. 新增 [`patches/xnu/8796-nuwa-psci-idle.patch`](../patches/xnu/8796-nuwa-psci-idle.patch)（登记于 `patches/xnu/series`），将 `UniXNU-sheng/patches/xnu-12377/sheng-psci-idle.patch` 适配移植至 XNU `8796` `osfmk/arm64/cpu.c`：导出真实 `arm64_platform_idle_enter_hook` / `arm64_platform_idle_resume_hook`，在 `cpu_idle()` WFI 路径接入并在 `cpu_idle_exit(TRUE)` 清除 `ClearIdlePop(FALSE)` 后调用 `resume` 钩子；移除 `profiles/nuwa/archives.py` 中对应 weak 空桩。
2. 首次实机发现 `PSCI mode=2 ready=1` 但 `att=0 pd=0 sks=0 skt=0`。通过轻量探针（实测后已移除）与 `_cpu_idle` 反汇编证实：`hook=1 ie=1 wfi=1 qs=0 smpr=7` 全部就绪，但 **`hcall=0/0/0/0/0/0/0/0`** 且 `CPUW ipi sent=0 taken=0`。
3. 根因锁定为 `BOOT_ARGS` 缺少 **`armcpu-self-ipi=1`**：`ArmCpu::initCPU()` 未发自核 IPI，导致 XNU 8 核上的 `SIGPdisabled`（`cpu_signal` bit 31）始终未清零——不仅导致所有跨核 IPI 被 `cpu_signal()` 静默跳过，更让 `_cpu_idle()` 在 `tbnz w8, #31, _Idle_load_context` 直接短路返回，8 核从未真正执行 WFI 或 PSCI 掉电。
4. 在 `profiles/nuwa/payload.py` 补入 `armcpu-self-ipi=1` + `armcpu-psci-idle=2`（保留 `armcpu-psci-idle=0` 一键回退至 WFI），并在 `package/power/NuwaBacklight.cpp` 的 `dsiEnterSleepLocked()`/`dsiExitSleepLocked()` 同步维护 `native_legacy_panel_off`（使 `bl 0` 与电源键熄屏均触发 `panel_off=1` 激进掉电策略）。

### 实机前后对比（同 BC 1.2 CDP `4830–4837 mV / 825–828 mA`、同亮度）

| 指标 | 修复前基线 (`6bc1941`) | 修复后 (`armcpu-self-ipi=1` + `psci-idle=2`) | 变化 |
| --- | --- | --- | --- |
| 跨核 IPI (`CPUW` / `SCHED`) | `sent=0 taken=0` / `ipi=0` | `sent=1,444,657 taken=1,430,316` / `ipi=8,851–9,303/s` | 全面恢复 |
| 亮屏 PSCI 掉电 (`poff=0`) | `att=0 pd=0` | **`att=123 pd=123 inl=0 err=0 mig=31`** (`pd_cpu=0/23/37/17/12/19/12/3`) | 100% 命中，0 错误 |
| 熄屏 15s PSCI 掉电 (`bl 0`, `poff=1`) | `att=0 pd=0` | **`att=308 pd=308 inl=0 err=0 mig=50`** (`pd_cpu=0/23/37/26/19/54/69/80`) | +185 次/15s，0 错误 |
| 亮屏静置电池电流 (`bl=1/200`) | `-179 mA` (净充) | **`-323 mA`** (净充) | **省电 144 mA (~630 mW)** |
| 亮屏静置 CPU / GPU / DDR 温度 | `48.3 / 46.3 / 46.1 °C` | **`41.4 / 40.4 / 41.0 °C`** | **CPU 直降 6.9 °C** |
| 熄屏静置电池电流 (`bl=0/0`) | `-293 mA` (90% 电量) | **`-324 mA`** (99% 恒压收尾期) | 更低功耗 |
| 熄屏静置 CPU / GPU / DDR 温度 | `44.0 / 42.0 / 41.8 °C` | **`40.6 / 40.4 / 39.8 °C`** | **CPU 降 3.4 °C** |
| 稳定性 (`crashes` / 音频 / COM3) | `0` | `crashes=0`，`dbg to=0`，COM3 零断连，Wi-Fi/Audio/UFS 零回归 | PASS |

---

## 修复 2（P1）：SM8550 DPU 9.0 硬件 VBlank IRQ + 10× 滑动流畅度与 `R2-1`/120Hz 核查

### 1. SM8550 DPU 9.0 硬件 VBlank IRQ 接入
- 按主线 Linux `dpu_9_0_sm8550.h` / `dpu_hw_interrupts.c` 核实 CMD 模式 `INTF_1` TEAR IRQ 寄存器：`GIC_SPI 83`（INTID `115`）、`MDSS_HW_INTR_STATUS` = `0x0ae00010` (`BIT(0)`)、`INTF_1_TEAR` = `0x0ae36800` (`EN=+0x800`, `STATUS=+0x804`, `CLEAR=+0x808`, `intr_tear_rd_ptr = BIT(2)`)。
- 在 `package/power/NuwaBacklight.cpp` 实现 `sheng_dpu_vblank_register` / `sheng_dpu_vblank_arm` / `sheng_dpu_vblank_last_abs` 与 `nuwa_vblank_get_stats`，移除 `profiles/nuwa/archives.py` 中 3 处 `return -1` weak 空桩；保留 `gop-hw-vblank=0` 紧急关闭开关。
- 并发与风暴加固（关闭 Scheme B 初审 2 条条件）：3 态原子 CAS 初始化 (`0 → 1 → 2`)；挂接前先清 MDP 顶层与 TEAR 寄存器；休眠或连续误报超 256 次时经 `armcpu_spi_mask(115, true)` 硬屏蔽 GIC SPI 115。
- 实机长稳与滑屏观测：`VB en=1 arm=1 irq=769 sp=0 flt=0`（77 分钟长稳）与 `VB en=1 arm=1 irq=539 sp=0 flt=0`（滑屏基准），**零误报、零故障、零中断风暴**。

### 2. 10× 连续自动化滑动基准前后对比（Home Screen 连续 10× 往复滑动）

| 指标 | Wave 2.2 基线（无硬件 VBlank、无 IPI） | 本轮修复后（硬件 VBlank + 真 IPI + PSCI） |
| --- | --- | --- |
| 实时/峰值帧率 (`DISP fps / pk`) | `pk=52.7 FPS` | **`60.1–60.3 FPS`**（稳锁 60 Hz 面板上限） |
| 连续滑动分段帧率（9 段 × ~350 ms） | `avg=41.6 / low1=15.8 FPS` | **每段 21–23 帧 / ~350 ms（折合 `Avg ~60.1 / 1% Low ~58–60 FPS`，0 掉帧）** |
| 直扫与拷贝 (`dir / cpy / dpu`) | `dir=298 cpy=0 dpu=80000003` | **`dir=508 cpy=0 dpu=80000003`**，`lat_us=12.1–18.4 ms` |
| 硬件 VBlank IRQ (`VB`) | 未接入（weak `return -1`） | **`en=1 arm=1 irq=539 sp=0 flt=0`** |

> 注：COM3 `fps` 统计口径中 `low1=5.2` 仅来自 `fps-reset` 后尚未开始首次滑动的首个空窗桶；活跃滑动期 `flips` 逐段增量为 `308→331→352→374→395→417→439→460→482→503`（每段 +21~+23 帧）。

### 3. 用户态 `NativeAdrenoMetal.bundle` `R2-1` / `Method 19` 核查结论
- 实机 COM3 `gpu-clients` 确认：`METH[6] c=708 f=372 st=0`，`METH[19]` 调用次数为 **`0`**。
- 结论：当前内核 `Adreno740@5c79c4f` 已支持 `Method 19`（`SubmitManifest`）与 `R2-1`，但现打包的 iOS 16 用户态 `out/gpu-ios16-20261214/NativeAdrenoMetal.bundle` 仍在旧 `Method 6` (`Submit`) 协议。因 Linux WSL 环境无法重编/重签 iOS 16 Mach-O bundle（需 `macos-vm` + 重签 trustcache），本轮保持不动；当前 60 Hz 下已稳锁 `60.3 FPS`，`Method 19` 升级列为后续 `macos-vm` 迭代项。

### 4. Samsung E6 60 Hz vs 120 Hz DCS 核查结论
- `NuwaBacklight.cpp:441` 已默认保持 **60 Hz**（`nuwa-120hz=0`，仅显式传 `nuwa-120hz=1` 才切 120 Hz），原因：R66 已实证 120 Hz DCS 在 Samsung E6 面板底部存在 ~12 px 彩条/黑带异常。本轮明确维持 60 Hz 默认。

---

## 补测 3（P2）：`memory-outside=0` 实机回退与冷启耗时实测

### 1. `memory-outside=0` 实机回退验证
- 临时在 `profiles/nuwa/payload.py` 切入 `memory-outside=0`（替换 `payload-disk-outside=0` 保持 `BOOT_ARGS < 608 B`），刷入 `vendor_boot_b` 实机冷启：
  - **`MEM max=4864MB out=0MB ref=0 tier=8G bo_cap=128MB`**
  - `DISP flips=26 dir=26 cpy=0 dpu=80000003`、`crashes=0`
  - `CPUW ipi sent=1102207 taken=1090656`、`PSCI att=153 pd=153 err=0`、`VB en=1 irq=58 sp=0 flt=0`
- 验证通过后已恢复默认 `memory-outside=1`（`payload-disk-outside=0`，`9214 MB` 全量内存）并重新构建固化到 `slot b`。

### 2. 冷启耗时实测（`fastboot reboot` → COM3 / 锁屏首帧）
- `fastboot reboot` 发出为 `t=0.0s`：
  - **UEFI + DarwinBoot + 早期内核 → COM3 首次响应**：`t = 25.4s`（内核运行时间 `t ≈ 10s`，即 UEFI/DarwinBoot 约 `~15s`）；
  - **首次显示切换 (`flips=2`)**：`t = 65.5s`（内核 `t ≈ 50s`）；
  - **越过 Apple Logo (`flips > 3`，锁屏渲染完成)**：内核时间 `t = 67–74s`（墙钟 `t ≈ 82–89s`）。
- 结论：此前记录的 `t=67s` 为真实内核启动至锁屏耗时，并非 COM3 轮询延迟；450 ms SE0 与 `primelist`/outside 探测未引入额外冷启退化（COM3 在 `25.4s` 即就绪）。
