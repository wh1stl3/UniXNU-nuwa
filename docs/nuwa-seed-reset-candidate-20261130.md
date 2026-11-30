# nuwa 新 seed reset 候选 — 2026-11-30

状态：主机构建、打包及下述检查 **self-checked**；审查结论由主控转述，
独立 `verifier` 尚未完成，未提交。本轮仅授权一次刷写，**未授权重启与 reset
执行**；已单次刷写、未启动（device/self-checked）。

## 最终审查与本轮边界（主控转述）

- `deep_reviewer` **PASS WITH CONDITIONS**：接受身份重绑逻辑，旧身份
  anchor 在写入前拒绝；`--allow-reset-with-waitchain` 只削弱打包保护，
  不改变运行时存储门禁。
- 普通 `reviewer` **PASS WITH CONDITIONS**；接受以下 outer 与 kernel：
  - outer SHA-256 `ef71fb2c591571c84876c15c3c15cafcfcce3ea857384d7b569d88f62f21017e`；
  - kernel SHA-256 `db9243d4214b09f8e13319051b7b2b97f3a5cd1a8646a3c500a0ff0f53cd381f`。
- 新 seed SHA-256
  `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`
  逐字节嵌入；逻辑身份
  `a106b0ce026771e221f578125e104a4854c2cbcda7c1b8390f6e056a47c63743`
  → `c2c647260c864d12f4320b89396f44bcf4f399ddcfbdbebc0d6a4ce0e9c7471c`。
  CHMH SHA-384
  `ceac2f9132bc7ee1a9ea88b745009e11000552c80cd23005a736feeb3fa6c1e79a68543d23d9ea45e854236d064143df`
  → `6c8e1b78df0caf9a0263a4b0a3e68b1ba1e1ce2c589677a3443092e83dc0f4bffb62b43d4c445716c54e8df5033ec37a`。
- 审查不是设备授权；本轮用户仅授权刷写，不授权重启或 reset 执行。

## 本轮刷写（device/self-checked）

- 刷前 `fastboot devices` 枚举两台；逐一读取 `product`，唯一 nuwa 为
  授权目标，另一台为 enuma，未对另一台写入。设备序列号不入库。
- nuwa：`current-slot: a`、`slot-unbootable:a: no`、
  `max-download-size: 805306368`；各次 `getvar` exit 0。
- 刷前主机复核 outer 100,663,296 B，SHA-256
  `ef71fb2c591571c84876c15c3c15cafcfcce3ea857384d7b569d88f62f21017e`，
  小于设备报告的下载上限。
- 对 `vendor_boot_a` 单次刷写，fastboot 输出：

  ```text
  Sending 'vendor_boot_a' (98304 KB)                 OKAY [  2.272s]
  Writing 'vendor_boot_a'                            OKAY [  0.036s]
  Finished. Total time: 2.342s
  ```

  exit 0；刷后 `fastboot devices` 仍能枚举该目标。未发起任何重启，
  未执行 reset；仅证 bootloader 接受写入，未做设备侧镜像回读，
  无启动或运行时证据。

## 输入、身份与影响

- 输入 `D:/Code/PortingiOS/nuwa/out/session-seed-20261130/scratch-data-modified.img`，
  3,010,720 B，SHA-256
  `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`。
- 旧 `SHNGSEED2` 身份
  `a106b0ce026771e221f578125e104a4854c2cbcda7c1b8390f6e056a47c63743`；
  新身份
  `c2c647260c864d12f4320b89396f44bcf4f399ddcfbdbebc0d6a4ce0e9c7471c`。
  这是逻辑内容身份，不是编码文件 SHA-256。
- **reset 会清空当前 Data overlay 的逻辑视图**：在既有存储门禁通过时，
  reset 清空位图并重建新 seed 的 header；这不是逐字节安全擦除证明。
  `sheng-data-reset=1` 不会自动消失，每次使用该包启动都可能再次 reset。
  V1-NODUR 不证明断电耐久。

新包同时需要 reset 和 waitchain：首次 reset 后仍需 MADF/SBW 观察。
打包器默认仍禁止两者同时使用，只有明确传入
`--allow-reset-with-waitchain` 才放行；新 seed 另以
`--reset-seed` 显式指定，并核对文件 SHA 与逻辑身份。打包器还要求
retained kernel 含所选 seed 的 32 字节身份；这种字节存在检查不单独
证明内核控制流，实际绑定另由重绑源码、构建和旧/新 kernel 比较支撑。

## 旧 anchor 兼容边界

旧 disposable anchor 已在早前 reset 清零是本任务的输入假设，不是
本次设备回读事实；既有
`nuwa-v1-nodur-reset-slot-restored-reboot-20261128-observation.md`
记录该次 reset 执行结果未知。`RetainedPersist.inc` 在 `reset=false`
时先检查 v3 与 disposable marker：全零块没有 marker，因此不进入
`validSuperblockForSeed`，不因身份常量重绑而改变此判定。其他 GPT、
seed、reset-pending 等门禁仍须分别满足。

