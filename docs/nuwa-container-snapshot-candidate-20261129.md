# nuwa 容器快照 daily 候选 — 2026-11-29

状态：构建、带 staged inputs 的 ABI 导出及下述主机检查 **self-checked**；
未提交、未独立 verifier，运行时尚未验证。

## 本轮审查与授权（2026-11-29，主控转述）

- 最终 diff/outer 普通 `reviewer` **PASS WITH CONDITIONS**，接受 outer
  `fe01d17f145e39bb446e0d1b631b58b863544d7c11b7056fec9a953a69ef4f4e`
  与 kernel `1e9f2afad025679548510cff378b61c33a0422addfec5a574edf1272e3c0063d`。
- `deep_reviewer` **PASS WITH CONDITIONS**，无构建前必修项。四帧 4000 B
  与默认栈 16384 B 之差是算术上限，不是实测余量；若 mount/readdir 阶段
  发生 panic，停止重试。
- 审查不构成设备写入授权；本轮用户已授权只刷写、不重启。

## 拟定构成

- retained v1 daily，不选择 `--v1-reset`，拟定启动参数不含
  `sheng-data-reset`；已有 reset 代码可能仍在内核，V1-NODUR 不证明耐久。
  `--mg-reset` 是原有独立选项，不是 Data reset。
- 保留上下各三个字符行的边距、新窗口/锁存语义的 `SBW`，并加入
  `SGM`、`SGT`、`SGD`、`MCM`。不含容器属主写入或容器 fixup setter。
  相比 `3049bf97…` 的旧内核还移除了旧属主 fixup，不能称两个内核仅差
  边距与观测行。快照仅请求 lookup/getattr/readdir，不证明整个系统无写。
- 与旧实机包的实际 FAT 参数逐字比较：只删除
  `nuwa-sb-stack=900`，末尾新增 `nuwa-waitchain=1`，其余字节和顺序不变，
  两者均无 `sheng-data-reset`。本次比较的是两个 outer 的 FAT 实际回读。

## 字段、判据与止损

- `SGM hit=n/34` 是启动时 34 项终点 lookup 成功且仍在 Data mount 的
  数量，不单独证明终点是目录。下一行 `miss <id>=<errno>` 最多列出四项，
  `+n` 为其余失败项，`miss -` 为无失败。ID 映射和逐项属性/errno 的
  控制台格式见 [快照说明](nuwa-container-snapshot-20261129.md)。
  例如 `hit=31/34 miss m=2 t=2 v=2` 只表明 mobileactivationd、
  pisco.suinfo、regulatory_images 这三项在该时刻 ENOENT，即定向缺失；
  其他 ID 也有 ENOENT 则表明名单未全部可达，与 seed 未落全的假设相符，
  但不能区分未创建、后续移除等原因。其他 errno 不是 ENOENT。
  `hit=34/34 miss -` 只表示全部路径可达，不单独证明类型或内容。
- `SGT ucrt=1/0/-` 分别表示 mobileactivationd 的 `Library/ucrt`
  lookup 成功、该子路径 ENOENT、根路径 ENOENT 而未查子路径；
  `SGT err=n` 为其他错误或跨 mount。
- `SGD tot=n[+] ext=n u=uid:gid/mode ex=name` 是父目录有界枚举：
  `tot` 为被处理记录中目录数，`ext` 为名单外有效项数，`+` 为部分结果，
  `ex` 为首个名单外条目的截断样例；`SGD err=n` 不是空目录或完整计数。
  若 `SGM hit=34/34 miss -` 且完整 `SGD tot=34 ext=0`，则对应各项
  在这些非原子采样中均有路径和目录类型证据；仍不证明内容、属主正确、
  注册或持久化。无 open 的 APFS readdir 接受性尚未实测。
- `MCM pid:state`/`MCM NONE` 是 Data 快照后第一次既有进程遍历的一次
  名称匹配，可能早于 MCM 启动，也不能证明初始化或容器认领。
