# nuwa 一包通刷全系存储配置（D10 稀疏 Data 卷自动扩容）验证记录（2026-12-19）

## 1. 目标与架构
按 `../docs/decisions.md` D10 为小米 13 Pro（`nuwa`，`8+128 / 8+256 / 12+256 / 12+512`）落地「**1 份基础稀疏 `DBRDISK1` 种子 + 多档极小页差量 `NUWADLT1`（`data-deltas.bin`）**」一包通刷方案：
- 档位优先级（按 `userdata - SHNGROOT - 4 MiB Guard - log-reserve - 位图开销` 从高到低匹配）：**`450 GiB`（512GB）→ `210 GiB`（256GB 主档）→ `206 GiB`（256GB 闪存批次兜底）→ `92 GiB`（128GB）**；若连 `92 GiB` 也放不下，严格 fail-closed 拒挂（`reject 16`），绝不覆盖 `SHNGROOT`。
- 保持 `BOOT_ARGS = 602 B < 608 B`（零新增默认参数；仅保留可选调试覆盖 `nuwa-data-gib=<N>`）、UEFI `timeout = 3` 不动、`UniXNU/` 零修改、零 Apple 二进制进 git。

## 2. 构建期派生与 `NUWADLT1` 生成
- **来源与许可**：基于 `UniXNU-upstream/scripts/seed-data-grow.py`（`diskutil apfs resizeContainer`）与 `UniXNU/drivers/DarwinBoot/Test/packed_ramdisk.py`（`DBRDISK1` / `SHNGSEED2`）；新增 `scripts/build_nuwa_data_deltas.py`（`BSD-2-Clause-Patent`）。
- 在 `macos-vm`（macOS 15.8.3）从 `out/apple-inputs/scratch-data-skip-setup-20h392.img`（`8 GiB` 基础 skip-setup 种子，`SHNGSEED2 = a826f6c7744e1e1bc0a77a56956a07bb4f4ce516fbe04e8e74a140f6be2f7434`）派生 4 档合法 APFS 稀疏种子并逐一通过 `fsck_apfs -n`（`ContainerUUID = 54F5B1EE-CCC7-4120-B931-1E957A184FDB`、`APFSVolumeUUID = B0E0F71F-A265-4038-8F5C-6D3632859DEF` 全部保持不变）：
  - `450 GiB`：`483,183,820,800 B`、`932` 非零页、`44` 条 delta 记录、zlib 压缩 `9,851 B`、`SHNGSEED2 = 7825ecce9ef0d095778a9e1bc0e86f8b1985275445da1404953aec650d66d86d`
  - `210 GiB`：`225,485,783,040 B`、`917` 非零页、`29` 条 delta 记录、zlib 压缩 `5,897 B`、`SHNGSEED2 = 4092940b227f8a31f98651daff3f887a76d154a84192c9d9b44cb06f94dd6c69`
  - `206 GiB`：`221,190,815,744 B`、`917` 非零页、`29` 条 delta 记录、zlib 压缩 `5,844 B`、`SHNGSEED2 = d4c5cbf6cc4ca895231711ac7dd928e4f23808b6aac370252a8383bdb64c8fb7`
  - `92 GiB`：`98,784,247,808 B`、`909` 非零页、`21` 条 delta 记录、zlib 压缩 `3,841 B`、`SHNGSEED2 = 3b693ad21d8143ab566a07de64926a43614bcbafd8aa7d4ea43b1b1eeff18d91`
- 产出 `out/nuwa-data-deltas/data-deltas.bin`（总计 **`25,745 B`**，SHA-256 `4441ac8bd302aecf80e3272a51fede4148a2b8293ad3733cb3b945a59dcd0fcf`），经 `profiles/nuwa/archives.py` 内嵌进 `libNativeRamBlock.a`，`payload-0.bin` 剩余 `233,472 B`。

## 3. 内核实现与主机单测
- `package/nuwa-data-write/RetainedPersist.inc`：
  - 新增 `persistEnsureIdentityLocked()` 与 `native_ufs_store_avail_blocks()`，在 `NativeRamBlock::start()` 阶段动态探测 LUN0 GPT `userdata` 可用空间；
  - 移除 `persistCheckMediaLocked()` 中的固定 `2 GiB (v1Blocks)` 长度断言，保留主/备 GPT 与 `placement()` fail-closed 边界门禁；每次开窗实读 LBA 1/2/backup，避免缓存标志跳过 GPT 读取。
- `package/nuwa-ramblock/NuwaDataDelta.h` & `NativeRamBlock.cpp`：
  - 解析 `NUWADLT1` 并按可用空间自动选档，`libkern/zlib.h` 解压后通过 O(N+M) 归并构造 `SeedDisk`，强校验 `target_seed_sha256`；任意损坏/越界均 fail-closed 拒挂（`reject = 16/17`）。
- `package/nuwa-ramblock/PersistOverlay.h`：
  - 位图首次清零写与重启恢复读改为 `128` 块（`512 KiB`）批量传输，并使用 64-bit `__builtin_popcountll` 统计已写页数。
- 主机测试 `tests/test_nuwa_data_deltas.py`（Python 逐页还原 + `clang++ -fsanitize=address,undefined -Wall -Wextra -Werror`）：`CPP_DATA_DELTAS_OK` / `PY_AND_CPP_TESTS_PASS` 全过；Scheme B 静态代码审查 `PASS`。

## 4. 实机双启验收（`<nuwa-serial>`，`slot b`，256GB 机型）
- **Boot #1**（首次切换 `210 GiB` 自动重建 overlay）：
  - `DATA st=3 hdr=1 gpt=0/0 gib=210 lba=63bd6a pgs=55050240 pres=214389 ld=17 wr=218406 er=0 bm=4858us rej=0 why=ok auto=done0`
  - 自动命中 **`210 GiB`**（`55,050,240` 个 4 KiB 逻辑页），位图清零写耗时 **`4,858 µs`**，`er=0`、`crashes=0`、`flips=4` 成功进锁屏；`APPS staged=5/0`。
- **Boot #2**（`COM3 reboot` 暖重启持久化与耗时验收）：
  - `DATA st=2 hdr=0 gpt=0/0 gib=210 lba=63bd6a pgs=55050240 pres=231662 ld=23078 wr=15224 er=0 bm=4751us rej=0 why=ok`
  - 稳定复命中 **`210 GiB`**，`st=2 hdr=0` 持久化恢复，`er=0`、`crashes=0`、位图读取+popcount 耗时 **`4,751 µs`（4.75 ms）**，内核开机至锁屏 `63s`（墙钟 `77s`，含 UEFI 3s 菜单），无回归。
  - 全栈零回归：`DISP flips=3 dir=3 cpy=0`、`DPU v0=0ada0282`（QSEED3Lite）、`PANEL mode=121 te=16507->8256us`（120Hz）、`MTL op=2 nr=2 s=4/0 o=backboardd`、`WIFI st=12 ctl=sess:1/conn:1/disc:0`、`BT st=7 qbt=2/0/1/1`、`HAPTICS st=3`、`FTS s4/4`、`AES aks=8`、`BOOT_ARGS = 602 B`。