若旧身份的 disposable SB0 仍存在，新身份的 reset 不会将其视为合法
的新身份 anchor：`validSuperblockForSeed` 失败，拒绝清除；daily
路径则在 seed 校验前按 `legacy-disposable` 拒绝。不能把此候选当作
旧身份 anchor 的清理工具。

## 产物与 FAT

- 旧 daily outer：`1e10109e5ddd7a026087fda19165dfbd02f3d4e611954468c7eaedeaf2a58bbd`。
- 旧 CHMH SHA-384：
  `ceac2f9132bc7ee1a9ea88b745009e11000552c80cd23005a736feeb3fa6c1e79a68543d23d9ea45e854236d064143df`。
- 新 CHMH SHA-384：
  `6c8e1b78df0caf9a0263a4b0a3e68b1ba1e1ce2c589677a3443092e83dc0f4bffb62b43d4c445716c54e8df5033ec37a`。
- kernel `out/nuwa-seed-reset-20261130-build/kernel.macho`，52,260,864 B，SHA-256
  `db9243d4214b09f8e13319051b7b2b97f3a5cd1a8646a3c500a0ff0f53cd381f`；
  outer `out/nuwa-seed-reset-20261130-package/vendor_boot.img`，
  100,663,296 B，SHA-256
  `ef71fb2c591571c84876c15c3c15cafcfcce3ea857384d7b569d88f62f21017e`。
- FAT SHA-256 `51de135b57e60731618b95fb46419321a1afbda9571e25eaa58ca5e9dc2db92c`，
  空闲 10,702,336 B。相对旧 daily outer，FAT 文件仅
  `kernel.macho`、`kernel.macho.adt`、`scratch-data.img` 和
  `unixnu.toml` 改变；head/tail 不变。`scratch-data.img` 从旧编码
  SHA-256 `3c81135b384d8e090521205f2d69b3c197521e6d03c63682419d021bf0f24e5e`
  变为上述新 seed；逻辑盘 8,589,934,592 B、8 个 extent，
  raw SHA-256 `0559dca0a77864f8792f77d6c29b12bc9bffff78b67e749730d449bb001288a1`。
- 相对旧 daily 的全部启动参数只在末尾追加
  `sheng-data-reset=1`（576 → 595 B，包括空格、不含 NUL）。
  `disable-jobs=com.apple.iconservices.iconservicesagent` 未变，
  没有重新禁用 `mobileactivationd`；其余参数及顺序不变。
- CHMH 仍是未认证实验绑定，认证 **NOT REACHED**。参数、kernel、
  loader、trust 和 parent ADT 参与原有摘要；新 seed 本身不单独纳入
  该摘要，由文件 SHA、逻辑身份与内核常量另行核对。

## 主机检查

- 内核构建完成；使用该次 `--staged-inputs` 的 derive exit 0，
  `proc.p_comm` offset 1464、width 17。
- `_vm_map_read_user` 由 map `[186]` 的 `osfmk/DEVELOPMENT/vm_map.o`
  提供，地址 `0xfffffff0073717a8`；native 与最终 kernel 均无未解析
  符号，`_nuwa_sbu_map_read` 均直接分支到该地址。
- 最终 kernel 的 `_native_ufs_store_open` 将 `Disposable::Seed`
  符号 `0xfffffff007043da0` 与运行时
  `native_ram_block_seed_sha256` `0xfffffff007ad2174` 以
  32 字节 `_memcmp` 比较；反汇编检查见
  `out/nuwa-seed-reset-20261130-build/seed-binding.disasm`。
- 静态栈帧复用 UCRT 检查：`_nuwa_data_mount_prepare` 为
  `96+3408=3504 B`，`_bsdinit_task=64`、`_load_init_program=304`、
  `read_metadata=544`、`plist_match=128`、`mkdir=992`、
  `VNOP_READDIR=144` B；默认栈 16,384 B。4096 B UCRT plist 缓冲在
  `__DATA,__bss`；`_uio_createwithbuffer` map `[562]` 指向
  `bsd/DEVELOPMENT/kern_subr.o` 的 `0xfffffff007711328`。静态帧
  不是实测栈余量。
- 新旧 kernel 的诊断行格式集合逐字节相同；新 kernel 中
  `MADF=4 SBW=11 SBU=3 SBU0=1 SBU1=1 SBT=5 SBF=4 DSV=2 BK=6
  CLI=2 SGM=4 SGT=2 SGD=2 MCM=2 UCRT=7`。这不证明运行时显示、
  调度、生命周期或行预算不变。
