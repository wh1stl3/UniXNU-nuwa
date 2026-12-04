# 20H392 display gate：离线取证与关联观测规格

状态：self-checked；仅离线规格，不是探针实现、执行结果或运行许可。
设备仓基线 `5dbe785799eae9904338d7b7f0cd1727a5c60c89`；输入和地址约定
见 `nuwa-display-abi-20261120.md` §12、§13、§16，donor SHA256
`2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`。
本表引用既有静态锚点，不把每个静态 callsite 称作运行可达。

## 入口与首个缺证转移

`D` 为 donor `self+5048` 显示 workloop 的 gate；`C` 为 `self+5040`
command gate，已在 `5c0c59c` 挂入 D。`P` 为 provider 的 loop gate；
P 与 D 的身份未证明相同。持有 C 的 action 与持有其所属 D 的 workloop
gate 需要在实际 8796 路径按对象身份核对，不能仅按名称合并。

| 入口或调用锚点 | gate 获取、释放与借用覆盖 |
| --- | --- |
| 276 `5c0c22c` | 静态 vtable 调用锚；caller 的实际 loop、取得/释放及从链头到最后访问的覆盖未证。不能判定运行可达或无锁。 |
| 276 `5c0daa4` | 同上；与 fake timer 的邻近地址不证明该 callsite 的动态 gate。 |
| 276 `5c0fb90` | 同上；不得由其接近 330 推定持有 C。 |
| 276 `5c17000` | 同上；无 caller gate 与借用区间闭合证据。 |
| 276 `5c1b188` | selector 72/73 的注册路线，`5c1b00c` 从 C `runAction`，gated body `5c1b01c` 的 index 5 插入后走 `5c1b200 → 5c1b168 → 5c1b188`；action 返回后释放该次 gate。摘链另经 `5c1b2a0` 的 C action。仅证该注册调用在 action 内，不证 276 的所有调用者或 sender 返回期间不让 gate/重入。 |
| 276 `5c25814` | 静态 vtable 调用锚；caller gate、取得/释放和借用覆盖未证。 |
| 330 `5c11a78`、`5c11af0` | 已知入口 `5c121ac–5c12214` 经 C `runAction → 5c10d44 → 5c11160`；`5c118d8` 在同一 gate 上 `commandSleep`，等待时释放、返回时重取 gate；随后路径可调用 330。必须逐次记录 sleep 前释放与返回重取，不能把整个等待称作连续排他。该证据不覆盖其他 330 caller，也不排除递归重入。 |
| 330 Legacy `5c0fbe8` 内直接发送 | `5c10078–84 → 5c1082c → 5c10894` 到 sender；sender 自身不取得 gate。若由上述 timeout action 抵达，仍需实测 C/D 身份和整段持有情况；不能推广到其他 caller。H10P 330 `5cd16e0` 不等同 Legacy 330。 |
| fake timer 发送 | `5c0d19c` 将 timer 挂入 D；8796 timer action 入回调前关该 loop gate。`5c1b838` sender 在 `5c1b948` 读头、`5c1b980` 发送、`5c1b9b4` 再访问 next；timer 入口本身不证明跨 sender 调用 gate 从未释放或无同线程重入。 |
| stop/free | 8796 phase-3 stop 可经 provider P 的 `_workLoopAction`；无 loop 则直接调用。不是全部经 victim D finalize。Legacy `5c0e24c/254` 清 timer，`5c0e2d4` 才移除 C，无整体 stop action 锚。P→D 锁序和跨整个 cleanup 的 D 持有均未证。 |

首个缺证转移：`5c0c22c` 所在 caller 的入口 → 实际 gate 对象和取得位置，
以及调用返回后释放位置；在这些点闭合之前不能说所有已知 276 入口由 D
覆盖。更具体的安全关键缺口是 `5c1b948` 借 head → `5c1b9b4` 最后
访问：仅有进入 gate 的锚，不证明中途没让 gate、没有递归摘链或节点保活。
`IOUserClient::sendAsyncResult64WithOptions` 经 IPC 到内核目的端口可同步
进入 `ipc_kobject_server`；零超时及 COPY_SEND 不能排除同步重入或保活链节点。
该链只证这种机制可达于内核目的端口，不证明本显示客户端实际使用该端口，
也未证 donor sender 自身确实让 gate。sleep 的让 gate 是上述 timeout 路径的
独立已知情况，不能代替对 sender 内部路径的证明。

## Host-only 关联规格（不挂运行路径）

