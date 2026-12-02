# nuwa UCRT 容器定向修复 — 2026-11-29

## 2026-12-01 DataArk 保留策略（待同一 deep_reviewer 复核）

用户转述 `deep_reviewer` 对上一候选判 **FAIL**：按六键不匹配自动
覆盖会丢失 daemon 写入的真实状态和额外键。本修订取代下文所有自动
覆盖策略；保留原字节优先于自动修复。

| 状态 | 行为 |
| --- | --- |
| `created` | 缺失时独占创建，写入六键模板并完成属性、fsync、close。 |
| `exists` | 已有内容六键均匹配，不改内容；竞争复查不改属性。 |
| `drift` | 已有内容缺键、值不符、解析失败或超过读取上限；不写、不截断、不改属性，附 `why`/`ext`/`k`。 |
| `attrs` | 已有内容六键均匹配但属性不符，修为 501:501/0600，fsync 成功后报告；内容不变。 |
| `err=<n>` | 查找、读取、创建或同步等失败，不称成功。 |

`O_EXCL` 返回 `EEXIST` 后仅只读复查：不写内容、不修属性，也不触发
强制迁移。默认 `NUWA_ARK_FORCE_MIGRATE=0`，已有文件无法进入内容
写入路径；包括前次创建失败留下的空文件或前缀，之后也只报 `drift`。
`attrs` 根据读取快照判断；现有 claim 不排除其他写者在读取后、
属性修复前修改同一 vnode，因此不能证明修复时内容仍匹配。
已有缺失或不匹配的激活字段不会自动恢复，daemon 可能继续失败。
人工处置应先在获得当轮授权后只读取证并备份，确定其来源和需保留的键，
再由用户决定如何恢复；本候选不自动删除、覆盖或 reset。

可选 `NUWA_ARK_FORCE_MIGRATE=1` 仅用于明确需要的一次性旧模板迁移，
正常候选不得开启。它只接受完整的 279 B 旧版本模板逐字节相等：
历史对象 `out/nuwa-ark-daily-20261130-build/nuwa_data_mount.o` SHA-256
`b8f28c4373c26881ab14949218a44c91e4fd485324aaa573051b2daaa8feb740`
中提取的模板 SHA-256 为
`7e837aa143021bfe091e2e72733364e5ae3306bfbf11bf78e2a547e2665cf2f8`。
开启后对非竞争目标比较持有 vnode 与打开对象及 mount，并在截断前重新
读取和比较全部旧模板；成功覆盖、设置属性和同步后报 `migrated`。
这不是原子迁移：复查后仍不能排除其他写者修改同一 vnode。必须先
备份并确保写者已停、获得同一深审和当轮设备授权；迁移完成后改回
默认构建。开关不会自行关闭，失败可能留下空文件或前缀。

## 2026-12-01 六键 XML 类型修订

原则：**认不出不等于符合**。根字典中三个字符串键只接受 `string`
及期望内容；三个布尔键只接受自闭合 `true`/`false` 及期望值。
有完整值元素但类型或值不符报首个 `why=v<n>`；缺键报 `why=m<n>`；
不闭合、键值不配对、未知元素或标量内容无法识别时报 `why=p`、
`ext=?`。结构不可信优先于 `v/m`。此前额外键中的
`<real>not a real</real>` 被误报 `exists`，现有 host fixture
观察为 `drift why=p`（self-checked）。

扫描器仍是有界子集，不是完整 XML plist 实现：文件最多读取 4096 B、
嵌套最多 128 层；支持 UTF-8、可选的 XML 1.0 声明、无内部子集的
DOCTYPE，根 `plist` 只支持可选 `version="1.0"`。额外值支持字典、
数组、字符串、布尔、整数、real、base64 data 和
`YYYY-MM-DDTHH:MM:SSZ` 日期；数字文本最多 63 字符。其他合法但不受
支持的编码、标签属性或值格式也会报 `p`，默认保留原文件；
不能将此子集描述为完整 plist 解析。布尔值检查
真实元素；bplist 沿用原有结构验证、根字典计数和 `0x08/0x09` 标记。
身份校验、属性修复及 fsync 路径不变。额外 data 解码复用现有
一次性 claim 的静态暂存；设备运行、深审及独立 verifier 均待完成。

## 2026-11-30 重建输入开关（self-checked）

历史 UFS 归档在清理后缺失，用户选择的新版副本及重建 PMGR 归档与旧值
不同；原 r35 控制链接按字节比对和旧 UFS 哈希门禁因此不能直接使用。
`scripts/build-nuwa-display-native.py --inputs-rebuilt` 默认关闭，必须同时
使用 `--r35l-dir` 和 `--data-v1-retained`。开启后仅接受下列已确认的
归档，大小或哈希不符、任一必需文件缺失均拒绝：

- UFS：522416 B，`a2fc296d63d7840a79a897052ab6eb0726e0267296c44a02befd117f12709425`，
  来自 `out/nuwa-cfx-sbw-20261130-build/nuwa-retained-persist/`。
- PMGR：244984 B，`91127cc9973a732246107685ffbb7edea47ccf5196fb0699a8716c05ce83522e`，
  来自 `scripts/build-nuwa-platform-power.py --out out/nuwa-power-restore-20261130`。
- RamBlock：324848 B，`330db715be981edcfab6744272ee7887bf0a953988c2c126b70909e975728f9c`，
  来自 `out/nuwa-cfx-sbw-20261130-build/libNativeRamBlock.a`；仅替换控制
  链接中的旧归档，后续候选仍按原配方重建并校验。

开启时核对原始清单的 961 个对象和控制链接的其余文件；950 项采用固定
provenance 记录，其余 11 项及少量附加输入采用本轮快照哈希。快照与
可用副本一致不等于历史独立认证。具名库的搜索目录若有同名 `.dylib`
或 `.tbd` 则拒绝，以免绕过锁定的归档。clang++、clang 包装器、
cross-clang 和 `llvm-nm` 固定为本机快照，`XNU_CLANG_DROP_FLAGS` 必须
为默认值；工具快照也不证明与历史构建环境相同。控制链接改查 ARM64 Mach-O、
段和节的顺序及保护、固定段地址、范围及重叠、既有全局符号数量及
关键符号的类型和所属段/节；
不比较全部字节、符号地址或旧 map，不能证明其余代码语义不变。
原 ABI、符号清单、CHMH、FAT 及其他门禁未关闭。默认模式仍使用原始
哈希及逐字节控制比较，不自动降级。

