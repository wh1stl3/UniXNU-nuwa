# nuwa 构建重构分步计划 — 2026-12-01

状态：草案（2026-12-01）。最终形态待与 enuma 的构建脚本对齐后再定；与 enuma 对齐时优先复用其结构，不另起一套。

尚未开始第 0 步；本次不构建、不操作设备。以下设计、路径、CLI 和工作量均为待对齐的草案，不构成已确定的实现方案。开始执行前按项目规则检查上游 HEAD、固定 revision，并确认基线输入、完整原始构建/打包命令和保留的基线文件可用。

## 待对齐项

1. 缓存和中间产物的位置：`out/intermediates`、独立构建根或 enuma 已采用的位置。
2. 执行方式：是否生成 `build.ninja` 交给 ninja 执行，而不是自研 action cache；保留 XNU 自带 make 的边界。
3. 模块描述文件格式：`blueprint.toml`、`board.toml` 扩展或其他 enuma 采用的格式。
4. 外部输入登记：设备抓取物、IPSW 及历史对象的身份、路径、哈希和缺失处理方式。
5. `build-id` 的命名、输入绑定与 dirty 标记规则。

## 总验收标准

第 0–2 步每次重构后，都须在相同输入和配置下完成构建、打包，并对产物和以下保留基线逐字节比较；同时计算 SHA-256，二者必须均与指定值一致。

| 产物 | 保留基线 | SHA-256 |
| --- | --- | --- |
| kernel | `out/nuwa-ark-preserve-20261201-build1/kernel.macho` | `4fa875cf432ae848c856716f3166148ddfc9005b5a88c4919922be8ef0968193` |
| outer | `out/nuwa-ark-preserve-20261201-package1/vendor_boot.img` | `f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8` |

任何字节差异、缺失基线、构建失败或未完成比较均为该步失败：停止推进，使用 `--legacy` 回退原流程并记录差异和原因；不得以「差异很小」接受。`--legacy` 是待实现的回退入口，在它实现之前直接运行保留的原脚本及原参数；回退不能改变已保留的基线。每一步都先编译并完成本步验证，退出条件全部满足后才能开始下一步。

上述候选及其输入背景见 [crashlog 记录](nuwa-crashlog-probe-20261201.md) 和 [重建输入记录](nuwa-ucrt-container-fix-20261129.md)。这两个哈希是已记录的主机候选，不是本次重新计算或独立验证的结果。保留基线或确切构建输入不可用时先停止，不以其他产物替代。

对每轮新目录的实际 `kernel`、`outer`，执行：

```sh
sha256sum out/nuwa-ark-preserve-20261201-build1/kernel.macho \
  out/nuwa-ark-preserve-20261201-package1/vendor_boot.img "$kernel" "$outer"
cmp out/nuwa-ark-preserve-20261201-build1/kernel.macho "$kernel"
cmp out/nuwa-ark-preserve-20261201-package1/vendor_boot.img "$outer"
```

要求四个哈希分别等于表中对应值且两个 `cmp` 均退出 0。`kernel`、`outer` 必须指向本轮新构建结果，不能指向基线本身。完整基线构建及打包命令须从保留的该候选实际日志和输入记录确认、记入本计划后复用；其他候选的命令不能自动当作本候选配方。

## 设计边界

保留 XNU 自带 make，在外层引入内容寻址 action；复用编译记录 `-MJ` 的 `.o.json`（argv、cwd）和 `-MD` 的 `.d`（依赖）。缓存键覆盖规则版本、保序且有依据的归一化 argv、工具 SHA-256、全部输入内容哈希和白名单环境；有语义的路径、参数及顺序不能随意消除。缺失依赖、工具或环境输入时拒绝命中，不将不完整键视为有效缓存。

补丁与文件关系由 `git apply --numstat` 生成 `patches/manifest.lock`，结合依赖记录映射对象；产物旁生成含输入、action、工具和输出哈希的 Merkle 追溯树 `build-tree.json`，不将它写入二进制产物。action、台账和追溯树的内容及模式均需版本化；不得弱化原有 pin、符号、ABI、CHMH、打包或审计门禁。

## 第 0 步：只读观测

