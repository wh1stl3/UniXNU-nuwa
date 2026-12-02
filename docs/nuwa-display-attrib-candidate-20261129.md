# nuwa 显示归因 daily 候选 — 2026-11-29

状态：**已构建，指定主机检查 self-checked**；独立 verifier 与设备运行
尚未完成。UFS fixture 的测试桩已修复并补跑此前中断的检查。

## 最终审查与本轮授权

以下审查结论由主控转述：

- 普通 `reviewer` **PASS WITH CONDITIONS**，接受 outer SHA-256
  `29203927a0d6b3f8f9906afd7252c18ceb7a834334aacf5d133bfadfad800803`
  与 kernel SHA-256
  `c2d7f18e6beac42aa35c9a3363a9d43ac3a00199847750dc31af28f63976b0ee`。
- `deep_reviewer` **PASS**，诊断门闭合。
- `BK` 按局部采样解释：`before.nz>0 && after.nz=0` 只说明该
  16×16 采样区变化，不能唯一归因于本次清屏；`before.nz=0`
  不能说明整屏已黑。缺 `+so` 不能排除空帧或未采事件；`drop`
  是累计丢样，不是丢帧。

用户最初仅授权本轮刷写、未授权重启；随后新增授权一次
`reboot-bootloader`，普通 `reboot`（启动系统）仍未授权。
审查结论本身不构成设备写入授权。

## 构成和边界

- 设备仓基座 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 加现有未提交
  改动；UniXNU 本地基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。
  构建前后上游 HEAD 分别保持设备仓 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`
  和 UniXNU `47657585ad2b357de7d544e7bd94057d0cef6c13`。
- retained v1 daily，未传 `--v1-reset`；已有 reset 代码可能仍在内核。
  `--mg-reset` 是另一个既有选项，不是 Data reset。`V1-NODUR` 不证明
  断电耐久。UCRT 在满足写门后会请求创建目录，此候选不是只读运行候选。
- 包含上下各三个字符行边距、窗口/锁存 `SBW`、寄存器 `SBF`、线程
  `SBT`、显示相关进程 `DSV`、scanout 签名 `BK`、连接清单 `CLI`、
  `SGM/SGT/SGD/MCM`、两阶段门禁和二次校验的幂等 `UCRT`，以及既有
  post-event、SBTH、UFS 和 crashcap 等诊断。`CLI` 的 `so/bk` 是 `?`，
  不是分 client 的 swap 计数。
- 未链接容器属主 fixup setter。旧 `3049bf97…` 基线有该 fixup，因此
  不能把两个内核的差异说成只有边距和诊断。CHMH 是未认证实验绑定，
  认证仍 NOT REACHED。

## 字段判读

- `SBW` 识别唯一 SpringBoard 主线程且横幅可用后开启 600 秒窗口，
  到期锁存 `last … done` 或 `none done`。`CAND` 最多两跳，仅是候选
  对端；`age` 和 PC 是采样值，不证明因果。`SBW! drop` 是 IPC 记录
  丢样，不能与 `BK drop` 混为一谈。窗口及状态细节见
  [waitchain 记录](nuwa-waitchain-candidate-20261129.md)。
- `SBF pc/lr/fp` 是主线程用户寄存器的非原子样本，`img=? chain=?`；
  **没有安全跨 task 读栈或 8–12 帧回溯**。`SBT` 轮换采样最多 32 个
  线程，`t` 为当轮枚举序号而非稳定 TID，`port=?` 不是接收端口身份；
  `trunc`/`stale` 表示样本不完整或过期。`DSV` 是约两秒一次的名称
  匹配，长进程名会截断、可能碰撞；存在不证明进程已初始化。
- `BK` 的 `crc/nz/uc` 前项是成功黑填充**前**，后项是在填充和 `dsb sy`
  **后**，对同一个 GOP scanout 映射中央最多 16×16 像素的读取；
  不是旧源 surface 的 PIX 前值。`nz` 只数采样窗口中非零 RGB，忽略
  alpha；`uc` 上限为 64。窗口前值非零、后值为零只说明两次读之间该
  窗口内非黑内容消失，不证明整屏、logo 身份或面板的精确变化时间。
  两次读取与其他写者可交错；真实 MMIO 时延、缓存及面板扫描未证。
- `BK #n`、`bks` 和 `so` 统计成功发布的诊断样本；环只保留 8 条，
  `bks` 的 `+` 表示早期事件已覆盖。`+so` 仅表示**相邻两条成功发布的
  BK 事件之间**至少有一个成功发布的非空 surface 样本；不是说同一
  事件里 `bk` 与 `so` 同时递增。首个 BK 不标 `+so`；缺少 `+so` 也
  不能排除丢样。`bkn=?` 不代表整张非空 surface 为黑，`cli=?` 不
  标识提交者。`t` 是 Mach ticks 换算的秒，不是录像时间。
