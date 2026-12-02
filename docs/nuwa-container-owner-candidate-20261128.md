# nuwa container-owner daily 候选 — 2026-11-28

**2026-11-29 撤回：**容器诊断已从工作树移除，不上机。下文是历史方案及
当时记录，不代表当前源码或本轮设备授权；保留的边距改动未构建、未上机。

2026-11-29 后续本候选施工树已并入诊断页上下各三行边距（只内缩、不新增清屏）；尚未重建，以下历史 outer 及审查不覆盖此改动。

状态：主机构建 **self-checked**；独立 verifier 尚未完成。以下审查结论由
主控转述，审查日期为 2026-11-29：

- 普通 `reviewer`：**PASS WITH CONDITIONS**，接受 outer
  `3049bf97d49b98b89a1fd533c58e81b627728ecf3cee5aa2c1b666e1344dabdb`
  与 kernel
  `55b56483c3ffea791c858bc3beb0239ce5524983e33b52883a47be5abf6a6854`；
  确认改动范围仅 4 个跟踪文件 + 4 个新文件，无 seed、边距、旧包装器
  改动或 `Data/System` 扫描；FAT 启动参数与 A 逐字节相同，无
  `sheng-data-reset`，不会写 LBA `57393401`。
- `deep_reviewer`：**PASS WITH CONDITIONS**，仅针对三目录最小 fixup，
  已闭合上轮 FAIL 的 `vnode_open(FREAD)`/FIFO 阻塞路径；剩余风险为
  非原子读改写、`ctime` 更新、MAC 授权与通知顺序。

审查不构成设备写入授权；本次刷写由用户当轮授权。

## 构成与 A 包的差异

基座为 detached `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`
及其现有未提交的三组根属主 fixup；不应用 stash 中的边距改动，不修改
seed。A 包 `vendor_boot.img` 的本地 SHA-256 实测为
`86624e665e904b66583e35ae9a335e8c023b561ce8423a8f23b6e11a8c386c10`；
A kernel 实测为
`3fda852321b78508ba4d3d9c2014601e2c8e2a585e127d407ddd0bb67b45222d`。
A 的构建命令和原始参数见 [A 包记录](nuwa-probe-merge-20261128.md)。
本轮从 A outer 提取的 FAT 与 `readback-fat.img` 逐字节相同，
SHA-256 为 `143fec42bd9fb502df3980a5592e350721dc40fe11d663c93ba0f8793f30ee22`；
FAT 内 `xnu` 参数为 577 字节，不含 `sheng-data-reset` 或
`nuwa-container-fixup`。

沿用 A 的 `--r35-dir`、`--r35l-dir`、`--data-candidate-gpt` 对应输入和
`--sb-threads --crashcap --pixsig --data-persist-diag --data-v1-retained
--post-event --cpu-only --no-software-vsync --candidate --mg-reset
--hid-standin`；RG 和 XP 仍走 A 的既有构建路径。打包为 daily，不传
`--v1-reset`。从两个实际 outer 的 FAT 回读，`unixnu.toml` 和 577 字节
参数与 A **逐字节相同**，不含 `sheng-data-reset` 或
`nuwa-container-fixup`；fixup 默认开启。

与 A 的 FAT 五个文件逐一比较，只有 `kernel.macho` 和含重绑 CHMH 的
`kernel.macho.adt` 内容不同；seed 和 trust 内容未变，outer header/tail
也未变。生成的 `BootProgress.c` 相比 A 恰有四处 CFX 声明/显示/优先级
增量，无边距变更；RG display 源码相同。`NativeRamBlock.o`、
`NativeUfs.o`、`nuwa_systemos.o` 和 `kern_exit.o` 的非 debug 节内容及
relocation 与 A 相同。对象整文件哈希因构建路径等因素不同；该检查不
宣称整个新内核与 A 在所有其他字节或运行行为上等同。