- **目标**：新增 `inspect` 子命令，从 `commands.json`、`link.filelist` 和当前 pin 生成模块图与输入台账；不接入或改变现有构建流程。模块图及台账只写独立输出位置。
- **改动文件范围**：`scripts/build-nuwa-display-native.py` 或其旁的观测脚本、对应 `tests/`、本文档与 `porting.toml`；不改原链接和打包语义。
- **验证命令与判定**：实现后运行该子命令及其 fixture，记录实际完整命令；比较台账与脚本当前所有适用 pin 的规范化路径/哈希集合，要求集合相等，缺失或额外项均失败。按上文冻结配方编译、打包，运行两组 `sha256sum` 和 `cmp`；检查观测前后构建参数不变。输出范围须覆盖真实依赖，不以 pin 集合相等替代对未 pin 输入的发现。
- **回退**：不调用 `inspect`，沿原脚本运行；不删除基线。
- **风险**：pin 有多套条件分支，错误归一化或漏掉 filelist 外输入会造成虚假完整性。
- **退出条件**：观测 fixture、集合比较、编译打包及两个产物逐字节比较全部成功，命令和结果记录入本文。

本步验证结论：尚未验证；产物哈希是否一致：尚未验证。

## 第 1 步：缓存 derive 与 control link

- **目标**：将历史 936 个对象登记为 `external`，核实计数和每项身份；`r35-control` 与 `abi_derive` 走内容寻址缓存。记录各 action 的输入、缓存键、命中和输出，并生成相应追溯树。936 是待核实的范围，不以它替代完整输入清点。
- **改动文件范围**：构建脚本、ABI derive 调度、`external.toml`、相关 `tests/`、本文档与 `porting.toml`；外部对象仅登记，不改写。
- **验证命令与判定**：运行相关 fixture 及冻结配方的首次/第二次构建，记录实际完整命令和逐 action 命中日志；第二次所有本步已接管 action 均命中，并检查缓存输出哈希。对控制链接产物与所选 pin 的 `native.macho` 执行 `cmp "$control" "$pinned_native"`，退出 0，且核对其 SHA-256 等于该 pin；不得屏蔽 UUID 或只比较结构。两次最终 kernel 与 outer 均按总验收标准比较。
- **回退**：`--legacy` 绕过 action 缓存，继续使用原脚本路径及既有门禁；在该入口落地前直接运行原脚本。
- **风险**：现有 `--inputs-rebuilt` 模式只做结构审计，默认模式也忽略控制产物的 LC_UUID 差异；两者都不满足本步严格 `cmp`。历史归档已发生变化，固定输出 basename 和原输入能否恢复尚未验证；不能用结构相似或重新固定 pin 降低门槛。
- **退出条件**：936 项经核实登记，所有新 action 冷/热运行正常、第二次全命中，控制链接与 pin 及最终两个产物均逐字节一致；否则保留失败结论并停在本步。

本步验证结论：尚未验证；产物哈希是否一致：尚未验证。

## 第 2 步：通用 object 模块

- **目标**：将 `candidate_link` 中 `bsd_init.o` 等手工对象路径推广为 `object` 模块，用锁定补丁映射和编译依赖决定失效范围；保持链接输入顺序与既有行为。
- **改动文件范围**：`scripts/build-nuwa-display-native.py`、相关构建模块与 `tests/`、`patches/manifest.lock`、本文档与 `porting.toml`；不修改内核补丁内容或扩大候选行为。
- **验证命令与判定**：对每个补丁以 `git apply --numstat -- <patch>` 生成并核对映射，运行 object/依赖及缓存失效 fixture。隔离副本中修改一个 hook 补丁，记录命中/重编译对象与哈希差异，要求仅其实际依赖对象失效和变化，下游必要链接可随之重做；若共享头影响多个对象，按 `.d` 真实依赖而非假定单对象判定。恢复原输入后按冻结配方构建和打包，执行总验收的哈希及 `cmp`；无输入改动时产物必须字节不变。
- **回退**：`--legacy` 使用原手工对象路径；不把隔离副本的测试补丁带回主工作树。
- **风险**：补丁涉及头文件、生成文件或重命名时，仅靠 numstat 无法完整推导依赖；必须结合 `.d`，无法确定时拒绝缓存命中。
- **退出条件**：映射、依赖和失效 fixture 通过，变更影响范围有记录，原输入复建的 kernel 与 outer 均逐字节一致。

本步验证结论：尚未验证；产物哈希是否一致：尚未验证。

## 第 0–2 步执行细则

