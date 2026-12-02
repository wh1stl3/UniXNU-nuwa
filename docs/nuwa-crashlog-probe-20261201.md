# nuwa 崩溃日志抽取探针 — 2026-12-01

状态：DataArk 保留候选刷写后，A 槽被标为不可启动；随后按用户授权
恢复 A 槽并 reboot，均获 bootloader 应答，启动状态未复查
（device/self-checked）；此前 package3 的 reboot 请求被拒，见下文。

## 2026-12-01 ARK/CR 合并修订

当前工作树尝试为 CR 摘要增加最新 SpringBoard `.ips` 的大小和年龄：
只识别 `SpringBoard.ips`、`SpringBoard-*.ips` 和 `SpringBoard_*.ips`，
内容页仍读取全目录最新的 `.ips`。在 capture 时以日历时间及文件 mtime
计算初始年龄，之后按单调时钟递增；未来 mtime 显示 `?`，capture 后
的日历时钟调整不会反映在该值中。是否准确依赖 capture 时日历时间正确。
宿主 CR fixture（含 ASan/UBSan）和原 renderer 行预算 fixture 已
运行（self-checked）；这不证明屏幕显示或设备时钟正确。

ARK 的 XML 类型和结构负例修订见
`docs/nuwa-ucrt-container-fix-20261129.md`。package3 的审查、哈希和
单次刷写结论不能转用到新的合并修订。

### DataArk 保留策略 daily 候选（self-checked，深审 PASS 用户转述）

- 内核 `out/nuwa-ark-preserve-20261201-build1/kernel.macho` SHA-256：
  `4fa875cf432ae848c856716f3166148ddfc9005b5a88c4919922be8ef0968193`。
- `out/nuwa-ark-preserve-20261201-package1/vendor_boot.img` 为 100663296 B，
  SHA-256 `f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8`。
- 新 CHMH SHA-384：
  `138818b7d81fbfaf2188fe24783442d13842cb46324ca9f81967774f6d1bd2bfa7967c12f8c737b4c2421810189b46b1`。
- 输入及包内回读 seed SHA-256
  `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`；
  `reset=false`，无 `sheng-data-reset` 或 `sheng-log` 启用项，保留
  `sheng-log-reserve=1024`。CHMH 是实验绑定，认证 NOT REACHED。
- 默认对象 `nuwa_data_mount.o` 无 `_vnode_setsize` 未定义引用和
  `migrated` 标签；默认及强制模式的 host fixture 检查逐字节保留、
  `EEXIST`、属性同步与精确旧模板迁移（含 ASan/UBSan）。其他
  waitchain、renderer、SB threads、post-event、ABI、XNU 语法、
  `--audit-only`、`fsck.fat -vn` 均为主机自检。
- `BootProgress.c:2303-2329` 完整预算顺序仍为 `EXIT / XP / XR /
  SBW / CR摘要 / CR内容×3 / MADF / UCRT / ARK`。独立 verifier
  尚未复跑。

#### 刷写前审查与授权

2026-12-01 用户转述 `deep_reviewer` 对 DataArk 默认保留策略定点复核
**PASS**，已核对源码、候选对象及镜像哈希；默认 ARK 不截断或覆盖已有
文件，`drift` 不自动修复，`EEXIST` 竞争后内容与属性均不写。审查仅
接受将 SHA-256
`f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8`
的 outer 单次刷写 `vendor_boot_a`，不含重启、其他分区或强制迁移构建；
这是 deep_reviewer 审查，非「方案 B 审查，未经 deep_reviewer」。
用户当轮明确授权「刷入，不要重启」；设备门禁及实际结果另记。

#### 单次刷写结果（device/self-checked）

`fastboot devices` 枚举到一台设备，`getvar product` 返回 `nuwa`，
`getvar current-slot` 返回 `a`；刷写前镜像 SHA-256 为
`f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8`。
仅执行一次 `flash vendor_boot_a`：

