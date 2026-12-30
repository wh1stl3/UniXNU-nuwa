# nuwa 16K 通用性能优化与诊断能力落地观测（2026-12-30）

## 1. 交付范围与构建产物
- 分支：`UniXNU-nuwa` `main`（`UniXNU-sm8550-common` 与 `uefi-nuwa` 保持各自 `feat/ios-18.6.2-22g100` HEAD）。
- 完整构建产物：`.cache/vendor_boot_ios18_16k_opt.img`（`100,663,296 B`，SHA-256 `3e4c1b3677435051253df72ee5b14505d0000f7f7c27ac35a863529f3eb48a2c`，`buildkit` 全节点 `xnu-objects`/`upstream-archives`/`board-*`/`kernel-link`/`prelink`/`payload`/`vendor_boot` `partial=false`）。
- 二分诊断实机镜像：`.cache/vendor_boot_ios18_16k_diag_mo0.img`（仅临时替换 `nuwa-panel-sleep=1` 为 `memory-outside=0`，`board.toml` 已恢复）。

## 2. 4 项实现与主机单测
1. **NativeMetal 跨 App 共享着色器缓存沙盒白名单与目录权限（`#52` 项 ②）**
   - `patches/xnu-11417/nuwa-metal-cache-access.patch`：补充严格 `/` 边界前缀校验、2 位十六进制分片（`00..ff`）、`com.nativeadreno.metal` / `pso-v2` / `pso-v1` / `air-v3` / `nircache` / `NativeAdrenoMetalV2-msl-modules` / `NativeAdrenoMetalV2-msl-cache` / `.nmpso` / `.nmir3` / `.tmp` / `.nm_probe` / `monolithic_metal.pcm` / `.pcm.tmp` / `.pcm.lock-*` / `modules.timestamp`（内核态使用 `strnstr`），补齐 `mac_vnode_check_unlink` / `mac_vnode_check_read` / `mac_vnode_check_setmode` 等全生命周期 VFS MAC 钩子，保持 O(1) `v_name`/`cnp` 预过滤。
   - `package/BootWatchdogPolicy.c`：幂等预建 `/private/var/mobile/Library/Caches/com.nativeadreno.metal/{air-v3,pso-v1,pso-v2,nircache}`（`501:501`, `0777`），不改祖先目录权限。
   - 新增纯 C11 `package/NuwaMetalCachePolicy.h` 与 `tests/test_nuwa_metal_cache_policy_host.c`（已接入 `.github/workflows/ci.yml`）。
2. **单线程冷启满载保频 + `qexp` 4 拍滑动窗 + 利用率采样前置（`#43` / `#44` / `#52`）**
   - `package/NuwaCpuFreqPolicy.h`：新增 `nuwa_cpufreq_cluster_util_pm()`（上限 `1000‰`）、`nuwa_qexp_window`（4 拍累计 `>= 2` 且 `d1 >= 350‰ || d2 >= 300‰` 门控）、`nuwa_cpufreq_single_thread_busy()`（`d1 >= 700‰ || d2 >= 650‰`）。
   - `package/CpuFreqProbe.cpp`：将 per-CPU 利用率采样前置到 `qexp` 窗口、`frameIdle250ms` / `quietIdle` 与 `memBcm`（`MC0`/`SH0`）降档判断之前。
   - 新增 `tests/test_nuwa_cpufreq_policy_host.c`（已接入 `.github/workflows/ci.yml`）。
3. **只读 `COM5 stall <name>` 线程抓栈探针与无锁 `COM5 prof`（`#44` / `#43` / `#52`）**
   - `patches/xnu-11417/nuwa-proc-thread-dump.patch`（已挂 `patches/xnu-11417/series`）：在 `osfmk/kern/task.c` 实现 `nuwa_dump_task_threads()`（最多 48 线程有界快照，先释放 `task_lock` 再格式化）、在 `bsd/kern/kern_proc.c` 实现 `nuwa_dump_proc_threads()`（支持大小写不敏感子串或精确 PID 匹配，`task_reference` 后即 `proc_rele` 避免锁序反转）。
   - `package/nuwa-usb-debug/NuwaUsbDebug.cpp`：接入 `kPendStall` / `stall <name>` 与纯原子无锁 `prof`（GPU/Wi-Fi/DDR/UFS 汇总）。
