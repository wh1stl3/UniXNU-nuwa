# nuwa SystemGroup 只读快照 — 2026-11-29

**历史版本提示：**本文描述加入 UCRT 定向 mkdir 之前的快照；当前工作树
的挂载后行为和周期 MCM 采样见
[`nuwa-ucrt-container-fix-20261129.md`](nuwa-ucrt-container-fix-20261129.md)。
下文的“不创建”和“一次 MCM 样本”不适用于该工作树。

状态：源码和主机 fixture **self-checked**；未构建内核或镜像、未访问设备，
未独立 verifier、待 `deep_reviewer`。这是本次新实现，不恢复已撤回的 CFX
或三目录属主修改，也不修改 seed、挂载策略或其他进程。

## 采样时机与只读边界

- Data 的设备、APFS 类型及读写方向验证成功后，`/private/var` vnode 仍被
  持有时，执行一次 SGM、SGT、SGD。它们发生在 initproc exec **之前**；
  内存结果完成后发布，后续绘制只读缓存，不再次访问 VFS。验证失败或
  采样尚未完成时无行。一次性 claim 防止重复采样；已有 first-mount
  latch 的多次 mount 语义未因此改变。
- MCM 在 Data 快照发布后的第一次现有 SB `proc_iterate` 中单次采样并
  缓存，不另建遍历或锁。为找到 MCM，该次遍历在找到 SB 后可能继续；
  后续 SB 遍历保持原先遇到 SB 即结束。采样可能早于 MCM 启动。
- 四项新增代码只请求 lookup、getattr 和目录 readdir；没有 open、创建、
  setattr 或写操作。已有 Data mount、watchdog 策略、文件系统和存储
  实现不属于这项只读声明；不据此断言介质零写入、持久化或断电耐久。
- 本次仅在 opt-in `--waitchain` live banner 接线；无 CFX，也没有把行
  加入 panic-safe band。屏幕可见性和目标 APFS 对无 open 的
  `VNOP_READDIR` 接受情况尚未实机验证。

## SGM / SGT

`SGM hit=32/34` 中的 hit 是最终 vnode lookup 成功且仍属于 Data mount，
不证明目标是目录；下面一行例如 `miss a=2 c=13` 给失败项标识和 errno。
依位序最多展示 4 个失败，其余用 `+n`；无失败为 `miss -`。跨 mount
由探针记 `EXDEV`，不是底层 lookup errno。34 项逐项缓存 lookup errno；
成功项另缓存 `va_uid:va_gid/va_mode` 和独立的 getattr errno。
控制台每项记 `SGM <id> u=<uid>:<gid>/<mode>`、
`SGM <id> attr_err=<errno>` 或 `SGM <id> err=<errno>`；属性未返回不会
冒充 `0:0/0000`。逐项属性不占屏幕行。

`SGT ucrt=1` 为 mobileactivationd 根存在且 `Library/ucrt` lookup 成功；
`0` 为子路径 ENOENT；`-` 为根的 lookup 返回 ENOENT、未查子路径。
其他 lookup 错误使用 `SGT err=<errno>`，不伪装成不存在。查找结果是
路径可达性而非内容正确性。

ID 为 0–9、a–x，严格对应以下 0 基位序；路径前缀为
`/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.`：

| 位 | ID | 后缀 | 位 | ID | 后缀 |
|---:|:--:|---|---:|:--:|---|
| 0 | 0 | AssetCacheServices.diskCache | 17 | h | lsd.iconscache |
| 1 | 1 | DeviceActivity | 18 | i | lskdrl |
| 2 | 2 | ReportMemoryException | 19 | j | media.books.managed |
| 3 | 3 | WiFiAssist | 20 | k | media.shared.books |
| 4 | 4 | appstored | 21 | l | mobile.installationhelperlogs |
| 5 | 5 | bluetooth | 22 | m | mobileactivationd |
| 6 | 6 | cfpreferences.managed | 23 | n | mobilegestaltcache |
| 7 | 7 | configurationprofiles | 24 | o | mobilestorageproxy |
| 8 | 8 | coreanalytics | 25 | p | nearbyd.datastore |
| 9 | 9 | dt.previews | 26 | q | nsurlstoragedresources |
| 10 | a | geod | 27 | r | ondemandresources |
| 11 | b | icloud.findmydevice.managed | 28 | s | osanalytics |
| 12 | c | icloud.ifccd | 29 | t | pisco.suinfo |
| 13 | d | icloud.searchpartyd.sharedsettings | 30 | u | powerlog |
| 14 | e | installcoordinationd | 31 | v | regulatory_images |
| 15 | f | logd_helper.FTABHarvest | 32 | w | sharedpclogging |
| 16 | g | lsd | 33 | x | userimagecache |

## SGD

示例 `SGD tot=34 ext=1 u=0:0/0755 ex=other-name`：

- 从已验证 Data 根 vnode 出发，逐分量 lookup `containers`、`Shared`、
  `SystemGroup`，每步不跟随末尾符号链接，检查 `vnode_vtype == VDIR` 和
  vnode 所属 mount；普通文件或 FIFO 返回 `ENOTDIR`，不调用 readdir。
  遇另一 mount 返回 `EXDEV`，不读取被覆盖的底层目录。
- `tot` 为所处理记录中子目录数，`ext` 为 34 项名单外的所有有效条目
  数（不限类型）；不计 `.`、`..` 和 inode 0。`ex` 为第一个名单外条目
  名字的前 12 字符，空格和不可打印字符替换为 `?`；没有则为 `-`。
  `u` 是父目录获取的 UID、GID、八进制 mode。`DT_UNKNOWN` 使用同父
  no-follow lookup 判断类型并立即 put；枚举不是原子快照。
