# SpringBoard / 空 surface 采样增量 — 2026-11-29

2026-11-30：当前源码按用户要求将 ARK 移到 UCRT 之后、SGD 之前；
ARK 仍占一个正文槽，SBW 保留槽和含标题最多 12 行不变。直接覆盖方案及
旧文件字段的 60 列优先级见 `nuwa-ucrt-container-fix-20261129.md`；
尚无新内核或设备结果。

## 2026-11-30 紧凑横幅与闪烁调查

用户报告本轮 `mobileactivationd` 反复退出；横幅闪烁，且横幅可见时也未见
`XP`/`XR`。主控转述 reviewer 退回 outer `69cf3259…`：原紧凑布局可裁掉
`SBW`，使等待链 worker 不开始采样，且多进程 EXIT 会突破 12 行。本次修改
横幅行选择及可见标记的触发条件，不修改 worker、退出记录或显示驱动；
未构建内核或镜像、未操作设备。以下为源码和宿主 fixture，实机面板、
deep_reviewer 及独立 verifier 均未验证。

默认显示顺序及合成示例（地址、PID 和次数不是设备实测）：

```text
UniXNU t=123s crashes=8 exits=11
EXIT p195 mobileactivationd sig=5 st=5 xN=8 other=3
XP p195 pc=0000000100123456
XR p195 b=0000000100000000
SBW 25 RECV pc=abc age=123ms chain=12
MADF p195 W pc=123 0:456
UCRT uuid=12345678 plist=1/1 act=mk err=0
ARK c=a u=2DE17A60 act=attrs fmt=x len=452
SGD hit=9/34 ucrt=- tot=16 ext=7 ex=EEF75A41
DSV bbd=54 sb=25:RUN mcm=61:RUN mad=195
D1 st=4 h=1 pres=1 why=window rst=read
DATA0 st=4 err=0 ro=0 dev=1234 seed=1 dur=?
```

标题后第一条 EXIT 与 XP/XR 指向可用的最近崩溃；XP 为保存的 PC，XR 为
image base，二者各自无效时独立显示 `-`。没有失败时显示 `EXIT -`；
没有可用崩溃时显示 `XP -`、`XR -`，EXIT 仍可显示其他失败。
其他进程不再单独占行；`other=N` 是已保留的其他进程名称分组数，不是
退出次数。分组淘汰或失败记录溢出后 `other=N+` 只表示下界。最新崩溃
进程仍优先于较新的非崩溃退出；宽度不足时先缩短名称，再省略 `sig/st`
以保留计数，仍不足时行末以 `~` 截断。
有四个正文槽时，EXIT、XP、XR、SBW 固定依次排列，XP/XR 分别位于标题后
第二、第三行；不足四槽时先保留 SBW，再按 EXIT、XP、XR 顺序取其余槽。

标题计入总上限，正文预算最多 11 行，因而无论 EXIT 分组数或 verbose
选择均不超过 12 行。令 `fit` 为 `bp_safe_rows` 的安全文本行数，
`cols=min(119,width/(6*scale))`；可绘制的几何下限是 `fit>=1`、
`cols>=5`。正文预算为 `min(11,max(1,floor(fit/2)-2))`：

- `fit=1`：只画 `SBW`，不画标题；`fit=2..7`：标题 + `SBW`。
- `fit=8..9`：标题 + EXIT + `SBW`（正文预算 2）。
- `fit=10..11`：标题 + EXIT + XP + `SBW`；`fit>=12` 才有 XR 槽。
- `fit>=26` 时才可容纳上述全部 12 行；行数仍受 framebuffer、锁和 yield 约束。

默认 `BP_MARGIN_ROWS=3` 时，`fit=1` 要求高度至少 `7*14*scale` 像素，
五列要求宽度至少 `5*6*scale` 像素。`fit=0` 或不足五列无法绘出完整
`SBW -`，本次不画横幅、不置位可见标记。

`xN` 只统计显示层从既有失败记录中观察到的事件，按该记录中最多 24 字符的
进程名称分组，重复重绘不增加计数；同名不同实例合并。
原记录只有最近三次失败，若两次显示读取间多于三条、或四个显示分组
发生淘汰，无法恢复未观察内容，`+` 表示下界；EXIT 采样本身还可能因
既有锁争用被丢弃。XP/XR 的原始四槽异常环可被后续异常覆盖，故不能
保证超过该保留范围后仍找到更早崩溃。EXIT/XP/XR 三行必须有至少四个
正文槽（另一个留给 SBW）；
原有 yield、两秒限频及 framebuffer 覆盖仍可使实际画面不完整或消失。
这些限制不能仅靠重新排列行消除。