- `BK drop` 是 PIX 发布门争用或弱 CAS 失败导致的**诊断样本丢失**，
  不是实际帧丢失；计数后 `+` 表示下界。发布门不串行化真实 swap，
  读回不是系统级原子快照。空间不足可只显示序号/drop 或 `BK trunc`。
- `CLI n` 是观察到的成功连接创建次数，不是当前存活 client 数；
  `p?` 表示身份未知，`n+` 表示计数下界。没有接入请求分发归属，
  清单内 `so=? bk=?` 及全局 `cli=?` 不能据此归因 swap。
- `SGM hit=n/34` 是同一 Data mount 的终点 lookup 结果；`miss` 的数字
  是 errno。`SGT ucrt=1/0/-` 分别表示子路径可达、子路径 ENOENT、
  根路径 ENOENT 且未查子路径；它是 UCRT 创建前的快照。`SGD` 是有界
  枚举，`+` 为部分结果，`err` 不等于空目录。`MCM pid:RUN` 只是周期
  名称样本，不证明容器认领或激活。
- `UCRT uuid=<前8位> plist=<k>/<ext> act=<mk|ok|-> err=<errno>`：
  完整有界扫描恰好一个 metadata 标识匹配且无错误后，二次验证同一
  held vnode 的 metadata，再相对其幂等创建目录。`plist` 分子是完整
  读取的 UUID metadata 数，分母还包括名单外非 UUID 项；二者相等
  不能单独证明所有 UUID metadata 已完整读取。`reverify` errno 或
  `mismatch` 时不请求 mkdir；创建阶段失败仍可能留下部分目录。
  `act=mk` 只表示至少一步新建，不能单独证明整树、MCM 认领或耐久。
  现有实验 Data 可丢弃，但扫描至 mkdir 的所有相关写者排除仍未证明；
  详情见 [UCRT 记录](nuwa-ucrt-container-fix-20261129.md)。

## 观察验收与停止条件

以下为将来获单独授权后的观察判据，不是本次实机结果：

1. `DATA st=2 why=ok er=0`；`UCRT` 找到真实目标、无截断或错误，
   `act=mk|ok err=0`，并用后续独立观察确认目标目录树完整。
2. live 中记录 `MCM <pid>:RUN`，并在能够捕获目标偏移的持续采样至少
   600 秒中，`mobileactivationd` 不再崩在 `+0x1bf3bc`；不同下游崩点
   只记阶段推进，不等于激活完成。
3. 记录 `SBW` 窗口状态、`SBF/SBT/DSV`、`CLI`、`BK` 各事件及两个
   独立 drop 计数；若有空 surface 成功样本，须取得可读的 scanout
   before/after。对不上 client 时保留 `?`，不得推断来源。
4. 这些仅是诊断判据，不等于官方显示验收：仍需已知画面、像素布局/
   行跨度/分配与缓存、交换完成、IOSurface 生命周期和通知、请求刷新率
   与实测帧时序；交互目标还要求断电重启回到同系统并可操作。

出现以下任一情况停止本轮并记录，不自动重试或刷机：panic/挂死、
`DATA` 偏离 `st=2 why=ok er=0`、采样结束后 `BK` 均为 `?` 或有 BK
事件但前后签名均不可读、`UCRT` 截断/错误/二次校验异常/目标不唯一
或创建后状态异常。`SBW error`、持续锁忙、drop 快速增长、画面停更、
目标身份异常，或 MCM/相关 daemon 新增权限错误也停止。`UCRT` 已成功
而同一 `+0x1bf3bc` 稳定复现时停止补建路线；即使进程停崩，仍全黑也
不能证明容器是显示原因。换回旧内核不能撤销已建目录；任何回退或 Data
恢复均须当轮设备写入授权。

## 产物和自检

本地文件均不上传，结果仅 **self-checked**：

