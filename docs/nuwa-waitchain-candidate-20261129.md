# nuwa 等待链 daily 候选 — 2026-11-29

**后续源码修订（未构建、未上机、self-checked）：**工作树现将 SBW 改为
实际 SBW 横幅行写入可用 framebuffer 且确认 SpringBoard 唯一主线程后，
开启 600 秒窗口；正常结束锁存 `SBW last … done` 或 `SBW none done`，
不再单独显示 `SBW done`。目标仍按名称和 task 代次动态识别，不固定 PID。
下面的 outer、审查和主机构建记录均属于旧 120 秒版本，**不覆盖本修订**
或工作树中新容器快照。本修订新增代码不加锁、不等待，但既有采样 helper
可能等待锁；窗口延长对开销和等待暴露的影响须 `deep_reviewer` 审核。
用户转述录像中首次可见约 `t=352s` 的旧版为 `SBW done sample=352079ms`，
随后 sample 增至 486156ms，没有读到 RUN/RECV/idle/pc/age/CAND；
这是用户转述，不是本次自行查看录像。旧代码的计时起点是首次确认目标
主线程，不是无条件开机计时；缺旧版窗口起点读数，不能推定其具体开始时刻。

状态：**主机构建及指定检查 self-checked；UFS 测试已适配并重跑。**
审查结论见以下留痕；独立 verifier 尚未完成。候选打包阶段没有设备操作、
提交或 push。

## 审查留痕（主控转述）

- 普通 `reviewer` **PASS**：接受 outer
  `0a3498360a40fd9bf99afe5c4ab25f63bfae5b632b928434543a60cfc37795d2`
  与 kernel
  `fd78acb1f1a20a848d9c928b4531ec8b45a9be58d5a240e7e7c7762765e63513`；
  确认改动范围、包内身份（含 `SBW`，不含 `CFX`/`SGM`/`SGD`/`MCM`，
  `SHOT`/`T0` 已移除）、daily 未选择 Data reset，且止损条件已写明。
- `deep_reviewer`：r2 四项阻断闭合，r3 `task_uniqueid` 原子 store 契约
  闭合，构建前必修项已清。
- 审查不构成设备写入授权；本轮 `vendor_boot_a` 刷写由用户当轮授权，
  仅刷写、不重启。此条记录授权范围，不作为已刷写或上机结果。

## 构成与基线

- 设备仓 detached `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 加工作区
  已有未提交内容；UniXNU 本地基座
  `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。构建前和长构建后只读
  查询官方 UniXNU HEAD 都是 `fdf81eaa832ce5c850d3c53c698407aa722a4653`，
  未改变本地 pin。
- 使用同一 `--r35-dir`、`--r35l-dir`、`--data-candidate-gpt` 和模板，
  构建选择 `--cpu-only --no-software-vsync --candidate --mg-reset
  --hid-standin --crashcap --pixsig --data-persist-diag
  --data-v1-retained --post-event --sb-threads --waitchain`；保留 RG、
  单行 XP 和 SBTH。`--mg-reset` 是保留的独立选项，不是 Data reset。
- retained v1 daily：不传 `--v1-reset`，实际 FAT 启动参数没有
  `sheng-data-reset`。内核可能仍含既有 reset 代码；此处只确认没有选择
  reset，不宣称删除了 reset 路径。V1-NODUR 不证明断电耐久。
- 新增上下各 3 个字符行的显示内缩和等待链；移除 `SHOT`、`SHOT2`、
  `T0`–`T3` 及续行的 stackshot 路径。不含容器 fixup、CFX/SGM/SGD/MCM
  探针或新增 XP 环。
- **基线差异修正：**实际 `3049bf97…` 内核包含容器属主 fixup/CFX（见
  [基线记录](nuwa-container-owner-candidate-20261128.md)）；本候选按明确
  构成要求将其移除。因此相对该 outer 不仅是边距和等待链增量，不能称作
  “只多边距和等待链”。未证明除此之外两内核所有字节或运行行为相同。

## `nuwa-sb-stack=900` 与 SBTH

