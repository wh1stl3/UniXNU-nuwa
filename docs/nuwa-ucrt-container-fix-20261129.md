# nuwa UCRT 容器定向修复 — 2026-11-29

历史状态：主控转述 `deep_reviewer` 复核认为凭据与授权复查闭合、字段匹配已
修正，但创建时目标唯一性仍未证明，**不放行**。本轮增加二次校验和
写者检索；闭源组件中的写者排除仍未证明，修订待深审复审与独立 verifier。
没有构建内核或镜像、没有操作设备。历史 seed 手工预置已废弃，主控提供
的验收及停止条件原文列于下方。

后续状态（2026-11-29，主控转述）：`deep_reviewer` **PASS WITH
CONDITIONS**，允许构建；不代表相关写者排除已证明。本轮实验 Data 为
可丢弃（无用户数据，可随时 reset 重建），符合深审的放行条件；若见
`DATA er>0`、MCM 异常或相关 daemon 新增权限错误，停用候选并恢复实验
Data；仅换回旧内核不会撤销已建目录。恢复 Data 属于设备写入，须另有
用户当轮授权。最终构建/测试仍需独立 verifier。

## 依据与四仓对比

- nuwa 基线 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 的
  [SystemGroup 调查](nuwa-systemgroup-seed-20261122.md)记录：20H392
  MCM 缓存同时包含 `MCMMetadataIdentifier`、`MCMMetadataUUID`、
  metadata plist 和 identifier-to-path 映射字样；34 个固定名目录无
  metadata，不能证明已被 MCM 注册。`mobileactivationd` 引用 `Library/ucrt`、
  `dcrt`、`internal`，后两者并非已证明的启动前提。
