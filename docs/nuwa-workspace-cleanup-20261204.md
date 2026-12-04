# 2026-12-04 工作区清理记录

状态：**self-checked**；本记录依据主控转述、现存备份清单及 2026-12-04 续轮执行结果整理，未由独立 verifier 复跑。

## 删除范围与释放空间

主控转述共删除工作树 19 个（6 + 6 + 3 + 4）；前轮另释放 seed 约 80 GiB。以下空间为工作树释放量，不含 seed。

### 批次 1（2026-12-03，6 个）

批次 1 和批次 2 合计释放约 2.16 GiB。

1. `worktree-seed-owner-b-20261128`：干净，HEAD 已在 main，无独有产物。
2. `out/display-20h392-astra`：分支已推送，无独有产物。
3. `out/display-20h392-libm`：分支已推送，无独有产物。
4. `out/display-20h392-libm-entry`：分支已推送，无独有产物。
5. `out/display-20h392-real-libm`：分支已推送，无独有产物。
6. `out/display-gate-forensics`：分支已推送，无独有产物。

### 批次 2（2026-12-03，6 个）

与批次 1 合计释放约 2.16 GiB。

7. `worktree-keychain-20261201`：独有文档和配置已备份。
8. `worktree-keychain2-20261201`：独有文档和配置已备份。
9. `worktree-skeleton-20261201`：独有文档和配置已备份。
10. `worktree-cold-read-decision-20261126`：两份研究文档已备份。
11. `worktree-gpu-adreno740`：配置和嵌套仓独有文件已备份。
12. `out/display-20h392-lifecycle`：寄存器和日志证据已备份。

### 批次 3（2026-12-04，3 个）

释放约 16.17 GiB。

13. `worktree-dualbank`：未提交文档已备份，内核已搬入主仓，测试脚本路径已修改。
14. `worktree-ufs-neon-20261126`：产物与日志已备份。
15. `worktree-ufs-owner-api-20261126`：35 个 96 MiB 镜像、35 个 64 MiB 回读镜像、sbth-r5 内核文件和设备日志已搬入主仓。

### 批次 4（2026-12-04，4 个）

释放约 19.45 GiB；逐树数据见下文阶段 4。

16. `worktree-sb0-wr-20261126`：8 个本地提交已推送后删除。
17. `worktree-lineage-host-20261126`：提交已在 `origin/display/20h392-abi`。
18. `worktree-linec-merge-20261128`：提交已推送。
19. `worktree-container-owner-20261128`：1135 个独有产物（6.427 GiB）已搬入主仓。

最终保留 3 个工作树：`UniXNU-nuwa`、`worktree-display-dsp`、`worktree-halt-keychain-20261202`。

## 备份与路径

- 备份位置：`out/backup-20261203/`。主控转述原 manifest 为 99 条、`shared-inputs.sha256` 为 1886 条，均已通过校验；本次未重跑校验。当前 `manifest.sha256` 有 1268 行，包含 97 条备份项、35 条外层镜像、1 条内核记录及续轮追加的 1135 条记录。
- 主控转述链接改指：159 个文件链接、48 个目录链接和 16 个浅层链接。审计表保留在 `out/backup-20261203/`。
- 主控转述已复制到主仓 `out/` 的产物包括 35 个 96 MiB 镜像、35 个 64 MiB readback，以及 sbth-r5 内核文件等；其中 `out/nuwa-dualbank-20261126-build/kernel.macho` 是 v3 内核测试的默认输入。
- `tests/test-nuwa-v1-build.py` 的 v3 内核默认路径改为主仓，并可通过 `--v3-kernel` 显式指定其他输入。

## 遗留

- 两个 qualification staged 文件保留旧 include，以保持原哈希。
- 历史 JSON 与文档仍可能包含旧路径，历史记录未批量改写。
- 5 个 raw 因 audit 绑定保留。

本记录整理未构建、未操作设备；实际构建与独立验证均未在本次执行。

## 2026-12-04 续轮：阶段 1–6

续轮从 `container-owner` 搬入 1135 个文件、6.427 GiB；`display-dsp` 删除 8.000 GiB raw；删除 4 个工作树释放 19.453 GiB，并删除 6 个已合入的本地分支，最终剩余 3 个工作树。逐项记录见下文；删除的 4 个工作树对应上文批次 4。

### 阶段 1：保全推送

- `research/nuwa-sb0-wr-20261126`：本地领先的 8 个提交已推送，远端 `8fdb29a..a0a6a3a`，新 tip `a0a6a3a`。
- `research/nuwa-linec-tree-20261128`：远端 ref 为 `d125096`，与本地 HEAD 一致。
- `research/nuwa-lineage-host-20261126`：origin 无同名 ref；HEAD `be3cded` 已包含在 `origin/display/20h392-abi`，`git branch -r --contains` 可复核。

### 阶段 2：`worktree-container-owner-20261128` 独有产物

- 工作树 `out/` 实际文件 3466 个（8.408 GiB），8 个 junction 未纳入（目标即主仓 `out/`）。
- 与主仓 `out/` 同尺寸候选 13661 个（33.39 GiB）逐文件 SHA-256 比对；1135 个文件、6.427 GiB 无同哈希副本，其中 >1 MiB 的 176 个、6.332 GiB。
- 已按相同相对路径复制到 `UniXNU-nuwa/out/`；逐文件复核 1135/1135 哈希与大小一致。目标路径均不存在，未覆盖既有文件。
- `out/backup-20261203/manifest.sha256` 追加 1135 行（`../<相对路径>`），总行数 1268。