- 在 `3049bf97…` 的原始 renderer
  `out/nuwa-container-owner-candidate-20261128-build/BootProgress.c:2551–2559,2640–2666`
  中，该参数是按 `seconds()` 的**一次性触发时刻**：到 900 秒或之后尝试
  arm 一次，目标是 `lsd`；不是“对 SpringBoard 连续采样 900 秒”。
  `:2586–2596,2608–2631` 还要求 pending 行已绘制才调用
  `stack_snapshot_from_kernel`；找不到目标或未满足绘制门禁可以不执行，
  不保证恰在第 900 秒获得快照，也不重试。
- 本候选的 `scripts/generate_nuwa_waitchain.py:35–48` 删除了 SHOT
  状态、采集、行格式、参数解析和触发；`scripts/package-nuwa-crashcap.py:81–91`
  因此移除已无消费者的参数并加入 `nuwa-waitchain=1`。等待链是**本轮替换的
  观测路径，不是旧 lsd stackshot 的等价替代**：SBW 观测 SpringBoard
  主线程及候选对端，不提供旧 SHOT/T 行的 lsd 栈帧。恢复参数不能恢复已
  删除的代码；本轮不恢复参数、不改变 FAT 或重新打包。
- `--sb-threads` 在 `scripts/build-nuwa-display-native.py:993` 设置
  `NUWA_SB_THREADS=1`。`package/nuwa-systemos/nuwa_systemos.c:539–580,610–629,663`
  经独立的进程采样调用 `nuwa_sbth_sample` 并输出 SBTH；进程 worker 的
  标称等待为 2 秒（本次生成的
  `out/nuwa-waitchain-candidate-20261129-build/BootProgress.c:1591–1604`，
  `package/boot-progress-r13/nuwa_boot_progress_stubs.c:260–265`），该路径
  没有以 `nuwa-sb-stack` 控制的 900 秒停止窗口。实际链接的 SBTH 符号和
  调用已做 host audit。删除该参数不会直接关掉 SBTH 或改其窗口；
  新等待链 worker 在同一进程采样路径执行，其 helper 若阻塞仍可能延迟
  后续 SBTH 采样，不能据静态检查保证实机节拍不变。

## 产物与绑定

| 项目 | 路径 / 数值 |
| --- | --- |
| 构建目录 | `out/nuwa-waitchain-candidate-20261129-build/` |
| 内核 SHA-256 | `fd78acb1f1a20a848d9c928b4531ec8b45a9be58d5a240e7e7c7762765e63513` |
| outer | `out/nuwa-waitchain-candidate-20261129-package/vendor_boot.img`，100663296 B |
| outer SHA-256 | `0a3498360a40fd9bf99afe5c4ab25f63bfae5b632b928434543a60cfc37795d2` |
| FAT SHA-256 / 可用空间 | `9a3a291d033892f9ba6445cda98a12d351836d0b9fcdd91baffd659e831e6b47` / 11005440 B |
| CHMH SHA-384 | `4e57dada9d95b29ef9bfa115e271c1c7a77c1af06e048d778ef2f2b85fa027cd11a27f53831f7d646274dc846ec2256a` |
| staged manifest SHA-256 | `ba5cfe6492cfa7e98a47372671e97a58d0bfe4109ccf11d060bd2c62b8c081d9` |

显式传入本次 `waitchain-inputs.json` 的 ABI 导出 exit 0，结果保留在
`build/waitchain-abi/`，没有覆盖 `package/NuwaWaitchainAbi.*`。map、
native 和 kernel 中 `_task_set_uniqueid` 地址一致，map provider 为本次
`build/waitchain-task.o`；固定原始源码、对象、recipe 哈希，以及 patch
后源码、编译对象哈希、atomic store 和完整编译 argv 核对成功：

- 原始 task.c / task.o / recipe SHA-256 分别为
  `ba1f9f7b0c78cbd8f3708ca6dd02e69a0a0f7b96ab436a6afe4e9960e20eba34`、
  `463d7784835e67a8299e05b77b2305182d355c45daf94ec34d9ec82435d64692`、
  `bcf2f80fb0830334d933d64f14e6f97d09504d56f6f5e419132bc5f7654680f2`。
- staged task.c / task.o SHA-256 分别为
  `ab100ae90e0e45ce3dc4c5f9737c0e5ec8b5ed046f3db6d1daee1ed272de645a`、
  `d24c78a85634406e684dbac2dff0c9232bcd6400e778c310dfbad8788bafd90e`。
