# nuwa — WidgetKit / AegirPoster / Wi-Fi 1024B IE / Zero-Power VBUS / Last-Hang (2026-12-18)

- **设备**：`nuwa`（Xiaomi 13 Pro，SM8550 / Adreno 740 / iOS 16.7.16 `20H392` / XNU `8796.141.3`，序列号 `<nuwa-serial>`，固化槽位 `slot b`）
- **提交链**：`2786751` → `a330ab0` → `e35c058` → `1636c80`
- **独立审查**：`方案 B 审查，未经 deep_reviewer`，结论 **`PASS`**（Reviewer `3c57f443`）
- **硬约束**：`BOOT_ARGS = 602 B < 608 B`（零新增默认参数）、`UniXNU/` 只读、`uefi-nuwa/` 倒计时不动、零 `enuma` 资产跨用、零 PMIC 写寄存器。

---

## 1. Track 1 — `AegirPoster` 崩溃循环 + `WidgetKit` 空白小组件修复（`2786751`）
- **根因 1（`AegirPoster` 15s `SIGABRT`）**：`0002-ios16-nativemetal-compat.patch` 无条件将 `supportsExtendedXR10Formats` 返回 `NO`，导致 `AegirPoster` 调用 `-[CAMetalLayer setPixelFormat:]` 抛 `NSInvalidArgumentException`。
  - **修复**：仅对 `strstr(getprogname(), "Poster") != nullptr && strcmp(getprogname(), "PosterBoard") != 0` 返回 `YES`，保持 `backboardd`/`SpringBoard`/`QuartzCore` 走 8-bit `BGRA8Unorm` 零拷贝直出。
  - **实测**：跨 6+ 次重启、`t > 1500s` 运行期间 `AegirPoster` **0 崩溃**。
- **根因 2（`WidgetKit` 空白白框）**：通过 `AdrenoMetal` A/B 实机对比（Maps/Tips/Battery/Stocks 全正常）锁定为 `NativeMetal` 差异；跨仓对照 `Kerfand-UniXNU-fuxi` 后确认 `RenderBox.framework` 在 `MTLGPUFamilyApple3` / `iOS_GPUFamily3` 返回 `YES` 时启用了 Adreno 不兼容路径。
  - **修复**：在 `NativeAdrenoMetalV2.mm` 中对 `dladdr(__builtin_return_address(0))` 命中 `/RenderBox.framework/` 的调用方，于 `supportsFamily:`（`MTLGPUFamilyApple3`）和 `supportsFeatureSet:`（`2/5/8/12`）返回 `NO`。
  - **实测**：DPU 截屏确认 **Calendar（`FRIDAY 18 / No events today`）、Maps、Battery（`100%`）、Stocks** 均恢复正常渲染；保持 `air-cache.nmpack`（6434 着色器）100% 命中，无键盘编译卡顿。
  - **已知剩余小项（已精准定界）**：`Weather` 与 `Tips` 两款 `SwiftUI LinearGradient` 小组件底色在 `NativeMetal` 下仍显示品红（`(248, 11, 248)`）；A/B 实验已 100% 定位到 `RenderBox` `primitive_gradient_fragment` 的 `small_stops`（`GradientStopsSmall`，14 B 步长、`align=2`）——走 Direct ST6 UBO 时输出品红 `(248, 11, 248)`，单独切到 SSBO（`isam.v` 或 LSU `ldib`）时输出黄绿 `(211, 237, 0)` / `(227, 255, 0)`（`B == 0`），说明属 `UniXNU/NativeMetal` 对 14 B 步长 `packed_half4` 渐变停靠点缓冲区的上游待修项（已回退试验改动以保持 `air-cache.nmpack` 100% 温热）。

## 2. Track 2 — Wi-Fi `<redacted-ssid>` 扫不到根治（`a330ab0`）
- **底层取证**：`COM3 wifi-scan` 证实内核 `Ath12kWifi` 已收到 2.4G（`2442 MHz -30 dBm`）与 5G（`5240 MHz -30 dBm`）Beacon，但原始 IE 长度分别高达 **`529 B`** 与 **`503 B`**，被旧 `nw_bss_info.ie[384]` 硬截断产生尾部畸形 TLV，被 iOS `wifid` 静默丢弃。
- **修复**：
  - 将 `nw_abi.h`（仓内与 `.bk-cache/ath12k-work/Ath12kWifi`）`ie[384]` 扩至 **`ie[1024]`** 并重编 `libNuwaWifi`；
  - 在 `nw_mainline.c` 与 `NuwaWifiNet.cpp`（`fill_result()`）改为 **TLV 边界安全截断**；
  - 在 `NuwaWifiNet.cpp` `known[]` 补齐中国区 2.4G 信道 12/13（`2467, 2472`）与 5G 信道 52–144（`5260..5720`）；
  - `NuwaWifiNw.cpp` `WIFI_SCAN_NOW` 新增 `ie=%u` 输出。
