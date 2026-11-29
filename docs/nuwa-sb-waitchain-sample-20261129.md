# SpringBoard / 空 surface 采样增量 — 2026-11-29

状态：**仅 host self-checked，禁止打包或上机**。同一候选加入 worker
上的 `SBU` FP 链和固定主线程的 `SBT`；client 分发层的 swap 计数与请求
归属仍未实现，79 列不能保证 32 线程八帧覆盖。没有构建、设备操作或
独立 verifier；跨 task 读取和发布仍需 `deep_reviewer`。

## 输出与周期

`SBF pc=... lr=... fp=... img=? chain=?` 仍只显示已引用主线程的用户
寄存器；它本身不是栈回溯。主线程无法唯一确定或其 PC 无效时标未知。
寄存器独立读取，线程仍可能运行，三者不是原子快照。

### SBU：主线程用户 FP 链

`SBU0 n=3 chain=3 img=? 0:1d4fd6b18 1:1d4fc5030` 和
`SBU1 n=12 6:... 7:...` 为**合成格式示例**，不是设备读数。SBU 只发布
已成功读取的 `[fp+8]` 返回地址（不包括 SBF 的 PC/LR），最多 12 项；
`n`/`chain` 是成功帧数，`chain=12+` 表示达到上限且下一 FP 非零。
每行按列宽显示一或两项，约每两秒在各自 0–5、6–11 范围内轮换；不足
七项不输出第二行，行预算不足也可能只显示第一行。`SBU n=0 err=<errno>
img=? chain=0` 是无帧失败；部分帧后失败在 `SBU0` 加 `err=`，不重试。
`EINVAL` 表示零或未对齐 FP，`EFAULT` 表示地址越界或读失败，`ELOOP`
表示下一 FP 没有向高地址前进，`ESRCH/EAGAIN` 表示目标或 map 身份失效。
目标变化或长时间无新样本显示 `SBU stale`，`SBF` 寄存器行仍独立保留。

仅 `process_monitor` 内核线程在既有约两秒采样后调用；`nuwa_pid1_sample`
还供 initproc 同步路径使用，因此没有把读栈放进该入口。每次成功或失败
完成后至少间隔 15 秒才再次展开同一目标。先检查唯一主线程 TID、PID、
task generation，短暂引用 task/map；每帧读取前检查该引用 map 的用户
地址上下界和 8 字节对齐，一次读 16 字节，最多 12 帧；附加映像读取
最多四次，总计最多 16 次 `vm_map_read_user`，首次失败即停止对应展开。
没有 task/thread 锁跨用户读，读完复核 task generation 和 map。
只发布 8 字节 PC/LR 数值及计数/标记，不发布 FP、task 或 map 指针。

每次 VM 读可缺页睡眠，**16 次是次数上限，不是墙钟超时**；阻塞的是
process monitor，其后续 SBW/SBT、PID1 及相关诊断采样也会延迟，不改变
真实 swap。xnu-8796 `vm_map.c:19003–19044` 和
`bsd/dev/dtrace/dtrace_glue.c:107–133` 是接口来源；该线程的 map
切换、缺页及锁序仍待深审。上游机制参考
`UniXNU/UniXNU-sheng@c8f92b208068eeaa4cd2b0f592671f04ee70076e`
`package/BootUiTraceProbe.c`（MIT），未复制板级资产。

映像信息仅在拿到 64 位 `all_image_info_addr` 后读取有界前缀及第一个
image，接着检查 Mach-O `MH_EXECUTE`、CPU、`LC_UUID` 与 proc 可执行文件
UUID、`__TEXT` 范围；load commands 超过 2048 字节或任一检查失败均降级。
只有落在已核对的主映像 `__TEXT` 中的帧才换成相对装载地址的偏移，并在
该项加 `+`；`img=main/mix/?` 区分全主映像、混合、无可确认偏移。
共享缓存和 dyld 本身不是主映像，保持原始值。地址、FP 和用户内存各自
采样且未暂停线程，甚至一条链也可能跨时刻；帧值最多支持调用链存在的
判断，**不证明等待或黑屏的因果**。