- `SBW` 显示目标线程状态、PC 和 age；最多两跳 `CAND` 是候选，不证明
  因果。确认唯一目标主线程且横幅可用后窗口为 600 秒，正常完成锁存
  `SBW last … done` 或 `SBW none done`；其余状态含 `pending`、`busy`、
  `lost`、`stale`、`trunc`。完整语义见
  [waitchain 记录](nuwa-waitchain-candidate-20261129.md)。
- 将来若有独立授权的设备观察，出现 panic、`DATA` 偏离 `st=2 why=ok`
  或 `SBW error` 即停止该轮；锁忙持续、drop 快速增长、画面停更或目标
  身份异常也停止并记录。回退属于设备写入，须当轮授权。

## 构建、产物与 ABI 导出

- 工作树 detached `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 加原有未提交
  修改；UniXNU 本地 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。本次重建
  前后设备仓上游 HEAD 均为 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，
  UniXNU 上游 HEAD 均为 `fdf81eaa832ce5c850d3c53c698407aa722a4653`。
- 新 build 为 `out/nuwa-container-snapshot-candidate-20261129-build-r2/`，
  kernel 52,228,096 B，SHA-256
  `1e9f2afad025679548510cff378b61c33a0422addfec5a574edf1272e3c0063d`。
  `out/nuwa-container-snapshot-candidate-20261129-package-r2/vendor_boot.img`
  为 100,663,296 B，SHA-256
  `fe01d17f145e39bb446e0d1b631b58b863544d7c11b7056fec9a953a69ef4f4e`。
  FAT SHA-256 `c28bde9e9089d9fc1c29c28617f2271071041985ce124ac0ee0c0aeac0a9f4b6`，
  空闲 11,001,344 B；CHMH SHA-384
  `13c5939a68b04b8777928543a83bd04315aa1c33efb8f751e30edb215461d2d36f1b0959d97382d67a9ce10aa3a876bc`。
  CHMH 是未认证实验绑定，认证仍 NOT REACHED。
- 历史上首次构建因 PowerShell→WSL 管道行尾 CR 污染目录名，在
  `scripts/derive-nuwa-hid-abi.py:194` 的汇编失败。本次按授权仅把该
  目录改名为 `out/nuwa-container-snapshot-candidate-20261129-build-FAILED-cr/`，
  未删除；4 个文件的逐文件 SHA-256 清单前后一致，清单摘要为
  `7d84940236505d5df05d195017324a7bc05825452d158be19beebbf12d9bb109`。
- 随后的旧 build 因导出器仅接受 `add x0,x0,#1464` 而在 `proc.p_comm`
  锚点失败。本次导出器在函数入口开始跟踪传入 `x0` 和 `mov x20,x0`
  保存值，只接受仍持有原 proc 的相应寄存器加上 probe 得到的精确偏移；
  寄存器被改写、未知指令或无条件转移均不能沿用该来源。独立的
  `_proc_best_name` 偏移检查保留。实际旧版和新版代码形态、两个正例及
  12 个来源/偏移负例均经主机 self-check。
- 对新 build 显式传入 `--staged-inputs "$b/waitchain-inputs.json"` 的
  **完整** derive exit 0；manifest SHA-256
  `81a8297c4ca8e638fbd563997802fe85a61814c1b348e54a8d86beb90e8d8519`。
  `proc.p_comm` probe 为 offset 1464、width 17；最终 `_nuwa_sb_cb` 在
  `0xfffffff0079a1298` 有 `mov x20,x0`，在 `0xfffffff0079a12ac` 有
  `add x0,x20,#1464`，独立 `_proc_best_name` 在
  `0xfffffff007700a8c` 为 `add x10,x0,#1464`。map/native/kernel 地址
  核对、staged task/IPC provider 和其输入检查及后续调用链检查均走完。
  `_task_set_uniqueid` 的本次 map provider 为 `build-r2/waitchain-task.o`。
  结果 JSON 通用 `status` 仍为 `baseline-only`，这里的结论来自本次显式
  staged 校验，不改变该字段的含义。

