# nuwa 接入共享 buildkit 的方案

状态：仅静态审查，方案未实现、未构建、未接设备。共享骨架起点 `enuma/UniXNU-enuma@43a0ebf8b46d632eeaf988caea71aad7dd8327dd`；本次只读核对当前 HEAD `4a84c64031ab299d0511af032583efa8df904e96`。只复用机制和代码，不复用 enuma 的板级输入或产物。本文 `buildkit/` 指该仓 `tools/buildkit/` 的当前 HEAD；`UniXNU/` 指本地基座，其他相对路径指本 nuwa 工作树。

## 1. 决策与前提

建议先恢复 nuwa 完整源码闭包，再让共享层实现五节点编排，把 nuwa 限定为工具注册与数据供应方。**当前不能声称五节点已可运行 nuwa**：它们只是各调用一个注册工具的壳，`Pipeline.key()` 直接返回 `None`；现有内核与出包脚本又读取旧 `out/`。需要先评审共享层的接口和实际依赖顺序，再接真实工具；不得通过项目自带 callable 把步骤藏进注册表绕过限制。

范围先固定一个明确的单核 nuwa 目标配置及其全部宏和 policy，具体选择须在实施前由主控以输入清单确认；不是假设 `board.toml` 的 stage-5 配置等于最近的 retained/waitchain 运行配置。只读盘点和测试不得重放已消费的设备 claim。历史产物可作离线对照证据，**不得作为新构建输入**；不从 enuma 接收板级资产。

## 2. 共享接口实况

| 接口 | 当前合同和限制 |
|---|---|
| `ToolSpec` | `buildkit/adapter.py:13-19`：`name`、`kind`、`argv`、`func`、`version_probe`；`:22-26` 缺注册失败；`:29-33` 探测版本；`:36-46` Python 为 `func(ctx, **kwargs) -> dict`，CLI 仅展开 `{workdir}`、`{outdir}`，不展开任意输入字段，输出来自 `ctx.outputs[spec.name]`。 |
| 五槽 | `buildkit/steps/{prepare,definition,payload,bootimg,firmware}.py:1-5` 每个只调用同名工具，**尚无 seed、prelink、ADT 等共享步骤实现**。`pipeline.py:11-14,28-53,63-72` 强制每槽一次、可声明顺序并检查两条依赖，要求 payload 报告 ADT；尚无完整依赖图、子工具调用或条件步骤。 |
| key | `buildkit/actionkey.py:7-9,40-59` 纳入 node、target、variant、recipe、仓库、输入、上游、补丁、配置、宏、argv、工具、环境、路径映射；`:12-37` 字符串不做 Unicode 归一，`path` 经 `manifest.relative_path` 处理。`pipeline.py:55-61` 的 `key()` 恒为 `None`；单独的 `Pipeline.action_key()` 把声明顺序写入 `config.pipeline_order`，但 CLI 不调用它作为实际 key。 |
| manifest | `buildkit/manifest.py:11-21,34-70`：相对路径；version 1、target、inputs `{path,sha256,kind}`、toolchain `{name,version,sha256}`、有序 macros/patches、outputs `{path,sha256,bytes}`、nondeterministic；不能把敏感值放入字段。`pipeline.py:72` 无条件标记 `adt.random-seed`。 |
| 比较 | `buildkit/compare.py:10-20,23-31,34-70` 验输出文件哈希；只产生 `identical` 或 `different`，`--allow` 不解释差异；CLI 预留 `equivalent` 但没有实现。`conformance.py:8-12,28-34` 是输入 key 对等和 schema 可比断言，不证明构建闭包。 |
| 缓存/入口 | `buildkit/cli.py:18-25,36-50,56-80`：输出必须是新建 `out/` 子目录；`key` 非空才查缓存，发布还需 nondeterministic 为空；`--reproduce` 要求 identical，差异时在写 manifest 前返回 2。`cache.py:35-60,69-90` 校验 blob，发布拒绝非确定 manifest，冲突报错；lookup 不校验敏感性、随机依赖或与本次期望完整输出的绑定（可选 expected_paths，CLI 未传）。 |

最终节点只有 `prepare`（seed+trust+addon）、`definition`（kernel+prelink）、`payload`（含 ADT）、`bootimg`（nuwa 上是 vendor_boot 外层）和 `firmware`（FD）。`kernel`、`prelink`、`adt` 只是概念子步骤，不注册、不单独缓存。默认顺序为 prepare → definition → payload → firmware → bootimg（`buildkit/pipeline.py:11-14`），并校验 definition 在 payload 之前、payload 和 firmware 均在 bootimg 之前；顺序经 `Pipeline.action_key()` 进入样本 key。**当前没有证据要求 nuwa 用非默认顺序**：若外层实际依赖 FD，默认 firmware → bootimg 已满足；实际依赖尚未闭合。若启用需要 kernel 的 `--init-data`（`UniXNU/scripts/unixnu/cli.py:36-40`），须显式声明可用的非默认顺序并消除任何依赖环；声明不同顺序的样本 key 不同，但 CLI 目前不使用它。

