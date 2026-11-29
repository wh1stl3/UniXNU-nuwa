# nuwa 禁用 mobileactivationd daily 候选 — 2026-11-29

## 刷写前审查与授权

- 主控转述：普通 `reviewer` **PASS**，接受 outer SHA-256
  `1d0d3735373244665903386eca149c02356a5f6a06f8ba0b7eebd0bf0e2ef6fa`
  与 kernel SHA-256
  `f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe`。
- 相对 SBU，唯一参数差异是向既有 `disable-jobs` 列表追加
  `com.apple.mobileactivationd`。主控仅允许重绑 ADT
  `/chosen/boot-manifest-hash` 的 48 字节（偏移 `0x2560`），其余
  ADT 字节不变。相同 SBU kernel 的深审记录见
  [SBU 刷写观察](nuwa-sbu-flash-20261129-observation.md)；未获本候选
  新参数和 CHMH 重绑的 `deep_reviewer` 审查结论或方案 B 身份。
- 用户已当轮授权刷写 `vendor_boot_a` 与刷写成功后重启；执行结果
  以本轮实际设备回执为准。
- **禁用后 XPC 立即失败、SpringBoard 推进是待检验假设**，不是实测结果。

状态：**主机出包及检查 self-checked；独立 verifier 尚未完成**。

## 假设与判读