### SBT 和过期标记

合成的主机 fixture 行：

```text
SBT n=32 t0=W pc=1000000f t17=W pc=10000011 t18=W pc=10000012 +29
SBT n=32 t0=W pc=1000000f t15=W pc=1000000e t16=W pc=10000010 +29 ~
```

每次最多采样 32 个线程，唯一 `THREAD_TAG_MAINTHREAD` 固定为 `t0`；
枚举中主线程若在前 32 项之外，则保留它与另外 31 项。不能唯一确定时
显示 `main=?`，不把其他线程冒充主线程。`R/C/S/W/?` 分别表示
RUN/RECV/SEND/WAIT/UNKNOWN；接收端口仍未知。`n` 是本次枚举数，
`65+` 是下界；`+n` 是此行未显示的线程数，`trunc` 表示 census 被截断。
`t1...` 是该轮的非主线程序号，不是稳定 TID；主线程固定项是判断依据，
其他线程只作补充。线程状态和 PC 都不是停止线程后的原子快照。

新样本推进一页，每页最多 4 个其他线程；在 119 列且上述合成 PC 长度
下，32 个线程八次采样覆盖。真实横幅可用列数只有 79 时，必须保留每项
完整十六进制地址及主线程，因而自适应减少每页项数；同一合成 fixture
需要 16 次采样，**不满足无条件约 16 秒覆盖的请求**。地址更长可能更慢；
改为多行或可逆压缩才有机会缩短周期，不能靠截断地址或跳项声称达标。
样本间线程枚举或 PC 长度变化也会改变分页，不保证跨轮为同一线程集。

`SBW` 和 `SBT` 超过六秒不更新时保留最后一次已发布的内容，并追加 `~`；
它表示过期，不表示新的状态。SBT 页号停在该快照，不再因横幅重绘轮转。
若剩余列连标记也容不下则显示带 `~` 的截断行；当线程枚举达 65 项上限，
既有代码拒绝该列表，不增加 `task_findtid`，输出 `n=65+ main=? trunc`。

`DSV bbd=71 sb=26 mcm=61 mad=112` 使用现有进程 worker 的**约两秒**
遍历；`-` 表示该次遍历未匹配。`containermanagerd`、
`mobileactivationd` 的 `p_comm` 均截断到 16 字节，前缀可能碰撞；
PID 和进程是否存在不是原子全系统快照，进程可在显示前退出。
发布期间或尚未采样不显示；实际列宽不足时为 `DSV trunc`。

### DSV 单发布者修正

本节记录源码阶段；后续构建与审查状态见
[MADF 候选记录](nuwa-madf-candidate-20261130.md)。

`nuwa_pid1_sample_internal(publish_dsv)` 沿用原采集及其他诊断工作；
process monitor 经 `boot_process_capture()` → `nuwa_pid1_sample()` 传入
`1`，是 DSV 的唯一发布入口。initproc 的 `nuwa_systemos_flush()` 传入
`0`，仍做进程遍历、PID1/SB/MCM 等既有工作及同步绘制，但不写 DSV epoch
或任何 PID。没有新增锁、try-acquire 或等待；不能让先开始的同步遍历在
稍后覆盖 monitor 的新 DSV。原双写者若交错，可能在同一 epoch 下发布
不同 PID，让读者接受混合 census；单写者按奇数/偶数 SC 序列发布。
这里的单写者结论以当前 process monitor 只启动一次、外部没有额外调用
`nuwa_pid1_sample()` 为调用合同；最终链接和执行仍须深审。

`tests/test-nuwa-dsv-single-writer.py` 编译实际入口和 census 代码，host
fixture 在 atomic store 后设置测试钩子：强制旧 initproc 遍历晚于 monitor
发布、monitor 部分写入期间穿插 initproc，以及反向遍历顺序；检查同步
入口不写 DSV、奇数期间读者拒绝、偶数代号每次递增 2 不重复、完整 PID
组不混合。另有并发读取和 2000 次发布检查。测试钩子只存在于 fixture，
不是内核代码，也不证明完整内核运行时序。