## 3. nuwa 现状盘点：实际动作和合并边界

| 动作 | 实际入口、依赖及合并情况 |
|---|---|
| 配置/源码 | `board.toml:5-36,42-78,105-120` 选择组件、defconfig、device patch series、prelink roots 和 IPSW；`feeds.toml:2-6` 固定 SM8550 源。`scripts/package.sh:1-17` 转发 `python3 <base>/unixnu release -D <device> ...`，不是本轮近期增量包的完整等价配方。`UniXNU/scripts/unixnu/cli.py:98-108` 负责解析 feeds 和装配树。 |
| `definition`：内核/归档/prelink | `UniXNU/scripts/unixnu/kernel.py:170-212,254-279` 先 bootstrap 编译记录，再建 archives、编译 XNU，再以 donor kernelcache 与 roots prelink。近期 `scripts/build-nuwa-display-native.py:1716-1726,1768-1830,1888-1961,1978-1980` 单入口产出 native 和 prelink，合并为一个 definition 节点，符合官方不拆原则；它仍须摆脱历史输入。`--device-archive` 是不同模式，不等价于完整近期候选（`:1729-1755`）。 |
| 历史链接闭包 | 给定基线的 `link.filelist` 有 961 项，其中 936 项来自 WSL `/root` 下 2026-11-11 XNU 构建树，另有 16 个归档；这是任务给定的历史盘点，实施时逐项核实，不等于已证明完整来源。`replay_r35` 读取 `commands.json`、filelist、原始 map 和旧 native 对照（`scripts/build-nuwa-display-native.py:1445-1517`），三归档重建开关仍为新基线而非源码闭包。该脚本亦读取历史 provenance（`:1951-1958`）。不可把 936 个旧 `.o` 改名成 external 输入以满足源码唯一真相。 |
| `prepare`：seed/trust/addon | 官方 `--init-data`、`--data-ramdisk`、`--gpu-addon` 在 `UniXNU/scripts/unixnu/cli.py:34-40`；实际是否启用按目标配置。`UniXNU/scripts/bundle-ipsw-trust.py:1-5,19-46` 将静态模块组合为 bundle；当前 ADT `TrustCache` 为 `{0,0}`，运行时加载为空操作，不可把 bundle 存在当作认证成功（`AGENTS.md:55-59`）。`scripts/macos/seed-add-dir.sh:1-10,27-40,72-77` 只是历史 raw seed 原位修改，缺从源码生成完整近期 seed 的工具。无证据证明当前目标需要 GPU addon 或 root-policy bundle，不得默认捏造。 |
| ADT/payload | 官方 `UniXNU/scripts/unixnu/payload.py:104-157,163-196,221-225` 的同一 `build()` 合并 boot args、kernel patch、trust/seed/addon/policy 复制、硬件 DTS 编译、ADT 生成与配置；`devicetree.py:309` 使用 `os.urandom(256)`，不能声称该工具单独调用 ADT。近期 crashcap 路径不同：它不生成 ADT，固定父 ADT 只用于摘要绑定，最终 ADT 从模板内既有 ADT 替换摘要而来。 |
| CHMH/policy | `scripts/build-chmh-only-payload.py:39-45,70-79` 对 kernel、loader、trust、args、parent ADT 算实验 SHA-384，再嵌 ADT；该脚本主体读取旧 FAT/ADT/loader（`:15-27,99-101`），不能直接作为合规步骤。新 kernel、args 或其他绑定输入变化要重新计算；这是实验身份，不是认证。当前空 runtime trust 和 opt-in 策略绕过见 `AGENTS.md:55-63`，不得把生成 bundle 当作认证完成。 |
| `payload` / `bootimg`：现有合并脚本 | `scripts/package-nuwa-crashcap.py:263-269,302-309,348-380` 从所选模板 outer 取 FAT/head/tail；读取 SHA `885094de…` 的固定父 ADT 用于绑定，再仅替换模板 ADT 中的 CHMH digest；复制模板 FAT 后用 `mcopy` 覆写成员。这些是目标 `payload` 的内部动作；`:373-380` 用 `unixnu vendor_boot --stock` 产 outer 并断言 head/tail 与模板一致，是目标 `bootimg` 动作。本路径**不产 boot.img**。旧脚本把两段连续执行，目前无法独立调用；读取四个历史 package（OLD/DSP/FRAME/PIX，按模式选一个）、历史 parser、parent ADT、build-input 和 `.cache` 中 loader/stock。原厂 stock 可作为有来源的 OEM 外部输入重新供应并 pin，其余旧实验产物必须从源码和同次运行产生或由共享工具替代。 |
| `firmware`：FD / 固件 DTB | `board.toml:183-210` 指定 nuwa DSC、FD、预检及 bootimg DTB；`scripts/prepare-nuwa-firmware.py:17-30` 复制固件树的 DTB；`UniXNU/scripts/unixnu/firmware.py:23-75` 在一次 firmware build 内处理预检、EDK II 配置、补丁及 FD。板级 DTS 用于 payload ADT，固件 DTB 另作输入或 preflight 输出，不能混同。若目标消费 FD，必须先由本次 firmware 生成；近期 vendor_boot 路径本身不直接生成 FD 或 boot.img。 |

