# nuwa UCRT daily 候选 — 2026-11-29

出包时状态：构建与指定主机检查 **self-checked**；当时无设备操作、
提交或 push，独立 verifier 与最终产物审查尚未完成。

## 最终产物审查及本轮授权

以下审查结论由主控转述：

- 普通 `reviewer` **PASS WITH CONDITIONS**，接受 outer
  `af36410c17e8985f2077c40c911ce858de79fc50558418617f8c772c27bcd60b`
  与 kernel
  `e9a011b9090569c674dac5f571bce866c3a0e04a9a959678da7d491070ff42af`。
- `deep_reviewer` r3 **PASS WITH CONDITIONS**：写门残余竞态的危害限于
  多出空目录；实验 Data 可丢弃；`act=mk` 不单独判成功。
- 审查不构成设备写入授权；本轮刷写 `vendor_boot_a` 与重启均已获用户
  当轮授权。

## 构成和前提

- 工作树为设备仓 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 加既有未提交
  修改；UniXNU 本地基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。
- retained v1 daily，不选 `--v1-reset`；`--mg-reset` 为既有独立选项，
  不是 Data reset。不选 reset 不表示内核删除了 reset 代码，V1-NODUR
  也不证明断电耐久。
- 上下各三个字符行边距、600 秒 `SBW`、`SGM/SGT/SGD`、`UCRT` 和
  MCM 周期采样；保留 SBTH、XP、RG 等既有诊断。`UCRT` 对完整有界扫描
  建立唯一匹配后再验证 metadata，再相对 held vnode 幂等创建目录；
  写阶段失败可能留下部分创建的目录。
- 主控转述 `deep_reviewer` **PASS WITH CONDITIONS**，允许构建。本轮
  实验 Data 可丢弃、无用户数据，可随时 reset 重建；这不证明扫描至
  mkdir 期间所有相关写者被排除。详细条件和代码边界见
  [UCRT 修复记录](nuwa-ucrt-container-fix-20261129.md)。

## 字段判读

- `SGM hit=n/34` 为 34 项路径中同一 Data mount 的 lookup 成功数；
  `miss` 列出失败项。`SGT ucrt=1/0/-` 分别表示路径可达、子路径
  ENOENT、根路径 ENOENT 而未查子路径；该快照发生在 UCRT 创建之前。
  `SGD tot=n[+] ext=n ...` 为有界枚举，`+` 表示部分结果，`err`
  是错误，非完整计数。
- `UCRT uuid=<8位> plist=<k>/<ext> act=<mk|ok|-> err=<errno>`：
  UUID 为首次匹配的目录前缀；`plist` 分子为完整读取的 UUID metadata
  数，分母还包括非 UUID 的名单外有效项。`+` 表示截断；`reverify`
  可为 errno 或 `mismatch`，出现时 `act=-` 且不请求 mkdir。
  **`act=mk` 只表示至少一步创建成功，不代表整树完整**；`ok` 表示
  目标目录树已存在。错误、截断及部分创建的具体边界见修复记录。
- `MCM <pid>:RUN` / `MCM NONE` 为既有周期进程遍历最近一次名称采样，
  名称截断可能碰撞；RUN 不证明 MCM 初始化或认领容器。`SBW` 的
  `CAND` 是候选对端，不证明因果；600 秒窗口及其他状态见
  [waitchain 记录](nuwa-waitchain-candidate-20261129.md)。

## 验收判据及停止条件