本次只收敛 DSV：同步入口仍调用既有 SBTH 采集；SBTH 发布假设单写者，
两个入口之间是否可能重叠及其影响仍须独立深审，不以 DSV 修正代替。

空 surface 成功黑填充后，若诊断门获取成功，以 `mach_absolute_time`
和当时 `so` 写入 8 项循环表。横幅按约两秒轮换：

```text
BK #2 t=372s so=3+so crc=f4d9ee2f>f5a0f415 nz=120/0 bks=2 bkn=? cli=? drop=0
```

`#` 是该计数的序号；`t` 是绝对 Mach ticks 换算的秒，不是拍摄视频
时间；`bks` 等于成功发布的 `bk` 样本数，大于 8 时后缀 `+` 表示早期事件已覆盖。
`+so` 只表示**相对上一条 bk 事件**有非空 surface 成功复制，不能解释为
`bk` 与 `so` 同时递增。`cli=?` 表示没有经证实的提交者身份。
`bkn=?` 表示只抽查中央最多 16×16，不能判定整个非空 surface 是否黑色。
宽度足够时还输出 `uc=前/后`；空间不足先省略 `uc`，再显示仅有序号、
`drop` 的截断行，最后降级为 `BK trunc`。事件时间记录在驱动填充成功后；横幅
可见性、画面扫描及当前候选是否会运行均未证。

### 诊断发布门与丢样

`nuwa_pix_blank` 和 `nuwa_pix_surface` 在读取 `state->last` 前对同一
原子门做**一次弱 CAS**，成功后持门完成采样状态更新、epoch 和全部
发布，再 release；失败立即丢弃该次诊断记录，不等待、不重试。
门只保护诊断采样和发布，**不串行化真实 swap**；争用时丢的是观测
样本，不是帧。空帧实际填充及其前后的 scanout 读回发生在调用
`nuwa_pix_blank` 前，不由此门冻结，仍可能与其他写者交错。

`bk`、`so`、`bks` 均只计成功发布的样本，出现丢样时是真实处理次数的
下界；`+so` 比较相邻成功发布的 `bk` 样本之间成功发布的 `so`，因此
缺少 `+so` 不能排除该区间曾丢失非空帧样本，首条 `bk` 不加 `+so`。
`drop` 是本 PIX 诊断门的丢样计数，**不是 SBW 的 IPC drop**。失败时
对计数仅尝试一次弱 CAS；计数 CAS 也冲突/虚假失败或计数饱和时设置
`drop_inexact`，显示 `drop=<下界>+`，不为计数自旋。drop 与事件是独立
标量采样，并发中的增量可能在下一次横幅刷新才显示；没有可读 BK 事件
但已有丢样时显示 `BK drop=<n> sample=?`。

门内用顺序一致的原子 epoch 和 payload 读写；读者单次检查版本，不重试，
可拒绝发布中的混合记录。它不保证真实 scanout 前后两次读或线程寄存器
是系统级原子快照。主机并发 fixture 和 ASan/UBSan 仅检查这些软件边界，
不替代设备调度、MMIO 或最终链接复核。
Clang 14 的 PIE 版 sanitizer fixture 曾在 WSL 的 `AddressSanitizer Init done`
之前 SIGSEGV；host fixture 改为 `-fno-pie -no-pie` 后单次及同二进制连续
20 次运行均 self-checked，初始化失败的具体根因未定。复跑：

```sh
/home/wh1stl3/.local/bin/python3.11 -B tests/test-nuwa-pixsig-concurrency.py
CC=clang /home/wh1stl3/.local/bin/python3.11 -B tests/test-nuwa-pixsig-concurrency.py --sanitize
```