## 4. 工具注册表草稿

下表的 `{base}`、`{device}`、`{soc}`、`{uefi}`、`{edk2}`、`{run}`、`{field}` 是**实施合同的占位符，不是当前 adapter 支持的模板语法**；由共享步骤从明确的字段构造 argv，非由项目写解析器或 wrapper。只将 `ToolSpec.argv` 中实际需要的 `{workdir}`/`{outdir}` 交给当前 adapter。工具脚本用自身 SHA-256 + 所在固定仓库 commit 作为版本身份；Python 版本探测 `python3 --version` 仅能识别解释器，不替代脚本 hash。下表命令为已检查的实际 CLI 形状或明确标记的拟议接口，不保证已满足隔离输出合同。

| 逻辑名 | kind、路径及 argv / 签名 | 版本探测与输入字段 | 状态 |
|---|---|---|---|
| `prepare` | **缺口**，kind 待共享层实现。现有工具候选：cli `python3 {base}/scripts/bundle-ipsw-trust.py {run}/prepare/trust.bundle {ipsw_static_trust}`；seed 候选 `python3 {base}/unixnu runtime -D {device} --out {run}/unixnu --config {local_config} --init-data`。 | `python3 --version` + 脚本 hash；`board.payload.*`、IPSW pin、seed recipe、可选 addon | 没有已证实的单工具完成近期 seed+trust+addon；runtime 对近期 seed 的适用性和 kernel 前置依赖未证，由共享步骤编排，不能注册项目自写步骤。 |
| `definition` | **缺口**。现有原子候选 `python3 -B {device}/scripts/build-nuwa-display-native.py --base {base} --cpo {current_cpo} --linker-dir {linker_dir} --r35-dir {historical_r35} --cpu-only --no-software-vsync --candidate --out {run}/definition`；含旧目录仅供诊断，**禁止注册进新链**。替代候选是 `python3 {base}/unixnu build kernel prelink -D {device} --out {run}/unixnu --config {local_config} --local-module soc:sm8550={soc} -j {jobs}`，但能否构建近期候选和输出路径须闭包完成后确认。 | `python3 --version`；另钉 clang/ld/llvm-ar 的 `--version` 和二进制 SHA；输入 `board.kernel.*`、XNU pin、补丁与宏、donor kernelcache | 官方入口存在，但不等价于近期自定义 replay/prelink；需要共享步骤使用已审工具并补齐源码。 |
| `payload` | cli 候选 `python3 {base}/unixnu payload -D {device} --out {run}/unixnu --config {local_config} --kernel {run}/definition/kernel.macho --trust-cache {run}/prepare/trust.bundle --data-ramdisk {run}/prepare/seed.img`；末两参数仅相应输入启用时提供。ADT 在内部产生，`ctx.adt` 为实际输出相对路径，manifest 记录其摘要并按当前合同标 nondeterministic；实施时按工具输出位置确认。 | `python3 --version`；基座/脚本 hash；`board.payload`、`board.payload.adt`、`device_tree`、OS profile、seed/trust、内核 | 原始工具存在；不得凭空假定它已产生近期 CHMH；需要共享层受审配合 CHMH 和输入隔离。 |
| `bootimg` | cli `python3 {base}/unixnu vendor_boot --stock {stock_vendor_boot} --ramdisk {run}/payload/payload.img -o {run}/vendor_boot.img -D {device} --out {run}/unixnu --config {local_config} --local-module soc:sm8550={soc} -j {jobs}`。 | `python3 --version` + 基座脚本 hash；stock、head、tail 各自 SHA-256、同次 payload hash、分区格式与预算、`--local-module` 的源码身份 | **共享层答复已确认**该槽可承载 vendor_boot，不新增逻辑名；当前实现无格式参数，现有设计表仍写 `boot.img`，合同扩展须评审。命令存在，但尚无 nuwa 注册及完整输入校验。 |
| `firmware` | cli 候选 `python3 {base}/unixnu firmware -D {device} --out {run}/unixnu --config {local_config} --uefi {uefi} --edk2 {edk2} --target DEBUG -j {jobs}`。 | `python3 --version`；另 `clang --version`、EDK II build/BaseTools 的版本及 hash；`board.firmware.*`、OEM Binaries、UEFI/EDK2 pin | 工具存在；按真实依赖安排顺序，并证明 FD 属于本次隔离构建。 |

仅上述五个逻辑名可注册。`ToolSpec(kind="python", func=...)` 只可用于已存在、可独立调用且不实施项目步骤的工具；项目不得以 `func(ctx, **kwargs)` 编排多个动作。`scripts/build-chmh-only-payload.py:39-45` 的 `digest_material(inputs)` 仅是 payload 内部算法参考，不是节点，其 main 读取历史产物；addon/root-policy 仅在目标实际启用时由 prepare 输入覆盖，不另立节点。脚本没有独立 `--version` 时固定脚本 hash/commit 和解释器探测，不臆造版本参数。

