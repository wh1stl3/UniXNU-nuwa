# nuwa 同 seed daily 伴生包 — 2026-11-30

状态：仅主机 **self-checked**，未刷写、未提交；最终 outer 与打包器改动
待主控安排审查，独立 `verifier` 尚未复跑。

## 用途与边界

本包用于 reset 包**确实完成 reset 之后**替换 reset 包，避免 reset
参数使每次启动再次重置 Data。当前没有本包的设备执行证据，也不把
reset 包刷入等同于 reset 已执行。替换、重启与任何其他设备操作都须
另有当轮授权。V1-NODUR 不证明断电耐久，认证 **NOT REACHED**。

daily 必须与已成功执行的 reset 包使用**同一逻辑 seed 身份**，否则
daily 不会恢复该 seed 创建的外层 overlay，不能预期 `st=2`。区别：

- daily 内核固定身份与加载的 seed 不匹配时，存储窗口拒绝打开；
- 若内核与加载的 seed 匹配、但介质上的 v1 header 属于另一 seed，
  host fixture 中 header 被保留、overlay 不激活，`st=7`，不是 `st=2`。
  此时 `why=ok` 只说明窗口检查的结果，不能单独证明 overlay 已恢复。
- `st=2` 是可读写已恢复的预期状态；是否达到该状态须按实机证据
  判断。reset 的其他门禁、pending marker 和 legacy anchor 约束也仍在。

以上拒绝/保留行为来自 `tests/test-nuwa-v1-retained.cpp` 的模拟案例，
不是设备介质回读或运行时结论。

## 产物与 reset 比较

| 项目 | 数值 |
| --- | --- |
| reset outer | `out/nuwa-seed-reset-20261130-package/vendor_boot.img`，SHA-256 `ef71fb2c591571c84876c15c3c15cafcfcce3ea857384d7b569d88f62f21017e` |
| daily outer | `out/nuwa-seed-daily-companion-20261130-package/vendor_boot.img`，100,663,296 B，SHA-256 `3cf1dca42e4fc7f055532d5a14521cf3cb8c1858102e5f8bf2f83ffc5637716e` |
| 复用内核 | `out/nuwa-seed-daily-companion-20261130-checks/kernel.macho`，52,260,864 B，SHA-256 `db9243d4214b09f8e13319051b7b2b97f3a5cd1a8646a3c500a0ff0f53cd381f`；与 reset 包内核逐字节相同 |
| 共同 seed | `D:/Code/PortingiOS/nuwa/out/session-seed-20261130/scratch-data-modified.img`，3,010,720 B，SHA-256 `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b` |
| 共同逻辑身份 | `c2c647260c864d12f4320b89396f44bcf4f399ddcfbdbebc0d6a4ce0e9c7471c`；与编码文件 SHA-256 不同 |
| daily FAT | SHA-256 `9420a0b13c5775b381d4dc86013fc294c9070ae2ed29dfe8c595df4fd4906229`，空闲 10,702,336 B |

对两个实际 outer 回读并遍历 FAT：文件集合相同，文件内容仅
`EFI/UniXNU/unixnu.toml` 和 `EFI/UniXNU/Payloads/kernel.macho.adt`
不同；内核、seed、trust 和其他文件、outer 首尾逐字节相同。
`unixnu.toml` 相对 reset 唯一变化为启动参数末尾去掉
` sheng-data-reset=1`：595 → 576 B，不含 NUL，其余参数和顺序
逐字节相同。`nuwa-mg-reset=1` 是另一既有参数，保持不变。
这里比较的是文件内容；重打包的 FAT 目录项时间等元数据不保证相同。
打包选项沿用 reset 的 `--v1-retained-template`、`--post-event`、
`--waitchain` 和 `--reset-seed`，仅不传 `--v1-reset` 与
`--allow-reset-with-waitchain`。

CHMH 用实际 kernel、loader、trust、参数及 parent ADT 重新计算；两个
ADT 的唯一变化为 `/chosen/boot-manifest-hash` 的 48 字节，其他 ADT
属性相等：

- reset CHMH SHA-384：
  `6c8e1b78df0caf9a0263a4b0a3e68b1ba1e1ce2c589677a3443092e83dc0f4bffb62b43d4c445716c54e8df5033ec37a`
- daily CHMH SHA-384：
  `611d42b010b5da718d708d70312b33a36235e582396d9925ac681c40b1270efe639067270695345ca3828bd0d5d5c1a0`

CHMH 仍是未认证实验绑定；seed 本身不单独纳入该摘要。实际 daily FAT
seed 与输入及 reset FAT seed 逐字节相等；解码为 8 GiB、8 extent，
逻辑 raw SHA-256
`0559dca0a77864f8792f77d6c29b12bc9bffff78b67e749730d449bb001288a1`。
新身份 32 字节在内核中出现 1 次，旧身份出现 0 次；链接检查还确认
`_native_ufs_store_open` 比较该常量与运行时 seed 身份，长度 32 B。

