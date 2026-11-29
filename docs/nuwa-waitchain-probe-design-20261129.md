# nuwa SpringBoard 等待链探针设计 — 2026-11-29

状态：**离线研究 / self-checked；设计未实现、未构建、未上机、未经过 deep_reviewer**。
本设计只读目标，不主动修改进程、消息、调度策略、端口或设备持久状态；采样
本身仍会使用 CPU、引用和既有锁，不能声称对运行完全无扰动。不把输出当作
认证、显示验收或持久交互证据。认证仍为 NOT REACHED。

## 结论

**按用户决定必须实现等待链探针，适配细节可调整，机制不可取消。** 固定版本
sheng 的两个指定文件本身**没有安装发送路径钩子**；同一提交的
`sheng-main-thread-profile.patch` 与 `BootLatencyTrace.c` 则确实实现了
`mach_msg2_trap`/接收 continuation 的三阶段钩子（见第 2 节）。本设计复用其
有界观测思路，并扩展为 SpringBoard → B → C，而不照搬 arm64e 版本或板值。
候选对端不是完整因果证明；只有获得等待状态、请求/应答阶段及对端身份的对应
证据后才能称为「A 在等 B」，B 的无关线程联系 C 也不能自动证明因果链。

本轮不授权实现。若以后要接入线程/IPC 锁、系统调用路径或用户栈读取，先回答
第 6 节的 deep_reviewer **适配细节**问题；不再审是否需要该机制。新内核和
上机分别遵守既有构建、审查及当轮设备授权门禁。

## 1. 来源与许可