与 A 的预期运行行为增量仅为三个 SystemGroup 根的属主 fixup 和 CFX
诊断行：验证 Data 挂载后，对报告为 `0:0` 的目录尝试设置 `501:501`，
并读取后态；其他属主保留。它会持久修改文件系统属主，可能导致底层
存储写入，不是无写实验。已有 reset 代码仍可能存在于内核中，不传参数
不等于内核不包含该代码或介质耐久已证明。完整保护和限制见
[fixup 记录](nuwa-container-owner-20261128.md)。

## CFX 字段与止损

`CFX a=<状态> b=<状态> c=<状态> err=<首个 errno>` 中，`a/b/c` 分别
对应 `systemgroup.com.apple.mobileactivationd`、`systemgroup.com.apple.pisco.suinfo`
和 `systemgroup.com.apple.regulatory_images` 的根目录。

- `W`：setter 成功，立即回读为 `501:501` 且 mode 未变；不证明断电耐久。
- `K`：初始 UID 或 GID 非零，未修改；记录各项实际 UID/GID 和 mode。
- `O`：观察到 `0:0`，但开关关闭或挂载只读，未修改。
- `S`：观察到 `0:0`，因先前不安全后态已抑制后续写入。
- `E`：操作出错；`E?` 表示 setter 已尝试但后态读取失败或不受支持。
  `err` 仅为本轮首个 errno。出现 `E` 且后态未知（包括 `E?`）立即停止，
  不再次上机；已知后态的 `E` 也不是成功，须记录控制台的阶段、错误和
  回读。`S`、混合或异常后态、mode 变化、挂载保护失败、APFS 错误、
  panic 或异常 Data window/overlay 也须停止并调查。
- 同一 `brk` 在本轮后仍复发，则“本轮属主修复能消除此崩溃”的假设不成立。

## 输入、产物和检查

本次阶段开始时未核对上游 HEAD：UniXNU `git ls-remote origin HEAD
refs/heads/main` 返回 `schannel: failed to receive handshake, SSL/TLS
connection failed`；按本轮指令不重试联网。构建全程基于本地设备仓 pin
`535fed8620fd7e9d395ed16d51bd70a3492a4c8a`、工作树未提交的 fixup 和
UniXNU 本地基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。

优先创建的两个 R35/R35L 目录联接被 WSL `Path.resolve()` 解析到本工作树
之外，因而不满足构建脚本的路径门禁；按主控后续授权改为复制到
`out/nuwa-cfx-r35-copy-20261128` 和 `out/nuwa-cfx-r35l-copy-20261128`。
分别为 115/104 个文件，构建前后逐文件 SHA-256 均与旧工作树输入相同。
GPT、loader、stock、原模板镜像复制到 `out/nuwa-cfx-inputs-20261128/`；
`.cache` 为指向该本地输入目录的联接。存储来源、审计器、ADT、打包配置
和 RG 基线通过本地 `out/` 下联接只读引用旧工作树。原输入未修改；没有
下载、设备命令、提交或 push。

| 项目 | 结果 |
|---|---|
| kernel | `out/nuwa-container-owner-candidate-20261128-build/kernel.macho`，52,224,000 B |
| kernel SHA-256 | `55b56483c3ffea791c858bc3beb0239ce5524983e33b52883a47be5abf6a6854` |
| outer | `out/nuwa-container-owner-candidate-20261128-package/vendor_boot.img`，100,663,296 B |
| outer SHA-256 | `3049bf97d49b98b89a1fd533c58e81b627728ecf3cee5aa2c1b666e1344dabdb` |
| FAT SHA-256 / 空闲 | `fab17718502f065e8d25032fd251b2d8224920271a35e36df6d8f495ca273066` / 11,005,440 B |
| CHMH SHA-384 | `e4cda6a8d109489a8386dabd61bb4e9d42ae7451b0f9f93704237e102e297a7e97b3651bbe28a7629737c4fc3e029920` |