构建日志、`build-report.json` 和 `rebuilt-inputs-audit.json` 首部警告
“新基线，不可与上次已验证内核按字节等同”；两个 JSON 记录三个归档的
实际哈希、字节数、来源及控制结构审计。新基线只表示不能复用旧内核
的字节级验证或上机结论，不是认证、硬件或运行时通过。

缺失的 `storage-bindings.o` 和 `BootProgressObserver.o` 均从上述 UFS
归档取回，与历史记录的哈希一致。`build2` 控制链接仍因新版 UFS 引用
而旧 RamBlock 不定义 `_nuwa_data_persist_open_why` 失败。新版 RamBlock
定义了 UFS 引用到的两个 RamBlock 符号；UFS 同时定义新版 RamBlock
引用的 17 个交集符号。这只检查符号存在性，不证明 ABI 或运行时行为。
`build3` 控制链接及结构审计完成，但候选归档在原有 UFS 符号清单检查
停止：四个预期新增符号在新 UFS 基线及候选中均各有一次定义，原检查
按基线加新增数要求各两次，错把相同的定义计算成两份。

现改为对最终候选链接的全部 filelist 对象、直接对象、force-load
归档以及按搜索路径解析的具名静态库用 `llvm-nm` 逐成员统计全局及局部
定义：每个要求的符号必须恰有一个定义，零个或多个均拒绝，重复时列出所有来源。
唯一来源还必须是本轮候选 `libObserveNativeUfs.a[NativeUfs.late.o]`；
其他来源即使唯一也会被拒绝并报告。
归档即使含未被按需提取的成员也全部统计；无法安全解析的库选项、
响应文件或涉及目标符号的链接器 alias 均拒绝。候选归档的其他导出仍
按原清单比较，最终生成的内核还必须再次各有一次定义。默认模式和
`--inputs-rebuilt` 使用同一判据；前三个 UFS 行符号在 Data 候选中
必需，第四个写失败符号在 retained 模式中必需。

宿主 fixture 覆盖正确来源、缺失、其他归档补足缺失、错误成员、跨输入
重复、最终内核符号缺失和两种模式的一致性。任何上机仍须当轮授权。

## 2026-12-01 build4 主机候选（self-checked，深审有条件）

`--inputs-rebuilt` 构建及同 seed daily 打包均 exit 0。984 个候选链接
输入中的四个目标符号及最终 kernel 中均各有一个定义，逐项来源见
`out/nuwa-cfx-ark6-20261130-build4/link-symbol-inventory.json`。

- kernel：52277248 B，SHA-256 `94294319188b8351d6601018fc27af4e5b6fd70a123f0f472a7651db31c2e62c`。
- `out/nuwa-cfx-ark6-20261130-package4/vendor_boot.img`：100663296 B，
  SHA-256 `896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`。
- payload：67108864 B，SHA-256 `1eac86e31aa7488c12ad9afde326e8da4937bbd1e9c36c0d3b423f91696b1bbc`。
- 新 CHMH SHA-384：`5d0501dde8a54e3d19181d064072e483cb3b31062b40a11dbdb65d26bd81dc405baaf6d37187cde5b4df6c3b9ae35bd6`。
- seed SHA-256 `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`；
  outer 回读的 seed 与输入一致，reset 参数未启用。

打包器 `--audit-only` 和 `fsck.fat -vn` exit 0；实际 renderer 与 host
fixture 生成的源码一致，完整 12 行预算下 ARK 紧随 UCRT。新基线不
继承旧内核的字节级或上机结论；认证仍 NOT REACHED。

### 刷写前条件

用户转述 `deep_reviewer` 对 outer
`896c3a3fbeaf17f03ce1cc9a47e1d639c777b02e947fa148deae7f39e758c80b`
给出 **PASS WITH CONDITIONS**：条件为（a）符号门禁堵漏、（b）PMGR
代码级对比、（c）最终 outer 回读核对、（d）以下风险接受。条件
（a）至（c）的结果见下，均为 self-checked，最终 diff 的复审及独立
`verifier` 待主控确认；风险接受不是设备写入授权。

用户当轮回复原文（2026-12-01，本会话）：「接受风险」
该原文来自主控会话中的用户消息，本仓库不保存会话日志，因此属于用户自述引用，不是独立可审计的第三方证据。
2026-12-01，用户当轮明确接受：本次刷写可能丢失 retained Data 窗口（含 MCM 已创建的 UUID 容器与 `2DE17A60` 内的 `data_ark.plist`）、非耐久写、以及旧 DMA 排除未证的残余风险；不在本轮先做窗口备份。回滚可恢复 `vendor_boot_a` 载荷，但不能撤销 Data 已发生的写入。

本轮未重建或更改镜像。对 `build4` 保存的最终链接命令及当前 984 项输入
重跑新来源门禁，四个符号各自唯一来源均为候选归档中的
`NativeUfs.late.o`，最终 kernel 的四个符号均各一次；既有构建时
`link-symbol-inventory.json` 也记录同一来源。此为主机自检，非设备运行证据。

PMGR 代码对比使用旧 kernel
`792410c256b4471c828de5349a2b9d4c9256892041b9738fe9e08715029ffce4`
及上述新 kernel：根据两份 `native-link.map` 中 PMGR 归档成员的范围，
以 `llvm-objdump` 对最终内核中的全部 174 个成员函数、1199 条指令
比较指令文本；忽略地址后，22 处 `ADRP` 后的页内立即数不同，均解析到
相同的字符串或虚表相同偏移，其他指令文本一致。257 个直接分支目标
按符号或函数内偏移核对一致；54 个 `ADRP` 引用中 53 个紧邻引用，
另一个经反向清理分支引用 `_nuwa_pmgr_observation`，目标均一致。

