# nuwa Stage 3 — 体验底层根因修复与用户态 `Method 19` 评估（2026-12-18）

- **基线**：`UniXNU-nuwa@21dba11`（Stage 2）+ `uefi-nuwa@010768e` + `DarwinBoot@59fcf5d`
- **构建产物**：`vendor-boot-0.bin` SHA-256 `a15ba67ca4c1b1140b448d1f3fefa59f8366c164dd6c75ff7cd3a167dce94930`
- **`BOOT_ARGS` 字节数**：**`602 B`**（`< 608 B` 硬红线，零新增）
- **独立审查**：方案 B 审查（未经 `deep_reviewer`），初审 `PASS WITH CONDITIONS`（Condition 1：`NuwaEdgeFilter.h:45` 第 2 帧 `hid_down == true` 时误回退至边缘主指），修复并补第 7 条单测后复审 **`PASS`**。

---

## 一、4 项体验根因核查与改动

### 1. 锁屏 / 壁纸黑斑
- **根因**：`KaleidoscopePoster` 与 `AegirPoster` 未进入 `nuwa_lite_jobs` 轻载白名单，且 `KaleidoscopePoster` 缺少 GPU/PosterKit 沙盒授权，容易在锁屏壁纸渲染/冷启切换时被限流或渲染不完整。
- **改动**：
  - `package/nuwa-watchdog/nuwa_watchdog_policy.c`：将 `com.apple.Wallpaper.KaleidoscopePoster,com.apple.Wallpaper.AegirPoster` 加入 `nuwa_lite_jobs`（实测 `nuwa_policy[2048]` 缓冲占用：`lite=1` 为 `1578/2048 B`，`lite=2` 为 `1636/2048 B`，零截断）。
  - `package/nuwa-gpu/NuwaGpuProbe.cpp`：将 `KaleidoscopePoster` 加入 `NativeSandboxGrantProcess`，并在 `NativeSandboxGrantEntitlement` 中补齐 `com.apple.posterkit.provider`。

### 2. Safari 10s 卡顿 & 键盘输入卡顿
- **根因**：`MobileSafari` / `InputUI` 已有进程授权，但 `com.apple.WebKit.Networking` 与 `com.apple.security.ts.opengl-or-metal` entitlement 授权未显式覆盖，导致 WebKit 渲染/网络协同及键盘输入扩展在沙盒校验上出现延迟。
- **改动**：
  - `package/nuwa-gpu/NuwaGpuProbe.cpp`：将 `com.apple.WebKit.Networking` 加入 `NativeSandboxGrantProcess`，并配置 `NativeSandboxGrantEntitlement = "com.apple.security.ts.opengl-or-metal,com.apple.posterkit.provider"`。

### 3. 屏幕边界触摸死区（曲面屏误触过滤过宽）
- **根因**：原 `NuwaTouchProbe.cpp` 两侧曲面防误触带宽度为 `160`（16 px，以 `0..14400` X 轴计）且边缘释放阈值偏保守，同时多指并存时未持续将有效内屏次指提升为主指，造成贴边按钮（如 `P` 键、边缘返回）偶发死区或回弹。
- **改动**：
  - 新增 `package/nuwa-touch/NuwaEdgeFilter.h`：将曲面屏防误触带由 `160 → 80`（8 px），边缘返回滑动释放阈值收窄至 `120`（12 px），保持底部键盘区（`ry >= 21000`）豁免；当主指落在边缘带而存在有效内屏次指时，在首帧及后续帧（无论 `hid_down` 状态）均稳定提升内屏次指。
  - 更新 `package/nuwa-touch/NuwaTouchProbe.cpp` 接入 `NuwaEdgeFilter.h` 并传入循环截断后的 `en`。
  - 新增 `tests/test_nuwa_touch_edge.cpp`：7 项主机单测（覆盖边缘拒绝、边缘滑动释放、底部键盘豁免、次指首帧与第 2 帧 `hid_down == true` 持续提升等）。

### 4. 用户态 `NativeAdrenoMetal.bundle` `Method 19` / `R2-1` 评估
- **核查结论（暂缓至独立 `macos-vm` 波次）**：
  - 核查 `macos-vm:~/nuwa-gpu-ios16/drivers/AdrenoMetal/` 源码基线，其为 2026-11-05 `Method 19` 之前的快照，并叠加了 5 项 iOS 16 专用补丁（`0031-m65`、Turnip 沙盒堆回退、`MTLResourceOptions & 0x3FF`、`SURFACE_USE_CMDBUF`、`0004-ios16-disable-feature-set-apple4`）。
  - 升级至上游 `AdrenoMetal@bfb49d4` 需将上述 5 项 iOS 16 补丁逐一重移植并重编 Mesa/Turnip + Rust bridge + 4 KiB 重签 `NativeAdrenoMetal.bundle` / trustcache。
  - 鉴于当前 60 Hz 面板配合硬件 DPU VBlank 已稳锁 `60.1–60.3 FPS`（`cpy=0`），本轮直接升级收益有限且签名/ABI 风险高，记录评估结论并留待后续独立 `macos-vm` 波次推进。

---

## 二、验证结果

### 1. 主机单测（ASan + UBSan）
```
clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -I package/nuwa-touch tests/test_nuwa_touch_edge.cpp -o /tmp/test_nuwa_touch_edge && /tmp/test_nuwa_touch_edge
=> test_nuwa_touch_edge: 7/7 PASS
```

### 2. `<nuwa-serial> slot b` 实机冒烟（COM3 遥测）
| 维度 | 实机遥测结果 | 判定 |
| --- | --- | --- |
| 锁屏首帧 & 崩溃 | `t=81s`, `flips=27`, `dir=27`, `cpy=0`, `crashes=0`, `exits=6` | PASS |
| Wi-Fi (`Ath12kWifi`) | `st=12`, `mhi=201 ee=2 flt=0`, `aspm=1/1/a0002`, `ctl=sess:1/conn:1/disc:0`, `dma_fail=0`, `nw=.../12/618/0`（12 AP） | PASS |
| CPU 轻载快降 & 基带关闭 | `CPU d0:307 d1:499 d2:595 L3:307 gpu:220(L1)`、`BB st=0 arc=0 qmp=-1` | PASS |
| 动态全内存 & PSCI & VBlank | `MEM max=9214MB out=4350MB tier=12G`、`PSCI att=144 pd=144 err=0`、`VB en=1 irq=63 sp=0 flt=0` | PASS |
| 供电 & 温控 | `ADSP bat=100% 4442mV -104..-247mA usb=1/4820mV/825mA(t1,3/b3,0)`、`THERM cpu=38.5C` | PASS |
| UFS（Stage 4 前基线） | `UFS total verify=3747ms read=64640ms reqs=227585`、`DATA st=2 pres=751710 wr=40802 er=0` | 记录基线 |

---

## 三、待人工验收队列（Stage 3 新增项）
- 锁屏/壁纸切换目视确认无新增黑斑；
- Safari 网页浏览与系统键盘连续打字手感（确认 10s 级卡顿缓解）；
- 屏幕左右曲面边界按钮（含 `P` 键与边缘返回手势）触摸手感确认无死区。