```text
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.266s]
Writing 'vendor_boot_a'                            OKAY [  0.035s]
Finished. Total time: 2.337s
```

退出码 0，主机计时 2.376 秒；刷写当轮未发送 reboot，未写其他分区或切槽。
结果仅表明 bootloader 报告刷写成功，未回读分区。

#### 随后单次 reboot（device/self-checked）

用户另行授权单次重启。`fastboot devices` 枚举到两台设备，
逐台 `getvar product` 分别返回 `enuma` 和 `nuwa`；仅一台为 nuwa。
对该 nuwa 单次发送 reboot：

```text
Rebooting                                          OKAY [  0.000s]
Finished. Total time: 0.000s
```

退出码 0。之后未等待启动或进行后续设备操作，启动结果未知。

#### 恢复 A 槽并 reboot（device/self-checked）

用户授权清除 A 槽不可启动标记并重启，不刷分区。重新枚举两台设备，
逐台确认 `product` 后，仅一台为 nuwa。操作前读取：

```text
slot-unbootable:a: yes
slot-retry-count:a: 0
current-slot: a
```

单次 `set_active a` 返回 `Setting current slot to 'a' ... OKAY`，
退出码 0；随后复查：

```text
slot-unbootable:a: no
slot-retry-count:a: 7
current-slot: a
```

满足 A 槽可启动条件后单次 reboot，返回 `Rebooting ... OKAY`，
退出码 0。未刷写或擦除分区；重启后的设备和启动状态未复查。

### 上一 daily 主机候选（deep_reviewer FAIL，用户转述）

- 内核 `out/nuwa-ark-xmlsafe-20261201-build1/kernel.macho` SHA-256：
  `f1505a3a5fbd9eb087844247d3030c10c3398a4b6858b96dea46366fa41d282c`。
- `out/nuwa-ark-xmlsafe-20261201-package1/vendor_boot.img` 为 100663296 B，
  SHA-256 `a225a19bbf2fad5cacff25d817083710ff3db6e907ed1c5a26f05c785cd04f28`。
- 新 CHMH SHA-384：
  `dbb6cc875b7808db5d905c19f47ba3793669ce2c8886fe847ca5f164478cd33f96e699c1845b38fd629d2f51c7d93553`。
- 输入及外包回读 seed SHA-256：
  `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`。
  `reset=false`，无 `sheng-data-reset` 或 `sheng-log` 启用项；保留
  既有 `sheng-log-reserve=1024`。CHMH 为实验绑定，认证 NOT REACHED。
- 构建、ARK/CR/UCRT fixture（含 ASan/UBSan）、snapshot、waitchain、
  renderer、SB threads、post-event、ABI 推导、XNU 语法、`--audit-only`
  和 `fsck.fat -vn` 均为主机自检。生成的 `BootProgress.c:2303-2329`
  完整预算顺序为 `EXIT / XP / XR / SBW / CR摘要 / CR内容×3 /
  MADF / UCRT / ARK`；实际面板输出未验证。
- 用户转述 deep_reviewer 对写入策略判 FAIL，因已有文件可能被整体
  覆盖；此 outer 不得刷写。新保留策略见
  `docs/nuwa-ucrt-container-fix-20261129.md`，须以新内核重绑 CHMH
  并送同一 deep_reviewer 复核。此前未操作设备、未提交。

## 读取范围与只读边界

探针在 Data 挂载验证后、initproc exec 前，与 ARK 复用一次性容器快照
claim；因此只能读取此前已经落盘的日志，不能读取本次启动后才生成的
崩溃日志。先找 `mobile/Library/Logs/CrashReporter`，仅在路径不存在时
尝试 `DiagnosticReports`；空目录不触发后备目录。各路径组件和文件
使用 no-follow、同一 mount 验证，vnode 引用逐一释放。

