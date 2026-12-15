# nuwa 多核 SMP、Data 持久化兼容、桌面 App 图标格/Dock 与设置应用实机记录（2026-12-15）

- **设备**：Xiaomi 13 Pro (`nuwa`, SM8550, serial `<nuwa-serial>`, slot `a`), iOS 16.7.16 (`20H392`), XNU `8796.141.3`。
- **审查口径**：方案 B 审查 PASS（`reviewer` 覆盖 `BootProgress.c` / `RetainedPersist.inc` / `nuwa_watchdog_policy.c` / `adt.py` / `payload.py` / `variant.json` / `tests/test_nuwa_buildkit.py`，未经 `deep_reviewer`）。

## 1. 关键修改
1. **`display` 329 panic 修复与 1 秒 banner 刷新**（`package/boot-progress-r12/BootProgress.c`、`profiles/nuwa/archives.py`）：
   - `boot_progress_prepare_scanout()` 改为有界 `assert_wait_timeout` + `thread_block`（`render_busy` 250×2 ms、`pulse` 100×2 ms），超时清 `display.yield_requested = 0`，消除多核下 swap 阻塞导致的 slot 329 panic；
   - `crash_banner()` 刷新周期由 2s/10s 调整为 1s；`NuwaHidStandin.cpp` / `NuwaTouchProbe.cpp` / `NuwaButtons.cpp` 补齐 `__ATOMIC_RELEASE`/`__ATOMIC_ACQUIRE` 内存序。
2. **多核 SMP 与 UFS Data 持久化并发修复**（`patches/xnu/8796-nuwa-smp-max-cpus.patch`、`package/nuwa-data-write/RetainedPersist.inc`、`profiles/nuwa/{payload.py,archives.py,variant.json}`）：
   - `board_config.h` 提升 `MAX_CPUS` 4 → 8；
   - 根因定位双核 `SpringBoard` `___ulock_wait` 与 `lsd sig11`（`performSystemContentSave:`）：`RetainedPersist.inc:171` 原先在 `sheng-smp` 存在时返回 `0` 静默禁用 UFS Data 持久化，使 `NativeRamBlock` 退化为只读返回 `kIOReturnNotReady`。移除该互斥检查后（所有 UFS 命令已受 `gHost.lock` / `gate` 单向锁序保护），多核下 `DATA st=2` 热启动持久化恢复正常；
   - 启动参数对齐 `fuxi`/`sheng`：`sheng-smp=1 armcpu-spi-ipi=1 cpus=8` + `nuwa-lite=2`（替代 56 B `disable-jobs=com.apple.iconservices.iconservicesagent`）。
3. **LaunchServices / Containers 目录补齐与 `CoreUI` 绕过**（`package/nuwa-watchdog/nuwa_watchdog_policy.c`、`profiles/nuwa/adt.py`）：
   - `nuwa_ensure_ls_dirs()` 在 `launchd` 前幂等创建缺失的 `/private/var/containers/{Bundle,Data}/*`、`systemgroup.com.apple.lsd.iconscache/Library/Caches`、`/private/var/mobile/Containers/*` 与 `LaunchServices`/`IconsCache`（仅对新建目录设 `0:0`/`501:501` `0755`，不覆盖已有目录）；
   - `adt.py` 保留 `ls_fixup`（`1c779c4`、`1bfb074`）并补充 20H392 `CoreUI` 4 字节绕过（`dyld_shared_cache_arm64.09,375dc00,e8d70294,e0031faa`）。

## 2. 实机观察（`<nuwa-serial>`）
1. **双核 SMP 首进锁屏**（`eb6d720797f5b72655d802f6d7854b5fe9fd10cbc5ca158cc6b9303c323b2030`，`cpus=2`）：
   - `t=131s` 进 iOS 16.7.16 锁屏（较单核 ~150s 更快），`LOAD user=38% sys=61% idle=0% (ticks 197)`（双核 2×100 Hz），`SCHED >50ms=0`（`mean_late_us=930`）；
   - `GPU1 DATA st=2 hdr=0 gpt=0/0 lba=38bc3ba`、`GPU2 wr=17248 sy=1367 er=0`、`SpringBoard n=29 w=21 r=8`、`LSD p93 t1/5 W`、`TOUCH st=5 ok=499 err=0`。
2. **`cpus=8` 进桌面首次出现 App 图标格/Dock 并打开「设置 → 通用」**（`3df06e121a9d718c8b5997b55c1c82d9dc573552ea691adabc53c796b9188c9b`，`cpus=8`）：
   - `t=138s` 进桌面，`LOAD user=14% sys=23% idle=61% (ticks 402)`（实测 4 核 100 Hz 在线，另 4 核待查），`SCHED >50ms=0`（`mean_late_us=949`），`UFS total verify=4228ms`，`GPU2 wr=37745 sy=3841 er=0`，`TOUCH st=5 ok=5485 err=0`；
   - 桌面首次出现圆角方形 App 图标底板（`nuwa-lite=2` 禁用 `iconservicesagent` 故为白色占位）及底部圆角 Dock；
   - 触控点击进入 **「设置 → 通用」（`Settings` → `General`）** UI 正常渲染并响应；点击「关于本机（`About`）」后卡顿并触发 `SpringBoard p27` 退出重启回到锁屏（`SB 304:RUN bbd=301:RUN`），原因待后续排查。
3. **默认构建恢复紧凑 banner**：归档前移除临时 `banner-compact=0`，保持锁屏/桌面清爽显示。