以下四条成功判据与四条停止条件照录自
[UCRT 修复记录](nuwa-ucrt-container-fix-20261129.md#验收判据及停止条件)：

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

上述原文中仅凭 `plist==ext` 不足以证明所有 UUID metadata 可读，须
独立完整枚举；600 秒判据须确认该偏移能被当前采样捕获。`act=mk`
单独不证明整树完成，`err=0` 也不证明 MCM 认领、激活或持久性。

若见 `DATA er>0`、MCM 异常或相关 daemon 新增权限错误，停用候选并
恢复实验 Data；仅换回旧内核不会撤销已建目录。panic、DATA 偏离预期、
`SBW error`、锁忙持续、drop 快速增长、画面停更或目标身份异常也停止
并记录。涉及设备写入的回退或恢复均须用户当轮授权。

## 构建和自检

- 阶段开始和长构建后只读查询上游 HEAD：设备仓均为
  `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，UniXNU 均为
  `47657585ad2b357de7d544e7bd94057d0cef6c13`；本地 pin 未改变。
- 新 build `out/nuwa-ucrt-candidate-20261129-build/`：
  `kernel.macho` 为 52,244,480 B，SHA-256
  `e9a011b9090569c674dac5f571bce866c3a0e04a9a959678da7d491070ff42af`。
  新包 `out/nuwa-ucrt-candidate-20261129-package/vendor_boot.img` 为
  100,663,296 B，SHA-256
  `af36410c17e8985f2077c40c911ce858de79fc50558418617f8c772c27bcd60b`。
  FAT SHA-256 `10ed3952e0b6555742de657055cea88e6235e81b2021de2d7a49ba5720897276`，
  空闲 10,984,960 B；CHMH SHA-384
  `9adfaafdde6b8a6cfc331a77ba5d70100df3cbd673a257f4be896e191a0c4e2e6c29ffd617ddd29784d3632db5db367a`。
  CHMH 是未认证实验绑定，认证仍 NOT REACHED。
- 显式传入本次 `waitchain-inputs.json` 的完整 derive exit 0；staged
  manifest SHA-256
  `f83c3ec0ffe7ab4d9431a6e5691805f9b05701031fd0a1ac7333f71541edcf34`。
  最终 `_task_set_uniqueid` provider 是本次 `waitchain-task.o`；
  `proc.p_comm` offset 1464、width 17，final anchor 和独立
  `_proc_best_name` 的偏移核对完成。JSON 通用 `status` 字段仍为
  `baseline-only`；这里使用的是显式 staged 检查，不把该字段改称 PASS。
- 本次 link map 中 `_uio_createwithbuffer` 位于
  `0xfffffff007711328`，provider `[562]` 为
  `bsd/DEVELOPMENT/kern_subr.o`，对象内为 private external；native、
  最终 kernel 和 `nuwa_data_mount_prepare` 的调用地址一致。
- 最终内核 `_nuwa_data_mount_prepare` 栈帧为 `96+3408=3504 B`，
  snapshot 已内联；4096 B plist 缓冲是 `__DATA,__bss` 中静态数组，
  **不占该栈帧**。另外实测编译结果中 `bsdinit_task=64 B`、
  `load_init_program=304 B`、`VNOP_READDIR=144 B`，
  `nuwa_ucrt_read_metadata=544 B`、`nuwa_ucrt_plist_match=128 B`、
  `nuwa_ucrt_mkdir=992 B`。默认栈为 16384 B；上述只是指定函数的
  静态帧大小，不是实测余量，不含更上游、间接 APFS 与其他下游调用。
  map SHA-256 `13dd16b16f1c4c3cd46bf969b8f91e32b18fcf560ca42e8595727cd3e2b0c448`；
  mount 对象 SHA-256
  `1bc89b6a9520438ddc8e37185e93011e31a3de47b126a57bfe32ac70dd983a80`。
- 对两个实际 outer 的 FAT 逐字节比较：参数 577→576 B，仅移除
  `nuwa-sb-stack=900`、末尾新增 `nuwa-waitchain=1`，其余字节顺序不变，
  两者均无 `sheng-data-reset`。仅 `kernel.macho`、重新绑定的
  `kernel.macho.adt` 与 `unixnu.toml` 内容变化，其余 FAT 文件和 outer
  首尾相同；本次 FAT 内核等于本次构建内核。
- kernel 标记计数：`SBW ` 10、`SGM ` 4、`SGT ` 2、`SGD ` 2、
  `MCM ` 2、`UCRT ` 7；无 `CFX ` 或容器 fixup 符号，mount 对象没有
  `_vnode_setattr` 引用。旧 baseline 含 fixup，因此不能说两个内核
  除边距与观测外相同。标记不证明实机输出。
- UCRT 普通及 ASan/UBSan、container-snapshot 普通及 dirent64
  ASan/UBSan、seed guard，以及 waitchain anchor/core/worker/hooks/
  task-id/package/renderer/XNU syntax 均 exit 0。
- post-event 合成及实际 renderer/linked kernel、SBTH、UFS、XR、
  crashcap、RG、retained v1 和 PIX 均 exit 0；retained fixture 中
  reset/CDB 为主机模拟，不是设备操作。
- outer `--audit-only` 与 `fsck.fat -vn` exit 0；后者为 9 files、
  107567/129022 clusters。Windows `git diff --check` 检查已跟踪 diff
  exit 0；两份 UCRT 未跟踪文档另作尾随空白检查，无异常。
- 构建、derive 和检查记录在 build 下的 `build.log`、
  `early-fixtures.log`、`remaining-fixtures.log`、`derive.log`、
  `ucrt-audit.log` 与 `linked-abi-stack.disasm`。

## 独立 verifier 复跑

以下为 WSL root，从本工作树运行；`$b`、`$pkg` 换成新的 `out/` 目录，
不得覆盖本次产物。附带 audit 脚本按 actual outer 回读，不以模板比较
替代 `3049bf97…` 基线比较。

```sh
set -e
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
o=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837
b=out/nuwa-ucrt-VERIFIER-build
pkg=out/nuwa-ucrt-VERIFIER-package
r=out/nuwa-cfx-r35l-copy-20261128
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
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain
$p -B out/nuwa-ucrt-candidate-20261129-build/audit-ucrt-candidate.py \
  --build "$b" --package "$pkg"
$p -B tests/test-nuwa-ucrt.py
CC=cc $p -B tests/test-nuwa-ucrt.py --sanitize
$p -B tests/test-nuwa-container-snapshot.py
$p -B tests/test-nuwa-seed-guard.py
for t in abi-anchor core hooks task-id package; do
  $p -B "tests/test-nuwa-waitchain-$t.py"
done
$p -B tests/test-nuwa-waitchain.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$b/fixture-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$b/BootProgress.c"
cc -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie \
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
  --out "$pkg" --v1-retained-template "$template" --post-event --waitchain --audit-only
fsck.fat -vn "$pkg/readback-fat.img"
sha256sum "$b/kernel.macho" "$pkg/vendor_boot.img"
```

Windows Git 工作树另运行 `git diff --check`；未跟踪文件不包含在该
命令的检查范围内。