目录按现有有界缓冲的 readdir 接口遍历，只统计文件名以小写 `.ips`
结尾的普通文件（区分大小写，`.IPS` 不匹配），并以 mtime 的秒、纳秒
选择最新一份；同一 mtime 保留先遇到的文件。最多处理 **64 条目录
记录**，包含非 `.ips`、目录、`.`、`..` 和无 inode 记录；一次 readdir
可预取更多记录，但不处理预算外的记录。达到上限且存在未处理记录或
未确认 EOF 时显示 `CR n>=N trunc`，`N` 仅是已观察报告数的下界，
不读取候选或声称找到最新报告。扫描失败、属性不可用时显示错误；
若第 64 条为 `DT_UNKNOWN` 且类型查询失败，未确认 EOF 时也同时显示
下界、`trunc` 和 errno，不读取候选。目录未锁定，因此完整遍历也只是一遍
观察，不保证与并发生产者形成原子快照。

恢复原 Data 挂载参数，不为本次诊断改变整卷 atime 策略；读取日志或
目录可能更新访问时间，这是用户接受的代价。探针不主动创建、写入、
截断、改属性或删除文件，也不启用 `sheng-log`。既有 ARK 修复及其他
组件仍可能写入 Data，故整套 daily 启动并非全局只读；v1 store 代码
与行为未改。

## 扫描与输出

单次从文件头读最多 65536 字节到静态缓冲，短读按实际字节处理；这是
完整缓冲扫描，重叠窗口为 **0 字节**。只扫描 ASCII，字符串识别 `\"`、
`\\`、`\/`、常用控制字符及 `\uXXXX`；非可打印或非 ASCII 输出为 `?`
或空格。键名经同样的转义处理。分隔符配对的最大深度为 **32**；不是
完整 JSON 解析器。首行 header 和后续正文可为两个顶层对象；`name`
仅取顶层键，避免把线程名当进程名。

依次抽取 `name`、`exception` 中的 `type/signal/codes`、`termination`
中的 `namespace/code/indicator`、`reasons` 首个字符串、`asi` 前两组
键值，以及首个 `frames` 数组中的前六个 `symbol`，同一 frame 的
`symbolLocation` 以 `+offset` 附在符号后。每个输出值最多 40 字符，
不存在或不完整时为 `?`。64 KiB 截断的未闭合段可保留截断前已完整的
字段；超出上限的内容不读取。键和值属于报告中的原文，不证明进程归属、
调用栈正确性或崩溃原因。

摘要一行，后面最多三行，每页用 `CR p当前/总数` 标记；按 `now/3`
轮换。显示宽度不足时沿用原横幅裁剪，可能进一步截断；重绘因屏幕归属
或让出渲染而跳过时不保证按时可见。优先保留 `EXIT`、`XP`、`XR`、
`SBW`，其后是 CR 摘要和内容页；预算不足时 CR 内容行减少，并按实际
可用行数重新分页。较低优先级的原有紧凑行可能因此不显示。

示例（所有行最多 60 字符）：

```text
CR n=0

CR n=1 sz=300 f=SpringBo
CR p1/6 name=SpringBoard
CR p1/6 type=EXC_CRASH
CR p1/6 signal=SIGABRT

CR n>=1 trunc

CR n>=63 trunc err=13

CR n=1 sz=10 parse=?
```

错误以 `CR err=<errno>` 显示；目录不存在、空目录及格式不匹配均不
触发 panic。日志内容可能含敏感信息，只显示到本机横幅，不写入仓库。

## 审查与修订候选

用户转述 reviewer 退回首版 outer `53f262bd0db2316b38e6afff82742c92f9ce1fbdd4f34e98776735cb798fda0d`：
该版改变整卷 atime 策略、未过滤 `.ips` 且目录枚举无实用上限。
再次修订的 outer `bfd96bc8ea4f30cdef32f9e6e6fea4cad56a06017f4f388131776391baaba0f9`
因第 64 条类型查询错误时可能漏报 `trunc` 而被 reviewer 退回（用户转述）。
上文为再次修订后的行为；前两版均不应刷写。

