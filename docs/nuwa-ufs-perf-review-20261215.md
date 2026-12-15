# nuwa UFS 性能跨仓核查（2026-12-15，只读）

状态：`ufs-scout`（task-4）只读核查完成；未修改代码、未构建、未刷设备。主机/文档证据已 static 核对；实机数字来自 lead 转述的本轮视频观察，待独立复核。

## 1. 结论先行

1. **当前 nuwa UFS = 上游 ShengUfs `99d8bcd3` + retained 拼接**（构建时由 `profiles/nuwa/archives.py` 从 tar 解出并就地改写），读路径是单槽、轮询、全局锁、逐 4K SHA-256、无预读/无缓存/无已验证位图；128 KiB 单 PRD。
2. **本轮 lsd 长停滞（t=264–480 s）不是 UFS 带宽造成**：该阶段 lsd 在 MobileGestalt/ICL/XPC 链，UFS 窗口多次仅 0–8 blocks；SpringBoard `_systemAppInfo==nil` → `removeObject:nil` 也不是 UFS 错误（UFS failures/integrity=0）。因此 **UFS 优化不是交互主线的第一优先级**。
3. **最值得先做的不是大改传输，而是**：
   - 先补齐诊断拆分：`gHost.lock` 等待 vs 服务时间、轮询次数、请求大小直方图、重复/顺序读取、窗口 `dt`、写命令对读的干扰；
   - 做第二次连续 warm 启动（`data_reset=false`）对比累计读取量、lsd 是否仍需重建 LS DB（warm 首帧约 3 GB 读取，需先排除“每次 warm 都在重建 LS/ICL”）。
4. 低风险项：收窄 `CombinedRead::issue` 的 cache maintenance（C1）；若确认重读率高，再以 opt-in 方式评估 verified bitmap（V1）；若轮询/小块问题被数据证实，再评估有界自旋（P1）、只读窗口预读缓存（R1）或 256 KiB 单 PRD（M1）。
5. **不建议本阶段做**：多槽/中断完成、SMMU/IOMMU 改写、时钟/PHY/HS Gear/reset 重训、零拷贝、SHA-256 硬件重写。官方 UniXNU 与同 SoC 的 fuxi 均以 128 KiB/单槽/逐块校验推进到桌面/锁屏；enuma 的 512 KiB/2-PRDT 与 verified bitmap 来自本地修改快照，非已证生产基线，只能作方法参考。

## 2. 当前实现要点（宿主/源码可核对）

- 来源：`profiles/nuwa/archives.py:27` 固定 `../offline-sources/nuwa-core/ShengUfs-99d8bcd3-git-archive.tar`；构建时 `splice_smmu_takeover()` + retained 拼接。无独立 `drivers/ShengUfs`。
- 读链：`NativeUfsBlock::doAsyncReadWrite` → `ufsReadWindow`（持 `windowLock`）→ `hostRead4k`（`IOLockLock(gHost.lock)`）→ `retainedReadLocked()` → `CombinedRead::issue(Command::Read)`（3 次 ownership `guard()`，每次 16 个 MMIO 读）→ `TransferPoll` 轮询（`IODelay(2)`）→ 逐 4K `vr_verify_block()` SHA-256 → copy。约 50 次 MMIO 读/命令。
- 上限：`kDataOffset=8192`、`kDataMax=131072`、`kDmaBytes=139264`，单 PRD；每命令最多 32×4K。
- 计时口径：`native_ufs_read_ticks` 覆盖 `gHost.lock` 等待 + guard/encode/cache + 轮询 + memcpy；**不含** `windowLock` 等待、verify、写锁；`native_ufs_verify_ticks` 只含 SHA-256；显示 `reqs` 对窗口读路径基本等于 READ 命令数，`blocks` 是 4K 校验次数。
- 写路径：retained V1-NODUR，`write10` 清 FUA；`native_ufs_store_sync()` 不发 SYNCHRONIZE CACHE；Data 行 `wr` 是页数、`sy` 是请求数（非 UFS 命令数）。写与读共享 `gHost.lock`，写时间不出现在 UFS 行。
- 诊断：`UFS since last` 是距上次绘制增量；首帧可能是自启动累计；80 列会截掉行尾 `| total ...`。`LOAD` 是所有核 CPU ticks 比例，不是 UFS 占比；`SCHED` 是 30 ms 定时唤醒迟到。

## 3. 本轮读数判读

| 窗口 | reqs | blocks | blk/req | read µs/req | verify µs/blk | 说明 |
|---|---:|---:|---:|---:|---:|---|
| warm t≈101 首帧 | 130,036 | 748,077 | 5.75 | 243 | 6.58 | 约 3.06 GB；可能是自启动累计，需 `total`/下一帧确认 |
| warm t=120 | 4,690 | 6,833 | 1.46 | 209 | 7.02 | 小请求为主，命令激活吞吐 ~29 MB/s |
| warm t=140 | 255 | 282 | 1.11 | 173 | 7.09 | 更小请求 |
| warm t=150 | 1,983 | 2,600 | 1.31 | 2,685 | 6.92 | read 含锁等待/排队，不能当 5.3 s 设备忙 |
| warm t=154 | 810 | 992 | 1.22 | 320 | 7.06 | |
| cold t=1292 | 2,052 | 2,985 | 1.45 | 806 | 7.04 | |
| cold t=1294 | 2,685 | 3,614 | 1.35 | 399 | 6.92 | |