以下所有命令在 WSL、工作目录 `/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128` 的 bash 下运行。`scripts/nuwa-build-refactor.py`、其子命令及相关测试均是下列待实现接口，不是当前已有命令；调用前先完成对应代码。每条命令应退出 0，除非另写明。

**阻塞先决条件**：现有 `out/nuwa-ark-preserve-20261201-build1/build-report.json` 和 package `audit.json` 未保存完整顶层构建与打包 argv/cwd/env，不能将其他候选的命令当成此候选实证。先从原始会话或原始构建日志恢复精确 argv、cwd、环境、seed、工具及输入，人工核对后保存到本地忽略的 `out/nuwa-refactor/baseline-invocation.json`；缺失或存在歧义即停止，不能填猜测值。该文件由执行者据真实记录提供，不包含密钥，不入库。以下 `baseline` 命令的职责是严格校验并执行该已提供配方，而不是推测配方。

### 共用待实现接口与验证约定

新增 `scripts/nuwa-build-refactor.py`：

```text
python3 scripts/nuwa-build-refactor.py inspect --invocation PATH --out DIR --check-pins
python3 scripts/nuwa-build-refactor.py baseline --invocation PATH --run-dir DIR [--legacy] [--cache-dir DIR] [--check-determinism]
python3 scripts/nuwa-build-refactor.py verify --run-dir DIR
python3 scripts/nuwa-build-refactor.py verify-cache --run-dir DIR --require-hit-percent 100
python3 scripts/nuwa-build-refactor.py verify-external --manifest PATH --expected-count 936
python3 scripts/nuwa-build-refactor.py patch-lock --invocation PATH --out PATH [--check]
```

`--invocation` 指向真实配方；`--out` 是不存在的观测输出目录；`--run-dir` 是不存在的本次运行目录；`--cache-dir` 是独立缓存；`--legacy` 调原流程并禁用缓存；`--check-determinism` 启用下述抽样。`baseline` 运行锁定原配方并将最终输出分别放在运行目录的 `kernel.macho`、`vendor_boot.img`，产生 `actions.json` 和 `build-tree.json`；它必须保留配方的 cwd、输入、输出 basename 和安全审计。任何配方缺项、输入哈希不匹配或已有运行目录均非零退出，不覆盖文件。`verify` 必须核对指定基线两个 SHA-256 和两个 `cmp`；不能只比较缓存日志。`verify-cache` 检查所有计划缓存 action 的记录与输出哈希、非空 action 集及 100% 命中，漏记录或损坏非零退出。

共用机器判定，下面以第 0 步为例；第 1/2 步的同名命令分别使用对应运行目录：

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
printf '%s  %s\n' \
  4fa875cf432ae848c856716f3166148ddfc9005b5a88c4919922be8ef0968193 out/nuwa-ark-preserve-20261201-build1/kernel.macho \
  f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8 out/nuwa-ark-preserve-20261201-package1/vendor_boot.img \
  4fa875cf432ae848c856716f3166148ddfc9005b5a88c4919922be8ef0968193 out/nuwa-refactor/step0/kernel.macho \
  f0528bf942c5f641848d5f4517e0a96f3dc331fde5902aa9648b80d36afd9ae8 out/nuwa-refactor/step0/vendor_boot.img | sha256sum -c -
cmp out/nuwa-ark-preserve-20261201-build1/kernel.macho out/nuwa-refactor/step0/kernel.macho
cmp out/nuwa-ark-preserve-20261201-package1/vendor_boot.img out/nuwa-refactor/step0/vendor_boot.img
```

期望四行 `OK`、两个 `cmp` 均 exit 0；仅验证哈希不是逐字节比较的替代品。

### 第 0 步：执行卡

#### 前置条件

原始配方文件、表中两个基线、`out/nuwa-cfx-r35-copy-20261128/commands.json`、`out/nuwa-cfx-r35l-copy-20261128/link.filelist`、配方列出的所有依赖和工具存在。预留至少 20 GiB 空闲，仅是操作预算而非已测峰值；若原配方需要更多则按实际需求加足。

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
git status --short --branch
df -h .
test "$(df -Pk . | awk 'NR==2 {print $4}')" -ge 20971520
test -f out/nuwa-refactor/baseline-invocation.json
test -f out/nuwa-ark-preserve-20261201-build1/kernel.macho
test -f out/nuwa-ark-preserve-20261201-package1/vendor_boot.img
test -f out/nuwa-cfx-r35-copy-20261128/commands.json
test -f out/nuwa-cfx-r35l-copy-20261128/link.filelist
```