- 内核 `out/nuwa-crashlog-20261201-build3/kernel.macho` 的 SHA-256：
  `d371d736fc1134b59c68df69a166a8a52275a84028a342045b5784efcfe226ea`。
- daily `out/nuwa-crashlog-20261201-package3/vendor_boot.img`，100663296 B，
  SHA-256 `9370d5161135ea844e78d2ff0cf25e15ddae4934f54476f2355e76edacc20dfc`。
- CHMH SHA-384：
  `46b943176b440d4e4ed0c9281c0838fd18b5eeaceb9ce5e122e76451ec3efcb0c5cf5d01db809e6f08300c6b1dda4495`。
- seed SHA-256 `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`
  与 ARK6 输入和外包回读一致。`reset=false`，无 `sheng-data-reset`
  或 `sheng-log` 启用项；保留既有 `sheng-log-reserve=1024`。
- 构建使用 `--inputs-rebuilt` 的三项固定归档；不继承旧内核的字节等价、
  运行时或审查结论。CR fixture（含 ASan/UBSan）、ARK/UCRT、snapshot、
  waitchain、renderer、SB threads、post-event、打包器 `--audit-only`
  和 `fsck.fat -vn` 均退出 0，仅 self-checked。
- 新 fixture 对第 64 条 `DT_UNKNOWN` 注入 `EACCES`：EOF 未确认时
  观察到 `CR n>=63 trunc err=13`，EOF 已确认时只显示 `CR err=13`；
  两种情况均未读取报告内容，输出均为主机模拟。
- 一次并行的内联核对在 `stdin:5` 的 reset/seed 合并断言处退出 1；
  随后拆分核对及原命令重跑均退出 0，首次不符原因未查明。
- 生成的 `BootProgress.c:2303-2329` 在完整紧凑预算中依次放
  `EXIT / XP / XR / SBW / CR摘要 / CR内容×3 / MADF / UCRT / ARK`。
  无匹配、截断、错误或解析失败时 CR 只占一行；面板实际显示和刷新未验证。

2026-12-01 用户转述普通 `reviewer` 定点复审接受 package3：上一轮唯一
退回项已修正；**方案 B 审查，未经 deep_reviewer**。主机实核镜像
100663296 B、SHA-256 为上述值。审查仅覆盖将此确切镜像单次刷写至
nuwa `vendor_boot_a`，不含重启、切槽或其他写入；审查不构成刷写授权。
用户当轮明确授权「刷入，无需重启」。独立 verifier 尚未复跑。

### 2026-12-01 单次刷写观察

`fastboot devices` 列出两台设备；逐台 `getvar product` 返回 `enuma` 和
`nuwa`，唯一目标为 nuwa。刷写前 `current-slot: a`；镜像为 100663296 B，
SHA-256 与上方审查值一致，计算哈希至刷写结束期间保持文件只读句柄。
用户当轮授权后仅执行一次 `flash vendor_boot_a`，输出：

```text
Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.264s]
Writing 'vendor_boot_a'                            OKAY [  0.036s]
Finished. Total time: 2.335s
```

进程退出码 0，主机计时 2.372 s（device/self-checked）。刷写回合未发送 reboot、
set_active、erase 或其他分区刷写；未做设备侧镜像回读，也没有运行时
结果。bootloader 应答不证明镜像已启动或可交互；本轮未提交。

### 2026-12-01 单次重启请求

用户随后单独明确授权一次 reboot；上述普通 reviewer 的刷写审查不涵盖
重启。重启前 fastboot 枚举两台设备，逐台 product 为 `enuma` 和 `nuwa`，
唯一目标为 nuwa。一次 `fastboot -s <nuwa> reboot` 返回：

```text
Rebooting                                          FAILED (remote: 'unknown command')
fastboot: error: Command failed
```

进程退出码 1（device/self-checked）。未重试，未刷写、切槽或擦除；
按用户要求未进行重启请求后的设备操作，设备当前状态和运行时结果未知。