重建 PMGR 归档成员与留存的 `NuwaPlatformPower.late.o`、
`original-bindings.o` 字节相同；按前者的重定位逐槽核对，两个最终
kernel 的 provider 虚表 325/325 个目标及 MetaClass 虚表 14 个目标
均对应同名符号，MetaClass 末尾额外槽均为零。325 个 provider 目标中
323 个 native 函数共 8605 条指令按上述方式比较，88 处页内立即数
变化均解析到相同符号/偏移，其余指令文本一致，1514 个直接分支目标
相同；另外两个目标位于 ApplePMGR。两份内核中 ApplePMGR 的完整
`__TEXT_EXEC` 均为 232428 B，SHA-256 均为
`74ac53a277da51806f323e8c7d765d4ce9baa443adf4e513be2cff52a245db0e`。
`original-bindings.S` 的八个 `.set` 值与重建绑定对象及两个最终 kernel
的八个 `N_ABS` 值相同；七个代码目标及 metaclass 数据目标的起始
32 字节也分别相同。未逐一证明上述继承函数所有未改变页内偏移的
数据重定位，完整调用链语义及运行时行为未证。

outer 回读一行结论（self-checked）：`896c3a3f…` 回读 kernel
`94294319…`、CHMH SHA-384 `5d0501dd…` 和 seed `0da87093…` 均与
预期一致；`reset=false`，启动参数无 `sheng-data-reset=1`。

## 2026-11-30 链接归档恢复（self-checked）

用户转述磁盘清理后，控制链接所需的四个归档丢失；按用户指定补齐，
没有链接新内核或操作设备。以下路径相对于 `nuwa/UniXNU-nuwa/out/`：

- `nuwa-ufs-apfs-root-integration-20261114/run-r5-visible-candidate/libObserveNativeUfs.a`：
  复制自本工作树 `out/nuwa-cfx-sbw-20261130-build/nuwa-retained-persist/`，
  522416 B，SHA-256 `a2fc296d63d7840a79a897052ab6eb0726e0267296c44a02befd117f12709425`；
  不同于历史 435312 B、`150bc8439d365249a884033011ef255537618909f97c42fc9bdfad6476a89c75`。
- 同目录 `libNuwaPlatformPower.a`：用当前工作树
  `scripts/build-nuwa-platform-power.py` 在新目录构建，244984 B，
  SHA-256 `91127cc9973a732246107685ffbb7edea47ccf5196fb0699a8716c05ce83522e`；
  不同于历史 244928 B、`d7141f5f6139bef7756caf49b5f3838fa8458167e1881bb8d1ae32c2ac55983a`。
- `verified-root-provider-20261113/libVerifiedRootProviders.a`：按保存的两条
  编译记录及 `build.py` 的成员顺序重建，19936 B，SHA-256
  `144ea75698720db92f523ab7bf72cba78f619951646aff0d28f6cf8a1dc908f4`，
  与历史一致；没有重跑该脚本后半段的链接审计。
- `root-external-policies-20261113/libNuwaRootInputs.a`：按残留配方重建
  `RootAnchor.o`、`RootPolicies.o`，2944 B，SHA-256
  `dc975e12945ef567763d530a5aac427f58ad321e5ff3b223db7998bf82388c57`，
  与历史一致。两个签名头取自一份旧控制内核，与另一份及历史哈希核对；
  未用 44 MB 归档替代目标，也不据此声明认证通过。

设备工作树为 `research/nuwa-madf-20261130`、HEAD
`667494f7b343370b81e2c59ec51ebc3e5b4a44a1`，已有未提交改动；
本次未改源码。PMGR 当前源码 SHA-256
`12e7cb55b39bf4e14e9c3c49a46c13dfbf8fc1140ba1e6b1d659fcbf62de926b`
与历史记录一致。VerifiedRoot 子仓 HEAD 为
`974f043d0c71ba2e60331483a41c6c6d35274ee3`，两个编译源文件均无 Git
改动且哈希与历史一致；子仓另有既存未跟踪的 `tools/__pycache__/`。
RootAnchor 源文件位于忽略的产物目录，生成的成员与留存归档成员相同。

原 `link.filelist` 961 项和控制链接命令的 27 个显式输入均存在；原有
`-L.../kernel/platform` 目录仍不存在，旧成功链接也有该警告。新 UFS
归档不满足 `scripts/build-nuwa-display-native.py` 的历史哈希门禁，
控制链接仍须通过其旧内核逐字节比较；本轮没有尝试链接，不能声明可
通过。PMGR 新对象的调试信息包含当前工作树路径，旧对象已缺失，尚不能
将全部哈希差异归因于路径。

由于 UFS 与 PMGR 归档不同，后续内核不可与上一次已验证内核按字节等同
看待，下一次上机结论必须作为新基线；上机仍须当轮授权。启动链及 UFS
变更待 `deep_reviewer`，最终构建/测试待独立 `verifier`。

## 2026-11-30 用户选择 A：DataArk 模板覆盖

用户决定允许覆盖既有文件；先有界读取旧内容用于诊断，再决定是否写入。
所用字段、类型及值来自 `dipa-studio/ios-sweet` @
`4e8f1e3f1f30d7ba254afc20c3dc3fd3cdb9681a`、
`tools/sweet-root-tweaks.py` 的 `activation()`（MIT）。上游 `save()` 默认写
二进制 plist；本次依用户明确给出的顺序写 **452 字节 XML**，不是上游文件
的逐字节副本。用户另提供 `UniXNU-raphael/scripts/seed_activation.py` 和
`xnu-xzs/tools/xzs-root-tweaks.py` 的相同字段作为旁证，本轮未独立核对。
本次也会修复既有 DataArk 文件的属性；既有目录属性不变。

复用同一 claim、finder、metadata 二次确认、no-follow 和同挂载门。新建
`Library`/`internal` 请求 501:501/0755；已有目录属性不改。正常缺失路径以
`O_CREAT|O_EXCL` 独占创建，请求新文件 501:501/0600。覆盖路径以
`FWRITE|O_NOFOLLOW` 打开，不带 `O_CREAT` 或 `O_TRUNC`；保留读阶段
vnode 的 iocount，将其与打开返回的 vnode 指针及挂载比较，一致后才显式
`vnode_setsize(..., 0, ...)` 截断。身份或挂载不一致时关闭并报 `changed`，
不截断、不写入；打开失败报 `err=<n>`。