任一 `test` 非零立即停止；不得清理现存用户数据以凑磁盘。

#### 改动清单

- `scripts/nuwa-build-refactor.py`（新增）：实现 `inspect`、原配方执行与 `verify`，不改原脚本执行逻辑。
- `tests/test-nuwa-build-refactor.py`（新增）：检查 pin 全集、丢项、额外项、路径和原流程不变。
- `docs/nuwa-build-refactor-plan-20261201.md`、`porting.toml`（修改）：记录结果与 findings。

`inspect --invocation PATH --out DIR --check-pins` 读取配方所选 `commands.json`、`link.filelist` 和脚本 pin，在 `DIR` 写 `inventory.json`、`module-graph.json`；`--check-pins` 双向比较适用 pin 集合及路径/hash，不等则非零。

#### 数据结构

`inventory.json` 顶层 `schema_version`（integer，`1`）、`inputs`（array）及 `pin_set_equal`（boolean）。每个输入：

| 字段 | 类型 | 含义 | 示例 |
| --- | --- | --- | --- |
| `id` | string | 稳定名称 | `r35.commands` |
| `path` | string | 仓库相对或原配方绝对路径 | `out/nuwa-cfx-r35-copy-20261128/commands.json` |
| `sha256` | string | 文件内容 SHA-256 | `1e3b9dee1cce2592043e821c5f860d0f778b06644adfa2ef3090c8de5b556518` |
| `kind` | string | 输入类别 | `pin` |

真实 pin 示例（来源 `scripts/build-nuwa-display-native.py` 的 `R35_PINS`；该路径是否属于本轮配方仍由实际配方校验）：

```json
{"id":"r35.commands","path":"out/nuwa-cfx-r35-copy-20261128/commands.json","sha256":"1e3b9dee1cce2592043e821c5f860d0f778b06644adfa2ef3090c8de5b556518","kind":"pin"}
```

`module-graph.json`：`schema_version`（integer），`nodes`（array，条目含 `id`、`kind`、`path`），`edges`（array，条目含 `from`、`to`）；从实际记录生成，不猜依赖。

#### 执行步骤

1. 完成以上文件实现，再运行 fixture：`/home/wh1stl3/.local/bin/python3.11 -B tests/test-nuwa-build-refactor.py`；exit 0。
2. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py inspect --invocation out/nuwa-refactor/baseline-invocation.json --out out/nuwa-refactor/inspect0 --check-pins`；exit 0，生成台账和图。
3. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step0 --legacy`；exit 0，完成原配方编译和打包。

#### 验收判定

`/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step0` 必须 exit 0；再执行共用的四哈希和两个 `cmp`。`python3 -c 'import json; assert json.load(open("out/nuwa-refactor/inspect0/inventory.json"))["pin_set_equal"] is True'` 须 exit 0；fixture 还必须覆盖缺项与多项拒绝。

#### 回退步骤

一条命令执行原配方并验证：`/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step0-rollback --legacy && /home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step0-rollback`。第 0 步前如该入口尚未完成，只能运行恢复出来的原命令；缺原命令即阻塞，不能宣称已回退验证。

#### 风险与检查点

编译失败：保存首个非零命令、日志和退出码，修复后使用新目录重跑。字节不一致：记录两份哈希和 `cmp` 首个差异，停步且回退。缓存误命中：第 0 步不启用缓存，fixture 必须确认没有 cache hit；出现则停步检查是否误接入。

#### 预计工作量

6–12 人时，不含恢复缺失原始配方所需时间。

#### 完成标志

- [ ] 原始配方及输入核对；台账 pin 集合双向一致。
- [ ] fixture、完整编译打包和两项 `cmp` 成功。
- [ ] 本文记录实际哈希与命令，`porting.toml` 同批提交。

### 第 1 步：执行卡

#### 前置条件

第 0 步全部完成；同一原始配方、外部对象、工具和基线存在，另预留至少 30 GiB（20 GiB 运行预算 + 10 GiB 缓存预算）。先运行 `test "$(df -Pk . | awk 'NR==2 {print $4}')" -ge 31457280` 和 `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step0`，均须 exit 0。

#### 改动清单