最初要求最终内核字节级不含 `Data/System` 与 A 包基线冲突；主控随后
将验收调整为 fixup 目标对象不含该字符串、最终内核出现次数与 A 相同。
实际 A kernel 含 5 处 `Data/System`，偏移分别为
`0x128527b`、`0x12852bb`、`0x1285393`、`0x1287fe3`、`0x129b3cb`；
A 的 `prelink.macho` 同样含 5 处，A 的 `native.macho` 为 0 处。固定
donor `kernelcache.decompressed`（SHA-256
`2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`）
也含 5 处；A 中各命中位置前 32 字节至后 64 字节的 96 字节上下文均
能在 donor 中找到。新 kernel 同为 5 处，五处 96 字节上下文的多重集合
与 A 相同。最终 kernel 中 `nuwa-container-fixup-system` 为 0，`_vnode_setattr`
字符串为 3，CFX 格式串为 1；`llvm-nm` 还显示 `_vnode_setattr` 和
`_nuwa_container_fixup_row`。实际 `nuwa_data_mount.o` 中 `Data/System`
和 `nuwa-container-fixup-system` 各为 0，CFX 格式串为 1，
`_vnode_setattr` 为未定义引用且 `_nuwa_container_fixup_row` 为定义。
这些静态检查不证明运行时执行或 APFS 后态。

以下均为主机 **self-checked**，不是独立 verifier 或设备验证：

- `tests/test-nuwa-container-owner.py --xnu-syntax-only --xnu-default-object`：
  fixture、集成路径和三种 ARM64 XNU syntax-only 配置 exit 0；每种
  syntax-only 配置有 10 条 warning；默认临时对象含 fixup 行及
  `vnode_setattr` 引用。
- `tests/test-nuwa-sb-threads.py`（含实际链接检查）、
  `scripts/test-handoff-xr.py`、`scripts/test-nuwa-postevent.py --source-only`
  及对本次 renderer/kernel 的链接反汇编检查均 exit 0。
- `tests/test-nuwa-retire-generation.py --normal-build`、`tests/test-nuwa-v1-retained.py`、
  `tests/test-nuwa-ufs-neon.py`、`tests/test-nuwa-crashcap.py` 和
  `tests/test-nuwa-pixsig.py` exit 0；retained 测试里的 reset/CDB 是主机
  模型，不是设备操作。RG 测试首次因缺 baseline 路径失败，补本地联接后重跑 exit 0。
- `package-nuwa-crashcap.py --audit-only` exit 0；其 `changed_files` 是相对
  原模板而非 A。`fsck.fat -vn` exit 0，9 files、107527/129022 clusters。
- WSL 直接运行 `git diff --check` 因 worktree `.git` 中的 Windows 路径
  返回 128；指定下方 `GIT_DIR`/`GIT_WORK_TREE` 后 exit 0。Windows Git
  及未跟踪文件空白检查也 exit 0。

复跑命令（WSL root，工作目录为本仓；重建时须为 `$b`、`$pkg` 选择新目录）：