`crc`、`nz`、`uc` 的前后项分别来自黑填充前、填充及 `dsb sy` 后对
**同一 GOP scanout 映射中央最多 16×16 像素**的读取，不再使用旧源
surface PIX 作为前值；RGB 计数忽略 alpha，`uc` 上限 64。直接用与原
驱动相同的对齐 32 位 volatile 访问，不接触用户内存、不调用新的锁或
等待原语；每次最多 512 个 device-memory 像素读取。无效地址、对齐或
几何降级为 `?`，但该检查不能捕获总线异常或保证设备访问有墙钟上界。
映射为 `kIOMapInhibitCache`；总线时延、读回与面板扫描的一致性、
其他写者及具体硬件行为尚未实测，须深审。

`nz=0` 只证明采样窗口的 RGB 全零，**不能证明整屏已黑或 logo 不在窗口
外**；前值 `nz>0`、后值 `nz=0` 表示采样窗口中的非黑内容在两次内存
读取间消失，不能单凭它证明面板上是 logo 或具体扫描时间。`BK` 时间戳
记录在后读回及既有观察回调之后，不是屏幕像素变化的精确硬件时间。
源 surface 的 `PIX` 含义仍见 [PIX 记录](nuwa-pixsig-20261125.md)。

成功 `newUserClient` 返回非空 client 时分配一条只增连接记录：

```text
CLI n=2 [c0/k1:p71(backboardd) so=? bk=?] [c1/k2:p? so=? bk=?]
```

`n` 是观察到的成功连接创建次数，不是当前存活的 client 数；`c` 是
记录槽，`k` 是本次观测连接序号，不能证明不同创建返回不同对象。
单次弱 CAS 若冲突或虚假失败就丢弃该次记录并令 `n` 后缀 `+`，表示
计数是下界，不在创建回调中重试。
仅当传入 task 等于当前 task 时复用既有 `pid_from_task` / `proc_selfname`
采集身份；后者是进程 self-name，不声称是 `p_comm` 原始字段。否则显示
`p?`。表容量 8、横幅最多列 3 项，超出或列宽不足显示 `+n`；按创建顺序
而非未知计数排序。读写只使用有界原子操作和固定表，不留 task/client
指针、不调用新锁或等待原语，也不读用户内存。

**尚未接入 user client 的 externalMethod 分发层。** 因此每条连接的 `so`
和 `bk` 均为 `?`，全局 `BK` 的 `cli=?`；这张连接清单不是 swap 来源
归属。同版 `SwapEnd` selector 5 及 `0x46c` 输入大小已有静态锚点（见
[display ABI](nuwa-display-abi-20261120.md) 的 A2 节），
但用于区分空/非空 surface 的输入字段、dispatch 对象生命周期和最终
request 对应合同尚未限定，不按创建顺序或 `kickOnce` 的当前 task 猜。