- `scripts/nuwa-build-refactor.py`：实现 `external` 检查、缓存及 `verify-cache`，只接管 control link 和 ABI derive。
- `scripts/build-nuwa-display-native.py`：显式暴露 control link action，不改变未接管路径或门禁。
- `scripts/derive-nuwa-waitchain-abi.py`：按原参数暴露 derive action，保留原输出。
- `external.toml`（新增）：登记已核实的 936 个历史对象。
- `tests/test-nuwa-build-refactor.py`：增加缓存冷/热、损坏、输入/工具/环境变化负例。
- `docs/nuwa-build-refactor-plan-20261201.md`、`porting.toml`：记录实际结果。

#### 数据结构

`external.toml` 使用 `[[external]]`；`id`、`path`、`sha256` 为 string，`required` 为 boolean。示例是已有 pin 的真实文件，仅展示格式，不能计入 936 个对象：

```toml
[[external]]
id = "r35.commands"
path = "out/nuwa-cfx-r35-copy-20261128/commands.json"
sha256 = "1e3b9dee1cce2592043e821c5f860d0f778b06644adfa2ef3090c8de5b556518"
required = true
```

`actions.json` 条目字段：`id` string（如 `r35-control`）、`key` string（64 位 SHA-256）、`status` string（`hit` 或 `miss`）、`argv` array[string]、`cwd` string、`tool_sha256` string、`inputs` array[{path,sha256}]、`environment` object、`outputs` array[{path,sha256}]；`build-tree.json` 使用版本号、根输出哈希和引用这些记录的 Merkle 节点。真实 action 的 key 和输出只能由首次执行生成，不预填虚构哈希。

#### 执行步骤