## 独立复跑

WSL root 中从本工作树执行，下列 `b` 和 `pkg` 均须为新目录；真实设备
不参与。`--reset-seed` 只选同一输入 seed，不传 `--v1-reset`。

```sh
set -e
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
o=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837
b=out/nuwa-crashlog-20261201-VERIFIER-build
pkg=out/nuwa-crashlog-20261201-VERIFIER-package
r=out/nuwa-cfx-r35l-copy-20261128
seed=/mnt/d/Code/PortingiOS/nuwa/out/session-seed-20261130/scratch-data-modified.img
test ! -e "$b" && test ! -e "$pkg"
for t in crashlog ark ucrt container-snapshot waitchain-abi-anchor waitchain-core waitchain-hooks waitchain-task-id waitchain-package waitchain; do
  "$p" -B "tests/test-nuwa-$t.py"
done
"$p" -B tests/test-nuwa-crashlog.py --sanitize
"$p" -B scripts/build-nuwa-display-native.py --base "$base" \
  --cpo "$o/iokit/DEVELOPMENT/IOPMGR.cpo.json" \
  --linker-dir /opt/unixnu-linux/CommandLineTools/usr/bin \
  --r35-dir out/nuwa-cfx-r35-copy-20261128 --r35l-dir "$r" \
  --cpu-only --no-software-vsync --candidate --mg-reset --hid-standin \
  --crashcap --pixsig --data-persist-diag \
  --data-candidate-gpt out/nuwa-cfx-inputs-20261128/gpt-sda.bin \
  --data-v1-retained --post-event --sb-threads --waitchain --inputs-rebuilt --out "$b"
"$p" -B scripts/derive-nuwa-waitchain-abi.py --base "$base" \
  --kernelcache "$base/out/ipsw/20H392/kernelcache.decompressed" \
  --native "$b/native-with-stabs.macho" --kernel "$b/kernel.macho" \
  --link-map "$b/native-with-stabs.map" \
  --recipe "$o/osfmk/DEVELOPMENT/mach_msg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_kmsg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_mqueue.o.json" \
  --proc-recipe "$o/bsd/DEVELOPMENT/kern_proc.o.json" \
  --staged-inputs "$b/waitchain-inputs.json" \
  --work-dir "$b/waitchain-abi/work" --out "$b/waitchain-abi"
"$p" -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$b/fixture-renderer.c"
cmp "$b/BootProgress.c" "$b/fixture-renderer.c"
"$p" -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$b/BootProgress.c"
"$p" -B tests/test-nuwa-sb-threads.py --build "$b" --normal-build
"$p" -B scripts/test-nuwa-postevent.py --source-only \
  --renderer "$b/fixture-renderer.c" --build-dir "$b" --r35-dir "$r"
"$p" -B scripts/test-nuwa-postevent.py --renderer "$b/BootProgress.c" \
  --kernel "$b/native-with-stabs.macho" --build-dir "$b" --r35-dir "$r"
args=(--base "$base" --kernel "$b/kernel.macho" --out "$pkg"
  --v1-retained-template out/nuwa-cfx-inputs-20261128/ufs-neon-vendor_boot.img
  --post-event --waitchain --reset-seed "$seed")
"$p" -B scripts/package-nuwa-crashcap.py "${args[@]}"
"$p" -B scripts/package-nuwa-crashcap.py "${args[@]}" --audit-only
fsck.fat -vn "$pkg/readback-fat.img"
```

对本次候选的回读核对可将 `b`、`pkg` 改为上述 `build3`、`package3`，
重新赋值 `args` 后仅运行 `--audit-only` 和 FAT 检查；若 verifier 的
复建哈希不同，应报告差异，不能用复建包审查替代上述确切 outer。再运行
`git diff --check`，从 UniXNU 目录运行
`python3 scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main`；
WSL 使用 Windows worktree 时须设置对应 `GIT_DIR` 和 `GIT_WORK_TREE`。