完整写入后，对实际打开的文件依次设置 501:501 和 0600，回读确认，
再 fsync、close；任一步失败报 `err=<n>`。模板完全相同时不重写内容：
属性正确报 `exists`；不正确则修复、回读并对同一 vnode 执行
`VNOP_FSYNC(..., MNT_WAIT, ...)`，同步成功才报 `attrs`，失败报
`err=<n>`。缺失创建报 `created`，不同内容覆盖报 `replaced`；
未找到父路径或匹配容器报 `err=ENOENT`。不创建临时文件、不删除。
既有 UCRT 依先前用户选择仍只读，缺目录报 `act=- err=2`。

属性设置使用内核 `vnode_setattr` → `VNOP_SETATTR`，不是用户态 syscall；
采集上下文来自 `vfs_context_kernel()`，不依赖 initproc。该 VFS 接口不是
用户态 `chown`/`chmod` 的完整授权路径，设置结果及属性回读仍依赖实际
文件系统；新代码须经 `deep_reviewer` 复核。

旧文件最多读取 `max(sizeof(template)-1, NUWA_UCRT_MAX_PLIST)`，本版为
`max(452,4096)=4096` 字节，并记录实际长度。`fmt=b/x/?` 分别为 bplist、
XML 或其他；超过读取上限的 bplist 不解析字段，其他未解析字段省略。
`bv/pv/as` 来自读取前的旧文件，单值最多 24 字符，非可打印 ASCII 用
`?`；ARK 行最多 60 列，优先状态、格式、长度，键值放不下时完整省略。
极端长度使基础字段超 60 列时省略 UUID，保留状态、格式和完整长度。

直接覆盖是用户决定，代价是旧内容丢失，截断或短写可能留下不完整文件。
若下次启动仍能成功定位同一对象并完成写入，不匹配模板的内容会再次覆盖；
这不是原子更新或断电耐久证明。完整内容写入后若属性设置、校验、fsync
或 close 失败，文件不会删除；下一次启动若内容相同而属性不符，会走
`attrs` 修复，若二者均相同会报 `exists`。`attrs` 路径同步同一 vnode
但不重写内容；`exists` 只表示本次读取时内容及属性相符，不是此前同步
成功或数据持久的凭据。

用户转述此前 `deep_reviewer` 对覆盖打开前身份未核对和 `attrs` 未同步判
**FAIL**；本修订待同一深审复核。XNU `bsd/sys/vnode.h` 的
`vnode_lookupat` 返回 iocount，正 iocount 阻止 vnode 回收复用；读取 vnode
一直持有到打开对象比较完成，因此这里比较指针是比较同一 vnode，而非
路径或文件属性。此比较不排除其他写者在比较后修改同一 vnode，亦不保证
后续名称绑定不变。

旧文件在读取后、打开前消失时，非创建打开报 `err=ENOENT`，不创建替代
文件；下一次独立捕获若仍缺失，才走独占创建。若新建文件系统未按创建
请求落定属性且后续设置失败，仍可能留下错误属主或权限；宿主注入模型
复现 `0:0/0644`、内容完整、未 fsync 的残留，下一次在设置和同步成功时
修复，实际文件系统残留未验证。
新目录创建成功但属性校验失败也可能留存；下一次将其视为已有目录，
按要求不修改其属性。
共享 claim 不排除其他写者，本路径须经 `deep_reviewer` 复审。

模板声明 `Activated` 及迁移完成，不证明真实激活或迁移；认证仍
**NOT REACHED**。解除条件是真实激活和迁移前置条件及结果获得证据。
源码与宿主 fixture 为 self-checked，未构建内核或镜像、未操作设备、
未提交；新源码尚未获得 deep review 或独立 verifier 复跑。

2026-11-30：只读探针方案暂停。实机显示容器 `2DE17A60` 已存在 `data_ark.plist`（`existing-unverified`），且本轮 `mobileactivationd` 未崩溃；先观察该轮结果，再决定是否需要读取文件内容。

2026-11-30：主控转述 `deep_reviewer` 对前一版 ARK 判 **FAIL**；修正未命中状态、移除前缀删除并复用 UCRT mkdir 后，用户转述深审 **PASS**（可构建）。同 seed daily 已构建，最终产物待 reviewer 审查和独立 verifier；未操作设备、未提交。

历史状态：主控转述 `deep_reviewer` 复核认为凭据与授权复查闭合、字段匹配已
修正，但创建时目标唯一性仍未证明，**不放行**。本轮增加二次校验和
写者检索；闭源组件中的写者排除仍未证明，修订待深审复审与独立 verifier。
没有构建内核或镜像、没有操作设备。历史 seed 手工预置已废弃，主控提供
的验收及停止条件原文列于下方。

后续状态（2026-11-29，主控转述）：`deep_reviewer` **PASS WITH
CONDITIONS**，允许构建；不代表相关写者排除已证明。本轮实验 Data 为
可丢弃（无用户数据，可随时 reset 重建），符合深审的放行条件；若见
`DATA er>0`、MCM 异常或相关 daemon 新增权限错误，停用候选并恢复实验
Data；仅换回旧内核不会撤销已建目录。恢复 Data 属于设备写入，须另有
用户当轮授权。最终构建/测试仍需独立 verifier。

## 2026-11-30 DataArk 版本信息绕行（历史方案）

### 静态路径依据（self-checked）

只读分析 nuwa 的 20H392 `/usr/libexec/mobileactivationd`，SHA-256
`bacffe352e6768c47615ccf5a6823ba0d48984ead504e59dbce48cb4733e4a58`。
未 slide VA `0x100202866` 是 `data_ark.plist`，CFString 为
`0x1002215d8`，代码引用 `0x10000d04c–58` 在
`-[DataArk initWithPath:]`（入口 `0x10000cf58`）中将它追加到传入路径。
`0x10004fd00–18` 将 `0x100034724` 的返回值传给该初始化器；
该函数的 once block `0x100034764` 在 `0x100034770` 取 system 容器根，
并于 `0x100034784–90` 追加 `Library/internal`
（字符串 `0x100206e6d`，CFString `0x100224cb8`）。
根的 once block `0x100034258` 在 `0x100034274–78` 将 **NULL** 传给
`container_system_path_for_identifier`，并非传入某个 identifier 字符串；
group API 用在另外的调用链，不是此构造路径的回退。