## 5. 输入闭包及保密规则

| 步骤 | 明确输入 / pin | 敏感和待补项 |
|---|---|---|
| 共通 | `board.toml`、`feeds.toml`、`configs/nuwa_defconfig`、`patches/xnu/series` 及展开后的有序补丁、全部被选组件源码与子模块、脚本、环境和工具链；每个文件内容 hash，仓库固定 commit 且记录 dirty diff。SM8550 `a9f45dc60c035084b95463781538380f4c3606c9`（`feeds.toml:2-6`）；基座和组件以实施时实际 clean commit/子模块锁为准。 | `AGENTS.md:69` 的基座是历史固定记录而非本次核验；构建前验证 pin、dirty 文件及配置合并结果。源码树不可指向旧对象目录。 |
| definition | iOS profile `xnu_revision=1b191cb58250d0705d8a51287127505aa4bc0789`、版本 8796.141.3（`UniXNU/profiles/os/ios-16.7.16-20H392/profile.toml:1-7`）；展开 `board.kernel.archives`、prelink roots/slide；每个有效宏及其值与 opt-in patch 独立记录，特别是 root-auth、trust-init、exec-policy 三个开关，禁止从 stage-5 配置推断近期值。 | donor 解压 kernelcache SHA-256 `2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`（同 profile `:35-41`）；原始 `kernelcache.release.iphone10b` 成员 SHA 在 `board.toml:119-120` 标明缺失，需从可信原件核定后写 schema，不能把解压 hash 当原始 hash。Apple 输入及派生件本地 `out/`，不入共享缓存。 |
| prepare | `DeviceTree.d22ap.im4p` SHA `480e8b0888949b4128b7aa2cd254497581c69e1bafa596a760b2fa955a8a6368`；`087-86698-044.dmg.trustcache` SHA `63e01c03b31e1532a5581a24865490673f0b5c297b0199fe0095637c6100ef4b`（profile `:22-31`）；bundle SHA `367e051548f9f0407fa9fe9d40007fa4e7c5ff27c45f5a7a30cedf344e24d98e`（`board.toml:146-151`）。 | seed 如由 OS/Cryptex 派生，其 `087-86698-044.dmg`、`087-86593-047.dmg` 的成员 SHA 尚未在该 profile 固定（profile `:22-28,97-99`）；按实际使用补齐，记录制作配方及输入树权限、ACL/xattr 等，不把历史 seed 当源码。私钥若选 owner 签名只从本地秘密输入读取，永不入库、缓存、日志或 manifest；不要求无签名目标提供密钥。 |
| payload/identity | `dts/nuwa.dts`、SoC DTSI、`board.toml:86-103,122-151,160-181` 的 product/ADT/payload 字段；同次 kernel、trust、可选 seed/addon/policy、kernel args、loader、parent ADT；CHMH 对确切实际字节重算。 | `--unique-chip-id` / `UNIXNU_UNIQUE_CHIP_ID` 是设备标识，仅通过本地受控输入传递，不输出值或可逆指纹；新生成 ADT 的 `random-seed` 每次新取且不记录值，固定父 ADT 的重绑路径不重新生成随机值。`chip_id` 是 board 记录的软件身份，不等价于设备唯一 ID。 |
| firmware/bootimg | `board.firmware.{config,dsc,fd,preflight,submodules,patches,packages,defines}`、`board.bootimg.dtb`、UEFI 与 EDK II clean commit/递归子模块、clang/SDK/工具链；nuwa OEM `Binaries/nuwa/**` 清单总 SHA `6cff995a23b458bcbee0518dbe9b9d74eeea388e410b17413c913a361e702cab`（`proprietary-files.txt:1-4`）。 | OEM 文件许可未核实；本地输入不入共享缓存或外发。`SOURCE_DATE_EPOCH` 的选择也进入 key；本次未核验 UEFI/EDK2 实际 pin、FD 可重建性。 |
| bootimg | 原厂 vendor_boot 原件、来源/大小/SHA、解析出的 stock header 和 tail 的偏移/长度/各自 SHA、分区格式参数、同次 payload。历史脚本固定 stock SHA `5ad2a9dc751870fa3c367fa2833582147541f5b62b880dcbdf525003ad68cc23`（`scripts/package-nuwa-crashcap.py:355-357`），仅是该原件的记录；header/tail SHA 尚待从确认原件计算，不得猜值。 | 原厂镜像仅本地受控输入；模板片段作为普通 `inputs[].kind` 登记，来源、大小和偏移/长度放经评审的附加元数据或本地报告（当前 schema 仅强制 `path/sha256/kind`），使用前实际校验。禁止把包含 Apple 派生件的 payload/outer 放共享缓存；loader 不读取 `.cache/boot-stage12-v4-r4.img` 作为新输入。 |