```sh
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
cpo=/root/nuwa-pmap-ret-native-20261111/nuwa/ios-16.7.16-20H392/nuwa_pmap_ret/tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPMGR.cpo.json
b=out/nuwa-container-owner-candidate-20261128-build
pkg=out/nuwa-container-owner-candidate-20261128-package
template=out/nuwa-cfx-inputs-20261128/ufs-neon-vendor_boot.img
renderer=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode/nuwa-container-owner-candidate-20261128-postevent.c
$p -B scripts/build-nuwa-display-native.py --base "$base" --cpo "$cpo" \
  --linker-dir /opt/unixnu-linux/CommandLineTools/usr/bin \
  --r35-dir out/nuwa-cfx-r35-copy-20261128 \
  --r35l-dir out/nuwa-cfx-r35l-copy-20261128 \
  --cpu-only --no-software-vsync --candidate --mg-reset --hid-standin \
  --crashcap --pixsig --data-persist-diag \
  --data-candidate-gpt out/nuwa-cfx-inputs-20261128/gpt-sda.bin \
  --data-v1-retained --post-event --sb-threads --out "$b"
$p -B tests/test-nuwa-container-owner.py --xnu-syntax-only --xnu-default-object --write-renderer "$renderer"
$p -B tests/test-nuwa-sb-threads.py --build "$b" --normal-build
$p -B tests/test-nuwa-retire-generation.py --build "$b" --normal-build
$p -B tests/test-nuwa-v1-retained.py "$base" "$b"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$renderer"
$p -B scripts/test-nuwa-postevent.py --renderer "$b/BootProgress.c" --kernel "$b/native-with-stabs.macho"
$p -B scripts/test-handoff-xr.py
$p -B tests/test-nuwa-ufs-neon.py "$b"
$p -B tests/test-nuwa-crashcap.py "$b/kernel.macho"
$p -B tests/test-nuwa-pixsig.py
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event
$p -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template "$template" --post-event --audit-only
fsck.fat -vn "$pkg/readback-fat.img"
A=../worktree-ufs-owner-api-20261126/out/nuwa-probe-merge-20261128-package
$p -B - "$A" "$pkg" "$b" <<'PY'
from hashlib import sha256
from pathlib import Path
import runpy, sys, tomllib
A, P, B = map(Path, sys.argv[1:])
m = runpy.run_path("scripts/package-nuwa-crashcap.py", run_name="fat_compare")
parser = Path("out/nuwa-stack900-20261125-package/audit2.py")
src = parser.read_bytes()
assert sha256(src).hexdigest() == "9c482847481bfd9d2794bf469f8dfac9f99cf988286e893488360fdb4c85e582"
ns = {"__file__": str(parser)}
exec(compile(src.split(b"def main():", 1)[0], str(parser), "exec"), ns)
outer_a, outer_p = (d.joinpath("vendor_boot.img").read_bytes() for d in (A, P))
assert sha256(outer_a).hexdigest() == "86624e665e904b66583e35ae9a335e8c023b561ce8423a8f23b6e11a8c386c10"
ha, fat_a, ta = m["regions"](outer_a)
hp, fat_p, tp = m["regions"](outer_p)
assert (ha, ta) == (hp, tp)
assert fat_a == (A / "readback-fat.img").read_bytes()
assert fat_p == (P / "readback-fat.img").read_bytes()
fa, fp = (m["files"](ns["FAT32"](f)) for f in (fat_a, fat_p))
assert fa.keys() == fp.keys()
assert {k for k in fa if fa[k] != fp[k]} == {m["KERNEL"], m["ADT"]}
assert fa[m["CONFIG"]] == fp[m["CONFIG"]]
entry, = (e for e in tomllib.loads(fp[m["CONFIG"]].decode())["entry"] if e["id"] == "xnu")
args = entry["args"].encode()
assert len(args) == 577
assert not {t.split(b"=", 1)[0] for t in args.split()} & {b"sheng-data-reset", b"nuwa-container-fixup"}
assert fa[m["SCRATCH"]] == fp[m["SCRATCH"]] and fa[m["TRUST"]] == fp[m["TRUST"]]
assert fp[m["KERNEL"]] == (B / "kernel.macho").read_bytes()
obj, new, old = (B / "nuwa_data_mount.o").read_bytes(), fp[m["KERNEL"]], fa[m["KERNEL"]]
assert obj.count(b"Data/System") == obj.count(b"nuwa-container-fixup-system") == 0
assert new.count(b"nuwa-container-fixup-system") == 0
assert old.count(b"Data/System") == new.count(b"Data/System") == 5
assert b"_vnode_setattr" in new and b"CFX a=%c%s" in new
print("FAT args identical; only kernel/ADT differ; Data/System A/new=5/5; fixup object=0")
PY
env GIT_DIR=/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.git/worktrees/worktree-container-owner-20261128 \
  GIT_WORK_TREE=/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128 git diff --check
```

最终 diff、outer hash 与 fixup 的审查结果和条件见顶部状态；独立
verifier 尚未完成。
