# nuwa Stage 4 — 存储追平（`RamBlock@847e720` + UFS 512 KiB 2-PRDT + Cache 收窄 + `MNTK_SSD`）（2026-12-18）

- **基线**：`UniXNU-nuwa@b26def6`（Stage 3）+ `uefi-nuwa@010768e` + `DarwinBoot@59fcf5d`
- **构建产物**：`vendor-boot-0.bin` SHA-256 `aa059c0528b3e1036c01b5dc78826d13266bb79260972847de72093d388dcd86`（已固化 `<nuwa-serial> slot b`）
- **`BOOT_ARGS` 字节数**：**`602 B`**（`< 608 B` 硬红线，零新增）
- **只读约束**：`d:\Code\PortingiOS\UniXNU/` 零脏提交（`DirectDisk.h` / `PersistOverlay.h` 自 `UniXNU/drivers/RamBlock@847e720` 同步至 `package/nuwa-ramblock/`）
- **独立审查**：方案 B 审查（未经 `deep_reviewer`），结论 **`PASS`**（锁顺序无死锁、2-PRDT 符合 UFSHCI 18-bit 限制、ARM64 cache coherency 覆盖全部 7 类 UFS 命令）。

---

## 一、改动清单

### 1. `RamBlock` `4be2d7e → 847e720`（`package/nuwa-ramblock/`）
- 同步上游 `UniXNU/drivers/RamBlock@847e7207056bd9d2b93543b43cc272fdf6ebf57d`（BSD-2-Clause-Patent）的 `DirectDisk.h` 与 `PersistOverlay.h`，并将并发直连引擎合并至 `package/nuwa-ramblock/NativeRamBlock.cpp`（完整保留 `NUWA_V1_NODUR`、`V1ResetMarker`、`nuwaV1WriteFailure`、`NUWA_DATA_CANDIDATE` 与 `sheng-data-reset` / `data-reset`）：
  - `kStagePages = 64`（256 KiB/槽）× `kStagePool = 16`（4 MiB 并发池）、`kRanges = 32` 范围锁；
  - `doAsyncReadWrite()` 在 `direct` 模式下释放全局 `gate` 并进入并发 `directReadWrite()`（无锁并发读 + 范围锁并发写 + `bitLock` 串行 `overlay.commitRun`）；
  - `start()` 公布 **`MNTK_SSD`**（`kIOPropertyMediumTypeSolidStateKey`）与 **4 MiB 传输上限**（`kIOMaximumByteCount{Read,Write}Key` / `kIOMaximumBlockCount{Read,Write}Key` / `kIOMaximumSegmentCount{Read,Write}Key`）；
  - 导出 `native_data_io_*` 原子遥测计数。

### 2. UFS 单次传输 `128 KiB → 512 KiB`（2-PRDT）+ ARM64 Cache Maintenance 收窄（`profiles/nuwa/archives.py`、`package/nuwa-data-write/RetainedPersist.inc`）
- `RootTransportLayout.h`：`kDataMax` 由 `131072`（128 KiB / 32 块）提升至 **`524288`**（512 KiB / 128 块），同步更新 `RetainedPersist.inc` `static_assert(persistMax == 128)`（满足 `NuwaData::write10` `uint8_t blocks <= 255`）。
- `encode()`：按 UFSHCI 18-bit PRDT 单条上限 `262144 B`（256 KiB）自动拆分 1–2 条 PRDT（`prdCount = (n + 262143U) / 262144U`），UCD 清零覆盖 `(kPrdtOffset + 32) / 4`。
- `issue()` ARM64 cache maintenance 收窄：
  - DMA 前：仅 `dc civac` UTRD(64 B) + UCD(64 B) + PRDT(64 B)，`dc ivac` RSP(512 B)；数据区读路径仅 `dc ivac`（省去无效写回），写路径 `dc civac`。
  - DMA 后：仅 `dc ivac` RSP(512 B)，数据区仅在 `toHost`（读）时 `dc ivac`（写路径零多余失效）。
- `NativeUfsBlock::start()`：同步公布 `Solid State`（`MNTK_SSD`）与 4 MiB 读传输上限。

---

## 二、验证结果

### 1. 上游 `RamBlock@847e720` 主机单测（ASan + UBSan）
- `concurrent`: **PASS**（4 writers × 4000 rounds + 3 readers + 20 crash snapshots）
- `direct`: **PASS**（runs, partial pages, seed immutability, reopen, readv fallback）
- `persist`: **PASS**（overlay header, bitmap, write order, stale seed kept, reset gate）
- `writeback`: **PASS**（7399 flushes, 379 failed flushes, 4427 power losses）

### 2. `<nuwa-serial> slot b` 双启持久化门禁与全栈回归验收
- **Boot #1**：刷入 `vendor_boot_b` → 进锁屏 → `wifi-scan` + 10× 连续滑动 → `reboot-fastboot` → `set_active b` + `reboot`。
- **Boot #2（二次重启持久化 + 10× 滑动 + 全栈核验）**：
| 维度 | Boot #2 实机遥测结果 | 判定 |
| --- | --- | --- |
| 持久化 & 崩溃 | `DATA st=2 hdr=0 gpt=0/0 lba=38bc3ba`, `pres=755196 ld=41336 wr=28608 sy=3538 er=0`, `crashes=0`, `exits=6` | PASS |
| UFS 吞吐对比 | 启后总请求 `227,585 → 212,196`（512 KiB 合并），滑动突发读 `1858 blocks / 260 ms`（`140 µs/block`），零错 | PASS |
| 10× 连续滑动 & VBlank | **`fps=59.9 dir_fps=59.9 pk=60.9/60.9 flips=278 dir=278 cpy=0`**, `VB en=1 arm=1 irq=310 sp=0 flt=0` | PASS |
| Wi-Fi (`Ath12kWifi`) | `st=12`, `mhi=201 ee=2 flt=0`, `aspm=1/1/a0002`, `ctl=sess:1/conn:1/disc:0`, `dma_fail=0`, **`WIFI_SCAN_NOW bss=13`**（2.4G+5G） | PASS |
| 功耗 & 温控 & 供电 | 静置 `CPU d0:307 d1:499 d2:595 L3:307 gpu:220(L1)`、`THERM cpu=36.9C`、`BB st=0`、`PSCI att=164 pd=164 err=0`、`MEM 9214MB`、`ADSP bat=100% 4451mV -357mA (t1,3/b3,0)`（BC 1.2 CDP 净充留驻系统） | PASS |
