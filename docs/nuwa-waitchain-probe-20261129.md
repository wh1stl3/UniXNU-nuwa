# nuwa SpringBoard 等待链探针 — 2026-11-29

**后续源码修订：**对旧版窗口早于横幅可见的问题，将窗口起点改为
实际 SBW 行写入可用 framebuffer 且 SpringBoard 唯一主线程已确认之后，
长度 600 秒；正常结束保留最后的短字段及候选行并加 `done`，无样本显示
`SBW none done`。旧版 `SBW done sample=…` 不再单独出现。本修订仅
源码/host fixture self-checked，未构建或上机，旧包审查不覆盖它。
用户转述旧版录像约 `t=352s` 起只见 `SBW done sample=352079ms`，
sample 随后增长至 486156ms；它支持“终态覆盖了可见期”的观察，
不证明原窗口从开机时刻开始，原代码实际在首次唯一主线程确认后开窗。

状态：**主控转述 r2 `deep_reviewer` 确认 r1 四项阻断已闭合，但要求修正
task 代次的并发写；r3 源码及 host fixture self-checked，等待构建前复审。**
没有本探针的最终内核、outer、
设备操作或独立 verifier 结果。本记录不覆盖施工树原有的 11 个边距修改及
两份文档；也不构成显示验收、认证或持久交互证据。

## 来源

- 机制参考：`UniXNU/UniXNU-sheng@c8f92b208068eeaa4cd2b0f592671f04ee70076e`，
  `package/BootLatencyTrace.c` 为 MIT，
  `patches/xnu-12377/sheng-main-thread-profile.patch` 无独立 SPDX、仓库许可
  BSD-2-Clause-Patent；被修改的 Apple XNU 源码遵循 APSL-2.0。
  本 recorder 针对 8796 独立实现，不带 sheng 板级值。
- 目标源码：本地 20H392 XNU 8796 三个原始 IPC recipe；源码、对象和
  recipe SHA-256 固定在 `scripts/build-nuwa-display-native.py`。
  设计出处和外部资料哈希见
  [nuwa-waitchain-probe-design-20261129.md](nuwa-waitchain-probe-design-20261129.md)。

## 已导出基线 ABI

固定 donor SHA-256
`2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`；
基线为 SBTH r5 `kernel.macho`
`d2a673dc5b7c91f7cddafd8b33c54097815ad71cbab091b1444afee04098729c`。
`package/NuwaWaitchainAbi.json` 包含两个不同原始 Mach/BSD recipe 的完整
编译命令、宽度、符号可见性和对象提供者；`package/NuwaWaitchainAbi.disasm.txt`
给出每项探针对象及 r5 **已链接内核**的实际指令。

| 字段 | 8796 r5 偏移 / 字节宽度 | 链接指令锚点 |
| --- | --- | --- |
| `ipc_port.ip_receiver` | 64 / 8 | `ipc_port_get_receiver_task_locked` |
| `ipc_space.is_task` | 40 / 8 | 同上，紧接 receiver load |
| `task.bsd_info_ro` | 960 / 8 | `task_pid`；它不是 `proc_t` |
| `task.threads` | 128 / 16 | `task_findtid` |
| `thread.state` | 496 / 4 | `thread_invoke` |
| `thread.wait_event` | 32 / 8 | `waitq_assert_wait64_locked` |
| `thread.ith_object` | 904 / 8 | `mach_msg_trap_receive`；是接收对象，不是发送对端 |
| `thread.c_switch` | 780 / 4 | `thread_invoke` |
| `proc.p_pid` | 96 / 4 | `nuwa_sb_cb` |
| `proc.p_comm` | **1464 / 17** | `nuwa_sb_cb`、`proc_best_name`；不沿用 donor 的 1384 |

`mach_msg_trap` → `mach_msg_overwrite_trap`、`mach_msg2_trap` →
`mach_msg_trap_send/receive`、send → `ipc_kmsg_send`、receive 的立即返回及
`ipc_mqueue_receive_continue` → `mach_msg_receive_continue` 均有 r5 链接指令
证据；不是运行时覆盖证明。相同偏移也对施工树既有、现已撤回的 container
candidate 链接内核做过自检。**新链接后必须用 `--staged-inputs` 重新导出并
互证，不把上述地址或旧 header 当新内核绑定。**