4. **`WifiNet.cpp` 扫频 generation 竞态修复与活跃期背景扫频节流（`#44` / `#52` 项 ⑤）**
   - 新增纯 C11 `package/NuwaWifiScanGen.h` 与 `tests/test_nuwa_wifi_scan_gen_host.c`（已接入 `.github/workflows/ci.yml`）。
   - `package/WifiNet.cpp`：`20 ms` / `350 ms` 缓存回调携带 generation，禁止在 `gHwScanActive` 为真时清零 `gScanning` 或误派发 `kEvScanDone`；补 `thread_call_allocate` 判空与 `thread_call_cancel`；导出 `nuwa_wifi_bg_scan_throttled` / `nuwa_wifi_scan_stale_ignored` 接入 `COM5 prof`。

## 3. 实机验证记录（`COM5` / `slot b`）
- **关键启动异常定位（`vm_resident.c:3044`）**：
  - 刷入 `opt` 后 `t≈26.1s` 退回 `fastboot`；回刷原版 `rc6`（`A5300A87…EACCDAA`）与 `rc5` 同样在 `t≈26s` 退回。
  - 通过 Webcam 录像抽帧确认 XNU panic 屏为 **`vm_resident.c:3044 Assertion failed: vm_page_lookup(object, offset) == VM_PAGE_NULL`**（`vm_page_insert_internal()`）。
  - 经 `Gemini Neon (High)` 离线深审 + 零重编 XNU 二分：`data-persist=0` 仍复现（排除 `userdata` 脏卷），**`memory-outside=0` 立即 `21.5s` 启动直达桌面**（`MEM max=10154MB out=0MB ref=0` 可用内存零损失）。
- **项 1（Shared Metal Cache）**：
  - `ls /private/var/mobile/Library/Caches/com.nativeadreno.metal` 实证 `pso-v2`、`air-v3`、`nircache`、`pso-v1` 均已自动创建；
  - 打开设置前后 `klog 32768` 零 `nativeadreno` / `metal` 沙盒拒绝。
- **项 3（`stall` & `prof`）**：
  - `stall SpringBoard`、`stall backboardd`、`stall wifid`、`stall bluetoothd`、`stall icon`、`stall Preferences` 与 `prof` 均稳定返回、零崩溃零卡顿。
- **项 4（`WifiNet` 扫频节流）**：
  - `WIFI st=17` 稳定关联；`PROF_WIFI s10=3 s86=0 t3=0 pc=1 air=2 bg_throt=1 stale_ign=0`。
- **项 2（静置功耗/温控与 4 轨 `COM5 fps` 速测）**：
  - 亮屏桌面静置自动回落最低档：`CPUFREQ d0:e1 c307 v0@307 d1:e1 c499 v12@1920 d2:e1 c595 v0@595 L3:e1 v0@307`；
  - 最终态：`BAT 100% / 4462mV / ma=0`、`THERM cpu=44.7C gpu=44.0C ddr=43.8C cap=100%/L8`、`ACM st=1 kb=1/2 pw=0`、`IOKIT busy=0 (quiet)`、`LAST_HANG none`、`crashes=0 failed=13 total=354`；
  - 4 轨 `COM5 fps`（含手势间隔 `650 ms` 静止期，仅作烟雾参考，待后续补凉态 `NUWABIN1 REPEAT` 精测对比 `rc6`）：`HOME_SWIPE10X avg=95.4 pk=111.0`、`CC_SWIPE avg=99.3 pk=119.9`、`TODAY_VIEW avg=38.6`、`APP_LIBRARY avg=20.2`。

## 4. `#44`（设置冷启异步蹦字）实机抓栈证据
- 点击设置图标后 `Preferences`（`pid=340`, `thr=5`）：`tid=0x1142`（`pri=47` 主线程）、`tid=0x117a`（`pri=47`）、`tid=0x11a7`（`pri=31`）3 个线程同时等在 `hint=2`（Mach IPC），`tid=0x1175`/`0x117d` 等在 `hint=15`（workqueue）；
- 同步 `iconservicesagen`（`pid=128`, `thr=3`）：全部线程仍处于 **`pri=4`（后台节流优先级）**，`tid=0x119c`（`pri=4`, `hint=10`）慢速响应图标请求。
- 本轮未在设置冷启路径上做未经 Webcam 逐帧验证的收口改动，`#44` 保持打开并更新证据至 `nuwa/ISSUES.md`。