## 新 link map 与 ARM64 栈

以下是对本次 r2 内核、最终链接 map 和实际对象的静态 **self-checked**：

- `native-with-stabs.map` 的 `_uio_createwithbuffer` 位于
  `0xfffffff007711328`，定义对象 `[562]` 为本次 map 所列的
  `.../bsd/DEVELOPMENT/kern_subr.o`；`llvm-nm -m` 显示其为 private
  external。最终 `nuwa_data_mount_prepare` 在 `0xfffffff0079a3558` 调用
  同一地址，不是引用旧 link map 的结论。
- `nuwa_container_capture` 与 `nuwa_sgd_capture` 被编译器内联进
  `_nuwa_data_mount_prepare`。最终对象及内核反汇编的入口为先
  `stp … [sp, #-96]!`，再 `sub sp, sp, #3392`，合计 **3488 B**；其中包含
  2048 B readdir 缓冲和 72 B UIO 缓冲，不再另加两个内联函数栈帧。
  `VNOP_READDIR` 在 `0xfffffff0079a3abc` 被直接调用，其 wrapper 入口
  `sub sp, sp, #144`，所以这两帧合计 **3632 B**。
- 紧邻上游 `_load_init_program` 为 **304 B**，`_bsdinit_task` 为 **64 B**；
  这四帧合计 **4000 B**。最终 `_stack_init` 在
  `0xfffffff0072c31ac` 将默认大小设为 **16384 B**，源码还允许
  `kernel_stack_pages` 覆盖；两个实际 outer 参数均没有该项。
  16384 − 4000 = **12384 B** 只是扣除这四帧的算术上限，
  不是实际余量：更上游调用、线程保留区、`VNOP_READDIR` 的间接 APFS
  实现及其子调用尚未计入，故启动栈余量**未确认**。
- map SHA-256 `ecd12551c4617e14054020728c4d76c59daec2562db8de034e665ac4b29bfab2`；
  `nuwa_data_mount.o` SHA-256
  `552d9dd61a49f9005063a6c7899542f1f9b6b1cb52aca17c617743bff2270645`。
  最终链接反汇编保存在 build 的 `linked-abi-stack.disasm`。

## 主机检查

- 对当前 kernel 的字符串计数：`SBW ` 10、`SGM ` 4、`SGT ` 2、
  `SGD ` 2、`MCM ` 2；`CFX ` 和 `_nuwa_container_fixup_row` 均为 0。
  `llvm-nm` 未见 `_nuwa_container_fixup`/`_nuwa_container_fixup_row`，
  且当前 `nuwa_data_mount.o` 无 `_vnode_setattr` 引用；内核中原有通用
  `_vnode_setattr` 仍存在。标记检查不证明运行时输出。
- waitchain 的 anchor/core/hooks/task-id/package/worker/renderer/XNU syntax
  全部 exit 0；container-snapshot 的 32/64 位 dirent、MCM fixture 以及
  独立 64 位 dirent ASan/UBSan exit 0。post-event 合成及实际 renderer/
  linked kernel、SBTH、UFS、XR、crashcap、RG、retained v1 和 PIX 检查
  均 exit 0。retained fixture 的 reset/CDB 均为主机模拟，不是设备操作。
- 与 `3049bf97…` 的两个实际 outer FAT 比较：仅 `kernel.macho`、
  重绑 CHMH 的 `kernel.macho.adt` 和 `unixnu.toml` 内容不同，其他 FAT
  文件及 outer 头尾一致；FAT 内 kernel 等于本次 kernel。参数 577→576 B，
  仅有前述一次删除和追加。专用审计、包装器 `--audit-only` 和
  `fsck.fat -vn` exit 0；后者 9 files、107535/129022 clusters。
- 本次只读审计脚本首次因 link map 含非 UTF-8 路径字节而解码失败；
  改用与 derive 相同的 `surrogateescape` 后整套重跑 exit 0。
  `git diff --check` 及新增未跟踪文件尾随空白检查 exit 0。日志和命令
  保存在本次 build 的 `host-fixtures.log`、`snapshot-audit.log`、
  `outer-audit.log` 和 `fsck-fat.log`。