## 探针、格式与限制

- 构建时 `--waitchain` 才替换三个 IPC 对象及 `task.o` 并链接 recorder；运行时仅
  `nuwa-waitchain=1` 开启。保留 64 个在途槽（每 TID 最多探测 8 槽）、128
  个 peer identity 组和 256 个暂存事件；静态大小编译期限制 ≤24 KiB。
  满槽、冲突和重入丢弃并计数；计数器的单次弱 CAS 若也冲突，`drop=…+`
  表示显示值只是下界。事件由 process worker 排空，不是持久日志。
- 捕获用户态目的端口**名称**、源 PID/TID、源和目标 `task_uniqueid`、
  消息 ID、接收登记时间和返回码；不持有跨回调的 port/task/proc 裸指针
  或消息载荷。目标 PID 不在 port 锁内读取，而由 worker 在锁外通过 task
  代次查找并持 proc/task 引用重新验证。`task_uniqueid` 与
  `proc_uniqueid` 不是同一个编号。
- `THREAD_TAG_MAINTHREAD` 标识来自本地 `bsd/kern/kern_fork.c` 的
  `thread_set_tag`；worker 用已引用线程的 `thread_get_tag` 找唯一主线程，
  最多枚举 64 个，缺失或超限不猜。`task_findtid`、`fill_taskthreadlist`
  等既有 helper 可能等待自身锁；每跳的 `proc_iterate` 也会分配 PID 列表
  并可能等待，不能称整个采样墙钟有界。
- 窗口内显示 `SBW <pid> RUN/RECV/WAIT/BUSY pc=… age=…ms`，`SBW1`/`SBW2`
  是对端 PID 与最多 12 个 ASCII 名称字符，`CAND` 表示候选而非因果；
  末行 `SBW!` 给采样时间、drop 和 worker 心跳。`RECV` 要求原 scheduler
  锁的非等待 try-lock 读到等待而非运行、port-receive block hint、
  `IPC_MQUEUE_RECEIVE` event 及本次 receive-armed 记录。`age` 从登记起算，
  不证明连续睡眠；PC 是有引用但非原子寄存器采样。`idle(obs)` 只表示
  没有匹配的在途记录，不证明进程真正空闲。PID/unique ID 复核失败、
  无主线程、窄屏、丢失或 worker 超过 6 秒未刷新时分别降级/标记。
  绘制路径只有在实际写出 `SBW ` 行、至少 6 行预算且至少 40 列时才原子
  标记横幅可用；未写出、yield 中断、只有 `SBW trunc`、窄屏或 `banner=0`
  均不打开窗口。该标记证明 framebuffer 写入，不证明面板扫描显示。
  后续 process worker 在可用标记和名称匹配的唯一主线程同时满足后发布
  动态 PID/task 代次，启动 600 秒窗口。worker 若被既有 helper 卡住，
  到期终态只能在它恢复后进入，不保证墙钟上按时关停。
- 窗口内尚无有效样本显示 `SBW none`；有效在途 IPC、有效主线程状态或
  有效 PC 会覆盖上一个格式化短样本。若只有 PC、调度状态未取得则末样本
  标为 `BUSY`；状态有效但无匹配在途记录且有丢失时标为 `LOST`，而不标
  为 `idle(obs)`。窗口内 PID/task 代次
  改变时重新匹配，后续有效样本替换旧样本；不硬编码某次启动 PID。
  正常到期保留 `SBW last p26 RECV pc=… age=…ms done` 及两跳 `CAND`
  行，若无样本为 `SBW none done`。失败启动显示 `SBW error`，不伪称
  正常结束；终态不再因 6 秒超时被改写成 stale。`last` 的 age、PC 和
  候选是采样时冻结的短字段，不保存内核指针。截止时间之后才返回的
  helper 结果不进入最后样本。真实面板结果仍未验证。