当前已接行序是 D1–D3 → RG → SBW → MADF → SBU → SBF → SBT → CLI → DSV → BK → SGM →
SGT → SGD → MCM → XP；UCRT 降到 XP 后的可选行。CLI 目前只有连接清单，
尚无分发层计数。
已有 SBW 的两秒 worker 有 `proc_find`、`fill_taskthreadlist`、
`task_findtid` 等可能等待的 helper；SBU 新增目标重验证和用户 VM 读取，
不能把整条采样路径称为非阻塞。
MADF 的撤销参数、采样限频、近似状态和深审边界见
[MADF 记录](nuwa-disable-mad-candidate-20261129.md#2026-11-30下一候选撤销禁用并采样-madf)。

## 黑屏含义

`bk` 在已验证的空 surface swap 经实际黑填充成功后递增；非空 surface
即使内容是黑色也走 `so`，不走 `bk`。因此 `bk>0` 证明该路径处理过
空 surface 请求，但不证明提交者想画黑、清屏后是否打算继续绘制，或该
事件导致 logo 消失。`0xff000000` 是该驱动对空 surface 请求的解释。
如果 framebuffer 再无写入且扫描和缓存不变，已有内容应保持；其他写者、
非空黑帧、硬件 blank、缓存或扫描路径改变均可能改变可见结果。

用户提供的背景是 iOS 16 swap 通常由 backboardd 的 CARenderServer 提交，
SpringBoard 经 CA 间接提交；本轮没有独立验证这一概括。即使将来拿到
backboardd PID，也不能据此断言 SpringBoard 直接提交 swap。

## 仍缺的接口证据

1. 有界阻塞读取已按用户本轮授权接入，但 xnu-8796 的
   `vm_map_read_user` 在该 kernel thread 的实际缺页、切图、锁序及退出
   竞争尚未验证，也没有墙钟超时；当前只是 host fixture 和语法检查。
   当前引用为强符号：既有 link filelist 含导出该符号的 `vm_map.o`，但
   未做最终链接；若将来移除该提供者会链接失败，而非运行时 `err=`。
   映像偏移只涵盖成功核对的主映像 `__TEXT`，非主映像和未知项保留
   原始值，不把 shared cache slide 当成主映像 slide。
2. `OriginalLegacySwapRequest` 已限定 surface、掩码与队列字段，尚未限定
   request→user client / connection 字段（见
   [display ABI](nuwa-display-abi-20261120.md#5-请求字段6-个)）。
   `newUserClient` 成功回调只证连接创建，不能关联后续异步 request；
   `kickOnce` 的当前 task 不能当成提交者。selector 5 有静态锚点，
   还缺可安全接入的 externalMethod 路径、surface 分类字段、对象
   生命周期和 request 对应合同。
3. scanout 内存读取在 host fixture 中只能验证计算、顺序及无效参数
   降级；真实映射读权限、缓存、device-memory 时延及面板扫描尚待
   深审/实机，不从 host 黑值推导面板结果。
4. 当前 `SBT` 是最多 32 项分页快照，不保证跨周期是同一线程集；接收端口名
   未取得。现有 recorder 的
   `port_name` 是发送目标名称，不得拿它冒充 receive port。将来取得线程
   状态、栈和映像后，`SBF/SBT` 仍仅是状态样本，不证明等待因果。

## 待深审及复跑

需审查 DSV 唯一 monitor 入口及 SBTH 的双入口、MADF 无锁状态读与 scheduler 写入、
跨 task 栈和映像读取的 map/exec/
page-fault/锁序、采样墙钟上界及阻塞对其他诊断的影响；另审发布序列、
单写者假设、事件覆盖/计数环、framebuffer 行预算、user client 身份
及 request 生命周期。最终语法检查和 fixture 由独立
`verifier` 针对最终内容复跑；本记录没有声明独立结果。

设备仓目录下的主机复跑（仅 syntax-only 和 fixture，不链接内核）：

```sh
p=/home/wh1stl3/.local/bin/python3.11
t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode/nuwa-madf-final-renderer.c
r=out/nuwa-cfx-r35l-copy-20261128
$p -B tests/test-nuwa-dsv-single-writer.py
$p -B tests/test-nuwa-display-census.py
$p -B tests/test-nuwa-container-snapshot.py
$p -B tests/test-nuwa-madf.py
$p -B tests/test-nuwa-sbu.py
$p -B tests/test-nuwa-waitchain.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$t"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$t"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$t" --build-dir "$r" --r35-dir "$r"
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r"
$p -B tests/test-nuwa-waitchain-core.py
$p -B tests/test-nuwa-waitchain-hooks.py
$p -B tests/test-nuwa-waitchain-task-id.py
$p -B tests/test-nuwa-waitchain-package.py
$p -B tests/test-nuwa-sb-threads.py
$p -B tests/test-nuwa-ufs-neon.py
$p -B tests/test-nuwa-pixsig.py
$p -B tests/test-nuwa-scanout-cli.py
$p -B scripts/test-nuwa-watchdog-policy.py
git diff --check
```

并在 `UniXNU` 目录用该 worktree 的 `GIT_DIR/GIT_WORK_TREE` 运行
`scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main`，
加工作树未提交路径的 area 检查；后者的方法见
`docs/nuwa-container-snapshot-20261129.md`。