manifest 的普通输入只记录允许公开的相对逻辑路径和 SHA；敏感值及设备相关 hash 不放 manifest、key、日志或报告。对无法安全表示但会影响输出的秘密输入，不生成可复用 key，强制不查不写缓存；不得为了 key 对等泄露秘密或假装其不影响结果。

## 6. 五步骤对照和拟议共享改造

| 共享步骤 | nuwa 覆盖 | 接入判定 |
|---|---|---|
| `prepare` | trust 打包、seed 生产、可选 addon | 覆盖多个动作，但现有单 ToolSpec 无编排；`--init-data` 若依赖 kernel，须由共享层解决节点依赖次序，不能拆出独立 seed 节点。 |
| `definition` | XNU bootstrap/archives/compile + donor prelink + 必要的目标补丁 | 作为一个合并动作可对应；现有 replay 不合规；恢复源码闭包并证明新构建的 prelink/ABI 后才替换。 |
| `payload` | ADT 内部生成或重绑、config、trust/seed、FAT 和 CHMH | 输出 `payload.img`、ADT 及成员摘要；现有近期脚本与外层组装相连且依赖历史模板，须取得可独立执行的合规 payload 工具。 |
| `firmware` | preflight + EDK II + FD/固件 DTB | 单一现成工具可对应；若其他节点实际消费本次 FD，则按依赖先运行。 |
| `bootimg` | 同次 payload + OEM stock → vendor_boot 外层及 header | 沿用 `bootimg` 名称并选 vendor_boot 语义；stock header/tail 各自 SHA 是输入边，不新增节点。 |

拟议依赖：默认顺序可用于当前已知边，`payload` 消费所需实际输出并内部生成 ADT，`bootimg` 消费本次 payload 与 stock 外层。`--init-data` 如需 definition 而 definition 又绑定 seed，必须先消除真实依赖环，不能读旧产物破环；loader、FD 与 CHMH 也按实际消费确定次序。当前顺序校验未覆盖所有真实依赖，完整依赖及输出/保密校验仍须补齐；未经评审不改共享层。

## 6A. 官方阶段 → 五节点映射及共享接口

依据 `enuma/UniXNU-enuma/docs/build-system-design-20261201.md:11-35,81-89,105-107`；左列是官方 `release` 阶段，不是项目步骤。下表的“缺”指 nuwa 当前落地接入或验证缺失，不否认已有命令；有缺项时不能称接入完成。

| 官方阶段 | 对应产物节点 | 状态 | nuwa 接入 |
|---|---|---|---|
| `deps` | 无独立节点；实际 seed/trust/addon 归 `prepare` | 缺 | 固定并核验 feeds、IPSW 和工具；近期 seed 闭包与五槽注册尚未落地。 |
| `preflight` | 各节点的输入检查；固件 preflight 归 `firmware` | 缺 | 固件复制脚本存在，但共享节点的全输入/sha 校验及同次输出闭包未完成。 |
| `patches` | `definition` 的输入 | 缺 | `patches/xnu/series` 存在；近期 replay 中全部实际源码差异、顺序和宏尚未闭合并进入 key。 |
| `build` | `definition`；固件构建为 `firmware` | 缺 | kernel+prelink 保持同节点，当前历史对象重放不合规；FD 源码闭包及独立隔离输出待验证。 |
| `pack` | `payload` + `bootimg` | 缺 | ADT 是 payload 内部子步骤，nuwa 的 `bootimg` 产 vendor_boot；旧脚本两段不可独立调用，缺等价 CHMH/干净 FAT 和共享节点语义。 |
| `verify` | 各节点内检查 + `compare.py`，无独立节点 | 缺 | 历史外层检查存在；新链未接全部成员/header 校验，比较器尚无 `equivalent`。 |

## 6B. 共享层答复与对应动作

以下结论为共享层答复；代码与文档事实以本次 `4a84c640` 只读检出为准，不代表接入或评审已完成。