- 本修订只加原子标记和短字段格式化/锁存，不新增锁或等待调用；原有
  `proc_find`、线程列表/引用和 peer 遍历可等待。窗口从 120 延至 600 秒
  增加既有采样逻辑的运行时间，不能保证“全链无阻塞”或无新增开销风险；
  此影响交 `deep_reviewer` 判断，不以用户转述的旧录像证明新源码安全。
- 第一跳确认后才开始跟踪 B；B 早于目标选择就进入的等待可能漏记。B 的
  主线程在等 C 不证明它正在处理 A 的请求，也不证明 A 因 B 而等待。
  未获取对应消息及回复身份关联前，不能把两个候选箭头升级为因果链。
- `--waitchain` 变体移除 `SHOT`、`SHOT2`、`T0`–`T3` 和续行及其 stackshot
  代码；live 预算按 D1–D3 → RG → SBW → 其他排列，保留 SB、PROC、PIX、
  GPU1/2、EXIT/XR/XP、SCHED 的输出路径。原页面/SBTH 位置保留；画面超出
  可用 SBW 预算或列宽时显示 `SBW trunc`，不默称完整。横幅预算不足五行
  时在标题行显示截断而不挤掉 D1–D3/RG；列宽不足十时同样用标题行。
  安全行数为零或列宽不足九时无法物理显示完整文字；目标屏幕实际可见性未证。
- 若采样锁忙持续、drop 快速增长、画面停更、目标退出/复用、panic 或异常
  Data/UFS 行出现，停止该轮并记录；不要因缺候选自动再刷。认证仍
  **NOT REACHED**，运行时与面板可见性均未验证。

## r1 退回后的修正

1. `nuwa_wc_resolve` 在仍持有 `proc_find` 的 proc 引用及新取的 task 引用时
   调用 `get_task_uniqueid` 与 `proc_uniqueid` 复核；失败路径释放两者，
   后续线程枚举只保留 task 引用。host mock 对检查时两项引用和失败平衡作断言。
2. `ipc_mqueue_receive` 只在 `THREAD_WAITING && has_continuation` 时调用
   `nuwa_wc_receive_armed`。host fixture 从实际补丁提取条件：外层 pending、
   内层非 continuation kernel RPC 等待、外层立即返回时，内层不修改 flags
   或时间戳；continuation 正例仍能登记。
3. `wc_read` 在相同偶数 version 区间内检查 owner，最后读取 version。
   同 PID/task ID、不同 TID 的 T→U→T 同槽强制交错拒绝混合数据；将测试用
   副本恢复为旧检查顺序时，负对照确实读到 U 的 peer。
4. 状态由 INACTIVE → ACTIVE → FINISHED 单向转换；首次目标及主线程确认后
   先发布 PID/task ID，再激活。终态后每个新进入的 IPC 钩子只读一次状态
   并返回，不取 TID、时钟或扫描槽。worker 不清零 recorder 槽，也不再读取
   或排空残留槽；终态前已越过门控的在途调用仍可能写完，其标量结果作废。
   fixture 覆盖无目标超过 120 秒、发布顺序、不可重启、终态路径和在途 begin。

锁内身份方案改为 task 自有代次，**不依赖未持有的 proc 生命周期**。8796
`kern/task.h:183` 定义 `task_uniqueid`；`kern/task.c:1470,2481–2483`
初始化该代次，`bsd/kern/kern_exec.c:6622` 在 exec 时更新。既有
`ipc_port.c:2422–2438` 同样在 port 锁下从 `ip_receiver->is_task` 取得
receiver；`ipc_right.c:773–784,833–839` 的接收权终止在 port 锁内处理。
本实现仅复制 task 自有字段，不调用该 helper：helper 还调用 `task_pid`，
其 `task_get_ro` 路径涉及只读反向指针校验。worker 的 `proc_iterate` 回调持
proc 引用、另取 task 引用，按 task 代次找到候选 PID；随后 `proc_find`
重新取得引用并复核 proc UID、task 代次和主线程。两个采样仍非原子快照；
代次在 exec 时可变，worker 在枚举前后再次比较，无法匹配时丢弃候选。
端口锁下借用 task 的生命周期仍须结合 r3 最终输入复审，以上源码引用不是
所有退出路径的独立证明。

## r3 task 代次原子读写契约