| 项目 | 结果 |
| --- | --- |
| kernel | `out/nuwa-display-attrib-candidate-20261129-build/kernel.macho`，52244480 B，SHA-256 `c2d7f18e6beac42aa35c9a3363a9d43ac3a00199847750dc31af28f63976b0ee` |
| outer | `out/nuwa-display-attrib-candidate-20261129-package/vendor_boot.img`，100663296 B，SHA-256 `29203927a0d6b3f8f9906afd7252c18ceb7a834334aacf5d133bfadfad800803` |
| FAT / 空闲 | SHA-256 `ac10c8d4c18a73d4882a3f822ee76f81a8b51756b318fcbb04a129d6e28294f2` / 10984960 B，来自构包审计 |
| CHMH | SHA-384 `3be80e7448ea4f8db4b1af4f3b087f5a4933f41c143e2b68abc64e6f056ee4e3201fa88fa80dfa291f6ca5faff3d8709` |
| staged manifest | SHA-256 `ea8d1c5140b1550715d6c2bb0c5331b77346f3014fa690871eec6a049b1159f2` |

- 显式传入本次 `--staged-inputs` 的完整 derive exit 0；`proc.p_comm`
  offset 1464、width 17，最终 provider/输入按导出器完成核对；
  `_task_set_uniqueid` 的 map `[102]` provider 是本次
  `waitchain-task.o`。结果 JSON 的通用 `status` 仍为 `baseline-only`，
  不将该字段改称 PASS。
- 本次 map `[562]` 将 `_uio_createwithbuffer` 绑定至 `kern_subr.o`
  private external `0xfffffff007711328`；native、最终 kernel 和
  `nuwa_data_mount_prepare` 调用地址一致。ARM64 静态帧：mount
  `96+3408=3504 B`，`bsdinit_task=64`、`load_init_program=304`、
  `VNOP_READDIR=144`、`read_metadata=544`、`plist_match=128`、
  `mkdir=992 B`。4096 B plist 缓冲在静态 `__DATA,__bss`；默认栈
  16384 B，不代表实测剩余或已计入下游栈。
- 两个实际 outer 的 FAT 参数逐字节比较：577→576 B，只移除
  `nuwa-sb-stack=900`，末尾新增 `nuwa-waitchain=1`，无
  `sheng-data-reset`；其他字节顺序不变。只有 kernel、重绑 ADT 和
  `unixnu.toml` 内容改变，外层头尾及其他 FAT 文件相同。
- 最终 kernel 字符串计数：`SBW` 10、`SBF` 4、`SBT` 4、`DSV` 2、
  `BK` 6、`CLI` 2、`SGM` 4、`SGT` 2、`SGD` 2、`MCM` 2、`UCRT` 7；
  `CFX` 和容器 fixup 符号未检出，mount 对象无 `_vnode_setattr` 引用。
  通用 kernel `_vnode_setattr` 的存在不代表该 fixup 存在。
- 全部 waitchain fixture、PIX 与并发 fixture（含 ASan/UBSan）、
  scanout-cli、display-census、container-snapshot（含 ASan/UBSan）、
  UCRT（含 ASan/UBSan）、seed guard、post-event（合成及实际链接）、
  SBTH（含链接检查）已运行且 exit 0。
- 首次 UFS fixture 因生成的 `waitchain-layout.cpp:98` 未声明
  `nuwa_sbf_row` 而中断；测试桩随后按实际签名补齐 SBF、SBT、CLI、
  DSV、BK 的零行模拟及 `now`，原 UFS 行序和边距断言未移除。对本次
  build、无 build 参数和旧布局 build 的 UFS fixture 均 exit 0。
- 补跑 XR、crashcap、RG、retained fixture、outer `--audit-only` 和
  `fsck.fat -vn` 均 exit 0；后者为 9 files、107567/129022 clusters。
  retained fixture 的 reset/CDB 为主机模拟，不是设备操作。完整补跑
  输出在 `out/nuwa-display-attrib-candidate-20261129-recheck.log`。
- 仅改测试桩和本文，未重建或重新打包；补跑结束后重算的 outer 与
  kernel SHA-256 均与上表及修改前相同。Windows `git diff --check`
  对已跟踪文件 exit 0，未跟踪本文另作尾随空白检查无异常；复跑脚本
  `bash -n` exit 0。

复跑入口为 WSL root、工作目录本仓；须指定未存在的新输出路径：

```sh
bash out/nuwa-display-attrib-candidate-20261129-host.sh \
  out/nuwa-display-attrib-VERIFIER-build \
  out/nuwa-display-attrib-VERIFIER-package \
  out/nuwa-display-attrib-VERIFIER-host.log
```

脚本在首个错误处停止；独立 verifier 应在最终 revision/输入上复跑完整
构建和检查。Windows Git 另执行 `git diff --check`；其不覆盖未跟踪
文件。截至主机自检结束，未提交、未 push、未运行设备命令。