来源固定为公开仓库
[`UniXNU/UniXNU-sheng@c8f92b208068eeaa4cd2b0f592671f04ee70076e`](https://github.com/UniXNU/UniXNU-sheng/tree/c8f92b208068eeaa4cd2b0f592671f04ee70076e)。
2026-11-29 只读查询该仓 HEAD 为 `993f6bdd2c0eb01181f69a25a302eb6eed1e4059`；
分析和以下哈希仍固定于请求的 commit，不跟随 HEAD。哈希对 GitHub raw 响应的
原始字节计算，不经过换行转换。

| 文件 | 字节 | SHA-256 | 文件头许可 |
| --- | ---: | --- | --- |
| [`package/BootProcessProbe.c`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootProcessProbe.c) | 8,028 | `d694aa0caa007e605660a7d1ef9a27756e3eca33ab9967453165812b80b74337` | `BSD-2-Clause-Patent` |
| [`package/BootUiTraceProbe.c`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootUiTraceProbe.c) | 73,166 | `fee1ce5ef169d71ba2c7384f5dcbfec5df8f615edcd4c07c663eb851fd245143` | `MIT` |

同一 commit 的仓库 [`LICENSE`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/LICENSE)
标识 `BSD-2-Clause-Patent`，但第二个文件头明确为 MIT，不能将两个文件都标为
BSD。辅助文件 [`BootUiTraceCore.h`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootUiTraceCore.h)
头亦为 MIT。以后若复制具体代码，分别保留适用版权、许可声明及二进制分发要求；
本次没有引入代码。sheng 是机制参考，不复制板级资产。

另外核对同 commit 的实际钩子来源：
[`patches/xnu-12377/sheng-main-thread-profile.patch`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/patches/xnu-12377/sheng-main-thread-profile.patch)
SHA-256 `3963c390c07b2c266100667e6039920f8bed108ce71c0844e1a88ec81ad3c9af`，
文件无独立 SPDX，仓库 LICENSE 为 BSD-2-Clause-Patent；补丁修改的 Apple XNU
源码另遵循 APSL-2.0。
[`package/BootLatencyTrace.c`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootLatencyTrace.c)
SHA-256 `305fc493c53196532bd1658845e35b5be8787d4b924dfb8bb183cd2d1424b04e`，
文件头 MIT。将来若复制代码必须分别保留许可。

## 2. 上游机制与证据边界

1. [`BootProcessProbe.c:40-91`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootProcessProbe.c#L40-L91)
   通过 `proc_iterate(PROC_ALLPROCLIST | PROC_NOWAITTRANS, ...)` 选择进程，
   从 `proc_pid`、`proc_best_name` 和 `proc_task` 取得 PID、名称和任务；其独立
   capture worker 在 `task_lock_try` 成功后遍历 `task->threads`，最多 128 个。
   每线程关中断并 `simple_lock_try(thread->sched_lock)`，读取 `state`、
   `sched_pri`、`wait_event`、`continuation` 和 `machine.upcb` 中用户 PC；
   并计数 `TH_RUN`、`TH_WAIT` 与锁忙项。任务锁失败即报告 unavailable/busy。
   线程计数有界不等于 `proc_iterate` 有时间上界：文件头明确指出它仍可能等待。
2. [`BootUiTraceProbe.c:107-165`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootUiTraceProbe.c#L107-L165)
   在任务锁下引用 `task->map` 和 `task->itk_space`；最多采样 64 个线程
   （`BootUiTraceCore.h`），在 scheduler 锁下复制 `thread_id`、`c_switch`、
   CPU recount、`state`、`block_hint`、`wait_event`、`sched_pri`、用户 PC/LR/FP、
   x16、x0–x7 和满足条件的内核栈。随后释放 task/thread 锁，在独立 worker 中
   `vm_map_read_user` 做有界用户帧指针读取；这个读取可以缺页或阻塞。
   线程引用、寄存器和用户帧不是一个停止所有线程的原子快照。
3. 上游 `lookup_peer` 只对保存的 `x16 == -47` 处理，取 x3 低 32 位作发送
   port name、`x1 & 1` 判有发送选项；`ipc_port_translate_send(space, name)`
   成功返回已加锁 port，`ipc_port_get_receiver_task_locked` 取当前 receiver
   PID，再 `ip_mq_unlock`。其 `peer_code` 区分不是 trap、零名字、无 space、
   转换失败、无发送选项等。查询是**采样时的接收者**，不证明消息已成功发送、
   该线程现在等待回复或接收者在处理该请求。指定文件没有用 `ith_object`
   来推断发送对端。
4. `boot_ui_trace_role_peer` 选该角色**第一个线程组**中 `peer > 1`、
   不等于自身、`peer_code == 0` 的 PID；不要求线程组是主线程或 `TH_WAIT`。
   [`BootProcessProbe.c:119-134`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootProcessProbe.c#L119-L134)
   从上一轮 SpringBoard 角色取第一跳，下一轮用 slot 4/角色 U 跟踪它；再从
   U 的上一轮结果取第二跳，slot 1/角色 B 跟踪。发布忙返回 -1 则保留先前
   选择；第一跳变化会清除旧第二跳。它是跨轮、按 PID 的启发式，可能跨时刻、
   跨线程或遇 PID 重用，并非已关联的 A→B→C 调用链。
5. 等待时长来自**另一条 stuck 扫描**，不是上述每条 peer 边的发送时间。
   [`stuck_age`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootUiTraceProbe.c#L549-L570)
   在 512 项表中以 TID 有界探测 8 项，比较 `wait_event`、`c_switch`，相同则
   用扫描时钟减首次见到的秒数；15 秒未刷新可回收。`boot_stuck_scan` 每 5 秒
   最多扫描一次，特定 `TH_WAIT` 且非 `TH_RUN`、VM 或不可中断条件下达到 20 秒
   才记作 stuck。它是匹配样本的时间跨度，不是内核提供的精确消息等待起点，
   也不能排除采样间发生不可见的状态变化。
6. 输出由 draft/published 缓冲和非等待的原子发布门交给 renderer：
   `boot_process_rows[10][120]` 为进程摘要，`STK*` 包含主线程/线程组、
   peer PID、寄存器、用户及内核帧，`STACK64` 为分页标签；`SK*` 为长等待线程、
   时间和栈。代码另有高频 client ring/latency 导出，属于可选的更大采样面，
   不是最小等待链所必需。上游分组可能省略无用户帧链的组，不能据无行推断空闲。

7. 同一 sheng 提交的
   [`sheng-main-thread-profile.patch:27-104`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/patches/xnu-12377/sheng-main-thread-profile.patch#L27-L104)
   在 xnu-12377 `mach_msg2_trap` 选择一个目标 TID，提取目的地/回复端口并
   翻译发送权，回调记录进入、接收开始、普通返回或 continuation 返回；
   不是前述两个快照文件内部的钩子。
   [`BootLatencyTrace.c:39-90,213-224`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootLatencyTrace.c#L39-L90)
   为该线程保留一条 pending，记录开始、接收、结束时间、PID、消息 ID 和返回；
   返回后总调用时长 ≥250 µs 才写事件 37，导出时仍未返回写事件 40。
   该阈值不是“仅等了 250 µs 才开始跟踪”；进入时就记 pending，普通纯接收
   不指明发送方。此源只跟踪单个 SpringBoard 主线程，不自动生成两跳因果链。
   `cs-profile=1` 的主线程选择和相关延迟采集在
   [`BootDiagExport.c:330-334`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/package/BootDiagExport.c#L330-L334)
   所示的至少 50 次 swap 后才启动；nuwa 当前需要在显示推进前观测，不能照搬
   这个启动门槛。该补丁的 `mach_msg_receive_results(NULL)` 与 nuwa xnu-8796
   的无参版本不同，必须按 8796 重新适配。

### 2.1 输出面、实际读取与官方说明

| 输出面 | 固定来源中的实际路径与限制 |
| --- | --- |
| 页面及 live 横幅 | 指定两个文件先填内存行，不是直接把等待链 `printf` 到串口。`BootProgress.c:327-329,350-351` 把 UI trace 画到 framebuffer；`:1001-1013` 在 live banner 放 SpringBoard、第一跳 U、第二跳 B，受剩余几何和角色行额约束。`boot-ui-trace` 每 8 秒分页，进程 worker 约每 2 秒采样；页面/面板是否可见是运行时问题。 |
| 持久化文本日志 | `BootLog.c:1-14,911-929` 用 `log=1` 把 `[stacks]` / `[stuck]` 行及消息缓冲约每 2 秒写入 sheng 的 UFS 日志窗口；每角色最多 64 行、stuck 最多 40 行，各 120 字节缓冲。`BootProcessWorker.c:12-26` 的独立 worker 需要 `boot-ui-trace=1`，不是 UART 写出。**这是 sheng 的存储实现，不得移植其分区位置或默认写 nuwa userdata。** |
| 选配二进制和 sysctl | `BootUiTraceProbe.c` 的 client 采样环由 `BootDiagExport.c:274-279,788-804` 导为 `kernel.client.bin`；`BootLatencyTrace.c` 的 Mach 事件进入 `kernel.latency.bin`。`BootDiagExport.c:20-36` 的 `kern.unixnu_prev_log` 是**上一轮 UFS 日志副本**，不是两个指定文件直接提供的实时 sysctl。`BootUiTraceProbe.c:1254-1257` 的 `printf` 是退出栈 `exit-trace`，不是等待链行。 |

源代码原始格式与**合成示例，非实机读数**：

```text
BootProcessProbe.c:87
  "%.15s p%d n%u r%u w%u b%u t%u s%x/%d W%llx C%llx U%llx +%x"
  SpringBoard p123 n10 r1 w9 b0 t1 s1/31 W1234 C5678 U123456 +0
BootUiTraceProbe.c:247,271
  "STK%c p%d cache+%x image=%llx pc=%llx lr=%llx fperr=%u peer=%d/e%u"
  "STK%c#%u x%u p%d(%.12s) %llx %llx"
  STKS p123 cache+0 image=100000 pc=100010 lr=100020 fperr=0 peer=456/e0
  STKS#2 x1 p456(daemon) 100010 100020
BootUiTraceProbe.c:707
  "SK%u p%d %s tid=%llx %us hint=%u ev=%llx st=%x%s"
  SK0 p123 SpringBoard tid=42 20s hint=1 ev=1234 st=9
```

这些行每个 `char[120]` 最多 119 个可见字节；trace 分页共 14 行，每行分成
两个 60 字节半栏，最多 64 线程、128 组。上面的 `SK` 仅来自特定 VM 或不可
中断等待、每 5 秒扫描且匹配跨度 ≥20 秒的 stuck 扫描，不是普通 peer 的门限。
代码没有直接 `printf` 整条等待链，也没有“必须达到 N ms 才采样对端”的条件。

官方文档分别固定版本，不能混用参数名：

- 本地 pin [`UniXNU@693f5d9c docs/zh/porting/display.md:51-56`](https://github.com/UniXNU/UniXNU/blob/693f5d9cae8a408dd18b39f3f9fdc4228c934241/docs/zh/porting/display.md#L51-L56)
  写“应先抓取显示服务和 SpringBoard 的等待链”，没有指定唯一呈现面。
  只读查询的当前官方 HEAD
  [`UniXNU@fdf81eaa docs/zh/porting/display.md:39-54`](https://github.com/UniXNU/UniXNU/blob/fdf81eaa832ce5c850d3c53c698407aa722a4653/docs/zh/porting/display.md#L39-L54)
  没有这一原句，但仍要求显示服务、画面、交换和帧时序证据。
- [`UniXNU@fdf81eaa docs/zh/guide/debugging.md:66-75,119-143,289-309`](https://github.com/UniXNU/UniXNU/blob/fdf81eaa832ce5c850d3c53c698407aa722a4653/docs/zh/guide/debugging.md#L66-L75)
  将 UART 和 framebuffer 诊断页列为不同来源；UI trace 8 秒翻页，抄录后用
  `python3 scripts/decode-boot-ui-trace.py trace.txt`。不要求每块板接实体 UART。
- [`UniXNU@fdf81eaa docs/zh/guide/requirements.md:113-120`](https://github.com/UniXNU/UniXNU/blob/fdf81eaa832ce5c850d3c53c698407aa722a4653/docs/zh/guide/requirements.md#L113-L120)
  对 **bring-up 整体**另列“有 UART 或 USB 日志通道”；本次仅靠横幅读单次
  等待链摘要，不等于宣称这项全局日志通道要求已满足。
- [`UniXNU@fdf81eaa docs/zh/porting/log-capture.md:114-149`](https://github.com/UniXNU/UniXNU/blob/fdf81eaa832ce5c850d3c53c698407aa722a4653/docs/zh/porting/log-capture.md#L114-L149)
  在存储就绪后说明日志窗口与 Linux/USB CDC 或 recovery 读取；参考配置
  `log=1 boot-ui-trace=1`。这是对持久化抓取的要求，不是给 nuwa 授权写存储。
  [`gpu-diagnostics.md:44-82`](https://github.com/UniXNU/UniXNU/blob/fdf81eaa832ce5c850d3c53c698407aa722a4653/docs/zh/porting/gpu-diagnostics.md#L44-L82)
  说明选定 250 µs Mach 调用和二进制解码，同时明确不采集完整 Mach 消息流。
- sheng 实机报告
  [`reports/ipados27-touch-frame-gaps.md:19-23,66-73`](https://github.com/UniXNU/UniXNU-sheng/blob/c8f92b208068eeaa4cd2b0f592671f04ee70076e/reports/ipados27-touch-frame-gaps.md#L19-L23)
  原文：“SpringBoard's main thread spent 4.644 s in a synchronous XPC call to
  `iconservicesagent` PID 387.” 同一报告要求对日志读取器产生的 `RUN` 执行
  `python3 scripts/sheng-springboard-profile.py "$RUN/diag/files/kernel.latency.bin"`，
  翻屏间隔来自 `kernel.rings.txt`；这是**日志文件/主机解码**证据，不是截图
  或实体 UART 证据。原始日志未随报告公开，不能独立重放该设备结论。

**nuwa 呈现决定：** 复用现有 BootProgress live 行及可拍摄诊断页作为本次
输出面，不要求额外 UART、sysctl 或持久化写入。它足以展示一次运行的当前
两跳摘要、状态、时间和失败计数；不能保证保留全部中间事件或证明因果。
以后若需长时间/完整事件，再单独设计从既有内核消息缓冲读取的输出，不在本轮
假定 UART 或写入 userdata 已可用。

## 3. 20H392 和本地重建内核适配清单

### 输入和判定含义

- 本次实算 donor `D:/Code/PortingiOS/UniXNU/out/ipsw/20H392/kernelcache.decompressed`
  50,937,856 B，SHA-256
  `2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`。
- nuwa SBTH r5 的本地**重建** `out/nuwa-sbth-20261128-build-r5/kernel.macho`
  SHA-256 `d2a673dc5b7c91f7cddafd8b33c54097815ad71cbab091b1444afee04098729c`；
  `native-with-stabs.map` SHA-256
  `72efff0fa0a43861853c8fd65d04690bd4e56ca65da50e8ff4dfe8730e652de4`。
  其 `native-with-stabs.macho`、map 和 `sbth-linked.disasm.txt` 对照确定符号及
  编译后的字段使用。地址为**该特定 r5 重建产物的静态地址**，不是 donor 地址，
  不可硬编码到未来内核。
- 检查使用两个 `scripts/derive-nuwa-*-abi.py` 所用的
  `kits/XnuPrelink/native_prelink.py`：`macho` + `exports` 读取外部已定义符号；
  后者不枚举隐藏/局部符号。两个 derive 脚本分别针对显示和 HID，**均不输出
  本表所需的 IPC/thread 原始偏移**。没有运行会写出 ABI 文件的 derive 命令。
  同时查看实际 r5 map、SBTH 反汇编以及本机 xnu-8796 工作树头文件/实现。
- **已取得** = r5 符号表、map、反汇编或同构建源码已找到；**待导出** =
  现有 derive 未产出该字段的数值，实施时按下节 D1 输出并核对。这里的“已取得”
  不代表运行安全合格；后续每个最终候选都重算，不硬编码 r5 地址。

| 必需项 / 本地具体来源 | 状态 | 导出失败时的最小同机制实现 |
| --- | --- | --- |
| `mach_msg2_trap` `0xfffffff00726b69c`、`mach_msg_overwrite_trap` `0xfffffff00726af04`、`mach_msg_trap` `0xfffffff00726b694`；r5 map `:44981-44987`；8796 `syscall_sw.c:137-154` 为 31/32/47，`syscall_sw.h` 为 -31/-32/-47 | **已取得**。donor 外部表未见；常规主线用 `mach_msg2_trap`，覆盖报告分别列出 -31/-32。 | 不猜 donor 地址：按已取得的 `ipc_kmsg_send` 共同发送路径接同一事件，保留 trap 入口/返回锚点以识别阶段；静态检查每一入口是否到达该路径。 |
| `ipc_kmsg_send` `0xfffffff007253988`、`mach_msg_trap_send` `0xfffffff00726b2a0`、`mach_msg_trap_receive` `0xfffffff00726b50c`；r5 map `:44693,44984-44985` | **已取得**。后两者为本地符号：未来在同一 `mach_msg.c` 编译单元插桩，不建立外部硬编码绑定。 | 若 map 导出缺失，按源文件的 `mach_msg_trap_send/receive` 精确锚点编译同 TU，检查生成对象和最终反汇编；不修改原语义。 |
| `ipc_mqueue_receive` `0xfffffff007259e80`、`ipc_mqueue_receive_continue` `0xfffffff007259d74`、`mach_msg_receive_continue` `0xfffffff00726aeb8`；r5 map `:44726-44728,44982`；`ipc_mqueue.c:868-895` | **已取得**。`THREAD_WAITING` 与立即返回、异步 continuation 是不同路径。 | 若单个符号缺失，使用同编译单元源码锚点 `ipc_mqueue_receive_on_thread_and_unlock` 的返回值和 `mach_msg_receive_continue`；即时返回与异步返回都必须闭合。 |
| `ipc_port_translate_send` `0xfffffff00725c2cc`、`ipc_port_get_receiver_task_locked` `0xfffffff00725e7cc`、`task_pid` `0xfffffff0072c6380`；r5 map `:44775,44817,46623` | **已取得**。translate 前无锁、成功后 port 锁持有且不新增引用；receiver helper 只在 port 锁内调用。 | 优先在已有 `ipc_kmsg_send` port 锁内取 PID；若仅有 trap 入口可用，参照 sheng 在无锁上下文 translate 并立即解锁，失败只记失败。禁止在已持 port 锁时再次 translate。 |
| `ipc_port.ip_receiver`、`ipc_space.is_task`：8796 `ipc_port.h:160,480-501`、`ipc_space.h:129`；r5 helper 已编入 | **待导出**，D1 字段 `ipc_port.ip_receiver`、`ipc_space.is_task`；仅在需要原始偏移时消费。 | 用已取得的 `ipc_port_get_receiver_task_locked`，不走裸偏移；若 helper 不可静态绑定，在已持 port 锁的**同一源码 TU**使用其源码的 `ip_in_a_space` 检查及 `task_pid`，不异步保留借用指针。 |
| `task->bsd_info`：8796 `task.h:272` 实际为 `bsd_info_ro`；r5 `_get_bsdtask_info` `0xfffffff007300cf8`、`_task_pid` | **已取得可替代接口；原始字段待导出**，D1 字段 `task.bsd_info_ro`。 | sender/receiver PID 使用 `task_pid` 或已有 `proc_*`；若需进程身份使用 `get_bsdtask_info` 与经过审查的 proc 引用合同，绝不把 `bsd_info_ro` 直接当 `proc_t`。 |
| `proc.p_pid` / `proc.p_comm` / `proc.p_name`：donor `_proc_pid` 指令 +96、`_proc_best_name` 的 comm +1384/name +1401；r5 SBTH callback +96/+1464、r5 `_proc_best_name` name +1481 | **已取得**，来源分别是 donor 与 r5 反汇编；两者 comm 不同。 | 用 `_proc_pid`、`_proc_name`/`_proc_best_name` 代替固定偏移；identity 由 worker 持引用核对。 |
| `thread.state`、`wait_event`、`ith_object`：8796 `thread.h:326,407,621-625,925` | **待导出**，D1 字段 `thread.state`、`thread.wait_event`、`thread.saved.receive.object`。`ith_object` 是接收对象，不是发送对端。 | 按相同编译配置在源码内直接读类型化成员；若不能安全读 `wait_event`，用 task 线程枚举 + port 的已持锁 receiver 信息和同 TID 收/发事件关联，持续时间按已记录的接收阶段而非伪造 wait_event；状态读取仅在既有 scheduler 锁合同获批后进行。 |
| `thread.thread_id`、`c_switch`、`block_hint`、`sched_lock`：8796 `thread.h:357,589,684,777,903`；r5 `_thread_tid` `0xfffffff0072d4d44` 反汇编读 +1232，`_thread_lck_grp` 已导出 | **TID 已取得；其余偏移待导出**，D1 字段 `thread.thread_id`、`thread.c_switch`、`thread.block_hint`、`thread.sched_lock`。 | 用 `_thread_tid` 和同 TU 的类型化成员；不能取得 `c_switch`/hint 时仍跟踪进出事件，但报告缺失标记，不把采样跨度冒充连续等待。 |
| `thread.machine.upcb`：r5 `_get_user_regs` `0xfffffff00740bd58` 读取 +272；SBTH 既有 `get_user_regs` | **已取得 r5 helper**，D1 可输出 `thread.machine.upcb` 交叉核对；不使用 donor 的猜测偏移。 | 通过带线程引用的 `get_user_regs`；此方案不依赖读取用户栈或寄存器确认目的地。 |
| `task.threads`、`thread.task_threads`、`task.thread_count`：8796 `task.h:196,202`、`thread.h:684`；r5 `_fill_taskthreadlist` `0xfffffff007302294`、`_task_findtid` `0xfffffff0072cc18c` | **helper 已取得；原始偏移待导出**，D1 字段 `task.threads`、`thread.task_threads`、`task.thread_count`。 | 复用现有 SBTH 的 `fill_taskthreadlist` + `task_findtid` + `thread_deallocate`；或在既有 task 锁内有界 `queue_iterate`。两个 helper 可能等锁，不能称非阻塞。 |
| 引用与释放：r5 `_ipc_space_reference` `0xfffffff0072659a4`、`_ipc_space_release` `0xfffffff0072659b8`、`_task_reference` `0xfffffff0072d2068`、`_task_deallocate` `0xfffffff0072d2070`、`_thread_deallocate` `0xfffffff0072d4488` | **已取得 r5 符号**；`ipc_space.h:237-238` 把 `is_reference/is_release` 映射到前两个接口；SBTH 既有源码及链接反汇编展示 task/thread 引用平衡。 | port 锁内只留标量不新增引用；需要跨采样持有 space/task/thread 时，在既有调用合同下成对引用与释放，实际 `_grp` 调用按最终重编对象核对。 |
| `current_thread` `0xfffffff007403e64`、`proc_selfpid` `0xfffffff0076fc3c8`、`get_task_uniqueid` `0xfffffff007302750`、时间和进程引用 | **已取得 r5 符号**，`proc_find`/`proc_rele`/`proc_uniqueid`/`mach_absolute_time` 及转换亦已导出。`get_task_uniqueid` 走 `get_bsdtask_info`/`proc_uniqueid_task`，不是裸读 `task.task_uniqueid`；port 锁内可否调用须深审。 | 在线程/进程 worker 锁外完成名称及 proc identity 验证；锁内只复制深审确认安全的标量，未验证的 peer 身份标候选并在下一轮重新取证。 |
| `proc_iterate` `0xfffffff0077006dc` | **已取得本地链接符号，不是最终外部导出**；既有 SBTH 已在同一静态链接中使用。 | 复用现有进程 worker 的身份/引用，不从新模块硬编码该地址；目标消失或 PID 复用则清理并重新寻找。 |

本地 donor 与重建内核的 struct 布局不可互换；所有 D1 输出都绑定 r5 或未来
最终重建内核 SHA。donor 外部符号表未见只说明 `native_prelink.exports` 未枚举，
不能推定该函数不存在。

### D1：待实现的导出器与命令

**以下是实现任务的接口规范，不是现有脚本或本轮已运行命令。** 新增
`scripts/derive-nuwa-waitchain-abi.py`，复用现有 `derive-nuwa-display-abi.py` 的
donor SHA 校验与 `native_prelink.macho/exports`；解析 r5 `native-with-stabs.map`
和重建产物，读取 XNU 原始 `*.o.json` 的 `directory`/`arguments`。按**同一**
8796 配置编译只含 `__builtin_offsetof`/`sizeof` 的独立 ABI 探针对象并从对象
常量段读取值；再对 `_thread_tid`、`_get_user_regs`、`nuwa_sb_cb` 做指令交叉
检查。不得把参考 donor 的偏移套到重建内核。三个已存在的原始 recipe 位于
`$tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/` 的
`mach_msg.o.json`、`ipc_kmsg.o.json`、`ipc_mqueue.o.json`。

```sh
# 后续实施时执行；本次没有创建或执行该脚本
tree=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree
obj="$tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT"
b=out/nuwa-sbth-20261128-build-r5
python3 -B scripts/derive-nuwa-waitchain-abi.py \
  --kernelcache /mnt/d/Code/PortingiOS/UniXNU/out/ipsw/20H392/kernelcache.decompressed \
  --native "$b/native-with-stabs.macho" --link-map "$b/native-with-stabs.map" \
  --recipe "$obj/mach_msg.o.json" --recipe "$obj/ipc_kmsg.o.json" \
  --recipe "$obj/ipc_mqueue.o.json" --out out/nuwa-waitchain-abi
```

约定输出 `out/nuwa-waitchain-abi/abi.json` 和
`out/nuwa-waitchain-abi/NuwaWaitchainAbi.h`，JSON 至少包含 `donor_sha256`、
`native_sha256`、每个 `symbols.<name>.{address,visibility,provider}` 和每个
上述 `offsets.<type.field>.{offset,width,recipe,checked_by}`；header 仅给
已验证项生成带类型/宽度的常量。数字是实际派生结果，不预填假值。
导出器失败时按表中类型化成员/现有 helper 实施同一等待链，再用同配置最终
反汇编与 host fixture 验证；若连该等价接口和锁合同都无法确认，则修复绑定、
不放行该构建，**不取消等待链机制**。

## 4. 必须实施的最小边界与事件路径

本节为后续实现规格；本轮仍不写代码。默认关闭、显式启用；只读目标数据，
不添加锁对象，不改变 `mach_msg` 参数、权利、调度、语义或返回值，失败只
更新失败/丢失标志。使用既有 IPC/task/scheduler 锁域或原子，绝不在诊断上
阻塞、重试或持锁打印。既有 XNU 例程自身可能等锁，实际最长耗时必须测量。

1. **固定内存。** 为最多 3 个进程（SpringBoard、B、C）、64 个在途 TID、
   256 个 64 字节事件及 3 行 `char[120]` 预留静态表；事件表 16 KiB、在途表
   4 KiB，连同目标、计数、发布区总计以编译期断言限制 ≤24 KiB。每次进程
   枚举最多 128 线程。满表、记录冲突或缺引用只记 `drop`/`busy`；不等待，
   不分配，不跟随用户地址或保存消息载荷/裸对象指针。事件至少存单调序号、
   TID、时间、源/目标 PID、可验证的 identity、类型、消息 ID、返回和标志。
2. **发送事件。** 以 8796 `ipc_kmsg.c:2873-2947` 为具体接入锚点：原有
   `ipc_kmsg_send` 取得目的 port 的既有 mqueue 锁，已通过 `ip_active` 后、
   kernel-space 分支前，对已选目标调用 `ipc_port_get_receiver_task_locked`，
   复制标量并记录候选接收 PID；每条消息只记录一次，importance `retry`
   不重复，排除内核自身发送/回复。对 `mach_msg_trap_send` 的结果另记
   send-result；原函数 `MACH_MSG_SUCCESS` 仍可能代表消息被销毁或交给内核，
   不能直接称对端已处理。helper 是否可在该锁域内使用须深审，若有问题，
   调整到 sheng 补丁所示的 trap 无锁入口翻译，并明确锁竞争与接收权变化。
3. **接收事件与 continuation。** 在 8796 `mach_msg.c:878-940` 设置
   `ith_object` 后、`ipc_mqueue_receive` 前记录 `RECV_ENTER`；在
   `ipc_mqueue.c:868-895` 检查到 `THREAD_WAITING` 后记录 `WAIT_ARMED`。
   在 `mach_msg_trap_receive` 的即时返回及 `mach_msg_receive_continue`
   异步返回各记录一次 `END`，保持同 TID/序号并复制原结果，既不改变也不
   重放调用。`WAIT_ARMED` 到显示时的 `a` 是**自等待登记起的经过时间**，
   并非已证连续睡眠时长；立即唤醒、超时、退出和漏记均需独立状态。
4. **两跳追踪。** 现有两秒进程 worker 负责 PID + `proc_uniqueid` 复核、
   名称和目标集；从 SpringBoard 的候选 PID 设置 B，再从 B 的事件设置 C，
   TID/采样序号及各自时间窗口分别保留。只有身份复核有效才继续跟踪；
   换 PID/unique ID、溢出、超时或缺样本即清理相关边并计数，不保留过时
   指针或名字。B 的线程没有与 A 的请求关联时，B→C 明确显示 `CAND`。
   `thread.state` 只有在既有锁合同确认后标 `WAIT`；状态不可取仍显示已记录的
   `ARM` 和候选对端，不把该情况当作取消探针的理由。
5. **发布与期限。** 热路径每次对固定槽位做有限次 relaxed 原子操作；单次
   CAS 失败即 drop，不自旋。多字 payload 均用原子字段；以 release 提交序号、
   acquire 读取并双读序号，版本变化即丢弃，避免仅用 relaxed 读出撕裂记录。
   所有打印、名称解析、行格式化和时间换算在 worker/renderer 锁域外。
   诊断运行窗口从首次确认目标身份时开始、持续 120 秒，每 2 秒发布一次；
   停用时不改变业务状态。
   单次已有锁调用可能没有墙钟上界，心跳只能标 `STALE`，不能强制取消它。

### 输出、行宽与优先级

最终固定三行，状态、一跳、二跳各一行；以下数字仅是合成格式示例：

```text
SBW st=LIVE seq=12 hop=2 drop=0 hb=61
SBW1 p123:SpringBoard>p456:daemon WAIT a=4000ms CAND
SBW2 p456:daemon>p789:service ARM a=2000ms CAND
```

`CAND` 表示接收权候选，不宣称 B 正处理 A 的请求；`WAIT` 仅是持锁采样到
该发送线程为 `TH_WAIT` 且非 `TH_RUN`，并非证明对端导致等待；`ARM` 是已
登记接收等待。`a` 为自 `WAIT_ARMED` 起经过的毫秒，不标为精确睡眠时长；
无登记时输出 `a=?`。`hop` 为身份复核后的可显示跳数，`drop` 为溢出/冲突
累计，`hb` 为工作线程心跳；状态含 `OFF`、`PENDING`、`LIVE`、`BUSY`、
`STALE`、`OVERFLOW`、`DONE`。每个 PID 内部绑定 unique ID 和样本序号，
屏显截取最多 12 个 ASCII 名称字符；不输出内核指针、端口地址或消息内容。

每行最多 **79 个可见 ASCII 字符**（缓冲 `char[120]` 另含 NUL），同时受
`min(BP_COLS-1, display.width/(6*scale))` 实际列宽约束；不够时采用完整的
短状态行并标 `trunc`，不得静默截掉状态或 PID 后仍声称完整。待实现时要
用最大 PID、时长、名称及小几何做机械测试，79 不是屏幕实测宽度。
行位：在现有 `crash_banner` live 行数组中分配**连续的 3 个逻辑行**，依次
为状态、一跳、二跳；由 `bp_banner_select` 按本次几何决定物理行，不指定
固定 y 坐标。选择优先级为 panic/exit、`DATA`/`PROC`/UFS 关键行和 SBTH
摘要优先，接着 SBW 状态、一跳、二跳，最后一般性能/GPU/栈明细。现有 SBTH
摘要行 0 和其独立的物理明细行 48–51 不改；确保 live banner 与该明细、
panic 保留区和 comb 的几何不重叠。空间不足时按同一顺序裁剪并显示 `trunc`，
不伪称整链；yield/bound 门不变。显示回写及可见性须在最终几何中验证，像素
写入不等于面板显示。

**一次授权上机可见：** 在诊断页可见、120 秒窗口内若产生目标通信，可拍到
SpringBoard→B 与 B→C 的候选 PID/名称、当前 `ARM`/`WAIT`、登记后经过时间、
丢失计数及心跳；无第二跳、身份失效、进程未出现或锁忙时明确显示相应状态。
不能保证每次都会出现通信，也不能从一张画面证明完整因果或空闲。

## 5. 适配细节可调整，机制不可取消

`ipc_port_translate_send` 要求入口无锁；在已持 IPC/scheduler/task 锁的点
重复翻译可能自锁或反转锁序。新事件必须局限于已审锁域的有界标量复制：
不在热路径分配、打印、取进程名、遍历任务或读用户内存。当前的候选接入点、
表容量和采样频次可依 deep_reviewer 调整，但不以纯 SBTH 或无对端的栈采样
替代等待链。即使原子发布，也必须审查嵌套、中断、SMP 与丢失；记录失败
不改变任何 `mach_msg` 返回值。

| 观察结论 | 最低证据 |
| --- | --- |
| A 的候选对端为 B | 发送事件中的活动 port 锁内 receiver PID、源 TID、捕获序号及 PID/unique ID 复核；移交、退出、丢失时降低为候选或失败，不推断 B 已处理。 |
| A 的线程正在等待 | 同 TID 的接收登记事件、未丢失的完成/取消事件以及经既有 scheduler 锁采样的 `TH_WAIT` 且非 `TH_RUN`。`a` 是登记后的经过时间；不自动等于实际连续睡眠。 |
| A 因 B 而等待，且 B 因 C 而等待 | 分别满足上两行，并补充消息/回复关联与 B 正处理 A 请求的证据；仅两个时间重叠的候选箭头不够。 |
| A 空闲 | 经身份确认的事件循环/接收等待、无未处理请求与已知输入能唤醒并处理的对照。无 peer、重复 PC 或 `TH_WAIT` 不够。 |

当前没有这些运行时证据。SBTH r5 单次刷写/reboot 只有 bootloader 回执，
屏幕样本在该轮记录中待照片，不能将其当成本探针实测。

### 5.1 实施拆解、验收与回退点

后续只在设备仓工作；以下新文件名/命令是**待实现的计划**，不是本轮运行结果。
每一步可单独审查，出现问题时保留前一步证据、回到上一个已审 host 产物并修复，
不取消机制；不得用 `git reset --hard` 或执行设备写入。

| 步骤 | 变更边界 | 验收 / 回退点 |
| --- | --- | --- |
| ① 导出与绑定 | 新增 D1 导出脚本，固定 donor 与目标 native 哈希，导出表中字段；若数值导出失败，按表中类型化成员/helper 路径继续。 | 运行 D1 命令；检查 JSON/header 值和 object 反汇编互证，核对同源配置、可见性、唯一符号、隐藏的同 TU 锚点；错误或漂移不得产生可用绑定。回退到已审 r5 输入并修脚本。 |
| ② 追踪表与钩子 | 设备仓新增 `patches/xnu/8796-nuwa-waitchain.patch`，对 `ipc_kmsg.c`、`ipc_mqueue.c`、`mach_msg.c` 按第 4 节的已取得锚点适配；扩展 `scripts/build-nuwa-display-native.py` 的既有 staged-TU / `link.filelist` 替换，按上述 `.o.json` 重编；新增固定大小 recorder。默认关闭，拟用 `nuwa-waitchain=1` 显式启用。 | 用 mock/链接反汇编核对覆盖 -47/-32/-31 的实际共享路径、收发/continuation 各一次、零新增锁对象、失败仅记数、全部原返回保留；禁用时行为与未插桩控制一致。失败只丢弃该候选并修锚点，保留上一步绑定证据。 |
| ③ 横幅接线 | 在现有 `generate_r35_display_diag.py` / `generate_nuwa_postevent.py` 的 renderer 接入三行 SBW；更新 `porting.toml` 对应 findings/evidence，同一提交记录。 | `char[120]`、≤79 列、最大 PID/名称/时长、三行优先级、窄屏/拥挤/yield/panic 几何、身份变化/截断均有 fixture；旧 DATA、PROC、SBTH 和像素 comb 不变。失败回到步骤 ② 的已审 host 候选修显示。 |
| ④ host 检查及终审 | 新增计划中的 `tests/test-nuwa-waitchain.py`，用固定时钟和模拟对象执行真实 recorder/formatter；重跑受影响的既有 SBTH、banner 和链接检查，进行 deep review。 | `python3 -B tests/test-nuwa-waitchain.py` 覆盖 A→B、B→C、普通接收、内核 port、send failure、立即完成、continuation、超时、PID 复用、锁忙、重入、满表、丢失、关闭/开启和输出限宽；审计**新增钩子本体调用图**无额外分配/等待/打印调用。`python3 -B tests/test-nuwa-sb-threads.py` 只跑现有 fixture；再用最终 build 与匹配 baseline 的 `--build ... --baseline ...` 跑其链接审计，以及适用 banner tests。最终构建、输入和 exact diff 交独立 verifier；不以本轮研究代替其复跑。 |

步骤 ② 的源代码变更属于锁与并发改动，必须有明确实施 brief 并经
`deep_reviewer`；步骤 ④ 的可执行测试命令目前尚不存在或尚未运行。
任何未来候选在设备操作前还需现行 final diff/outer 审查和用户当轮授权。

## 6. 交给 deep_reviewer 的适配问题

对象：`worktree-ufs-owner-api-20261126` 的 xnu-8796/20H392；以后提交具体
候选 patch、编译 recipe、原始及最终汇编、测试结果和内核哈希。任务只审下面
细节，**不重新决定是否实施等待链**：

1. **锁序：** `ipc_kmsg_send` 的 active-port 锁域中调用
   `ipc_port_get_receiver_task_locked`/`task_pid` 会否递归获取现持锁或倒序？
   若调整到 `mach_msg2_trap` 入口，`ipc_port_translate_send` 的 space→port
   锁和抢占/中断状态怎样与现有路径闭合？
2. **引用计数：** 既有 kmsg/port 引用、receiver space/task 的生命周期是否
   覆盖锁内 PID/identity 复制？释放 port 后不得携带借用指针；如何处理 port
   transfer/death、proc exit/exec、PID 重用和 identity 复核？
3. **重入与原子：** 64 在途、256 事件固定表在 nested trap、continuation、
   单核抢占与未来 SMP 下是否存在递归、ABA、撕裂或丢失未计数？单次 CAS
   失败即丢弃及 release/acquire 发布是否满足无新锁、无自旋合同？
4. **阶段与返回：** -47/-32/-31 到公共发送路径的实际覆盖；即时收到、
   `THREAD_WAITING`、异步 continuation、超时/中断/退出、kernel reply 和
   importance retry 是否各正确记一次、不会改变原结果或消息权利？
5. **性能上限：** 对选中与未选中线程分别测禁用/启用开销、port 锁额外持有
   时间与丢失率；初始设计预算为所选热路径增量 P99 ≤10 µs、最大 ≤50 µs、
   未选中线程 CPU 增量 ≤1% 基线，均为待实测提案，可由 reviewer 调整并记录；
   任何阻塞式 helper 的墙钟时间不得伪称有界。
6. **语义和显示：** 何种 identity/请求/回复证据足以把候选提升为真正的
   A 等 B、B 等 C；`WAIT_ARMED` 年龄如何处理提前唤醒与丢失；现有 live
   banner 三行优先级、窄屏及 panic/yield 是否能不覆盖既有关键诊断？

## 7. 本轮核对与后续复核

已执行：固定 commit raw 字节 SHA-256、仓库 LICENSE/文件头读取；donor 与
r5 kernel 的 SHA-256；`native_prelink.exports` 对 donor、native 和 r5 的符号
枚举；r5 map 和相关反汇编；本机 xnu-8796 源文件及现有 SBTH 源/记录只读核对。
UniXNU 仓只读远端 HEAD 查询为 `fdf81eaa832ce5c850d3c53c698407aa722a4653`，
没有改变本地 pin。没有运行 derive 的写出路径、编译、项目测试套件、设备命令
或刷写；只做文档格式/引用和只读输入核对。
以上为 **self-checked**；对运行时行为、具体锁序和等待链有效性均属
**尚未验证**。

独立 `verifier` 若获主控指派，以下 WSL 命令只读复核固定源与关键本地输入，
不会运行生成器或构建（raw 管道对原始字节计算）：

```sh
set -o pipefail
cd /mnt/d/Code/PortingiOS/nuwa/worktree-ufs-owner-api-20261126
rev=c8f92b208068eeaa4cd2b0f592671f04ee70076e
for f in BootProcessProbe.c BootUiTraceProbe.c; do
  curl -fsSL "https://raw.githubusercontent.com/UniXNU/UniXNU-sheng/$rev/package/$f" | sha256sum
done
for p in package/BootLatencyTrace.c patches/xnu-12377/sheng-main-thread-profile.patch; do
  curl -fsSL "https://raw.githubusercontent.com/UniXNU/UniXNU-sheng/$rev/$p" | sha256sum
done
base=/mnt/d/Code/PortingiOS/UniXNU
b=out/nuwa-sbth-20261128-build-r5
sha256sum "$base/out/ipsw/20H392/kernelcache.decompressed" "$b/kernel.macho" "$b/native-with-stabs.map"
llvm-objdump -d --start-address=0xfffffff0075cc914 --stop-address=0xfffffff0075cc950 \
  "$base/out/ipsw/20H392/kernelcache.decompressed"
sed -n '142,166p' "$b/sbth-linked.disasm.txt"
```

重新核对 donor/r5 外部符号可使用下面的只读检查；`-` 是未见外部定义，并非
断言底层函数不存在：

```sh
python3 -B - <<'PY'
import sys
from pathlib import Path
base = Path('/mnt/d/Code/PortingiOS/UniXNU')
sys.path.insert(0, str(base / 'kits/XnuPrelink'))
import native_prelink as np
donor = base / 'out/ipsw/20H392/kernelcache.decompressed'
native = Path('out/nuwa-sbth-20261128-build-r5/kernel.macho')
tables = []
for path in (donor, native):
    data = path.read_bytes()
    tables.append({name: addr for addr, names in np.exports(data, np.macho(data)).items() for name in names})
for name in ('_mach_msg_overwrite_trap', '_mach_msg2_trap', '_ipc_port_translate_send',
             '_ipc_port_get_receiver_task_locked', '_get_bsdtask_info', '_task_pid',
             '_proc_pid', '_proc_best_name', '_fill_taskthreadlist', '_task_findtid',
             '_get_user_regs', '_proc_iterate'):
    print(name, *(hex(t[name]) if name in t else '-' for t in tables))
PY
```

实际实现之后，必须针对最终 revision 另行复跑适用构建和测试；本轮没有可供
复跑的等待链构建。