主控转述 `deep_reviewer`：r2 的 relaxed 原子读与原 setter 的普通字段写
不能配对，`OSIncrementAtomic64` 只原子更新计数器；不能靠提高读端序、
对齐或事后复核修复。r3 在 opt-in 8796 补丁中将
`task_set_uniqueid` 的**目标字段**写改为
`__atomic_store_n(&task->task_uniqueid, ..., __ATOMIC_RELAXED)`，与
`nuwa_wc_task_id` 的 relaxed 原子读配对。该字段只传递代次数值，不发布
其他数据；一次读仍可能在并发 exec/corpse 代次切换前或后取样。

对固定 XNU 源树 `.cache/xnu-work` 全树文本检索及 fixture 分类：

| 写入 | 判定 |
| --- | --- |
| `osfmk/kern/task.c:2483` | 原树中唯一显式 `task->task_uniqueid` 写；r3 经 setter 改为原子 store。调用点为 `task.c:1470,2444`、`bsd/kern/kern_exec.c:6622`。 |
| `bsd/kern/kern_fork.c:937`、`osfmk/kern/task.c:1004` | `proc_task_zone` 分配时 `Z_ZERO` 隐式初始化整个对象；在该对象被发布前发生，不是并发更新。 |
| `osfmk/kern/task_ident.c:157` | 写 `token->task_uniqueid`，目标是 identity-token 结构体，不是 task 字段。 |
| `osfmk/kern/kern_stackshot.c:2694` | 写 `latency_info.task_uniqueid`，目标是 stackshot 结构体，不是 task 字段。 |

同一检索还找到 `corpses/corpse.c:413` 和 `kern/task_ident.c:157` 的既有
普通 task 字段读取，分别位于 corpse 列表锁及 task 锁域；它们不属于新增
写入。这里未凭文本检索宣称所有生命周期/间接别名已被形式化证明。

`--waitchain` 的 staged 构建现在还固定 `task.c` / `task.o` / `task.o.json`
的 SHA-256，应用同一补丁并在 filelist 中替换唯一 `task.o`。最终 ABI
导出器的 `--staged-inputs` 还要求 `_task_set_uniqueid` 的 map provider
是对应 staged 对象，并校验原始输入、patch 后源码、对象和编译命令；
这些是尚待最终链接执行的门禁，不是已链接证明。host fixture 以假编译器
测试真实 staged/filelist 接线及 provider/命令/源码负例，没有编译 native
对象或生成内核。

## 本次窗口修订的 host 检查

以下 WSL root 命令为源码和 host fixture **self-checked**，没有内核构建、
链接、打包或设备命令。`deep_reviewer` 还须审核 framebuffer 信号、
终态发布/重入和 600 秒的既有 helper 等待及开销。

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
p=/home/wh1stl3/.local/bin/python3.11
r=out/nuwa-cfx-r35l-copy-20261128
t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode/nuwa-waitchain-window-renderer.c
for name in core hooks task-id package; do "$p" -B "tests/test-nuwa-waitchain-$name.py" || exit $?; done
"$p" -B tests/test-nuwa-waitchain.py
"$p" -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$t"
"$p" -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$t"
"$p" -B tests/test-nuwa-container-snapshot.py
"$p" -B scripts/test-nuwa-postevent.py --source-only --renderer "$t" --build-dir "$r" --r35-dir "$r"
"$p" -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r"
"$p" -B tests/test-nuwa-sb-threads.py
"$p" -B tests/test-nuwa-ufs-neon.py
"$p" -B scripts/test-handoff-xr.py
```

Windows 工作树 `git diff --check`，以及官方 `porting-record` 和未提交
路径的附加 area 检查，命令见
[容器快照记录](nuwa-container-snapshot-20261129.md#复用来源及复跑)。
这些命令应由独立 verifier 针对最终内容复跑。

## 原 r3 的 host 检查（历史）

以下均为 **self-checked**。无完整内核构建、链接、镜像打包或设备命令。
原施工树边距修改导致 `generate_nuwa_crashcap.py` 仍查找旧几何锚点，
已改为匹配 `bp_safe_rows`；`tests/test-nuwa-crashcap.py` 的 host fixture
复跑完成，不改变其 recorder/yield 逻辑。

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
p=/home/wh1stl3/.local/bin/python3.11
r=out/nuwa-waitchain-abi/syntax/renderer-final.c
$p -B tests/test-nuwa-waitchain-core.py
$p -B tests/test-nuwa-waitchain.py
$p -B tests/test-nuwa-waitchain-hooks.py
$p -B tests/test-nuwa-waitchain-task-id.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$r"
$p -B tests/test-nuwa-waitchain-package.py
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$r"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$r" \
  --build-dir out/nuwa-cfx-r35l-copy-20261128 --r35-dir out/nuwa-cfx-r35l-copy-20261128
$p -B tests/test-nuwa-sb-threads.py
$p -B scripts/test-handoff-xr.py
$p -B tests/test-nuwa-crashcap.py
```