诊断同 reset：`MADF/SBU/SBW/SBT/SBF/DSV/BK/CLI/SGM/SGT/SGD/MCM/UCRT`
及 margin 3。两包是相同内核；字符串存在和静态 margin 配置不证明
运行时画面、生命周期或实际显示行预算。

## 主机检查

- 使用 reset 已构建内核和它的原始 `--staged-inputs` 完整重跑 derive：
  exit 0，`proc.p_comm` offset 1464、width 17；没有重编内核。
- `_vm_map_read_user` map `[186]` 来源为
  `osfmk/DEVELOPMENT/vm_map.o`，地址 `0xfffffff0073717a8`；native
  与最终 kernel 无未解析符号，SBU 直接分支至该地址。`llvm-objdump`
  对一并列出的 SBU 数据符号给出不影响检查的反汇编警告。
- 栈帧和 `_uio_createwithbuffer` 绑定断言 self-checked：
  `_nuwa_data_mount_prepare` 静态帧 `96+3408=3504 B`，
  `_bsdinit_task=64`、`_load_init_program=304`、`read_metadata=544`、
  `plist_match=128`、`mkdir=992`、`VNOP_READDIR=144` B；
  不是实测栈余量。
- MADF、DSV、SBU、waitchain、PIX 及并发、scanout CLI、display
  census、container snapshot、UCRT、seed guard、Data persist、
  dualbank/disposable、post-event、SBTH、UFS、XR、crashcap、RG 与
  retained v1 的脚本中全部 host fixture exit 0，包含对应 ASan/UBSan
  检查。reset 后同介质 daily reopen、外来 header 保留以及 seed
  不匹配拒绝均为 host 模拟。
- 改动的 packager 保留 seed 文件 SHA/逻辑身份与内核身份门禁；默认
  reset+waitchain 拒绝及许可参数门禁不变。新增的 daily 选项通过
  实际打包；新内核/旧 seed、旧内核/新 seed 两个负例在创建输出前
  拒绝。
- packager `--audit-only`、`fsck.fat -vn` exit 0；9 files、
  108119/129022 clusters。`git diff --check` exit 0；本文及忽略的
  脚本另检查空白。
- `porting-record.py check --base origin/main` 自检 14 个 area；
  对未提交修改另执行 `check_changes`，覆盖相对 `origin/main` 的
  80 个已跟踪变更路径。
- 日志 `out/nuwa-seed-daily-companion-20261130-host.log`，实际两个
  outer 的逐项审计
  `out/nuwa-seed-daily-companion-20261130-checks/daily-audit.json`。
- 构建前后设备仓远端 HEAD 均为
  `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，UniXNU 远端 HEAD 均为
  `47657585ad2b357de7d544e7bd94057d0cef6c13`；工作树 HEAD
  `667494f7b343370b81e2c59ec51ebc3e5b4a44a1` 加未提交改动，UniXNU
  本地基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。

## 独立复跑

WSL root、此工作树内，使用不存在的新目录：

```sh
bash out/nuwa-seed-daily-companion-20261130-host.sh \
  out/nuwa-seed-daily-VERIFIER-checks \
  out/nuwa-seed-daily-VERIFIER-package \
  out/nuwa-seed-daily-VERIFIER-host.log
```

该命令复用并重核 reset kernel、不重编内核；新的测试包可能因 FAT 目录项
时间而有不同 outer hash，不替代上表候选。再对**上表实际候选**运行：

```sh
p=/home/wh1stl3/.local/bin/python3.11
base=/mnt/d/Code/PortingiOS/UniXNU
seed=/mnt/d/Code/PortingiOS/nuwa/out/session-seed-20261130/scratch-data-modified.img
b=out/nuwa-seed-daily-VERIFIER-checks
pkg=out/nuwa-seed-daily-companion-20261130-package
"$p" -B scripts/package-nuwa-crashcap.py --base "$base" --kernel "$b/kernel.macho" \
  --out "$pkg" --v1-retained-template out/nuwa-cfx-inputs-20261128/ufs-neon-vendor_boot.img \
  --post-event --waitchain --reset-seed "$seed" --audit-only
"$p" -B out/nuwa-seed-daily-companion-20261130-audit.py --build "$b" --package "$pkg" --seed "$seed"
fsck.fat -vn "$pkg/readback-fat.img"
sha256sum "$pkg/vendor_boot.img"
```

Windows Git 在工作树运行 `git diff --check`；未跟踪文件不在该命令范围内。