此规格供未来独立实现/解码；不授权修改 donor、锁、运行路径或设备。
观测器必须先证明自身不会引入锁序、调用被观测对象方法、改变调度或延长
借用对象寿命；否则数据不可用于生命周期结论。

* 一次 capture 使用独立 `capture_id`；对每次对象分配/注册分配单调不复用
  的 `generation`，标识 `(capture_id, kind, generation)`，不是指针、swap ID、
  槽序号或 timer generation。槽复用也必须分配新 generation；计数回绕则
  显式终止 capture 并标为不完整。未知创建时机标 `unknown`，不按地址猜身份。
* 固定容量关联表满时产生独立 `OVERFLOW` 记录及丢失计数，不覆盖活跃槽、
  不复用 generation；若连溢出记录也不能保证记录，则整个 capture 标记
  `INCOMPLETE`。任何 overflow、记录丢失、未知身份或次序不完整的区间只能
  判未知，绝不能判唯一完成、无重入或安全释放。
* 每条记录至少含 capture ID、单调序列、线程 ID、CPU、事件、对象 generation、
  显示/command/provider loop 的独立身份、gate 操作及结果；如支持嵌套，还需
  action/call ID 与父 ID。记录的 gate 身份不等于持有证明；取得、释放、
  sleep 前释放、唤醒重取、递归深度及 action 进出都要分别记录。
* 从**安全存活的入口**保存本次请求 ID、节点 ID 和 action ID 至观测器自己的
  栈/槽，再标 `HEAD_BORROW`、`SEND_ENTER`、`SEND_RETURN`、
  `LAST_NODE_ACCESS`；摘链、释放及 sender 内同步重入需独立记录。不能为
  添加记录而额外解引用可能已失效的 node。只观察到同一 gate 进出而缺中途
  gate 操作或重入信息，结果为未知。
* event 6 只表示 **attempt**，不是发送成功、completion 或释放证据。
  另记录实际返回值以及 completion enter/return、330 enter/return、释放
  和摘链；对 completion 或 330 前后，使用调用前保存的 ID 和标量，
  返回后绝不读取旧 request/node/owner 指针或其字段。返回时对象已经释放
  也必须可解码；观测本身不以 retain 改变生命周期。
* 每个 identity 的完整轨迹须含创建、借用、可能的 sleep/reentry、摘链、
  最后访问和退休；decoder 区分 attempt、成功、失败、未知及重复 completion。
  两次使用同一地址但 generation 不同不得合并；线程和 gate 名称相同不等于
  对象相同。观测不能证明未被记录的其他调用路径不存在。

### 主机夹具验收向量

1. 两个不同 generation 复用同地址：分成两条轨迹。
2. 满槽、记录丢失、generation 回绕：显式不完整，不给安全/恰一次结论。
3. event 6 后无 completion、失败返回、成功返回各一例：均不把 attempt
   单独解释成 completion。
4. completion 或 330 在调用内释放对象：返回事件仅用保存 ID 解码；不读旧对象。
5. `HEAD_BORROW → SEND_ENTER → 同线程递归摘链 → SEND_RETURN →
   LAST_NODE_ACCESS`：报告借用寿命冲突，不能因 gate 可递归而判安全。
6. `HEAD_BORROW → sleep release → 其他线程摘链 → reacquire → last access`：
   报告覆盖中断；同一 gate ID 不能掩盖释放窗口。
7. 普通用户端口排队与内核端口同步回调分别建轨迹；未知端口类别标未知。

## 可复用 8796 原语与边界

固定 8796 feed `1b191cb58250d0705d8a51287127505aa4bc0789`：
`IOWorkLoop::runAction`（`IOWorkLoop.cpp:565–576`）同步且 gate 可递归；
`IOCommandGate::commandSleep` 会在等待时让出 gate、返回时重取；
`IOTimerEventSource` 在回调前进入所挂 loop 的 gate，并以 generation
排除已过期 callout。它们可用于设计真实实验，但不能单独证明全路径
生命周期、锁序、同线程不重入或 timer owner 保活。被动 timer 的
`cancelTimeout` 不等待已在途回调，`removeEventSource` 不等于 join。
来源为 Apple xnu 8796.141.3，依源文件许可；本次未引入实现。

本轮仅整理仓内既有静态证据并定义规格；没有新反汇编覆盖、夹具执行、
真实 IOKit 运行、设备操作或独立 verifier。需要先补上述首个 caller 转移，
再由适当审查确定能否实现不扰动的观测；不得据此解除现有 guard。