| 问题 / 已确认结论 | nuwa 侧具体动作 | 验收 |
|---|---|---|
| Q1 `bootimg` 可承载 vendor_boot，不新增逻辑名。依据 `buildkit/adapter.py:36-46`；共享层答复引用 design 节点契约 `585f6700` 起。 | 登记工具及 `vendor_boot.img` 输出；将“外层镜像组装、项目决定格式”的最小文档合同送共享评审。当前 HEAD 的 design `:88` 仍写 `boot.img`、FD/DTB/shim；不把答复误写成文档已改。按动作 A 核实头尾。 | 共享合同获评审且输出登记、格式、偏移及外层检查均吻合；无法解释的字段改动阻断。 |
| Q2 两槽可注册同一可执行文件、以子命令区分；`pipeline.py:63-70` 分槽调用、`adapter.py:36-46` 不限定工具唯一性。 | 按动作 B 检查能否独立执行 payload 与 outer；项目不自带步骤编排，不把现有脚本直接声称可拆。 | 两段独立成功并对照实际同输入成果；若不可拆则按 B 原子 target 处理。 |
| Q3 header/tail 是普通模板输入，可用 `inputs[].kind` 标识，无需专用字段。 | 固定 stock 来源、大小和 SHA；分段时另记录 header/tail 偏移、长度、SHA，实际读取前重算验证；`--local-module` 解析出的 commit/内容及实际消费者身份也入输入校验与样本 key。 | 修改一个字节、错误长度/偏移/来源或不匹配模块 pin 时构建失败；合法输入与报告一致。具体附加元数据不冒充已存在的必填 schema。 |
| Q4 完整动作在受控闭包下可重复且可安全复用，才可条件性标 deterministic；不是仅看随机 API。 | 按动作 C 两次独立构建；默认 `Pipeline` 仍标随机（`:72`），通过经评审的通用 target 声明真实状态；更改 Pipeline 的声明和传播接口须共享评审。 | 未通过 C 或安全评审前保持 nondeterministic；绝不固定本应新鲜的熵，真实随机下游不复用。 |
| Q5 `Pipeline.key()` 仍返回 `None`；独立 `action_key()` 和 `assert_key_parity()` 可用。 | 仅做第 8 节的样本级 key/parity 与顺序负例，不启用流水线缓存。 | 样本内容及预期结果一致；只有 key 接线、完整快照/闭包和独立复跑均完成才升级为流水线级。 |
| Q6 比较器没有 `equivalent`。 | 对 `different` 保留原始 verdict 和 hash，另出完整差异字节范围及 ADT→FAT→outer 传播报告交评审。 | 不得私自把 `different` 改为等价；存在未解释字节则不作等价结论。 |
| Q7 真实项目使用 `--cache off`。 | 补输入闭包、构建前输入快照、随机污染传播、来源/权限、完整输出集合/类型/权限、命中后再验证；shadow 仅允许隔离环境有限观察。 | `off` 不读写缓存；当前默认 Pipeline 的 shadow 因 key 为 `None` 只记录 `ineligible`，不是命中率预测；未完成门禁不切 `on`。 |
| Q8 节点文档矛盾已由 `4a84c640` 修正：`build-system-spec-portable-20261201.md:53-69` 五节点，`kernel`/`prelink`/`adt` 是子步骤；答复称 `build-refactor-steps:217` 已改为 `definition`。 | 将 kernel+prelink 保持在 `definition`、ADT 保持在 `payload`，不注册、不单独缓存子步骤。 | 审查实际注册表和缓存条目只有五节点；不凭既有动作命名认定接入完成。 |

### A. 外层不变区域离线核验

`UniXNU/scripts/unixnu/vendor_boot.py:87-115` 会按新 ramdisk 重写 header 大小/地址、ramdisk 表项及 AVB footer 的偏移等；`scripts/package-nuwa-crashcap.py:380` 要求新 outer 的整个 head/tail 与**模板 outer**一致，不能由工具说明直接推出。实施时只读解析 stock、模板和本次实际 outer，记录版本、总长、页大小、ramdisk、DTB、table、bootconfig、vbmeta/footer 的偏移/长度和逐段 SHA，并分别比较 stock↔产物、模板↔产物。对每个差异记录绝对范围、相对字段、旧/新值及原因；字段移动按解析后的内容比较，空洞/对齐和全部未覆盖范围也要计入。验收：明确列出逐字节确实不变的区域；如果要求完整 head/tail 相同，则逐字节相同才通过，否则记录首个变化并阻断旧断言、交评审确认新的范围，不能自行弱化。模板仅作为只读对照证据，不作为新构建输入；该检查本次未执行。

### B. payload / bootimg 切分与原子退路

建议切分点是 `scripts/package-nuwa-crashcap.py:194-350` 的 profile/参数、kernel 检查、seed 检查（`require_*`、`disposable_seed`）、模板成员解析（`regions`、`files`）、boot args 转换、`digest_material` 和 ADT CHMH 重绑，与 `:358-370` 的 FAT 内容写入一起归 `payload`；输入为已声明的本次 kernel、合规同次父/模板 ADT、FAT 来源、trust、loader、seed、args 和适用选项，输出 `payload.img`、ADT、成员及绑定报告。`:355-357,371-380` 的 stock 校验、`unixnu vendor_boot --stock`、outer/head/tail 检查归 `bootimg`；`:381-419` 的 FAT 成员、CHMH、空间与 readback 审核按其真实输入分配给 payload 或最终 outer 验收。历史 `--crashframes/--pixsig/--*-template` 等隐式选择和历史 `audit2.py` 不能直接成为新构建输入；将其含义映射到显式来源与受审共享工具。