- 校验单价稳定约 6.6–7.1 µs/4K；warm 首帧 verify 4.9 s、cold 总 verify 5.7–6.0 s，均远小于启动时间；它优化的是 CPU/锁持有时间，不是长启动的主因。
- 小请求（1–1.5 blocks/req）下单位字节成本高；累计 5.75 blocks/req 时命令激活期吞吐可达约 97 MB/s。是否值得合并/预读取决于请求直方图与顺序/重复性（目前未知）。
- **证据不足**：`read` 中设备服务 vs `gHost.lock` 等待的占比；首帧是否累计；重复读率；写干扰；链路/HS Gear 速率。

## 4. 跨仓对照

- **官方 UniXNU/ShengUfs**：与 nuwa 同源 `99d8bcd3`，单槽轮询、128 KiB、逐块 SHA-256，无位图/预读；官方端口可推进到锁屏/桌面。
- **fuxi（同 SM8550）**：`NativeUfs` + `--verified-root` 同样 128 KiB/单槽/逐块校验，已到桌面/锁屏；其 `ufs-speed-gear` 补丁是 UEFI 速度条动画，不是 UFS HS Gear。
- **enuma**：候选快照 `shengufs-r64-source-20261129` 有 512 KiB/2 PRDT、verified bitmap、收窄 cache maintenance；但来源是本地修改快照，不是可解析上游 commit，且另有全量输入快照仍是 128 KiB/无位图。**仅方法参考；不得复制资产/固件**。
- **nuwa 历史结论**：`reqs` 对当前窗口读路径基本是 READ 命令数（旧文档中“blk/req 不是 UFS 命令数”需要修正/限定）；旧轮次“UFS 不是 lsd 卡点根因”的判断与本轮数据一致。

## 5. 优化候选与推荐顺序

| 顺序 | 项 | 内容 | 风险/成本 | 判据 |
|---|---|---|---|---|
| 0 | **D1** | 诊断拆分：wait/service、polls、blocks 直方图、重复/顺序计数、窗口 dt、GPU2 写干扰、compact total 行 | 低；不改 I/O | 先拿到数据，决定后面所有项 |
| 0 | **Q1** | 不改代码 A/B：`banner=0`、`diag_sb=false`、再跑一次 warm 启动，判断 `LOAD sys` 与 LS 重建 | 低 | 归因渲染/诊断/LS 持久化 |
| 1 | **C1** | 收窄 cache maintenance（clean 仅 UTRD 64 B + UCD/PRDT + 写方向 data；invalidate 仅 response 512 B + 读方向 data） | 低–中 | 无 failures/integrity 增加，read 不升 |
| 1 | **V1** | opt-in verified bitmap，命中跳过 SHA-256，失败不置位，分配失败 fail-closed/回退 | 中；校验契约需 reviewer | 重读率高时才有收益；否则不做 |
| 2 | **P1** | 有界自旋轮询实验（默认关；当前 `IODelay(2)` 走 timer/thread_block） | 中 | 仅当 D1 证明 polls/等待显著且 service 可降 |
| 2 | **R1** | 只读窗口小块缓存/预读（默认关） | 中–高 | 仅当 D1 证明顺序/重复局部性；否则不做 |
| 2 | **M1** | 128→256 KiB 单 PRD（persistMax 32→64） | 低–中 | 仅当直方图显示 32-block 截断占比高 |
| — | 暂缓 | 512 KiB/2 PRDT、多槽/中断、SMMU、时钟/PHY/HS Gear、零拷贝、SHA-256 重写 | 高 | 无证据前不做 |

注意：`sheng-log=1` 会让 `RetainedPersist.inc` 的 Data store mode 变为 0，不能在与持久化验证同时使用；`nuwa-ufs-neon` 当前不在构建路径中，不能当现有校验加速。

## 6. 建议的下一步验证

1. 连续第二次 warm 启动（`data_reset=false`），记录可读的累计 UFS、lsd 是否仍 `ICL/scan`、锁屏到达时间；确认 3 GB 读是否每次重复（LS DB 持久化问题）。
2. `banner=0` / `diag_sb=false` 归因 `LOAD sys`；再决定 D1。
3. 若继续 UFS 优化：先 D1，再按数据选择 V1/P1/R1/M1；C1 可低风险并行。
4. 任何 UFS 改动都保持 `failures/integrity` 不增、持久化验证不削弱；不以 UFS 优化替代 lsd/SpringBoard 主线。

## 7. 明确不能据此下结论

- 不能把 `read` 直接当设备服务时间；不能把 t=150 的 5.3 s 直接当设备忙。
- 不能确认首帧 748 k blocks/31.6 s 是否自启动累计（80 列截断 `total`）。
- 不能确认重复/顺序读比例；不能确认链路/HS Gear/时钟速率。
- 不能把 lsd 长期等待或 SpringBoard `removeObject:nil` 归因给 UFS。
- 不能把 enuma 的快照优化当作生产基线或直接跨用其代码/资产。
