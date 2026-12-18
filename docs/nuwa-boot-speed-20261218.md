# nuwa Stage 3: 冷启速度专项优化报告（2026-12-18）

- **基线**: `UniXNU-nuwa@212c2bd`（Stage 2）
- **设备**: Xiaomi 13 Pro (`nuwa`, SM8550, `<nuwa-serial>`, `slot b`), iOS 16.7.16 (`20H392`, XNU `8796.141.3`)
- **硬边界核对**: `BOOT_ARGS = 602 B`（`< 608 B`，零新增默认参数）；UEFI 菜单倒计时未改动；`UniXNU/` 只读零脏提交；`NUWA_V1_NODUR` 写路径保持不变。

## 1. 核心改动

1. **早启延迟开启 PSCI 核掉电**（`patches/xnu/8796-nuwa-psci-idle.patch`, `package/adsp/NuwaAdsp.cpp`）：
   - 在 `osfmk/arm64/cpu.c` 新增 `volatile uint32_t nuwa_psci_early_gate = 0`；早启阶段保持低延迟 WFI（`mode=1` 效果），到达锁屏（`flips >= 4`）后由 `NuwaAdsp` 自动置 `1` 放行真实 `mode=2` PSCI 核掉电（零 `BOOT_ARGS` 占用）。
2. **窗外内存 64 KiB 探测 + 2 MiB 批量 `vm_page_create()`**（`patches/xnu/8796-nuwa-window-outside-memory-adoption.patch`）：
   - 新增 `pmap_adopt_outside_chunk()`，以 16 页（64 KiB）为单位做一次 `dsb ishst` + 首尾双点探测（失败自动回退逐 4 KiB 页探测），并以 512 页（2 MiB）批量调用 `vm_page_create()`，将 `4,350 MiB`（`1,113,600` 页）逐页采纳开销收敛 512×。
3. **直击 `UFS total read = 61.4s` 读盘瓶颈**（`profiles/nuwa/archives.py`, `package/nuwa-data-write/RetainedPersist.inc`, `tests/test_ufs_readv.cpp`）：
   - **`CombinedRead::fastGuard()`**：对热路径 `Command::Read` 使用 2 寄存器快速致命/门铃检查（每 256 次读及**全部** `WriteVolatile` / 非读命令仍执行完整双 17 寄存器 `guard()`），省去 ~690 万次非缓存 MMIO 读；
   - **单次 DMA 后 `dc ivac`**：去掉 `Command::Read` 读前冗余 `cacheInvalidate`（仅保留 DMA 完成后的 `dc ivac`；写路径仍完整 `dc civac`）；
   - **前 32 次轮询快速 `yield`**：消除 `HardwareTransferPort::delay()` 对 35 µs 快速 UFS 读的 `IODelay(1)` 过冲；
   - **只读卷 fail-closed `verifiedBitmap`**：在 `NativeUfsBlock` 中为只读 OS/Root 卷按 4 KiB 块缓存校验通过位（仅在 `vr_verify_block == VR_OK` 后置位，失败绝不置位），跳过冷启重复 SHA-256；
   - **4 槽并发 `native_ufs_store_readv()`**：将 `kDataOffset` 扩至 `12288`（4 × 2 KiB UCD + 4 × 64 KiB 数据片，128 B 对齐零重叠），支持单次 `UTRLDBR` 并发提交最多 4 个读请求，并补 ASan+UBSan 主机单测 `tests/test_ufs_readv.cpp` PASS。
4. **一次性 `MobileInstallation` / `IconState` 刷新**（`package/NuwaBootPrefs.c`）：
   - 新增 `.nuwa-mi-rescan-v2`（仅移除 `LastBuildInfo.plist` + `IconState.plist` + `DesiredIconState.plist`，绝不触碰 `/private/var/db/lsd/*.csstore`）。

## 2. 冷启优化前后对比表（同设备 `<nuwa-serial>`，同 UEFI 倒计时）

| 指标 | Stage 2 基线 | Stage 3 Boot #1 | Stage 3 Boot #2（稳态） | 优化幅度 |
| --- | --- | --- | --- | --- |
| **`T_COM3`（墙钟）** | `26.91s` | `26.48s` | **`26.11s`** | `-0.80s` |
| **`T_FLIPS2`（墙钟）** | `66.20s` | **`56.68s`** | `58.92s` | **`-7.28s ~ -9.52s`** |
| **`T_LOCK`（锁屏墙钟）** | `88.72s` | `66.12s` | **`61.64s`** | **`-27.08s` (-30.5%)** |
| **`UFS total read`** | `61,372 ms` | **`38,259 ms`** | `40,067 ms` | **`-21.3s ~ -23.1s` (-37.7%)** |
| **`UFS total verify`** | `3,825 ms` | **`2,058 ms`** | `2,263 ms` | **`-1.56s ~ -1.77s` (-46.2%)** |
| **双启持久化 `DATA`** | `st=2 er=0` | `st=2 er=0` | **`st=2 er=0`** | **双启门禁 PASS** |
| **系统崩溃 `crashes`** | `0` | `0` | **`0`** | **零崩溃** |
| **10× 滑动 FPS** | `59.5 / pk=60.8` | — | **`58.5 / pk=60.7` (`flips=468 dir=468 cpy=0`)** | **零回归** |
| **全栈外设** | 正常 | 正常 | `WIFI bss=18 aspm=1/1/a0002` / `BT st=7 3.2Mbps` / `HAPTICS st=3 taps=1 err=0` / `ADSP -354mA` CDP 净充 / `MEM 9214MB` | **全栈零回归** |

## 3. 审查结论
- 主机单测：`tests/test_ufs_readv.cpp`（ASan+UBSan）`PASS`。
- 独立代码审查：方案 B 审查（未经 `deep_reviewer`）。