落地后先以新目录独立执行 payload，检查退出状态、ADT/CHMH、FAT 成员及完整输出；再单独调用 `python3 {base}/unixnu vendor_boot --stock {stock} --ramdisk {run}/payload.img -o {run}/vendor_boot.img -D {device} --out {run}/context --config {local_config} --local-module soc:sm8550={soc} -j 1`，重解析 outer 并验证嵌入 FAT 与 payload 原始字节一致。以同一明确输入和受控非随机条件，将新产物与旧路径**只读基准**的完整 FAT 成员、ADT、外层及 SHA 对比；仅全字节一致称一致，随机或时间差异保留 `different` 及完整解释。旧路径依赖历史 out，因此不能把旧 outer、FAT、parser、父 ADT 当作新链输入，也不能声称在无历史输入条件下可直接重跑旧脚本。若某部分不可拆，保留完整原子动作并通过**共享层提供的通用 target** 整体执行、声明输入输出并禁止伪造独立节点/缓存；在符合源码闭包前仍为 blocked，不在 nuwa 自写步骤或用旧产物绕过。

### C. ADT deterministic 的前置证明

在合规源码闭包和共享入口落地后，以同一固定源码、补丁、工具、所有绑定输入及允许稳定重用的 ADT 来源，连续两次冷构建到不同新目录，不能固定本应新鲜的熵。以下为**待实现入口与输出位置的命令模板，不是现存可运行命令**；`<ENTRY>`、`<TARGET>` 和 `<ADT_REL>` 实施时据实际接口替换：

```sh
python3 <ENTRY> --target <TARGET> --cache off --out out/nuwa-adt-a
python3 <ENTRY> --target <TARGET> --cache off --out out/nuwa-adt-b
cmp -- "out/nuwa-adt-a/<ADT_REL>" "out/nuwa-adt-b/<ADT_REL>"
sha256sum "out/nuwa-adt-a/<ADT_REL>" "out/nuwa-adt-b/<ADT_REL>"
```

两次构建及 `cmp` 均 exit 0、SHA-256 完全相同，且 manifest 记录的 ADT 摘要与实文件一致，才证明该样本逐字节相同；再核查完整动作闭包、安全复用语义及两个 run 的来源/环境，完成共享评审后才能声明 deterministic。改 kernel、loader、trust、args、父 ADT 各一项还须检验正确重绑。两次相同本身不证明未来确定性或缓存资格；其中若含新鲜随机值、设备标识或 Apple 派生数据，仍执行相应不可复用及禁止共享缓存规则。任一前置证明缺失或失败，保持 nondeterministic，payload 及实际消费者不复用。

## 7. 迁移阶段与准入

以下为粗略工程量（人日，未包含等待外部输入、审查或长构建），不是已测工期；每阶段先固定 clean 源码和所有外部输入，缺项即停在该阶段。

| 阶段 | 内容 | 退出判据 | 估算 |
|---|---|---|---|
| 0 源码闭包 | 从 filelist、commands、archives、编译记录和派生工具倒查所有对象的仓库 commit、源文件、patch、宏、SDK 与编译命令；将脚本内字符串替换转为可追溯候选补丁；核定原始 IPSW/OEM pin。 | 从空输出、固定源和外部原件完整重建全部实际所需对象/归档；不读历史 `out/`、WSL 旧 `.o`、历史模板；输入与构建日志闭合；ABI/符号与选定基线经审核。历史字节不同明确标新基线。 | 5–15 人日，受缺失源码/工具影响无上限。 |
| 1 单入口 | 经共享评审补齐共享步骤、注册表输入及顺序；项目仅注册工具和提供字段；输出唯一 run dir，缓存强制 off。 | 一条 buildkit 入口从干净输入完成全部启用步骤并产 manifest、实际 ADT/FD/选定的 boot 或 vendor 输出及验证报告；无项目步骤实现、无旧产物读取；失败无成功报告。 | 3–7 人日，依赖共享层评审。 |
| 2 补丁化 | 将近期 replay 的 source 改写、宏与需要的驱动变更整理为有序 source patches，保留 opt-in；CHMH、policy 和 seed 绑定输入显式化。 | 补丁能在固定源码干净应用/重建，宏和补丁列表与日志/manifest/key 一致；审查 ABI、启动链等需 `deep_reviewer` 的改动；不以历史二进制替代源码。 | 4–12 人日，依赖基线复杂度。 |
| 3 输入标准化 | 固定 IPSW 成员/外部文件 sha256、工具与 SDK 身份、路径映射、seed 规格、敏感输入策略；执行 key 和 manifest 双跑。 | 每个字节影响项有 pin 或显式秘密不可缓存分类；改一个关键输入 key 改变，随机传播与秘密泄漏负例通过；比较器按第 8 节给真实 verdict；cache 保持 off，除非共享资格门禁经审。 | 2–5 人日。 |
| 4 历史归档 | 将旧 replay/旧 package 的**引用关系和实验记录**标历史，主入口不再引用；保留原文件和历史产物，不做删除。 | 全仓新入口依赖审计不引用旧 out，回归测试只用受控本次输出；未完成的输入和历史差异列明；主控接受后才标迁移完成。 | 1–3 人日。 |

阶段 0 与 2 可交错，但不得以“先把历史对象登记为 external”代替 0；历史 `docs/nuwa-build-refactor-plan-20261201.md` 中 external 936 项方案与本任务无历史产物输入约束冲突，只可作盘点线索，不采用其缓存/准入路径。