`DSV` 的 SB/MCM 状态仅在各自 PID 与 DSV PID 匹配时附加，来源是独立
快照，不是同一时刻的原子状态。`SBW` 保留等待链原有状态和过期标记，
`chain` 来自已有 SBU 行，未知时为 `?`；它不证明等待因果关系。没有可用行
或列宽为 5–9 时显示 `SBW -`。所有行
最多 60 个字符或屏幕列宽，两者取较小值，截断用 `~` 标记。`SGD` 中
`ucrt=e5` 等表示原 SGT 的错误码。`D1` 的 `why` 保留
`window rst=...`，不再另占一行。
`SBW` 必须保留槽位：worker 在 `nuwa_wc_banner_visible` 置位前只发布
PENDING，不进行后续线程采样。标记仅在该槽的 `px_text` 返回后发布；
`SBW -` 和 `SBW trunc` 也计为已绘制，不再以六行预算或 40 列为门槛。
显示所有权、framebuffer、render/exit 锁或绘制前 yield 阻止绘制时不
新增置位；标记一旦置位仍保持原有粘滞语义。实际绘制不保证画面持续可见，
worker 还须找到对应 SpringBoard 主线程才开始采样窗口。

默认不选择 `PIX`、`PIX+`、`BK`、`CLI`、`GPU1/2`、`SCHED`、独立
`SGM`/`SGT`/`SB`/`MCM`/`PROC`、`SBT`/`SBF`/`SBU` 及独立窗口行。
需要重新查看旧细节时，编译渲染器时设置 `NUWA_BANNER_VERBOSE=1`
（生成的 `build-boot-progress-margin.py` 可接受
`--define NUWA_BANNER_VERBOSE=1`）；默认值为 0。普通
`build-nuwa-display-native.py` 目前不透传该选项，之后若确需开启应在
其渲染器编译调用添加该 `--define`。启用时紧凑优先区最多九行，
正文预算为 10 或 11 时留一或两行给 verbose 选择；低预算仍优先紧凑区，
verbose 行不能挤占 SBW，且总行数仍不超过 12。

### XP/XR 原因与证据

本轮已刷包对应的 `out/nuwa-ark-daily-20261130-build/BootProgress.c:2101-2132`
先把 D1–D3、RG、SBW、MADF、SBU、SBF、SBT、CLI、DSV、BK、UCRT、ARK 和
容器行放进优先区；`:2135-2169` 随后生成 EXIT/XR/XP；
`:2271-2274` 只在剩余预算内选择后者。优先区填满预算时，XP/XR 即使
已生成也会被排除；现场每次实际 `priority/budget` 没有独立记录，不能把
此源码上的充分条件称为该帧唯一已实测原因。

`package/boot-progress/BootProgressLifecycle.h:6-22` 的失败和 crash 分别
各保留三条；原始渲染器最多生成三条独立 EXIT，不是 EXIT 占满的八槽表。
`BootProgress.c:1381-1425` 的异常环有四槽，按 PID、名称、信号、
namespace、code 区分；`IOMFB_FDR_Loader` 被排除。原来的 XR 和 XP
均读取同一 `exit_ring[0]`，只要求 `exit_ring_count>0`；XP 的 PC 或 base
独立无效时输出 `-`，并不要求两者同时有效，也没有计时清除。
`bp_xp_sample` 使用退出当时的当前线程和 task，PID 不匹配或寄存器不可用
则相应字段无效，不依赖 waitchain 采样线程。新布局直接使用既有记录，
提前保留三行；不新增或挪用异常环槽位。

### 闪烁：源码支持的解释

- `out/nuwa-ark-daily-20261130-build/BootProgress.c:1212-1221` 将固件
  vinfo 映射存入 `display.frame`；`:2404-2432` 的 `touch_monitor` 每约
  30 ms 调用 `touch_overlay`，`:2315-2328` 在既有 render_busy 保护下
  调用 `crash_banner`。`:2072-2095` 在显示交接后限频至少两秒，并用
  计数/时间签名决定重画；`:2299-2311` 的 `px_text` 直接写该映射。
  不是每个 swap 或显示帧都重画，yield/忙时可跳过。
- 同一包的
  `out/nuwa-ark-daily-20261130-build/archive/NativeLegacyDisplay.cpp:275-305,323-340,350-405`
  在通过 `native_legacy_prepare_scanout` 后，把黑帧或 IOSurface 复制到
  `bootMapping`；`package/NuwaLegacyDisplay.cpp:253-259,268-276`
  验证该映射物理地址与 GOP console 一致并接入交接。该路径可覆盖横幅，
  下一次定时重画再出现，是最符合现有代码的解释；本轮未记录覆盖事件
  的时间关联或其客户端，不能断言具体由 SpringBoard 或 backboardd 导致。
- 该实际构建的 staged driver 没有独立的 direct-scanout/flip 路径；不能从
  用户态可能有多个 IOSurface 推导面板在两块物理扫描缓冲间切换。
  没有同时记录 UI 动画与横幅时间戳，也无法证明拍频。

建议暂时接受闪烁，使用行压缩和多次拍摄：零新增显示路径成本，不会改变
尚未验收的显示交换。若仍无法取证，备选是每次成功复制/清屏后安排一次
有界横幅重画：可缩短遮挡窗口，但增加慢速 framebuffer 写入与交接争用，
需审查既有 yield/所有权及启动延迟。再提高到每帧或与显示同步代价更高，
依赖尚未闭合的交换/刷新通知，可能拖慢启动并扩大到 defer 的显示路径；
本轮均未实施。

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