1. `/home/wh1stl3/.local/bin/python3.11 -B tests/test-nuwa-build-refactor.py`；exit 0。
2. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify-external --manifest external.toml --expected-count 936`；exit 0 且全部必需文件哈希一致。
3. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step1-cold --cache-dir out/nuwa-refactor/cache`；exit 0。
4. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step1-warm --cache-dir out/nuwa-refactor/cache --check-determinism`；exit 0。

#### 验收判定

```sh
/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step1-cold
/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step1-warm
/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify-cache --run-dir out/nuwa-refactor/step1-warm --require-hit-percent 100
cmp out/nuwa-cfx-r35l-copy-20261128/native.macho out/nuwa-refactor/step1-warm/HOST-ONLY-r35-control.unstripped
printf '%s  %s\n' d04e6044b6452737b3b0fe1734bd1ec1acb58e8230ba7b88c754e024470fa829 out/nuwa-refactor/step1-warm/HOST-ONLY-r35-control.unstripped | sha256sum -c -
```

均 exit 0，命中率 100%，两个完整产物按 `verify` 中哈希及 `cmp` 判定。此命令针对配方使用的 r35l pin；若经证据确认配方不同，必须先修正命令与 pin 并重新审查。当前 rebuilt 控制仅结构比较，严格 `cmp` 很可能阻塞，不能降级验收。

#### 回退步骤

`/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step1-rollback --legacy && /home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step1-rollback`；exit 0 才表示回退产物与基线一致。

#### 风险与检查点

编译失败：记录第一条失败 action 和退出码，隔离定位。字节不一致：先确认 basename、工具与所有输入哈希，再比较文件；不掩盖 UUID。缓存误命中：输入、工具、环境各变更一个字段必须产生 miss；输出篡改必须拒绝，禁用该缓存并保留日志。

#### 预计工作量

12–24 人时；恢复历史控制链接输入不计入。

#### 完成标志

- [ ] 936 条对象与原始清单逐项核实。
- [ ] 冷/热、负例、100% 命中和抽样确定性均通过。
- [ ] control、kernel、outer 均严格逐字节一致；记录并提交。

### 第 2 步：执行卡

#### 前置条件

第 1 步全部完成且基线、配方、`.o.json`、`.d`、补丁和工具可读取；预留至少 30 GiB。先执行 `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify-cache --run-dir out/nuwa-refactor/step1-warm --require-hit-percent 100` 及 `test "$(df -Pk . | awk 'NR==2 {print $4}')" -ge 31457280`，均 exit 0；缺 `.d` 时先取得真实完整依赖记录，不能假定已有。

#### 改动清单

- `scripts/nuwa-build-refactor.py`：实现 object action、补丁 lock 的生成和 `--check`。
- `scripts/build-nuwa-display-native.py`：将 `candidate_link` 的对象替换改为同顺序 object 记录。
- `patches/manifest.lock`（新增）：固定补丁、文件与对象依赖映射。
- `tests/test-nuwa-build-refactor.py`：增加单补丁、共享头、无关对象和缺依赖负例。
- `docs/nuwa-build-refactor-plan-20261201.md`、`porting.toml`：记录结果。

#### 数据结构

`patches/manifest.lock` 用 TOML，`schema_version` integer；`[[patch]]` 含 `path` string、`sha256` string、`files` array[string]、`objects` array[string]；对象由 `.d` 实际确定。真实补丁文件和已有脚本固定哈希的示例（对象示例是待依赖记录核对的候选，不是已验证映射）：

```toml
schema_version = 1
[[patch]]
path = "patches/xnu/8796-nuwa-smp-affinity.patch"
sha256 = "bd19f351eb63f1d628815192f98a27444a5df8f10a9b8e732349c888e385e4ff"
files = []
objects = []
```

这是格式示例，不是可用 lock；真正的 `files` 必须来自 `git apply --numstat -- patches/xnu/8796-nuwa-smp-affinity.patch`，`objects` 来自真实 `.d`，不能以空数组通过检查。object action 沿用第 1 步字段，另加 `patches` array[{path,sha256}]；共享头及生成文件必须归入输入集。

#### 执行步骤

1. `/home/wh1stl3/.local/bin/python3.11 -B tests/test-nuwa-build-refactor.py`；exit 0，包含隔离 fixture 中单 hook 改动及对象失效断言。
2. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py patch-lock --invocation out/nuwa-refactor/baseline-invocation.json --out patches/manifest.lock`；exit 0，内部对每个补丁执行 `git apply --numstat` 并结合依赖生成。
3. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py patch-lock --invocation out/nuwa-refactor/baseline-invocation.json --out patches/manifest.lock --check`；exit 0，重生成字节完全一致。
4. `/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step2 --cache-dir out/nuwa-refactor/cache --check-determinism`；exit 0。

#### 验收判定

`/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step2` 须 exit 0，逐字节比较和双哈希均为总验收指定值；fixture 必须机器判定受影响对象集合等于依赖闭包，未受影响对象命中，且删除 `.d` 时拒绝命中。该步的真实补丁修改只在隔离 fixture 进行，不修改保留基线。

#### 回退步骤

`/home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py baseline --invocation out/nuwa-refactor/baseline-invocation.json --run-dir out/nuwa-refactor/step2-rollback --legacy && /home/wh1stl3/.local/bin/python3.11 -B scripts/nuwa-build-refactor.py verify --run-dir out/nuwa-refactor/step2-rollback`；exit 0 才证明回退一致。

#### 风险与检查点

编译失败：定位第一条失败对象命令，保留输入与日志。字节不一致：复核对象顺序、输出 basename、链接参数及 `cmp`，停步并回退。缓存误命中：补丁、`.d`、间接头任一改变必须重新计算闭包；缺依赖或错误对象命中即失败，保留输入及日志。

#### 预计工作量

16–32 人时，具体受历史依赖记录可用性影响。

#### 完成标志

- [ ] lock 可重生成，重命名、共享头及依赖缺失负例通过。
- [ ] hook fixture 的变动对象集合等于真实依赖闭包。
- [ ] 原输入编译、打包、两个哈希及 `cmp` 全通过，记录并提交。

### 完整走查：修改 DataArk 字符串

这是第 2 步之后在隔离副本中进行的真实源码改动，不是第 0–2 步的等价验收。`package/nuwa-data/nuwa_data_mount.c` 当前直接包含 `NuwaContainerArk.h`；先从它的 `.d` 和 action 记录枚举所有依赖该头的对象，再在隔离副本中修改一个实际被编译和使用的字符串常量。预期 `nuwa_data_mount.o` 失效并重编译；任何其他 `.d` 指向该头的对象也须重编译。未依赖该头、工具及环境未变的已缓存 action 应命中；其下游链接、prelink、CHMH 和 outer 打包按依赖重新执行。

对于保留到最终产物的字符串，预期 kernel、CHMH 和 outer 哈希变化，应验证新产物可构建且变更传播正确，而不是要求其等于 `4fa875…`/`f0528b…`；若优化移除了该字符串，哈希不变也可能发生，须先确认字符串确实进入产物。反之，重构验证场景不改任何源码与输入，必须严格匹配两项基线。新 kernel 属新候选，审查、CHMH 重绑和设备当轮授权要求不变。

### 缓存目录结构与清理策略

计划缓存位置 `out/nuwa-refactor/cache/`，按 `规则版本/键前两位/完整键/` 保存 action 元数据和输出；`out/nuwa-refactor/step*/` 保存运行日志与产物。上限 10 GiB；达到上限时停止并报告，不自动删除基线、运行记录或用户文件。只允许清理由本次缓存管理器创建且无活动构建持有的条目；先输出拟删除清单与总大小，再按项目破坏性操作规则取得授权，超过 50 文件由用户手动处理。清理后运行第 1 步 cold 命令使用新的运行目录重建，再 warm 复验 100% 命中及两个产物哈希；缓存不是唯一证据。

### 每天开工与收尾清单

开工：检查 `git status --short --branch` 并保留既有改动；按项目规则检查上游 HEAD 与 pin；执行 `df -h .` 和当步磁盘门槛；运行 `verify-external --manifest external.toml --expected-count 936`（第 1 步实现后）并核对基线哈希；检查原配方和所需输出目录，绝不覆盖既存结果。

收尾：记录首个失败及原因、实际命令、kernel/outer 哈希与 `cmp`、缓存命中及独立验证状态；`git diff --check` 和设备记录检查后，同批提交本步代码、本文档状态与 `porting.toml`。失败步骤不标完成，不将失败产物作为新基线。

## 第 3 步：重建历史 external 对象

为何暂缓：会故意产生新基线，不能继承第 0–2 步逐字节等价及旧运行结论；需重新审查与获得当轮授权后上机。

## 第 4 步：扩展 action 缓存范围

为何暂缓：先完成第 0–2 步与第 3 步新基线审查，避免扩大未验证的缓存影响范围。

## 第 5 步：收敛与清理旧构建路径

为何暂缓：须先完成前序步骤及其验证，保留 `--legacy` 直至回退不再需要且经明确决策。

## 确定性清单

- 固定构建根和工作目录；保留记录的路径语义，勿为迁移而默改编译参数。
- 检查 `-ffile-prefix-map`、`SOURCE_DATE_EPOCH`、`ZERO_AR_DATE`、`LC_ALL=C`、归档成员顺序及输出 basename；固定值必须来自基线证据。新增或更改上述设置可能改变产物，先在隔离验证中核对，不能为了确定性破坏逐字节门禁。
- 输出 basename 影响链接器 LC_UUID；严格控制同名，不能用屏蔽 UUID 充当相等。
- `--check-determinism` 为待实现选项：每种已缓存 action 至少抽取一个，并按 action key 稳定抽取其余 action 的 5%（按哈希取模 20）；缓存命中时在固定根、相同 basename 和环境下隔离重跑选中 action，逐字节比较全部声明输出并报告 key、输入、两个输出哈希及结果。每次阶段验收额外至少对各类型执行一次无缓存重跑；不一致即失败并停用该命中，不覆盖基线。

## 台账格式

`external.toml` 以 `[[external]]` 条目登记：`id` 为稳定唯一标识，`path` 为固定根下可解析的路径，`sha256` 为 64 位小写十六进制内容哈希，`required` 为布尔值。路径、哈希和身份变更须显式审阅；历史 936 项按实际清单逐项登记，不臆造内容。

`patches/manifest.lock` 版本化记录每项 `patch` 路径、`patch_sha256`、按补丁顺序的 `files`（由 `git apply --numstat` 取得的路径，含重命名两端）及对应 `objects`（由编译 `.d` 和配方解析）；遇二进制、重命名或路径歧义须明确处理，不能静默丢项。lock 需可重生成并比较，补丁 SHA 或映射不一致即失败。

外部必需输入缺失时报错格式：`ERROR external missing: id=<id> path=<path> expected_sha256=<sha256>`，非零退出；哈希不符应同时报告预期和实际值，不回退至其他文件或自动更新 pin。

## 每日收尾

每步完成后同一提交包含本步代码、本文档的实际命令与状态、`porting.toml`；记录「本步验证结论：产物哈希是否一致」，并附 kernel/outer 的实际哈希、`cmp` 结果、缓存命中和失败原因。未完成或失败不得写成完成。构建和测试先标 `self-checked`，独立 `verifier` 在获授权后复跑最终构建/测试才可记录其结果；上机另需当轮授权及适用审查。