因此目标是 `containers/Data/System/<UUID>/Library/internal/data_ark.plist`，
不是 SystemGroup。二进制内嵌 `CFBundleIdentifier` 和签名标识均为
`com.apple.mobileactivationd`，并声明 `com.apple.security.system-container`；
本方案据此匹配同名 `MCMMetadataIdentifier`，但 NULL 查询在设备上的
实际 MCM 解析和注册关系未证明，必须实机确认，不能称作 API 实参。
`/private/var/mobile/Library/mad/data_ark.plist` 是另一个完整字面量
（`0x1002060be` / CFString `0x100224058`），在迁移函数中由
`0x10002a594` 检查存在、`0x10002a5b8` 读取、`0x10002a658` 删除；
不是已证的初始化回退。只读搜索同版 MobileActivation framework 的非 BSS
section 未发现上述文件名或 `Library/internal`。

### 版本策略与边界

新模板仅包含 `-BuildVersion=20H392` 和 `-ProductVersion=16.7.16`，
不设置 `-PreSydroDataMigrationCompleted`。用户提供的依据是 seed 来自
20H392 的 `/private/var`，同 build 的 ruby 真机 DataArk 也有
`-BuildVersion=20H392`；版本数值是 seed 版本事实，不是编造另一个版本。
文件及记录是本方案补写的，并不能证明迁移已经完成。
用户提供的反汇编在 `0x10001ae34` 调用 `isEqualToString:`，
`0x10001ae38` 对不等值转入 `0x10001b054` 的迁移路径；版本相等则跳过
该内层迁移。预期若该路径生效，`mobileactivationd` 不再因迁移失败崩在
候选 `+0x1bf3bc`；这是待验证的预期，不是实测因果。
若 DataMigrator 不等待该 daemon，进度条仍可能卡住；进度条是否走完未证。
代价是相应迁移未执行；解除条件为真实迁移跑通或补齐真实前置条件。
激活及认证仍为 **NOT REACHED**，写版本不等于认证。

### 实现与状态

共享 `NuwaContainerSnapshot.h::nuwa_container_parent` 和
`nuwa_dir_scan` 的 no-follow、同 mount 的路径查找与有界 dirent 遍历；
共享 `NuwaContainerUcrt.h::nuwa_ucrt_find_visit`、
`nuwa_ucrt_read_metadata` 与 `NuwaContainerBplist.h::nuwa_bp_plist_match`
匹配和复验 metadata。UCRT 原扫描位于 `Shared/SystemGroup`，不是
`Data/System`；ARK 对后者调用同一遍历器，最多 16 条原始 dirent，须
恰好一个 UUID 目录匹配且复验成功。随后 ARK 与 UCRT 的 `Library/ucrt`
创建处于同一个 `nuwa_container_capture` claim 和 kernel context 中；
ARK 在持有的 system 容器及其 `Library` 下，逐级复用同一个
`nuwa_ucrt_mkdir` 创建或查找 `Library`、`internal`。该路径使用
no-follow、同 mount 检查和相同的创建授权语义；新目录请求
root:root、0755，既有目录的权限与所有权不修改。任一级失败均报错，
已创建的上级目录可能保留；claim 不排除其他写者。

固定模板长度为 279 B；目标文件读取上限直接取模板长度，超过即
`existing-unverified`，不读也不改。此前的 256 B 只是主控给出的防御性
上限，没有外部依据。相同长度且逐字节相同为 `exists`；包括空文件在内，
短于模板的文件即使内容完全相同于模板前缀，也只报
`existing-unverified`，不改、不删。其他不同内容及非普通文件同样不改。
读取、创建、短写、fsync 或 close 失败返回 `err=<errno>`。目标缺失时
以 `O_EXCL|O_NOFOLLOW` 创建；遇 `EEXIST` 只读复查竞争文件。创建写全、
`VNOP_FSYNC(MNT_WAIT)` 和 close 都成功才报 `created`。

主控转述 `deep_reviewer` **FAIL**：前版释放 vnode 后按名删除，检查至
删除之间的名字绑定不能证明不变；本版只报告前缀、不删除。代价是空文件
或半写文件不会自动修复，只能 reset 实验 Data 或人工处理；设备写入仍须
用户当轮授权。文件写完前最终名可见，失败或断电可留下空、前缀或完整
文件；`exists` 不证明先前 fsync 成功或断电耐久。claim 仅防本采样二次
进入，不排除其他写者；`created` 不证明名字之后未被替换。watchdog
路径的调用上下文和语义不同，不复用。

输出 `ARK c=a|n u=<UUID前8位|-> act=<state>`，保持 `UCRT` 后、`SGM` 前。
`a` 表示取得 app/system 容器候选，`n` 表示尚未取得匹配 UUID；本实现不
选择 group，不输出 `g`。状态含义：

- `parent-absent`：`containers/Data/System` 路径中某分量查找返回
  `ENOENT`，未扫描、未请求 ARK 写入。
- `none-empty`：完整扫描无有效非 `.` / `..` 目录项且无匹配。
- `none-entries`：完整扫描至少一个有效目录项但没有匹配 identifier。
- `created`：必要目录已存在或已创建，最终文件名独占创建、完整写入、
  fsync 和 close 均成功。
- `exists`：持有 vnode 的完整内容与模板逐字节一致。
- `existing-unverified`：同 mount 的已有文件为空、前缀、内容不同、
  超过模板长度或不是普通文件；不删除、不修改。
- `err=<errno>`：扫描、metadata 查找或读取、复验、截断、目录创建、
  文件读取或创建失败；即使 errno 为 `ENOENT`，也不归类为正常零匹配。

零匹配只说明本次有界扫描未匹配，不证明 MCM 一定尚未创建容器；应进一步
确认 MCM 注册和实际解析结果。若多个候选，报错且不写；`c=a` 不证明 MCM
已认领。用户转述源码深审 PASS；最终产物及 diff 仍需 reviewer 审查。
实际 APFS、上机和独立 verifier 均未验证。

### 2026-11-30 ARK daily 主机候选（self-checked）

- kernel `out/nuwa-ark-daily-20261130-build/kernel.macho`：52,260,864 B，
  SHA-256 `5e01fc73e3991e444d08560f510f2f0b6104c1995374157d7fe28162c10f721c`。
- outer `out/nuwa-ark-daily-20261130-package/vendor_boot.img`：100,663,296 B，
  SHA-256 `47d3c9eb687a818c9761567491286068c3d3225522283f9d0c65513fbaf44b51`；
  最终 hash 与 diff 待 reviewer 审查，不构成设备授权。