- 官方 [UniXNU `f61fd6c1` 的 `make-data-seed.py`](https://github.com/UniXNU/UniXNU/blob/f61fd6c1/scripts/make-data-seed.py#L59-L74)
  和 [skip-setup 脚本](https://github.com/UniXNU/UniXNU/blob/f61fd6c1/scripts/seed-data-skip-setup.py#L64-L91)
  显式创建 `containers/{Bundle,Data/System,Shared/SystemGroup,Temp}`，
  不显式创建 34 个固定名叶；前者还动态复制 donor var，因此不是整个
  seed 最终内容的穷举。
- [UniXNU-merlinx `fb616afa`](https://github.com/Dracen-W/UniXNU-merlinx/blob/fb616afa1231b0ad2b6a6f4832a299b76b64031c/data-seed.json)
  的目录规格包含额外容器和缓存；规格不是本机 Data 的回挂结果。
  详细对比见 [seed 三方记录](nuwa-seed-full-comparison-20261124.md)。
- [UniXNU-opi5plus `ecd0df26`](https://github.com/Hange777/UniXNU-opi5plus/blob/ecd0df26eb747d8bc9df0306c799c919beb744a9/porting.toml)
  记录在 kernel mount 后依次建 `Library/{ucrt,dcrt,internal}`、
  root-owned `0755`；其固定名路径与 iPadOS 17 实机记录只作先例，不
  证明 nuwa/iOS 16 的 UUID 映射或这些权限是 MCM 的合同。

以上是 nuwa、官方、merlinx、opi5plus 四仓对比。用户给出的 marble
参照尚未找到固定 revision 的父骨架源文件，不据此推导其完整 seed。
结构化 plist 字段匹配仍不验证 UUID 归属、MCM 认领或 metadata 真实性。

## 作用范围和时机

在已验证 Data 的设备、APFS 类型及挂载方向后，仍持有挂载点 vnode 时，
现有快照的单次 claim 将本次操作限制为一次；它在 initproc exec 之前运行。
同一 SGD readdir 遍历最多处理 128 条原始记录，逐分量确认 parent 为
同一 Data mount 的 `VDIR`；跳过 `systemgroup.*`，只对 36 字符十六进制
UUID 形态且实际为同一 mount 的目录处理。

对 UUID 相对 no-follow lookup `.com.apple.mobile_container_manager.metadata.plist`，
要求 `VREG`、同一 mount、`va_data_size` 为 1–4096 B。每个合格文件以
`vn_rdwr(UIO_READ, UIO_SYSSPACE, 0, vfs_context_ucred(ctx))` 单次读取；
此 `ctx` 为 `vfs_context_kernel()`，读错误或短读均拒绝。不调用
`vnode_open` / `VNOP_OPEN`。

有界最小 `bplist00` 解码器只从**根字典**读取
`MCMMetadataIdentifier`：键和值均须为 ASCII 或 UTF-16BE 字符串，且键名、
目标值的长度和内容完整一致。无关字段、嵌套字段、`other.` 前缀或
`-test` 后缀均不命中；XML、超过 256 对象、缺键/非字符串、未知类型、
越界、重叠、循环或重复键等不支持/损坏/歧义数据报错，不进入写阶段。
它不是通用 plist 框架；对真实 MCM metadata 的格式覆盖率尚未验证。

操作分两阶段：先只读扫描全部有界 UUID 条目并持有首个匹配 vnode；
仅当**恰好一个匹配、无截断、无读取/解析/枚举错误**时，才对该 vnode
再次检查类型/mount，重新 no-follow lookup、读取并解析其 metadata，
确认根字典的 identifier 仍完全一致；然后才逐级创建 `Library` 和其
三个子目录。二次读取使用与首次相同的 4096 B 上限、内核凭据和短读
拒绝。它占用原 SGD 128 条预算中的一个额外单位，故已处理 128 条记录时
即使 EOF 也以 `EOVERFLOW` 拒绝创建；整个过程不递归。

重复命中、SGD 上限截断、扫描错误、预算不足或二次校验错误/不匹配均不
请求创建。`plist` 分子仍是扫描阶段完整读取的 UUID metadata 数，不把
同一文件的二次读取再计为一个 UUID。mkdir 使用相对已持有 vnode 的 namei/授权/
创建流程，新目录请求 `0755, uid=0, gid=0`；已有目录不改属性，非目录
或跨 mount 报错。compound 创建授权返回 `EACCES`/`EPERM` 时，仅复查同一
父目录、同一 mount、no-follow 的现有目录；不能确认则保留原授权错误。
`EKEEPLOOKING` 按 XNU 现有续查顺序交还 vnode。

不写 metadata 文件、不创建任何固定名 SystemGroup 目录；未满足写门时
UCRT 代码不请求任何文件或目录写入。已有 Data mount、watchdog 和文件
系统内部行为不在此零写声明中。写阶段的失败可能发生在部分目录已创建
之后，不会自动回滚；扫描及二次校验错误的零创建承诺不适用于创建阶段
后续的 mkdir 失败。

### 写者排除检索与边界（仅静态审查）

- 调用链：已验证 Data 后 `nuwa_data_mount.c:574` 同步调用
  `nuwa_container_capture`；`:586` 的 watchdog policy 在其返回**之后**。
  现有 r35l 暂存 `tree/bsd/kern/kern_exec.c:6926–6945,6978–7004` 在
  `load_init_program` 中先调用 Data 准备、再调用
  `load_init_program_at_path`；后者 `:6884` 调用 `execve`。`bsd_init.c`
  `:1200–1234` 构造首个 initproc，`:1110–1135` 调用
  `load_init_program`。因此扫描时 initproc 尚未 exec，常规 launchd 及
  其派生用户态进程尚未运行；内核线程本身不因此停止。
- 本轮按 `SystemGroup`、`containers/Shared`、`systemgroup.com.apple`、
  `mobile_container_manager`、`MCMMetadataIdentifier` 大小写不敏感检索。
  受检范围为设备工作树（除 `.git`、`.cache`、`out`、`reports`、
  `docs` 和构建缓存）、`UniXNU-sm8550-common`、基座 `drivers/`、
  `kits/`、`scripts/`、`patches/`、本机 xnu-8796 `.cache/xnu-work`，
  以及保留 r35l 的暂存内核源码。分别扫描 1065、20、374、120、344、
  145、4985、11 个文本文件；无读取错误，无超 4 MB 文件或未跟随的目录
  链接。文档、其他 `out` 产物、压缩/二进制内容不属于这一源码检索。
  另按源码/脚本扩展名检查构建树中的 2479 个 XNU 生成源码/头文件、
  1025 个构建树脚本和 14 个 DarwinBoot 源文件：生成源码和 DarwinBoot
  无命中，脚本仅命中三个离线 seed 脚本；无读取错误。
- 设备源码命中中，snapshot 只做 lookup/readdir；UCRT 是本次定向
  mkdir。`package/nuwa-watchdog/nuwa_mg_reset.c:16,108–138,154–175`
  在 opt-in 下可将固定 `mobilegestaltcache/Library/Caches` 内文件重命名
  为备份，**是 SystemGroup 子树写者**；它由 watchdog policy 同步调用，
  在 `nuwa_container_capture` 返回后才执行，不是该次扫描至创建窗口中的
  并发写者，也不以目标 metadata 或 UUID 直接条目为操作对象。
- 基座 `patches/xnu/zzyb-native-cryptex-os-view.patch` 及对应 xnu-12377
  补丁含 MobileGestalt 缓存 unlink；受检 r35l 暂存 `kern_exec.c` 未含该
  函数。基座 seed 脚本和设备 fixture 命中为主机离线操作，不是这条内核
  启动调用链的运行时写者。受检 XNU、SoC 和驱动文本无上述字面量命中；
  字面量未命中不能排除动态拼接或经通用 VFS 接口写入。
- 既有 r35l `native.macho`、`prelink.macho`、`kernel.macho` 作 ASCII
  字面量检查：前者无上述匹配，后两者各有 25 处 `SystemGroup` 命中，
  按同目录 `prelink.json` 映射均落在闭源
  `com.apple.security.sandbox:__TEXT`；这些字符串本身既不证明也不排除
  写入。预链接还包含闭源 `com.apple.filesystems.apfs`。该检查不是最终
  新内核检查，也不是所有闭源代码的语义审计。

**结论：相关并发写者排除尚未证明，不能声称串行化已闭合。** 一次 claim
只约束本钩子自身，held vnode 和二次读取不冻结命名空间；在两次操作之间
或二次读取之后仍可能有另一个匹配目录或 metadata 改变。若另有证据能够
证明从扫描开始到 mkdir 期间所有相关写者均被排除，则扫描唯一性加目标
二次校验可以支持这一阶段的唯一目标假设；目前缺闭源组件的相应排除
证据，也没有与其共用的序列化机制，故当时不放行；后续附条件放行见文首，
不改变这一证据边界。

新的 seed 策略只面向**将来**的 reset/新镜像，不会更改现有 daily 卷；
没有含 34 项叶预置的现成构建脚本。历史手工 heredoc 已废弃并只作记录，
不能把本次守卫或内核增量说成已清除已有 daily 叶目录。

### Seed 构建期守卫

`scripts/build-linux-data-candidate.py` 在其已有的独立 APFS **只读回挂**
`build-a/data-linux.raw` 后、卸载前检查实际
`containers/Shared/SystemGroup` 直接子目录；A/B 的 raw 和 packed hash
此前已被该构建器要求相同。检测 `systemgroup.com.apple.*` 目录，跳过
普通文件和符号链接；父路径缺失表示没有该叶，父路径不是实际目录则
报错。历史预置目录无 metadata，会被 MCM 当孤儿删除；守卫仅按名字
告警，**未验证**任何匹配项的 metadata 或实际删除。

默认 `--forbid-legacy-systemgroup=0` 只输出 `WARNING`；明确传入
`--forbid-legacy-systemgroup=1` 则输出 `ERROR` 并使构建失败，例如：

```sh
python3 -B scripts/build-linux-data-candidate.py \
  --work out/<fresh-work> --mount /var/tmp/<fresh-mount> \
  --output reports/<fresh-report>.json --forbid-legacy-systemgroup=1
```

该命令只供以后按其既有前提执行，本轮未运行。守卫作用于此 Linux
目录型候选 seed 生成器；直接复用已打包 seed 的
`package-nuwa-crashcap.py` 和其他路径未接入此检查，不能将它们称为已受
守卫保护。当前日常包和已有镜像均未修改。

## 输出与限制

```
UCRT uuid=12345678 plist=1/3 act=mk err=0
UCRT uuid=12345678 reverify=5 act=-
UCRT uuid=12345678 reverify=mismatch act=-
UCRT uuid=NONE plist=0/3
UCRT uuid=NONE plist=0/3 err=5
```

`uuid` 是首个命中的 8 位目录前缀，重复命中时仍显示首个并报错；`plist` 分子是成功完整读取的 UUID
目录 metadata 数，分母是 SGD 的名单外有效项数（包括非 UUID 项）；`+`
表示 128 条上限导致部分枚举。`act=mk` **只表示至少一步创建成功，不表示
整树完整**；`ok` 表示命中且目录已存在，`-` 表示没有成功新建或完整的已存在树；
`err` 为首个 UCRT 或 SGD 错误的 errno，包括无命中的失败。若枚举失败，
计数可能是部分结果；截断写门报 `EOVERFLOW`。`err=0` 和匹配均不证明
MCM 认领、激活或持久性。
二次校验失败时 `reverify` 为 errno 数值，字段值不匹配时为 `mismatch`；
两种情况 `act=-` 且不请求 mkdir。

live 行序为 D1–D3、RG、SBW、UCRT、SGM 两行、SGT、SGD、MCM、XP；
不足预算时 SBW 优先。单行缓冲为 `BP_COLS=120`，实际屏幕列宽更小时由
渲染器截断。`MCM <pid>:RUN` / `MCM NONE` 等状态来自与 SB 同一现有
两秒进程表遍历，取**最近一次**完成采样；`p_comm` 截断匹配仍可能碰撞。
没有新增 VFS 轮询或线程。

## 验收判据及停止条件

**成功判据（同时满足 1–4）**：
1. `DATA st=2 why=ok` 且 `er=0`；
2. `UCRT uuid=<8位> plist=<k>/<ext> act=<mk|ok> err=0`（命中真实 UUID 并完成补建）；
3. live 横幅显示 `MCM <pid>:RUN`；
4. `mobileactivationd` 不再崩在 `+0x1bf3bc`（持续采样 ≥600s 内该偏移为 0；若推进到下游不同崩点如 `+0x1bf504`，记为阶段推进并按新崩点再议）。
   附加观察：屏幕是否脱离 `bk=2` 纯黑（不作为否定条件）。

**失败并停止条件（命中任一立即停手）**：
1. **系统回归**：挂载期 panic/挂死，或 `DATA` 偏离 `st=2 why=ok er=0` → 立即回退本轮内核钩子；
2. **目标容器未建**：`UCRT uuid=NONE` 且 `plist==ext`（全部 UUID metadata 均可读但无 `mobileactivationd`）→ 停止补建路线，转查 MCM 为何不建该容器；
3. **原地继续崩**：`UCRT uuid=<8位> act=<mk|ok> err=0` 已成功但 `mobileactivationd` 仍稳定崩在 `+0x1bf3bc` → 停止 mkdir 尝试，说明卡点不是缺 `Library/ucrt` 目录；
4. **容器解阻但屏幕仍纯黑**：`mobileactivationd` 停崩后仍 `bk=2 so=3`、`SB 26:RUN` → 容器支线收尾，主线切回 `SBW` 丢包（`drop` 874→1214、`SBW1 -`）查 SpringBoot 真正等待对端。

上述为主控提供的原文。现有 `ext` 还计入非 UUID 的名单外项，且枚举
可能被截断；仅凭 `plist==ext` 不能证明括号中的“全部 UUID metadata
均可读”，须有独立的完整枚举证据。600 秒判据也须确认该崩溃偏移可被
当前采样捕获；`MCM RUN` 不证明初始化。涉及设备写入的回退须当轮授权。

主机判据：ASCII/UTF-16 plist 字段及错误格式、无关字段和前后缀负例、
重复 UUID/截断/读取错误、二次校验失败/值变化及预算不足时零创建、
二次校验成功正常创建、真实 context cred、授权拒绝复查和
`EKEEPLOOKING` 成败引用平衡、逐级创建/已有目录不变，以及三配置
syntax-only、post-event、SBW、容器快照和 porting-record 自检。
这些不能替代实际 APFS 与最终内核 link。

自检及独立 verifier 应复跑的命令（WSL root，工作目录为本工作树；
`p=/home/wh1stl3/.local/bin/python3.11`，`r=out/nuwa-cfx-r35l-copy-20261128`，
`t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode`）：

```sh
$p -B tests/test-nuwa-seed-guard.py
$p -B tests/test-nuwa-ucrt.py
CC=cc $p -B tests/test-nuwa-ucrt.py --sanitize
$p -B tests/test-nuwa-container-snapshot.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$t/nuwa-ucrt-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$t/nuwa-ucrt-renderer.c"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$t/nuwa-ucrt-renderer.c" --build-dir "$r" --r35-dir "$r"
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r"
$p -B tests/test-nuwa-sb-threads.py
$p -B tests/test-nuwa-ufs-neon.py
$p -B scripts/test-handoff-xr.py
for f in tests/test-nuwa-waitchain-core.py tests/test-nuwa-waitchain.py tests/test-nuwa-waitchain-hooks.py tests/test-nuwa-waitchain-task-id.py tests/test-nuwa-waitchain-package.py tests/test-nuwa-waitchain-abi-anchor.py; do "$p" -B "$f" || exit $?; done
```

Windows Git 工作树执行 `git diff --check`。UniXNU 目录执行
`python3 scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main`；
另按[快照记录](nuwa-container-snapshot-20261129.md#复用来源及复跑)对
`git status --porcelain=v1 -uall` 调用 `check_changes`，覆盖未提交文件。

## 必须提交 `deep_reviewer` 的问题

首先解除从扫描到 mkdir 的相关写者排除阻塞；复核二次读取和预算。
复核有界 plist 解码及唯一目标/截断/错误零写门、held vnode 的时序，
`namei` / compound mkdir / `EKEEPLOOKING` / 授权复查的引用与锁生命周期、
no-follow 和跨 mount 约束、APFS 无 open readdir/read 的合同、`vn_create`
属性处理及失败后的部分创建、静态缓冲与单次 claim 的发布、启动栈余量、
MCM 周期遍历的延长和并发发布、只读 Data 的行为，以及最终内核链接的
真实符号绑定。目录权限是实验
假设；需设备证据才能认定 MCM 映射与迁移改善。

二进制 plist 格式参考 Apple CF `CF-744.18` 的
[`CFBinaryPList.c`](https://opensource.apple.com/source/CF/CF-744.18/CFBinaryPList.c)
（APSL-2.0）和 CPython 3.11 `plistlib`（PSF-2.0）；本仓解码器为有界
专项实现，未引入通用解析框架。主机测试用 CPython `plistlib` 生成输入。

VFS 依据为 Apple `xnu-8796.141.3` commit
`1b191cb58250d0705d8a51287127505aa4bc0789`，APSL-2.0：
`bsd/vfs/vfs_syscalls.c` 的 `mkdir1at`、`bsd/vfs/vfs_subr.c` 的
`vnode_lookupat`/`vn_create`；本仓代码 BSD-2-Clause-Patent。最终构建及
测试须独立 verifier 复跑，设备验收和集成由主控负责。