- **实测**：
  - `WIFI_SCAN_NOW bss=17`：
    - `[05] 2442MHz -30dBm WPA2 ie=529 bssid=<redacted-bssid> ssid=<redacted-ssid>`
    - `[08] 5240MHz -30dBm WPA2 ie=503 bssid=<redacted-bssid> ssid=<redacted-ssid>`
  - Settings → Wi-Fi 列表实拍确认 `<redacted-ssid>` 及所有 `>384 B` Wi-Fi 6 AP 正常显示，`ctl=sess:1/conn:1/disc:0`、`dma_fail=0`。

## 3. Track 3 — 零额外功耗锁屏首帧充电状态 + USB 3 拍防抖（`e35c058`）
- **零功耗锁屏充电状态**：
  - `package/adsp/NuwaAdsp.cpp` 100% 保持原 `flips >= 4` 门限不动（避免低电量开机撞峰）；
  - `NuwaUsbDebug.cpp` 导出纯只读 `nuwa_usb_vbus_state()`（复用 PM8550B `PPID=0x729` `gHp.lastVbus`，0 额外硬件读写）；
  - `package/power/NuwaBattery.cpp` 在 ADSP 未就绪（`st < 5`）期间直接通过 `nuwa_usb_vbus_state()` 上报 `ExternalConnected` / `AppleRawExternalConnected` / `IsCharging`，ADSP 就绪后无缝切回完整 `qcom_battmgr` 遥测；
  - 新增 `testUsbVbusEarlyFallbackBeforeAdsp`，`tests/test_nuwa_battery.cpp` ASan+UBSan **`6/6 PASS`**。
- **USB 热插拔防误报插拔声**：
  - `NuwaUsbHotplugCore.h` 新增 `kNuwaVbusDropDebounce = 3u`（~360 ms），吸收 ADSP APSD SDP→CDP 切换瞬间 1 拍 `VBUS` 抖动，消除 Windows 反复 USB 断连提示音；
  - `tests/test_nuwa_usb_hotplug.py` **`3/3 PASS`**；实机 Boot #1 + Boot #2 均为 **`USB hp=2/1/1/1/1/0/0`**（`attachCnt=1, unplugCnt=0`）。

## 4. Track 4 — 移植 `enuma` `33dd7d3` 同构无锁 `last-hang` 现场快照（`1636c80`）
- 新增 `package/nuwa-usb-debug/NuwaLastHangCore.h`（`"NHNG"` 魔数、CRC32、无锁 `msgbufp` 16 KiB 尾部拷贝、`dc cvac; dsb sy; isb` PoC 刷写）、`NuwaGpuProbe.cpp` 导出 `nuwa_gpu_mmio_base/bytes`、`NuwaUsbDebug.cpp` 接入 `COM3 last-hang` / `last-hang klog` / `!!!FB` 及 panic 捕获，并统一 `reboot`/`fastboot` 走 `PSCI_1_1_FN64_SYSTEM_RESET2`。
- `tests/test_nuwa_lasthang.py` 主机单测 **`PASS`**。
- **待后续跟进**：SM8550 ABL 在 `PSCI_RESET2` 重启时仍清零了 `0xBAAF0000`（`Display Reserved` 尾部）与 `0xA6FE0000`（`DBI Dump` 尾部），后续需核查 SM8550 ABL 真正跨热重启保留的 `ramoops`/IMEM 物理地址。

## 5. 双启门禁实测摘要（`<nuwa-serial> slot b`）
- **Boot #1**：`DATA st=2 er=0`、`USB hp=2/1/11/1/1/0/0`、`PSCI mode=2 ready=1 att=7 pd=7 err=0`、`MEM 9214MB`、`WIFI ctl=sess:1/conn:1/disc:0 dma_fail=0`、`APPS staged=5/0`。
## 6. 升级 `UniXNU/NativeMetal@91d38c1e`（PR #78）+ `Allenwdk/NativeMetal@7f6c5695`
- 将 `NativeMetal` 升至上游最新 `91d38c1e`（PR #78：`air-to-nir` C ABI v6 / cache v12、`pm4-a740` in-pass SYSMEM barrier、MRT dirty mask），叠加移植 `Allenwdk/NativeMetal@7f6c5695`（disjoint slab 子区间 `resources_alias` 追踪、RO-aware `useResidencySet`、`_curBatchHasGpuBufferWrite` pre-render-pass 封装与 `prune_unwritten_device_buffer_access`），重编纯 v12 `air-cache.nmpack`（6434 着色器、`23.65 MiB`），并升级 `NuwaBootPrefs.c` 一次性 `chronod` 快照缓存轮转（`stale-cp3`）。
- 独立方案 B 审查（`方案 B 审查，未经 deep_reviewer`）结论 **`PASS`**。
- 实机 `<nuwa-serial> slot b` 验真：`GPU8 flt=0`、`AegirPoster` 0 崩溃、**天气 App 实时渲染恢复纯正平滑天空蓝渐变**（`(102, 122, 206) → (127, 149, 213)`）、Calendar/Maps/Battery/Stocks 全部正常；`chronod` 重绘后的 Weather/Tips 占位小组件底色仍为纯绿 `(1, 237, 1)`/`(0, 255, 0)`（属 `WidgetRenderer_Default` 归档 `RBDisplayList` 渐变占位独有路径，已安全停驻 `fastboot`）。
