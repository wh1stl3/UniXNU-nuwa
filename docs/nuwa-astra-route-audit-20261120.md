# 20H392 Astra 选路：有界主机审计

状态：**undetermined，self-checked**。基点 `5dbe785799eae9904338d7b7f0cd1727a5c60c89`；
复用 `nuwa-display-abi-20261120.md` §14、§15A、§16，不重跑其无变化检查。
这次只读同版 OS 镜像，没有设备操作或构建。

## job 与三个环境变量

只读挂载 §14 的 `os-window.raw`；同版 OS 的
`System/Library/LaunchDaemons/com.apple.backboardd.plist` SHA256
`d5f1e51f1a1354265ddc081681fb3a919157d9f8a1ddb20bc079b76fc74aa6c0`，
指定 label `com.apple.backboardd`、`/usr/libexec/backboardd`、
`UserName=mobile`、`RunAtLoad=true`、`KeepAlive=true`，提供
`com.apple.CARenderServer` 和 `com.apple.backboard.display.services` Mach 服务；
没有 `EnvironmentVariables` 字段。对应可执行文件 SHA256
`7aa6f8bf5ea2c3634fb8c8916a4e9c3c84508de78eccf57ca65c1ae4f676267c`，
包含 `BKDisplayStartWindowServer`、`StartWindowServer: ...` 及
`CAWindowServer` 字符串。因此它是有证据支持的 display server **候选 job**，
不是仅凭 plist 就证明运行时已创建 server；本次没有闭合创建调用指令，不能把
候选认作已执行的创建者。`KeepAlive` 也不能用来跨 PID 合并观测。

三个变量的读取点与判据来自 §15A：`CA_FORCE_TIMER` 的 `atoi` 非零置 VBL 位；
位清时检查 `CA_BENCHMARK`、`LK_BENCHMARK`。来源区分：

1. job plist 显式环境：该 plist 没有 `EnvironmentVariables`，仅说明这里没赋值。
2. launchd 启动时传入的继承/域级动态环境：没有该次运行快照，不能由 plist 或
   kernel args 推断为空，也不能假设其覆盖顺序。
3. 进程运行期更改的环境：各 `getenv` 当次实际值未知，不能用启动环境代替。

这三层不是三变量各自的独立来源；每个变量都可能受动态环境影响。环境或 MG
缓存的实际状态不可缩小，按任务边界停止继续静态追踪。

## 判定与离线对照

设阻止用户 timer 的 ChipID 集合
`S={0x7000,0x7001,0x8000,0x8003,0x8001,0x8002,0x8004,0x8010}`。
仅在非零 `CA_FORCE_TIMER` 未覆盖时，MG 返回属于 S 才置 VBL 位；
查询失败按该调用默认返回 0，0 不属于 S，但本次不能证明查询失败。
`0x4acab8db` 是软件 chosen 种子，不是 MG 返回值；缓存/后端不明，
不能证明所有可达值都在 S，也不能证明全部在 S 外。环境和缓存未知故不可从
配置推导实际选路。benchmark 条件仍独立于 ChipID。

离线对照以一次同 PID、同一次 server 构造及同一对象的事件为单位：

* 记录 force 的实际解析结果、是否走 MG 及其**该次调用返回值**（若跳过则
  `not-called`），对照 `S` 预期 VBL 位；同时记录构造后 `server+0x30d`
  的 bit 1。记录 benchmark 的实际判定结果，而不是仅记录三个启动字符串。
* 位清且 benchmark 判定为零，仅推导 timer **候选**；接着实际捕获
  `add_vsync_source` 所选择的控制流和 `CADisplayTimer` 创建/挂接结果。
  bit 置位或 benchmark 非零不能报告选中该用户 timer。
* 选择和创建不等于 callback 已运行，更不等于首帧：首帧另需同 swap ID 的
  selector 5 正常返回、恰一次退休及 GOP 出现该帧；缺一项标未证。
* 缺事件、顺序不成立、对象/PID 不同、发生重启或记录丢失，均判
  `inconclusive`；出现与静态预期不符也保留原始记录并判不一致，不补猜值。

## 一次性同进程分支观测规格（未执行）

优先使用镜像中既有 `/usr/libexec/debugserver` 或已有系统追踪设施；仅在已有授权、
实际可 attach 且支持**硬件执行断点/只读寄存器与内存**时采用，不修改签名、
二进制、环境、身份或注入代码，不调用 MG 函数模拟结果。文件存在不证明
权限、attach 或硬件断点可用；若不能在 server 构造前捕获，或只能以软件断点、
重签、注入或改身份实现，则停下报告不可观测，不做替代。未来设备操作须另获当轮授权。

同一次启动中绑定 boot/run ID、PID 和进程启动时间、主程序/共享 cache UUID、
slide、线程、单调时间及 server 对象地址；先核对运行映像与 20H392 静态映射，
VA 加同一 cache slide，映像不符即停止。记录只包含所需结果，不采集整份环境
或设备唯一标识。拟捕获：

1. `0x18836d0ec–164` 内已解析的 force 分支和 MG 调用返回；读取寄存器的
   精确指令位置/寄存器须在部署前对同版指令逐条确认，不用猜测值。
2. `0x1883da1c0–1d4` 写入后采 `server+0x30d`；`0x1882d9f10–90` 捕获
   同一 server 的实际分支；若进入 benchmark，捕获 `0x1882cf1a4–1c8`
   最终判定。若本次构造前无法布置，不能用后来进程快照反推已走分支。
3. 对照 §16 的 `0x18837bd24–64` 实际创建/挂接结果；需要首帧时另采
   `SwapEnd`、selector 5 返回、swap ID 退休及 GOP 帧，不将静态可达当作运行。

硬件断点可暂停线程并改变时间，单次观察只能证明该次受观测执行，不能证明
无扰动或连续显示。诊断设施的可用性和准确触发点尚未验证。