独立复跑清单（WSL root，从本工作树运行；`b` 与 `pkg` 须为新目录；
本次运行的命令和输出见上述日志）：

```sh
set -e
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
o=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837
b=out/nuwa-container-snapshot-VERIFIER-build
r=out/nuwa-cfx-r35l-copy-20261128
pkg=out/nuwa-container-snapshot-VERIFIER-package
template=out/nuwa-cfx-inputs-20261128/ufs-neon-vendor_boot.img
test ! -e "$b" && test ! -e "$pkg"
$p -B scripts/build-nuwa-display-native.py --base "$base" \
  --cpo "$o/iokit/DEVELOPMENT/IOPMGR.cpo.json" \
  --linker-dir /opt/unixnu-linux/CommandLineTools/usr/bin \
  --r35-dir out/nuwa-cfx-r35-copy-20261128 --r35l-dir "$r" \
  --cpu-only --no-software-vsync --candidate --mg-reset --hid-standin \
  --crashcap --pixsig --data-persist-diag \
  --data-candidate-gpt out/nuwa-cfx-inputs-20261128/gpt-sda.bin \
  --data-v1-retained --post-event --sb-threads --waitchain --out "$b"
b="$(realpath "$b")"
$p -B scripts/derive-nuwa-waitchain-abi.py --base "$base" \
  --kernelcache "$base/out/ipsw/20H392/kernelcache.decompressed" \
  --native "$b/native-with-stabs.macho" --kernel "$b/kernel.macho" \
  --link-map "$b/native-with-stabs.map" \
  --recipe "$o/osfmk/DEVELOPMENT/mach_msg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_kmsg.o.json" \
  --recipe "$o/osfmk/DEVELOPMENT/ipc_mqueue.o.json" \
  --proc-recipe "$o/bsd/DEVELOPMENT/kern_proc.o.json" \
  --staged-inputs "$b/waitchain-inputs.json" \
  --work-dir "$b/waitchain-abi/work" --out "$b/waitchain-abi"
for t in abi-anchor core hooks task-id package; do $p -B "tests/test-nuwa-waitchain-$t.py"; done
$p -B tests/test-nuwa-waitchain.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$b/fixture-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$b/BootProgress.c"
$p -B tests/test-nuwa-container-snapshot.py
clang -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined \
  -DNUWA_FIXTURE_DIRENT64=1 tests/NuwaContainerSnapshotFixture.c \
  -o "$b/container-snapshot-asan64"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$b/container-snapshot-asan64"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$b/fixture-renderer.c" \
  --build-dir "$b" --r35-dir "$r"
$p -B scripts/test-nuwa-postevent.py --renderer "$b/BootProgress.c" \
  --kernel "$b/native-with-stabs.macho" --build-dir "$b" --r35-dir "$r"
$p -B tests/test-nuwa-sb-threads.py --build "$b" --normal-build
$p -B tests/test-nuwa-ufs-neon.py "$b"
$p -B scripts/test-handoff-xr.py
$p -B tests/test-nuwa-crashcap.py "$b/kernel.macho"
$p -B tests/test-nuwa-retire-generation.py --base "$base" --build "$b" --normal-build
$p -B tests/test-nuwa-v1-retained.py "$base" "$b"
$p -B tests/test-nuwa-pixsig.py
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain
$p -B out/nuwa-container-snapshot-candidate-20261129-build-r2/audit-snapshot-candidate.py \
  --build "$b" --package "$pkg"
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain --audit-only
fsck.fat -vn "$pkg/readback-fat.img"
sha256sum "$b/kernel.macho" "$pkg/vendor_boot.img"
```

另在 Windows Git 工作树运行 `git diff --check`；不能仅用包装器的
template audit 替代 `3049bf97…` 的比较。最终构建、检查与审查仍待
独立 `verifier` 和主控整合。