`porting-record.py check --base origin/main` 在 WSL 必须显式设置 Git 工作树：
Windows worktree 的 `.git` 文件中是 Windows 路径，WSL Git 不能直接解析。
官方检查比较 `origin/main..HEAD`，不覆盖本轮未提交文件；还须用同一脚本的
`check_changes` 对工作区 diff 和未跟踪文件做覆盖检查。WSL 会把 Windows
`.cache` junction 当作符号链接；它被 Windows Git 的目录规则忽略，不作为
待提交文件。

ABI 基线重导（WSL root；会在施工树 `out/nuwa-waitchain-abi/` 写两个
编译探针对象，在 `package/` 写 JSON、header 和指令摘要）：

```sh
base=/mnt/d/Code/PortingiOS/UniXNU
t=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree
o="$t/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
b=/mnt/d/Code/PortingiOS/nuwa/worktree-ufs-owner-api-20261126/out/nuwa-sbth-20261128-build-r5
$p -B scripts/derive-nuwa-waitchain-abi.py --base "$base" \
  --kernelcache "$base/out/ipsw/20H392/kernelcache.decompressed" \
  --native "$b/native-with-stabs.macho" --kernel "$b/kernel.macho" \
  --link-map "$b/native-with-stabs.map" \
  --recipe "$o/osfmk/DEVELOPMENT/mach_msg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_kmsg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_mqueue.o.json" \
  --proc-recipe "$o/bsd/DEVELOPMENT/kern_proc.o.json" --work-dir out/nuwa-waitchain-abi
```

## 审查通过后的未执行步骤

`deep_reviewer` 只审适配细节：r3 的 setter/load 原子契约及 task.o 接线、
port/space/task/proc 生命周期和锁序、锁内 task 代次读取与 exec 的并发、
事件/发布在重入及 SMP 下是否
撕裂或漏计、立即接收/continuation/超时返回配对、禁用和启用的开销、
主线程 tag 及 UI/yield 几何。任何未闭合项先修复并重新审，不以 fixture
代替。尤其记录目标线程及非目标线程的热路径开销；目前没有实测 P99。

审查接受后，主控可按 `docs/nuwa-container-owner-candidate-20261128.md`
的相同输入和新输出目录重建，在 build 命令额外加 `--waitchain`，包装命令
加 `--waitchain --post-event --v1-retained-template …`，**不传 `--v1-reset`**。
包装器会去掉失效的 `nuwa-sb-stack=900`、加入 `nuwa-waitchain=1`，拒绝 reset、
缺探针标记或旧栈行格式。重建后对新 `kernel.macho`、`native-with-stabs.macho`
和 map 使用上面的 ABI 命令并追加 `--staged-inputs "$b/waitchain-inputs.json"`；
旧 r5 的 JSON/header 不可当作新链接证据。

还须复跑上述适用 fixture、三配置 syntax、post-event、SBTH 实际 linked audit、
XR、`git diff --check`、`porting-record`、FAT 参数/marker、CHMH 重绑和 outer
readback；新 outer 的完整 diff 和确切 SHA-256 必须立即交 reviewer。最终
构建/测试须独立 `verifier` 复跑；现有结果不替代。设备操作仍需用户当轮
明确授权；不提交、不 push 由本次指令控制。