目标是检验：禁用 `com.apple.mobileactivationd` 后，SpringBoard 的
同步激活查询能否立即失败而不是继续等待，以及界面是否出现新元素。
这是待测假设，不保证 XPC 会快速失败，也不证明该等待导致黑屏。
目前仓内可直接引用的符号化链是此前 **lsd T1** 的
`mach_msg2_trap` → `mach_msg_overwrite` → `mach_msg` →
`_dispatch_mach_send_and_wait_for_reply` →
`xpc_connection_send_message_with_reply_sync` →
`__NSXPCCONNECTION_IS_WAITING_FOR_A_SYNCHRONOUS_REPLY__` →
`-[NSXPCConnection _sendInvocation:...]` →
`-[MadGate copyActivationRecord:]` → `copyActivationRecord`，见
[符号化记录](nuwa-lsd-stack-20261124-symbols.md#第四轮禁用-iconservicesagent-后-t374s)。
这是 lsd 的采样，不能冒称 SpringBoard 栈；具体 XPC 对端未证，运行时
cache UUID 未观测。本轮 SpringBoard 栈符号化链还需主控提供记录。

如后续候选经审查和单独授权上机，对比 SBU 基线：

- 看 `SBW` 与 `SBT` 的唯一主线程 `t0` PC 是否离开已符号化的
  `mach_msg2_trap`，并记录 `SBF`/`SBU` 可见帧；单次 PC 变化不能证明
  请求已经失败。`SBW` 候选对端不是因果证明，`~` 为过期样本。
- 看 `DSV mad=-`；它仅表示本次进程遍历未匹配，进程名截断、采样时差
  和未观测策略提交均使其不能单独证明全时段禁用生效。
- 对比是否出现新的锁屏、图标或其他界面元素；没有新元素不等于显示
  路径已验收。
- **停止条件**：panic、`DATA` 偏离预期（既有 waitchain 判据为
  `st=2 why=ok`），或 SpringBoard 崩溃且无新界面；停止使用该参数。
  任何刷写、回退或 Data 修改须另获当轮设备授权。

## 格式、时机及可逆性

`package/nuwa-watchdog/nuwa_watchdog_policy.c:66–117,120–154,192–218`
读取一个 `disable-jobs=<label>[,<label>...]`，标签以逗号分隔，1–127
个 ASCII 字母、数字、点或连字符；列表与 `nuwa-lite` 和
`disable-watchdogd` 的列表共同构建，重复标签去重。`sheng-disable-jobs`
仅在非前缀参数缺失时作为别名。同名参数不要重复：本地 xnu-8796
`pexpert/gen/bootargs.c:90–109,140–185` 对字符串继续扫描，后一个
同名项覆盖前一个，不会合并。`disable-watchdogd=1` 不是该机制的
前提，SBU 已有该参数，必须原样保留。

只读挂载既有 donor OS window，读取到 system domain 的
`/System/Library/LaunchDaemons/com.apple.mobileactivationd.plist`：
`Label=com.apple.mobileactivationd`，程序为
`/usr/libexec/mobileactivationd`，`MachServices` 包括
`com.apple.mobileactivationd` 和 `com.apple.mobileactivationd.lockdown`；
未设置 `RunAtLoad`。挂载已卸载，没有改写镜像；此静态 donor 证据不证明
运行中 launchd 接受策略或任何具体 XPC 对端。

`package/nuwa-data/nuwa_data_mount.c:549–586` 在 Data 的设备、APFS
和读写模式验证成功后、initproc exec 前调用策略；调用者忽略返回值。
策略 `nuwa_watchdog_policy.c:225–350` 生成 root:root/0644 XML，
安全创建同目录临时文件，并在准备成功后 rename **覆盖整个**
`/private/var/db/com.apple.xpc.launchd/disabled.plist`，不是合并旧
plist；还创建或校验同目录空的 `disabled.migrated` 标记。目标条目值为
`true`。任一步失败可能不提交新列表，不能仅凭参数断言生效。

**可逆性**：该策略写入挂载的 Data 文件；同一 Data 的持久内容可跨启动
保留，V1-NODUR 和设备实际挂接/断电耐久尚未证明。

1. SBU 保留 `disable-watchdogd=1 nuwa-lite=1`。下次启动若移除
   `disable-jobs`，且 Data 校验和策略 rename 均成功，会用 watchdog 和
   lite 的新列表覆盖旧文件，移除 mobileactivationd 和原有显式
   IconServices 标签。要只撤销 mobileactivationd 并保留 SBU 旧行为，
   应使用 `disable-jobs=com.apple.iconservices.iconservicesagent`，
   仍保留 watchdog/lite；只有提交成功才完成撤销。
2. 若所有策略参数都缺省，函数直接返回，**不会清除**已有
   `disabled.plist` 或 `disabled.migrated`；若策略执行失败，也不能假设
   旧禁用已撤销。因此只移除参数不保证解除，需成功重写列表，或经单独
   授权手工修改该 Data plist 中的键并保留其他需要的键，再核对生效。
3. 另一个潜在手段是单独授权的 Data overlay reset：成功 reset 会丢弃旧
   overlay 内容并回到 seed，但丢弃范围远不止一个禁用项，且之后策略仍
   会按当次参数重写。`sheng-data-reset=1` 不是自清除；本候选不含 reset，
   `nuwa-mg-reset=1` 也不是 Data reset。不得将 reset 当作本实验的自动
   恢复，实际 reset 与持久性均须另行验证。

先前实际使用的 V1-NODUR daily 参数原文，见
[记录](nuwa-v1-nodur-20261128.md) 与
[刷写观察](nuwa-v1-nodur-daily-boot-20261128-observation.md)：

```text
-v serial=3 native-ufs-root=1 native-ufs-lun=0 nuwa-pmgr=2 rd=uuid boot-uuid=DADD93F8-DBBF-4B17-A1DF-0F11E64172F7 boot-progress=2 aks=1 disable-watchdogd=1 build-tag=V1-NODUR boot-progress-scale=3 sheng-data-persist=2 sheng-log-reserve=1024 offline-mobile-graphics-load=1 offline-legacy-register=1 offline-legacy-gop=1 offline-legacy-pm=1 offline-legacy-phase=4 offline-legacy-validate=1 offline-legacy-transfer=1 offline-legacy-cpu-present=1 nuwa-lite=1 nuwa-mg-reset=1 nuwa-hid-standin=1 nuwa-sb-stack=900 disable-jobs=com.apple.iconservices.iconservicesagent nuwa-ufs-neon=1
```

## SBU 回读与候选身份

实际回读的 SBU outer SHA-256
`7451848c8d89f8779f2684439b6ef5baaf0b82d1869399accc2bdef3186c9ee2`；
其中 kernel SHA-256
`f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe`，
seed SHA-256 `3c81135b384d8e090521205f2d69b3c197521e6d03c63682419d021bf0f24e5e`，
ADT SHA-256 `1c27ac99092965dac2fbb5efb188d577abb6b89f0126441a79383261ea1cde17`。
实际两个 outer 的 FAT 回读逐字节比较，唯一参数变化是：

```diff
-disable-jobs=com.apple.iconservices.iconservicesagent
+disable-jobs=com.apple.iconservices.iconservicesagent,com.apple.mobileactivationd
```

其余参数字节及顺序不变，无 `sheng-data-reset`。长度 576 → 604 字节，
连 NUL 为 605，小于 xnu-8796 的 608 字节缓冲。FAT 文件内容只有
`EFI/UniXNU/unixnu.toml` 和 `EFI/UniXNU/Payloads/kernel.macho.adt`
不同；kernel、seed、trust 与其他 FAT 文件内容相同，outer 首尾相同。

`scripts/build-chmh-only-payload.py:39–45` 的实验身份包含 `args`；
`scripts/package-nuwa-crashcap.py:254–261,285–300,330–337` 审计
要求重算后等于 ADT `/chosen/boot-manifest-hash`。实际 SBU 的旧值为
`b6eca5e03d0a696cde890d11557c3be73b8695e64b3bdc432fba298757f7060c77380d758e833685bfdfd5ce915ff82f`；
候选的重算值为
`cea7b580ad919e91367a4ce06c24f263844dd4c4c38f4da0a655d56383bc812c21a4161781d9abe4801dafce2d7cf3bf`。
回读 ADT 的 CHMH 与重算值相同。主控澄清只允许该 CHMH 区间重绑；
它是未认证实验身份，不是 Apple 认证，认证仍 NOT REACHED。

ADT 回读直接比较：旧 CHMH 在偏移 `9568`（`0x2560`），长度 48 字节；
区间前后字节逐一相等，区间内实际 47 个字节不同。将两份 ADT 对应
48 字节清零后逐字节相等，SHA-256 均为
`c3953d040f09e71cad8be861cb1fac27b8ec7c4f2391fddccecc0727c0dc0eb4`。
另解析整棵 ADT，只有 CHMH 值变化；四项安全属性仍是 `0/0/1/1`，
`unique-chip-id`、`chip-id`、`random-seed` 和 AMNM 字节保持相同。

| 产物 | SHA-256 / 大小 |
| --- | --- |
| outer | `1d0d3735373244665903386eca149c02356a5f6a06f8ba0b7eebd0bf0e2ef6fa` / 100663296 B |
| kernel | `f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe` / 52260864 B |
| ADT | `b580069d1d51ddcc96801e77c12c7dfec07798038425bd89b86076c665ad7b34` |
| FAT | `ae6a737284aebb886998ece50bf548020bf653769208726e2a49139b63ff2cc5`；空闲 10968064 B |
| seed | `3c81135b384d8e090521205f2d69b3c197521e6d03c63682419d021bf0f24e5e` |

候选为 `out/nuwa-disable-mad-candidate-20261129-package/vendor_boot.img`；
保留 SBU 的 retained v1 daily 构成和 `nuwa-mg-reset=1`，无 Data reset。
既有 UCRT 路径可能写 Data，V1-NODUR 不证明断电耐久。
出包后只读检查远端 HEAD：nuwa
`535fed8620fd7e9d395ed16d51bd70a3492a4c8a`，UniXNU
`47657585ad2b357de7d544e7bd94057d0cef6c13`；本地 UniXNU 基座仍为
`693f5d9cae8a408dd18b39f3f9fdc4228c934241`，未改变 pin。

## 本次检查

- 基线和候选各自的 outer `--audit-only`、`fsck.fat -vn` 均 exit 0；
  候选为 9 files、107600/129022 clusters。候选 audit 对两份实际 outer
  回读逐文件比对，并重新计算新旧 CHMH 和检查 ADT 非 CHMH 字节。
- `scripts/test-nuwa-watchdog-policy.py` 和
  `scripts/test-nuwa-watchdog-atomic.py` exit 0；对前者做内存中的精确
  双标签变体，得到 34 键、1605 字节及两个各出现一次的 XML 条目。
  fixture 替代了 boot-arg 解析器和设备 syscall，不是设备验证。
- 内存变体第一次因自写测试脚本对现有 `puts` 行的缩进假设错误而在
  生成 fixture 前断言失败；修正匹配后 exit 0。没有改项目源码。
- `git diff --check` exit 0，仅覆盖已跟踪文件；本文另做空白检查。
  没有新内核构建、设备操作、提交或 push。

独立 verifier 对最终输入复跑（WSL root，Windows Git 另跑
`git diff --check`）：

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
p=/home/wh1stl3/.local/bin/python3.11
$p -B out/nuwa-disable-mad-candidate-20261129.py --audit-only
fsck.fat -vn out/nuwa-disable-mad-candidate-20261129-package/readback-fat.img
$p -B scripts/test-nuwa-watchdog-policy.py
$p -B scripts/test-nuwa-watchdog-atomic.py
sha256sum out/nuwa-disable-mad-candidate-20261129-package/vendor_boot.img \
  out/nuwa-sbu-candidate-20261129-build/kernel.macho
```

需要复现出包时，脚本的 `--out` 必须指定全新 `out/` 子目录；
重新生成的 outer 须重新审查，不能沿用原候选的审查结论。