### 阶段 3：`worktree-display-dsp` seed 收敛

- `out/seed-full-20261125/roundtrip.py`：改为把 `seed-encoded.img` 解码到临时目录并校验 SHA-256 `203a34d1…b0bbfc`；`--help`、`py_compile` 与实际解码均通过（8589934592 B、8 extents）。
- `out/seed-full-20261125/final-fat-seed-extract.py`：改为解码 `final-encoded.img` 到临时目录并校验 SHA-256 `26957263676b0312f3bebe213c2985deb8ce5652ac2ce3e99d59da77aba89584`；存在 audit raw 时只读比对，运行通过。
- 删除 `final-disabled.raw`（8 GiB）：与保留的 `final-fat-roundtrip.raw` 同哈希，且可由 `final-encoded.img` 重建；无脚本或文档绑定。
- 保留 `final-fat-roundtrip.raw`：审计绑定见 `docs/nuwa-data-persist-fix-20261125.md:75` 与 `docs/nuwa-display-client-deploy-20261125.md:52`。
- 保留 `peer-edited.raw`（`e0b345c8…`）：无 `peer-encoded.img` 对应，`peer-roundtrip.py` 未改动；该脚本当前不可复跑。
- 释放 8.000 GiB。

### 阶段 4：工作树删除

删除 `worktree-sb0-wr-20261126`、`worktree-lineage-host-20261126`、`worktree-linec-merge-20261128`、`worktree-container-owner-20261128`。删除前共移除 83 个 reparse point（23 junction、26 个目录符号链接、24 个文件符号链接、10 个空目标链接），未删除链接目标。

未提交内容已存 patch（含未跟踪文件）：

| patch（`C:/Users/Administrator/AppData/Local/Temp/opencode/`） | 字节 | 文件数 | SHA-256 |
| --- | ---: | ---: | --- |
| `abandoned-worktree-container-owner-20261128.patch` | 212085 | 17 | `EB958D3E…19C8E` |
| `abandoned-worktree-lineage-host-20261126.patch` | 12466 | 1 | `31B3E666…EF0E1` |
| `abandoned-worktree-linec-merge-20261128.patch` | 1905 | 1 | `3E3A3DD1…909D9` |
| `abandoned-worktree-sb0-wr-20261126.patch` | 59146 | 10 | `B714FFFA…9F57D` |

释放空间（按 D 盘可用空间逐树计）：

| 工作树 | 释放 |
| --- | ---: |
| `worktree-sb0-wr-20261126` | 7.859 GiB |
| `worktree-lineage-host-20261126` | 3.152 GiB |
| `worktree-linec-merge-20261128` | 0.013 GiB |
| `worktree-container-owner-20261128` | 8.429 GiB |
| **合计** | **19.453 GiB** |

意外与处置：

- `lineage-host` 首次 `git worktree remove` 因 Windows `Filename too long` 失败；git 已注销该工作树但目录残留，随后用 `\\?\` 长路径删除完成。
- `container-owner` 内容已删完但空目录被本地 `adb.exe`（pid 35984，CWD 在该树）占用；执行 `adb kill-server` 后 `rmdir` 成功。未操作设备。
- `git worktree prune` 后剩余 3 个工作树：`UniXNU-nuwa`、`worktree-display-dsp`、`worktree-halt-keychain-20261202`。

### 阶段 5：本地分支清理

已用 `git branch -d` 删除 6 个已合入 `main` 的分支：

- `gpu/adreno740`（`87594b4`）
- `nuwa/ufs-readonly-neon-20261126`（`8aa2a4e`）
- `research/nuwa-cold-read-decision-20261126`（`8aa2a4e`）
- `research/nuwa-madf-20261130`（`5a6f16a`）
- `research/nuwa-ufs-owner-api-20261126`（`a16a53d`）
- `wip/ufs-owner-20261202`（`535fed8`）

保留 `main`、`research/nuwa-halt-keychain-20261202`、已合入但检出于保留工作树的 `display/20h392-dsp-diag`，以及全部未合入分支：`display/20h392-abi`、`display/20h392-textfixup`、`integration/nuwa-touch-linec-20261128`、`nuwa/ramblock-state-20261126`、`research/20h392-{astra-route,display-gate-observation,libm-closure,libm-entry,real-libm}`、`research/nuwa-lineage-host-20261126`、`research/nuwa-linec-tree-20261128`、`research/nuwa-sb0-wr-20261126`。

### 阶段 6：验证与遗留

- `git worktree list`：3 个工作树（见阶段 4）。
- 断链扫描（主仓与两个保留工作树，跳过链接目标内部）：707 个 reparse point，0 个断链。
- 本续轮删除 27.453 GiB（工作树 19.453 + seed 8.000），搬入主仓 `out/` 6.427 GiB，相抵净释放约 21.03 GiB；当前 D 盘可用 296.40 GiB。
- 遗留：两个 stash 未动（`margin-3rows + fixup-draft 20261128 (parked)`、`nuwa-postevent-20261127-preexisting-20261128`）；`worktree-display-dsp` 按阶段 3/4 保留，未列入阶段 4 删除清单；`final-fat-roundtrip.raw` 与 `peer-edited.raw` 共 16 GiB 保留；所有未合入分支保留。
- 本续轮未构建、未操作设备；`adb kill-server` 仅停止本机 adb 服务。以上均为 self-checked，独立 verifier 尚未复跑。