- CHMH SHA-384
  `0c17cfb3f9f3fcc1bd22f62845c95c953839d70d9dbeafd8f5f4c8896d5366da8ae8d297c4706eeca82d3e6de78e9fd2`，
  以实际内核、loader、trust、启动参数及 parent ADT 重算并与包内 ADT
  比对；实验绑定不认证身份。
- 与同 seed 旧 daily 的 FAT 文件逐字节比较，仅内核与 ADT 改变；
  seed SHA-256 `0da8709396cf8caa29bdc0f968ccf88f79d70e5dbd87044b5529d1a790daca7b`、
  `SHNGSEED2` 身份 `c2c647260c864d12f4320b89396f44bcf4f399ddcfbdbebc0d6a4ce0e9c7471c`
  不变。实际参数不含 `sheng-data-reset` 或 `sheng-log`，保留
  `sheng-log-reserve=1024`，未传 reset 打包许可。
- 实际 renderer 行序为 `UCRT → ARK → SGM`；ARK 状态字符串和符号已链接。
  derive、打包器 audit、`fsck.fat`、ARK/UCRT/snapshot、waitchain、
  crashcap、post-event 和 Data host fixture 为 self-checked；实际画面、
  APFS 行为及独立 verifier 尚未验证。首次额外 CHMH 审计缺少 `scripts`
  导入路径，修正调用后重跑成功，产物未改。
- 用户允许 Apple donor 组件仅留本地 `out/`。ADT 未发现 `ECID` 或
  `serial-number` 命名属性，保留的 `unique-chip-id` 与本地软件种子相同；
  未对未知设备标识值做全镜像匹配。构建的 ARK 写入处有 `-Wcast-qual`
  警告，最终产物审查须包含该警告及静态栈/调用链变化。

## 依据与四仓对比

- nuwa 基线 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 的
  [SystemGroup 调查](nuwa-systemgroup-seed-20261122.md)记录：20H392
  MCM 缓存同时包含 `MCMMetadataIdentifier`、`MCMMetadataUUID`、
  metadata plist 和 identifier-to-path 映射字样；34 个固定名目录无
  metadata，不能证明已被 MCM 注册。`mobileactivationd` 引用 `Library/ucrt`、
  `dcrt`、`internal`，后两者并非已证明的启动前提。