- MADF、DSV、SBU、waitchain、PIX 和并发（含 ASan/UBSan）、
  scanout CLI、display census、container snapshot（含 ASan/UBSan）、
  UCRT（含 ASan/UBSan）、seed guard、post-event、SBTH、UFS、XR、
  crashcap、RG、Data persist、dualbank/disposable（ASan/UBSan）与
  retained v1 全部所列 host fixture exit 0。后者包括
  全零旧 anchor 的 reset→`reset=false` daily 重开及真实旧身份 SB0
  的 reset 拒绝，均为模拟，不是设备介质读数。
- 正反例检查：默认 reset+waitchain 拒绝，缺一参数的显式许可拒绝；
  用新 kernel 配旧 seed、旧 kernel 配新 seed 的实际打包调用均在
  创建输出前拒绝。基线与新 kernel 的身份字节计数分别是
  旧 1/新 0、旧 0/新 1。
- 实际 outer audit 与 `fsck.fat -vn` exit 0；FAT 9 files、
  108119/129022 clusters。`git diff --check` exit 0；未跟踪本文与
  `out/` 脚本的空白另行检查。
- 增加 kernel/seed 拒绝门后，用最终打包器另生成仅测试用
  `out/nuwa-seed-reset-20261130-repack-check/vendor_boot.img`
  （SHA-256 `ea369312afb7d7e5b6e006ceec763796a7697041a00f25af27d77b10e9aca166`）；
  outer audit 与 `fsck.fat -vn` exit 0。它和交付候选的 5 个 FAT
  文件内容与 outer 首尾逐字节相等，原始 FAT 仅 16 字节不同，均为
  四个短目录项的创建/修改时间字段；测试包不是审查交付对象。
- 首次审计在 `out/nuwa-seed-reset-20261130-audit.py:105` 因复用
  栈检查时漏传 `ROOT` 而停止；已修审计，未修改或重建上述内核与包。
  首轮及续跑主日志为 `out/nuwa-seed-reset-20261130-host.log`，
  补充的 Data persist、dualbank/disposable fixture 和最终门禁负例
  单独执行；机器审计为 `out/nuwa-seed-reset-20261130-build/baseline-audit.json`。
- `porting-record.py check --base origin/main` 自检 14 个 area；
  对该命令未覆盖的未提交修改另调用其 `check_changes`，覆盖相对
  `origin/main` 的 80 个已跟踪变更路径。WSL 的 Git 使用显式
  `GIT_DIR`/`GIT_WORK_TREE` 指向此 Windows worktree。
- 构建前后远端 HEAD 均为设备仓
  `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`、UniXNU
  `47657585ad2b357de7d544e7bd94057d0cef6c13`；本地 HEAD
  `667494f7b343370b81e2c59ec51ebc3e5b4a44a1` 加本次未提交改动，
  UniXNU 基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。

## 独立复跑

WSL root、此工作树内，使用不存在的新目录：

```sh
bash out/nuwa-seed-reset-20261130-host.sh \
  out/nuwa-seed-reset-VERIFIER-build \
  out/nuwa-seed-reset-VERIFIER-package \
  out/nuwa-seed-reset-VERIFIER-host.log
```

重跑记录检查（官方 `--base` 只比较到 HEAD，因此另覆盖未提交路径）：

```sh
p=/home/wh1stl3/.local/bin/python3.11
d=/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
base=/mnt/d/Code/PortingiOS/UniXNU
export GIT_DIR=/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.git/worktrees/worktree-container-owner-20261128
export GIT_WORK_TREE="$d"
"$p" -B "$base/scripts/porting-record.py" check --device "$d" --base origin/main
"$p" -B - <<'PY'
import os, runpy, subprocess, tomllib
from pathlib import Path
device = Path(os.environ["GIT_WORK_TREE"])
check = runpy.run_path("/mnt/d/Code/PortingiOS/UniXNU/scripts/porting-record.py")
old = tomllib.loads(subprocess.check_output(
    ["git", "-C", str(device), "show", "origin/main:porting.toml"], text=True))
new = tomllib.loads((device / "porting.toml").read_text())
paths = subprocess.check_output(
    ["git", "-C", str(device), "diff", "--name-only", "--no-renames", "origin/main"],
    text=True).splitlines()
check["check_changes"]({a["id"]: a for a in old["area"]},
                       {a["id"]: a for a in new["area"]}, paths)
print("working-tree change coverage:", len(paths), "paths")
PY
```

Windows Git 再运行 `git diff --check`。重打包可能因 FAT 短目录项时间
改变 outer hash，不以语义相同的测试包替代指定 hash 的候选。

## 预期与停止条件

预期：`mobileactivationd` 不再崩在 `+0x1bf3bc`，或崩点前移/后移；
MADF 为采样而非崩溃点的直接证明。出现 panic、`DATA` 偏离既有
`st=2 why=ok` 预期，或连续两次 reset 后仍同点崩溃即停止并记录；
该预期与停止条件不构成重启、reset 或连续启动授权。