- 一个枚举使用固定 2048 字节数据缓冲及栈上 UIO，可以分多次
  `VNOP_READDIR`。每个 dirent 检查头、步长、4 字节对齐、边界、
  名长、末尾 NUL、嵌入 NUL 及 `/`；字段用 memcpy 读取以避免
  64 位字段非对齐。最多处理 128 个原始记录，**包含** `.`、`..` 和
  inode 0。达到上限且缓冲仍有记录或 filesystem 未报 EOF 时
  `tot=<n>+`；tot、ext、ex 均是部分结果。恰好 128 且已到 EOF 无 `+`。
- lookup、类型、mount、getattr/属性不支持、UIO、readdir、异常 dirent
  或非 EOF 无进展均输出 `SGD err=<errno>`，不将部分值当完整计数；
  ENOENT 不等于空目录。所有成功取得的 vnode 都有对应 `vnode_put`；
  根 vnode 由调用者持有和释放。条目数有界不代表 VFS 墙钟时间有界。

## MCM / 行优先级

`MCM <pid>:RUN`、其他已有 `p_stat` 名称或 `MCM NONE` 是单次进程
样本，不证明服务初始化。匹配 `p_comm` 的 16 字节 `containermanager`，
可能与其他长名字碰撞；`NONE` 不表示其之后未启动。

有空间时 live banner 先排 D1–D3、RG、SBW、SGM 的两行、SGT、SGD、
MCM，再排 XP 及其他原有行；所有缓存行均限制在 `BP_COLS` 缓冲内。
SBW 优先于容器行。SGD 被预算挤掉时标题显示 `SGD-`；SBW 也截断时
宽度允许则显示 `SBW trunc SGD-`。列宽不足以同时显示两者时保留
`SBW trunc`；无可绘制行或面板更窄时不能保证物理标记可见。

## 这些快照能回答什么 / 不能回答什么

能回答：挂载验证之后、initproc 之前，这 34 路径的 lookup/属性结果，
mobileactivationd 的 ucrt 路径是否可达，以及父目录有界样本；第一次
可采样的既有进程遍历中是否匹配到 MCM 名称。

不能回答：MCM 后续是否启动、认领或删除容器；实际 plist/ACL/内容或
注册是否正确；启动后路径是否改变；文件级持久化、断电耐久、认证、
显示验收或持久交互是否达成。MCM 与文件系统三项也不是同一原子时刻。

## 复用来源及复跑

- VFS 接口契约参考 Apple `xnu-8796.141.3` 本地源码
  `1b191cb58250d0705d8a51287127505aa4bc0789`，APSL-2.0：
  `bsd/sys/{vnode.h,vnode_if.h,uio_internal.h,dirent.h}` 和
  `bsd/vfs/vfs_subr.c`。没有复用其删除/打开流程。
- 34 名单来源于本仓
  [`nuwa-systemgroup-seed-20261122.md`](nuwa-systemgroup-seed-20261122.md)，
  不是 MCM 格式合同；设备仓基线 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，
  BSD-2-Clause-Patent。
- 阶段只读查询：设备仓 `origin/HEAD=535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，
  UniXNU `origin/HEAD=fdf81eaa832ce5c850d3c53c698407aa722a4653`；未更改
  本地 pin。既有 r35l `link.filelist` 中 `kern_subr.o` 的
  `_uio_createwithbuffer` 为 Mach-O private external；这不是新内核链接验证。
- WSL root，工作目录为本工作树，`p=/home/wh1stl3/.local/bin/python3.11`、
  `r=out/nuwa-cfx-r35l-copy-20261128`、
  `t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode`：

```sh
$p -B tests/test-nuwa-container-snapshot.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$t/nuwa-container-snapshot-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$t/nuwa-container-snapshot-renderer.c"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$t/nuwa-container-snapshot-renderer.c" --build-dir "$r" --r35-dir "$r"
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r"
$p -B tests/test-nuwa-sb-threads.py
$p -B tests/test-nuwa-ufs-neon.py
$p -B scripts/test-handoff-xr.py
for f in tests/test-nuwa-waitchain-core.py tests/test-nuwa-waitchain.py tests/test-nuwa-waitchain-hooks.py tests/test-nuwa-waitchain-task-id.py tests/test-nuwa-waitchain-package.py; do "$p" -B "$f" || exit $?; done
```

Windows Git 工作树运行 `git diff --check`；在 UniXNU 目录的 WSL root
环境核对记录（WSL Git 需要显式工作树路径）：

```sh
export GIT_DIR=/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.git/worktrees/worktree-container-owner-20261128
export GIT_WORK_TREE=/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
$p -B scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main
$p -B - <<'PY'
import runpy, subprocess, tomllib
from pathlib import Path
d = Path("../nuwa/worktree-container-owner-20261128")
m = runpy.run_path("scripts/porting-record.py")
old = tomllib.loads(subprocess.check_output(
    ["git", "-C", str(d), "show", "origin/main:porting.toml"], text=True))
new = tomllib.loads((d / "porting.toml").read_text())
paths = [s[3:] for s in subprocess.check_output(
    ["git", "-C", str(d), "status", "--porcelain=v1", "-uall"], text=True).splitlines()]
assert (d / ".cache").is_symlink()
paths = [s for s in paths if s != ".cache"]  # Windows-ignored junction
m["check_changes"]({a["id"]: a for a in old["area"]},
                   {a["id"]: a for a in new["area"]}, paths)
print("working-tree area check:", len(paths), "paths")
PY
```

最终需 `deep_reviewer` 复核 vnode/mount 和 UIO 生命周期、无 open 的
APFS readdir 合同、dirent 验证、一次性发布和延长的 SB 遍历、
跨线程可见性及时序。最终构建/测试还需独立 verifier 复跑；当前不构建、
不提交、不上机。