## 8. 等价性及拟执行自测

1. **样本级而非流水线级**：为同一 nuwa board、XNU pin、补丁和宏构造两份不含秘密的完整样本字典 `a`、`b`，并固定 recipe、工具链、SDK、外部文件 hash、argv、环境、上游身份、路径映射及 `config.pipeline_order`。在共享包导入根调用 `from tools.buildkit.conformance import assert_key_parity; from tools.buildkit.actionkey import action_key; assert_key_parity(a, b); assert action_key(**a) == action_key(**b)`；该步骤不要求先构建，不证明真实输入闭包。**仅板/pin/补丁/宏相同不足以推出 key 相同**。不同工作目录须映射成相同规范相对路径，不归一任意字符串。
2. 样本分别改变一个补丁字节、宏、donor hash、工具 hash、argv、上游身份或有效节点顺序，断言相应 key 改变；直接调用 `action_key()` 时须把顺序显式放入 `config.pipeline_order`，或调用 `Pipeline.action_key()`（`pipeline.py:58-61`）。检查默认顺序与合法非默认顺序 key 不同、违反依赖顺序的 Pipeline 被 `validate()` 拒绝。对含设备唯一值/随机输入或其传递消费者，不生成可复用 key、不执行 lookup/publish。
   升级为流水线级的前提是共享层完成真实 `Pipeline.key()` 接线、受控输入快照和完整闭包、顺序/变更负例以及安全资格检查，并经独立 verifier 复跑；当前 `key()` 恒为 `None`，样本 parity 不能证明流水线缓存。
3. 对两次本次新输出调用 `python3 -m tools.buildkit.conformance --manifest out/<run-a>/manifest.json --manifest out/<run-b>/manifest.json`；再 `python3 -m tools.buildkit.compare --baseline out/<run-a>/manifest.json --candidate out/<run-b>/manifest.json --json out/<new-report>.json`。实际模块导入根应是共享包所在目录，实施时确认；比较器先核输出文件的大小和 SHA。
4. 有新鲜 ADT random-seed 时，其 ADT、含 ADT 的 FAT、vendor_boot，以及包含该数据或依赖该数据的其他下游预计返回 `different`，不是失败的可忽略差异，也不是 `equivalent`。比较确定性节点的独立 manifest/字节可得 `identical`；当前单次 Pipeline 总 manifest 含随机输出，必须经共享层评审后提供可分离的节点证据。`--allow` 和 `--reproduce` 不提供语义等价绕行。
5. 固定父 ADT 路径仅在新链具备来源合规的同次输入后，固定全部绑定输入分别重建两次，检查 ADT、payload 和外层原始 hash；逐项改变 kernel、loader、trust、args 或父 ADT，检查摘要正确重绑及相关节点重建。该测试不使用历史模板作为构建输入，也不证明可缓存；当前 `Pipeline` 是整条流水线单个 `NodeResult`，不具备五节点独立缓存，需共享层评审实现。
6. 如需 `equivalent`，依赖共享层实现、评审及负例覆盖结构化差异和完整下游传播；此前只报告 `different` 与经本地审核的差异说明，不改写 verdict。历史产物若只作只读比较基准，应另行说明与源码新基线不一定逐字节等价，且不能被构建过程读取。

## 9. 阻塞、风险与不做事项

- **比较器缺口**：`equivalent` 未实现；坚持字节比较和真实 `different`，不得以 `--allow` 放行。独立格式语义比较只能作为待共享评审的未来能力。
- **缓存资格缺口**：lookup 前未验证秘密、Apple 派生件、随机下游与期望路径。真实项目一律 `--cache off`；`shadow` 只允许隔离环境的有限观察，当前默认 Pipeline 仅记 `ineligible`，不是命中率预测。待共享层实现并测试数据分类、输入快照、传递闭包、来源/权限、输出集合/类型/权限及命中后再验证，再单独决定可缓存范围；Apple 派生件、设备标识、私钥及包含它们的产物永不进入共享缓存。
- **其他缺口**：`Pipeline.key()` 恒为 `None`；五槽只是壳，无法合规承载多工具或分别缓存；默认顺序已满足 firmware → bootimg，但 seed 可能依赖 kernel，真实依赖尚未闭合；历史对象、旧 CHMH 与模板缺源码闭包；官方 stage-5 配置不自动等价近期候选；工具可执行位、输出隔离、IPSW 原始成员 pin 和真实 seed recipe 均待核验。产物不能因脚本完成即视为启动或认证通过。
- **不做**：本方案不实现、不构建、不连接设备、不提交；不改 enuma 仓和共享层（未来仅允许经评审接口扩展）；不引入 DSL 或通用输入解析器；不删/覆盖历史产物，不动已消耗 claim；不复用其他板的身份、镜像或参数；不外发私钥、设备标识、Apple 派生件。

本次仅静态阅读，未运行上述构建或测试；方案落地后由主控安排复核与独立 verifier，任何设备动作仍须当轮授权。