- 导出器仍将 JSON 的通用 `status` 字段标为 `baseline-only`；上面的结论来自
  本次显式 staged 校验及最终输入，不将旧基线 ABI 当作本次链接证据。

实际两个 outer 的 FAT 回读逐字节比较：参数由 577 变 576 字节，
**只移除** `nuwa-sb-stack=900` 并在末尾 **新增** `nuwa-waitchain=1`；
其他参数及其顺序一致，两者均无 `sheng-data-reset`。FAT 文件中仅
`kernel.macho`、重绑的 `kernel.macho.adt` 和 `unixnu.toml` 不同，seed、
trust、outer header/tail 相同。审计脚本还检查本次 kernel 等于 FAT 内
kernel。

kernel 字符串自检含 `NUWA-WAITCHAIN-20261129`、`SBW` 状态/候选/心跳格式
和旧单行 XP 格式；未检出 `CFX `、`SGM `、`SGD `、`MCM `、
`_nuwa_container_fixup_row`、旧 SHOT/SHOT2 格式及 T 行和续行格式。
基线符号表有 `_nuwa_container_fixup_row`，本次无。静态标记检查不证明
运行时输出。

## 当前源码的 SBW 含义、预期和止损

- `SBW <pid> RUN/RECV/WAIT/BUSY pc=<值或?> age=<毫秒或?>ms`：目标
  SpringBoard 主线程的一次采样。`RECV` 需要线程状态及等待登记共同匹配；
  `age` 从 receive armed 登记起计，不是已证连续睡眠，PC 不是原子快照。
- `SBW1 >pid:name age=...ms CAND`、`SBW2 ... CAND` 是最多两跳候选接收方，
  `-` 为无候选；`CAND` 不证明对端正在处理请求，也不证明因果链。
- `SBW! t=...ms drop=... hb=...` 是采样时刻、丢失计数和 worker 心跳；
  `drop` 后的 `+` 表示计数可能只是下界。`pending`、`busy`、`lost`、
  `stale`、`trunc` 分别是未就绪、采样忙、记录丢失、超过 6 秒未
  更新和显示预算不足；`idle(obs)` 只表示未匹配在途记录。
- 窗口开始前为 `SBW pending`；窗口内尚无有效样本为 `SBW none`（可附
  采样时间）。正常到期后保留最后一次有效样本，例如
  `SBW last p26 RECV pc=123456 age=2000ms done`，对应的 `SBW1/2` 仍为
  候选行；从未捕获则为 `SBW none done`。`done` 只作为正常结束的后缀；
  recorder 启动失败为 `SBW error`。终态的 PC、age 和候选均为采样时
  的冻结值，不随当前时间增长。
- 窗口从已确认的唯一目标主线程和可用横幅两者同时具备后开始，长度为
  600 秒；worker 若卡在既有 helper 中，到期终态等它恢复才会发布。
  若有可解析的消息记录则可出现候选对端；不保证发生候选或面板可见。
  若 `SBW` 显示
  `idle` 而独立证据确认 SpringBoard 确有等待，则视为**探针未命中**，
  不把它解释为进程空闲。
- 出现 panic 或 `DATA` 偏离预期 `st=2 why=ok`：**立即停止并回退**。
  锁忙持续、drop 快速增长、画面停更或目标身份异常亦停止该轮并记录；
  不因为缺少候选而自动再刷。回退本身是设备写操作，须当轮授权。
  预期读数不是本候选的实机结果；认证仍 NOT REACHED。

## 主机检查结果

均为 **self-checked**：

- 全部七个 waitchain fixture（core、worker、hooks、task-id、renderer、
  package、XNU syntax）exit 0；XNU 包含关闭/启用、systemos 三配置和
  实际 renderer syntax。
- post-event 合成 renderer 和实际 renderer/linked disassembly、SBTH
  fixture 与实际 linked audit、XR、crashcap fixture 与 linked kernel
  均 exit 0；另跑 RG 和 retained v1 host fixture，均 exit 0。retained
  fixture 中 reset/CDB 为模拟，不是设备操作。
- outer `--audit-only` 与 `fsck.fat -vn` exit 0；后者为 9 files、
  107527/129022 clusters。FAT 参数/内核标记比较 exit 0；`git diff
  --check` 对已跟踪 diff exit 0。