- 官方 [UniXNU `f61fd6c1` 的 `make-data-seed.py`](https://github.com/UniXNU/UniXNU/blob/f61fd6c1/scripts/make-data-seed.py#L59-L74)
  和 [skip-setup 脚本](https://github.com/UniXNU/UniXNU/blob/f61fd6c1/scripts/seed-data-skip-setup.py#L64-L91)
  显式创建 `containers/{Bundle,Data/System,Shared/SystemGroup,Temp}`，
  不显式创建 34 个固定名叶；前者还动态复制 donor var，因此不是整个
  seed 最终内容的穷举。
- [UniXNU-merlinx `fb616afa`](https://github.com/Dracen-W/UniXNU-merlinx/blob/fb616afa1231b0ad2b6a6f4832a299b76b64031c/data-seed.json)
  的目录规格包含额外容器和缓存；规格不是本机 Data 的回挂结果。
  详细对比见 [seed 三方记录](nuwa-seed-full-comparison-20261124.md)。
- [UniXNU-opi5plus `ecd0df26`](https://github.com/Hange777/UniXNU-opi5plus/blob/ecd0df26eb747d8bc9df0306c799c919beb744a9/porting.toml)
  记录在 kernel mount 后依次建 `Library/{ucrt,dcrt,internal}`、
  root-owned `0755`；其固定名路径与 iPadOS 17 实机记录只作先例，不
  证明 nuwa/iOS 16 的 UUID 映射或这些权限是 MCM 的合同。

以上是 nuwa、官方、merlinx、opi5plus 四仓对比。用户给出的 marble
参照尚未找到固定 revision 的父骨架源文件，不据此推导其完整 seed。
结构化 plist 字段匹配仍不验证 UUID 归属、MCM 认领或 metadata 真实性。

## 作用范围和时机

在已验证 Data 的设备、APFS 类型及挂载方向后，仍持有挂载点 vnode 时，
现有快照的单次 claim 将本次操作限制为一次；它在 initproc exec 之前运行。
同一 SGD readdir 遍历最多处理 128 条原始记录，逐分量确认 parent 为
同一 Data mount 的 `VDIR`；跳过 `systemgroup.*`，只对 36 字符十六进制
UUID 形态且实际为同一 mount 的目录处理。

对 UUID 相对 no-follow lookup `.com.apple.mobile_container_manager.metadata.plist`，
要求 `VREG`、同一 mount、`va_data_size` 为 1–4096 B。每个合格文件以
`vn_rdwr(UIO_READ, UIO_SYSSPACE, 0, vfs_context_ucred(ctx))` 单次读取；
此 `ctx` 为 `vfs_context_kernel()`，读错误或短读均拒绝。不调用
`vnode_open` / `VNOP_OPEN`。

有界最小 `bplist00` 解码器只从**根字典**读取
`MCMMetadataIdentifier`：键和值均须为 ASCII 或 UTF-16BE 字符串，且键名、
目标值的长度和内容完整一致。无关字段、嵌套字段、`other.` 前缀或
`-test` 后缀均不命中；XML、超过 256 对象、缺键/非字符串、未知类型、
越界、重叠、循环或重复键等不支持/损坏/歧义数据报错，不进入写阶段。
它不是通用 plist 框架；对真实 MCM metadata 的格式覆盖率尚未验证。

操作分两阶段：先只读扫描全部有界 UUID 条目并持有首个匹配 vnode；
仅当**恰好一个匹配、无截断、无读取/解析/枚举错误**时，才对该 vnode
再次检查类型/mount，重新 no-follow lookup、读取并解析其 metadata，
确认根字典的 identifier 仍完全一致；然后才逐级创建 `Library` 和其
三个子目录。二次读取使用与首次相同的 4096 B 上限、内核凭据和短读
拒绝。它占用原 SGD 128 条预算中的一个额外单位，故已处理 128 条记录时
即使 EOF 也以 `EOVERFLOW` 拒绝创建；整个过程不递归。

重复命中、SGD 上限截断、扫描错误、预算不足或二次校验错误/不匹配均不
请求创建。`plist` 分子仍是扫描阶段完整读取的 UUID metadata 数，不把
同一文件的二次读取再计为一个 UUID。mkdir 使用相对已持有 vnode 的 namei/授权/
创建流程，新目录请求 `0755, uid=0, gid=0`；已有目录不改属性，非目录
或跨 mount 报错。compound 创建授权返回 `EACCES`/`EPERM` 时，仅复查同一
父目录、同一 mount、no-follow 的现有目录；不能确认则保留原授权错误。
`EKEEPLOOKING` 按 XNU 现有续查顺序交还 vnode。

不写 metadata 文件、不创建任何固定名 SystemGroup 目录；未满足写门时
UCRT 代码不请求任何文件或目录写入。已有 Data mount、watchdog 和文件
系统内部行为不在此零写声明中。写阶段的失败可能发生在部分目录已创建
之后，不会自动回滚；扫描及二次校验错误的零创建承诺不适用于创建阶段
后续的 mkdir 失败。

### 写者排除检索与边界（仅静态审查）

- 调用链：已验证 Data 后 `nuwa_data_mount.c:574` 同步调用
  `nuwa_container_capture`；`:586` 的 watchdog policy 在其返回**之后**。
  现有 r35l 暂存 `tree/bsd/kern/kern_exec.c:6926–6945,6978–7004` 在
  `load_init_program` 中先调用 Data 准备、再调用
  `load_init_program_at_path`；后者 `:6884` 调用 `execve`。`bsd_init.c`
  `:1200–1234` 构造首个 initproc，`:1110–1135` 调用
  `load_init_program`。因此扫描时 initproc 尚未 exec，常规 launchd 及
  其派生用户态进程尚未运行；内核线程本身不因此停止。
- 本轮按 `SystemGroup`、`containers/Shared`、`systemgroup.com.apple`、
  `mobile_container_manager`、`MCMMetadataIdentifier` 大小写不敏感检索。
  受检范围为设备工作树（除 `.git`、`.cache`、`out`、`reports`、
  `docs` 和构建缓存）、`UniXNU-sm8550-common`、基座 `drivers/`、
  `kits/`、`scripts/`、`patches/`、本机 xnu-8796 `.cache/xnu-work`，
  以及保留 r35l 的暂存内核源码。分别扫描 1065、20、374、120、344、
  145、4985、11 个文本文件；无读取错误，无超 4 MB 文件或未跟随的目录
  链接。文档、其他 `out` 产物、压缩/二进制内容不属于这一源码检索。
  另按源码/脚本扩展名检查构建树中的 2479 个 XNU 生成源码/头文件、
  1025 个构建树脚本和 14 个 DarwinBoot 源文件：生成源码和 DarwinBoot
  无命中，脚本仅命中三个离线 seed 脚本；无读取错误。
- 设备源码命中中，snapshot 只做 lookup/readdir；UCRT 是本次定向
  mkdir。`package/nuwa-watchdog/nuwa_mg_reset.c:16,108–138,154–175`
  在 opt-in 下可将固定 `mobilegestaltcache/Library/Caches` 内文件重命名
  为备份，**是 SystemGroup 子树写者**；它由 watchdog policy 同步调用，
  在 `nuwa_container_capture` 返回后才执行，不是该次扫描至创建窗口中的
  并发写者，也不以目标 metadata 或 UUID 直接条目为操作对象。
- 基座 `patches/xnu/zzyb-native-cryptex-os-view.patch` 及对应 xnu-12377
  补丁含 MobileGestalt 缓存 unlink；受检 r35l 暂存 `kern_exec.c` 未含该
  函数。基座 seed 脚本和设备 fixture 命中为主机离线操作，不是这条内核
  启动调用链的运行时写者。受检 XNU、SoC 和驱动文本无上述字面量命中；
  字面量未命中不能排除动态拼接或经通用 VFS 接口写入。
- 既有 r35l `native.macho`、`prelink.macho`、`kernel.macho` 作 ASCII
  字面量检查：前者无上述匹配，后两者各有 25 处 `SystemGroup` 命中，
  按同目录 `prelink.json` 映射均落在闭源
  `com.apple.security.sandbox:__TEXT`；这些字符串本身既不证明也不排除
  写入。预链接还包含闭源 `com.apple.filesystems.apfs`。该检查不是最终
  新内核检查，也不是所有闭源代码的语义审计。

**结论：相关并发写者排除尚未证明，不能声称串行化已闭合。** 一次 claim
只约束本钩子自身，held vnode 和二次读取不冻结命名空间；在两次操作之间
或二次读取之后仍可能有另一个匹配目录或 metadata 改变。若另有证据能够
证明从扫描开始到 mkdir 期间所有相关写者均被排除，则扫描唯一性加目标
二次校验可以支持这一阶段的唯一目标假设；目前缺闭源组件的相应排除
证据，也没有与其共用的序列化机制，故当时不放行；后续附条件放行见文首，
不改变这一证据边界。

新的 seed 策略只面向**将来**的 reset/新镜像，不会更改现有 daily 卷；
没有含 34 项叶预置的现成构建脚本。历史手工 heredoc 已废弃并只作记录，
不能把本次守卫或内核增量说成已清除已有 daily 叶目录。

### Seed 构建期守卫

`scripts/build-linux-data-candidate.py` 在其已有的独立 APFS **只读回挂**
`build-a/data-linux.raw` 后、卸载前检查实际
`containers/Shared/SystemGroup` 直接子目录；A/B 的 raw 和 packed hash
此前已被该构建器要求相同。检测 `systemgroup.com.apple.*` 目录，跳过
普通文件和符号链接；父路径缺失表示没有该叶，父路径不是实际目录则
报错。历史预置目录无 metadata，会被 MCM 当孤儿删除；守卫仅按名字
告警，**未验证**任何匹配项的 metadata 或实际删除。

默认 `--forbid-legacy-systemgroup=0` 只输出 `WARNING`；明确传入
`--forbid-legacy-systemgroup=1` 则输出 `ERROR` 并使构建失败，例如：

```sh
python3 -B scripts/build-linux-data-candidate.py \
  --work out/<fresh-work> --mount /var/tmp/<fresh-mount> \
  --output reports/<fresh-report>.json --forbid-legacy-systemgroup=1
```

该命令只供以后按其既有前提执行，本轮未运行。守卫作用于此 Linux
目录型候选 seed 生成器；直接复用已打包 seed 的
`package-nuwa-crashcap.py` 和其他路径未接入此检查，不能将它们称为已受
守卫保护。当前日常包和已有镜像均未修改。

## 输出与限制

```
UCRT uuid=12345678 plist=1/3 act=mk err=0
UCRT uuid=12345678 reverify=5 act=-
UCRT uuid=12345678 reverify=mismatch act=-
UCRT uuid=NONE plist=0/3
UCRT uuid=NONE plist=0/3 err=5
```

`uuid` 是首个命中的 8 位目录前缀，重复命中时仍显示首个并报错；`plist` 分子是成功完整读取的 UUID
目录 metadata 数，分母是 SGD 的名单外有效项数（包括非 UUID 项）；`+`
表示 128 条上限导致部分枚举。`act=mk` **只表示至少一步创建成功，不表示
整树完整**；`ok` 表示命中且目录已存在，`-` 表示没有成功新建或完整的已存在树；
`err` 为首个 UCRT 或 SGD 错误的 errno，包括无命中的失败。若枚举失败，
计数可能是部分结果；截断写门报 `EOVERFLOW`。`err=0` 和匹配均不证明
MCM 认领、激活或持久性。
二次校验失败时 `reverify` 为 errno 数值，字段值不匹配时为 `mismatch`；
两种情况 `act=-` 且不请求 mkdir。

加入 ARK 前的历史 live 行序为 D1–D3、RG、SBW、UCRT、SGM 两行、SGT、SGD、MCM、XP；
不足预算时 SBW 优先。单行缓冲为 `BP_COLS=120`，实际屏幕列宽更小时由
渲染器截断。`MCM <pid>:RUN` / `MCM NONE` 等状态来自与 SB 同一现有
两秒进程表遍历，取**最近一次**完成采样；`p_comm` 截断匹配仍可能碰撞。
没有新增 VFS 轮询或线程。

## 验收判据及停止条件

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

上述为主控提供的原文。现有 `ext` 还计入非 UUID 的名单外项，且枚举
可能被截断；仅凭 `plist==ext` 不能证明括号中的“全部 UUID metadata
均可读”，须有独立的完整枚举证据。600 秒判据也须确认该崩溃偏移可被
当前采样捕获；`MCM RUN` 不证明初始化。涉及设备写入的回退须当轮授权。

主机判据：ASCII/UTF-16 plist 字段及错误格式、无关字段和前后缀负例、
重复 UUID/截断/读取错误、二次校验失败/值变化及预算不足时零创建、
二次校验成功正常创建、真实 context cred、授权拒绝复查和
`EKEEPLOOKING` 成败引用平衡、逐级创建/已有目录不变，以及三配置
syntax-only、post-event、SBW、容器快照和 porting-record 自检。
这些不能替代实际 APFS 与最终内核 link。

自检及独立 verifier 应复跑的命令（WSL root，工作目录为本工作树；
`p=/home/wh1stl3/.local/bin/python3.11`，`r=out/nuwa-cfx-r35l-copy-20261128`，
`t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode`）：

```sh
$p -B tests/test-nuwa-seed-guard.py
$p -B tests/test-nuwa-ark.py
CC=cc $p -B tests/test-nuwa-ark.py --sanitize
$p -B tests/test-nuwa-ucrt.py
CC=cc $p -B tests/test-nuwa-ucrt.py --sanitize
$p -B tests/test-nuwa-container-snapshot.py
$p -B tests/test-nuwa-waitchain-renderer.py --write-renderer "$t/nuwa-ucrt-renderer.c"
$p -B tests/test-nuwa-waitchain-xnu-syntax.py --renderer "$t/nuwa-ucrt-renderer.c"
$p -B scripts/test-nuwa-postevent.py --source-only --renderer "$t/nuwa-ucrt-renderer.c" --build-dir "$r" --r35-dir "$r"
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r"
$p -B tests/test-nuwa-sb-threads.py
$p -B tests/test-nuwa-ufs-neon.py
$p -B scripts/test-handoff-xr.py
for f in tests/test-nuwa-waitchain-core.py tests/test-nuwa-waitchain.py tests/test-nuwa-waitchain-hooks.py tests/test-nuwa-waitchain-task-id.py tests/test-nuwa-waitchain-package.py tests/test-nuwa-waitchain-abi-anchor.py; do "$p" -B "$f" || exit $?; done
```

Windows Git 工作树执行 `git diff --check`。UniXNU 目录执行
`python3 scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main`；
另按[快照记录](nuwa-container-snapshot-20261129.md#复用来源及复跑)对
`git status --porcelain=v1 -uall` 调用 `check_changes`，覆盖未提交文件。

## 必须提交 `deep_reviewer` 的问题

首先解除从扫描到 mkdir 的相关写者排除阻塞；复核二次读取和预算。
复核有界 plist 解码及唯一目标/截断/错误零写门、held vnode 的时序，
`namei` / compound mkdir / `EKEEPLOOKING` / 授权复查的引用与锁生命周期、
no-follow 和跨 mount 约束、APFS 无 open readdir/read 的合同、`vn_create`
属性处理及失败后的部分创建、静态缓冲与单次 claim 的发布、启动栈余量、
MCM 周期遍历的延长和并发发布、只读 Data 的行为，以及最终内核链接的
真实符号绑定。目录权限是实验
假设；需设备证据才能认定 MCM 映射与迁移改善。

二进制 plist 格式参考 Apple CF `CF-744.18` 的
[`CFBinaryPList.c`](https://opensource.apple.com/source/CF/CF-744.18/CFBinaryPList.c)
（APSL-2.0）和 CPython 3.11 `plistlib`（PSF-2.0）；本仓解码器为有界
专项实现，未引入通用解析框架。主机测试用 CPython `plistlib` 生成输入。

VFS 依据为 Apple `xnu-8796.141.3` commit
`1b191cb58250d0705d8a51287127505aa4bc0789`，APSL-2.0：
`bsd/vfs/vfs_syscalls.c` 的 `mkdir1at`、`bsd/vfs/vfs_subr.c` 的
`vnode_lookupat`/`vn_create`；本仓代码 BSD-2-Clause-Patent。最终构建及
测试须独立 verifier 复跑，设备验收和集成由主控负责。