## 5. `opt2` 增量收口：`#58` 根治连续双启、`#52` 项 ② 残余后缀、凉态 4 轨 `NUWABIN1 REPEAT` 精测与 `#44` 深审
- **构建产物**：`.cache/vendor_boot_ios18_16k_opt2.img`（`100,663,296 B`，SHA-256 `0142b7f434aeff3616e0737583f1d59352cc3c5b73ff2299c1db72575fc522eb`，`buildkit` 全 9 节点 `partial=false`，零环境 key 抖动）。
- **`#58` 根治（默认关闭 16K `outside memory` 采纳）**：
  - `patches/xnu-11417/nuwa-window-outside-memory-adoption.patch` 在 `arm_vm_outside_init()` 加入 `#if __ARM_16K_PG__ uint32_t wanted = 0; #else uint32_t wanted = 1; #endif`（不增加 `board.toml` `BOOT_ARGS` 长度；显式 `memory-outside=1` 仍可开启）。
  - **连续 2 次冷启实机验收（`slot b`）**：
    - Boot 1：直达桌面，`MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`、`COH -> on`、`ADDN 40/40 fail=0`、`DATA st=2 er=0`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`LAST_HANG none`、`crashes=0`、`BAT 100%/4468mV/ma=269`。
    - Boot 2（`COM5 reboot` → `fastboot set_active b && reboot`）：`t=22.5s` 直达桌面，`MEM max=10154MB out=0MB ref=0`、`ADDN 40/40 fail=0`、`DATA st=2 er=0`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`LAST_HANG none`、`crashes=0`、`BAT 100%/4454mV/ma=97`。
  - `#58` 已闭环并从 `nuwa/ISSUES.md` 删除。
- **`#52` 项 ② 残余后缀**：`nuwa-metal-cache-access.patch`、`package/NuwaMetalCachePolicy.h` 与 `tests/test_nuwa_metal_cache_policy_host.c` 补齐 `.idx.lock`（内核态 `strnstr`）与 `.mtlb`（ASan+UBSan+`-Werror` `PASS`）。
- **凉态 4 轨 `NUWABIN1 REPEAT` 精测对比 `rc6`（起始 `THERM 47.5/47.1/47.3°C`，`BAT 100%/4466mV/ma=-12`）**：

| 轨道 | `rc6` 基线 REPEAT | `opt2` REPEAT | 变化 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X` | `116.22 fps (1x=96.2%)` | `114.25 fps (1x=95.3%, p99=16.60ms, 1%low=60.24, seg#4/6=121.0 100%)` | `-1.97 fps`（基本持平） |
| `CC_SWIPE` | `118.44 fps (1x=98.1%)` | `114.46 fps (1x=96.2%, p99=16.56ms, 1%low=60.39, seg#5=121.0 100%)` | `-3.98 fps`（`seg#4 max=57.91ms`） |
| `TODAY_VIEW` | `93.48 fps (1x=80.6%, slow=80)` | `95.54 fps (1x=81.7%, p99=33.14ms, slow=76)` | `+2.06 fps (+2.20%)` |
| `APP_LIBRARY` | `72.09 fps (slow=105, ca_cpu_late=140ms)` | `92.60 fps (1x=71.3%, p99=24.80ms, max=33.05ms, slow=86, ca_cpu_late=0)` | `+20.51 fps (+28.45%)` |

  - 全部 4 轨慢帧 100% 归因 `gpu_fence_late`（`ca_cpu_late=0`）。
  - 测后桌面静置稳态：`CPUFREQ d0:v0@307 d1:v12@1920 d2:v0@595 L3:v0@307`、`BAT 100%/4462mV/ma=0`、`THERM 47.5/46.7/47.3°C`、`PROF_WIFI bg_throt=3 stale_ign=0`、`ACM st=1 kb=1/2 pw=0`、`IOKIT busy=0 (quiet)`、`crashes=0 failed=12 total=352`。
- **`#44` 离线深审结论（`Gemini Neon (High)`）**：核查全部 147 个 XNU 补丁与 `userland/NuwaAppleID.mm`，确认无补丁抑制 QoS/turnstile/importance 继承；`iconservicesagen` 全员 `pri=4`（`MAXPRI_THROTTLE`/`TH_BUCKET_SHARE_BG`）属 iOS 18 `DARWIN_BG` + 异步 XPC 原生语义（连带受限于 E 核与 `TIER3` I/O 节流，且 `arm64-ui-critical-tg-ageout` 对 `BG` 桶不生效），`lsd.iconscache` 缓存已完整落盘（上百 `.isdata` + `626,688 B store.index`），`wifid`/`bluetoothd` 已豁免 E-only 且 `WifiNet` 扫频竞态已闭环。设置冷启分批回填属 iOS 18 `Preferences` 框架懒加载与多守护进程异步回调固有行为，XNU/板级侧无安全最小根因改动可彻底消除蹦字（未宣称闭环）。