- UFS 状态测试初次因旧布局断言失败；修正后又暴露旧 R35L 输入目录缺少
  `BootProgressDisplay.h`，改用与原 renderer SHA-256 相同、本候选构建使用的
  R35L 副本。`tests/test-nuwa-ufs-neon.py` 在当前 build、无 build 参数和
  旧布局 build 均 exit 0。新用例执行实际 UFS 行生成及生成的 banner
  前缀、选择器与三行边距几何，覆盖预算 8/9/24；这不证明实机 UFS 状态。
- 本轮重跑全部 waitchain fixture、post-event、SBTH、XR、crashcap、
  PIX fixture、outer audit 与 fsck，均 exit 0；FAT/内核与上次相同，无需
  新包。日志在本地 `build/recheck-20261129.log`。

## 构建及独立复核命令

以下为 WSL root；`$b` 和 `$pkg` 必须是新的 `out/` 目录。独立 verifier
可用新目录重建，并对其实际产物重跑以下检查；构建与 package 命令不触及
设备。`audit-waitchain-candidate.py` 位于本次 build 目录、只读输入。

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
t=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree
o="$t/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
cpo="$o/iokit/DEVELOPMENT/IOPMGR.cpo.json"
b=out/nuwa-waitchain-VERIFIER-build
pkg=out/nuwa-waitchain-VERIFIER-package
template=out/nuwa-cfx-inputs-20261128/ufs-neon-vendor_boot.img
$p -B scripts/build-nuwa-display-native.py --base "$base" --cpo "$cpo" \
  --linker-dir /opt/unixnu-linux/CommandLineTools/usr/bin \
  --r35-dir out/nuwa-cfx-r35-copy-20261128 --r35l-dir out/nuwa-cfx-r35l-copy-20261128 \
  --cpu-only --no-software-vsync --candidate --mg-reset --hid-standin \
  --crashcap --pixsig --data-persist-diag \
  --data-candidate-gpt out/nuwa-cfx-inputs-20261128/gpt-sda.bin \
  --data-v1-retained --post-event --sb-threads --waitchain --out "$b"
b="$(realpath "$b")"
$p -B scripts/derive-nuwa-waitchain-abi.py --base "$base" \
  --kernelcache "$base/out/ipsw/20H392/kernelcache.decompressed" \
  --native "$b/native-with-stabs.macho" --kernel "$b/kernel.macho" \
  --link-map "$b/native-with-stabs.map" --recipe "$o/osfmk/DEVELOPMENT/mach_msg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_kmsg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_mqueue.o.json" \
  --proc-recipe "$o/bsd/DEVELOPMENT/kern_proc.o.json" \
  --staged-inputs "$b/waitchain-inputs.json" \
  --work-dir "$b/waitchain-abi/work" --out "$b/waitchain-abi"
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain
$p -B out/nuwa-waitchain-candidate-20261129-build/audit-waitchain-candidate.py \
  --build "$b" --package "$pkg"
for test in core hooks task-id package; do $p -B "tests/test-nuwa-waitchain-$test.py"; done
$p -B tests/test-nuwa-waitchain.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$b/waitchain-fixture-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$b/BootProgress.c"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$b/waitchain-fixture-renderer.c" \
  --build-dir "$b" --r35-dir out/nuwa-cfx-r35l-copy-20261128
$p -B scripts/test-nuwa-postevent.py --renderer "$b/BootProgress.c" \
  --kernel "$b/native-with-stabs.macho" --build-dir "$b" \
  --r35-dir out/nuwa-cfx-r35l-copy-20261128
$p -B tests/test-nuwa-sb-threads.py --build "$b" --normal-build
$p -B scripts/test-handoff-xr.py
$p -B tests/test-nuwa-crashcap.py "$b/kernel.macho"
$p -B tests/test-nuwa-retire-generation.py --base "$base" --build "$b" --normal-build
$p -B tests/test-nuwa-v1-retained.py "$base" "$b"
$p -B tests/test-nuwa-ufs-neon.py "$b"
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain --audit-only
fsck.fat -vn "$pkg/readback-fat.img"
sha256sum "$b/kernel.macho" "$pkg/vendor_boot.img"
```

Windows Git 可在本工作树直接 `git diff --check`。本轮没有运行独立
verifier；最终测试和设备行为均未独立验证。
