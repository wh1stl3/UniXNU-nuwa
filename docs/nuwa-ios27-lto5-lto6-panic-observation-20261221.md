# nuwa iOS 27.0.1 24A446 lto5/lto6 观察：IOKit 首次 IIG dispatch 的 PAC 失败（2026-12-21）

## 结论

- lto5 照片判读：slot 51 品红，说明 `PE_lockdown_iokit()` 已返回；slot 52–56 已到达，slot 57 及之后未到达；slot 79 红色，说明已进入 panic。slot 27–29 仍为黑，与 lto4 一致。
- lto6 开启 `panic_screen=true` 后，panic screen 在设备上成功显示文本：`PAC Failure from kernel with IA key while branching to x8 at pc 0xfffffff00b2e3770, lr 0xfffffff00b2e24dc`。x8/x16 是指向 `IOService::StateNotificationItemCreate_Impl` 的 PAC 签名指针，签名 discriminator 为 `0xa2a5`，调用点 `blraa x8, x17` 认证 discriminator 为 `0xbcad`，认证失败。
- 栈符号化：`IOService::_Dispatch(IOService*, IORPC)`（pc）← `IOService::Dispatch(IORPC)` ← `OSMetaClassBase::Invoke(IORPC)` ← `IOService::StateNotificationItemCreate` ← `IOSystemStateNotification::initialize` ← `IOService::setPlatform` ← `IOPlatformExpert::start` ← `IOService::startCandidate` ← `probeCandidates` ← `doServiceMatch` ← `_IOConfigThread::main` ← `Call_continuation`。
- 根因：Linux clang 24 没有 Apple 的 `__builtin_load_member_function_pointer`，IIG 生成的 `.iig.cpp` 走 union 回退；在 `-fptrauth-function-pointer-type-discrimination` 下，成员函数指针物化使用成员函数指针类型 discriminator（`0xa2a5`），而调用点按 `cfnty` 函数指针类型 discriminator（`0xbcad`）认证。lto6 的 panic 是这个不匹配的首次命中，不是新硬件问题。

## 设备门禁与刷写

- lto5：`fastboot devices` 唯一 `<nuwa-serial>`，`getvar product`=`nuwa`，`current-slot: b`，`slot-unbootable:b: no`；`flash vendor_boot_b C:\Users\Public\vendor_boot_lto5.img` 退出码 0。首次重启后设备回到 fastboot 且 `slot-unbootable:b: yes`，按 unbootable 自动恢复规则 `set_active b` 清除标记后重启；随后停在探针/panic 屏，不在 fastboot/adb。
- lto6：用户手动进入 fastboot 后按同一门禁刷入 `C:\Users\Public\vendor_boot_lto6.img` 到 `vendor_boot_b`，退出码 0；重启后停在 panic 屏，不在 fastboot/adb。
- 照片：lto5 为 `8b657487e71b0466cd03d8f7951ccf78.jpg`（2000×1500），lto6 为 `f624890f9187386437a427913a40a6a4.jpg`（2000×1500）。

## lto5 探针判读

照片按 1440×3200 屏幕坐标采样 slot 方块（x=(n%10)*80, y=220+80*(n/10)）：

| slot 行 | 观察 | 判读 |
| --- | --- | --- |
| 0（0–9） | 固定色 | 全部到达 |
| 1（10–19） | 固定色 | 全部到达 |
| 2（20–29） | 20–26 固定色，27–29 黑 | 仍未进入 `bsd_init()` |
| 3（30–39） | 10/10 固定色 | 全部到达 |
| 4（40–49） | 10/10 固定色 | 全部到达 |
| 5（50–59） | 50 白、51 品红、52 蓝、53 黄、54 橙、55 品红、56 红；57–59 黑 | `machine_lockdown()` 返回；`PE_lockdown_iokit()` 返回；`zalloc_iokit_lockdown`、`StartIOKitMatching` 入口、`workLoop` 后、`registerService` 后、`startIOServiceMatching` 返回均到达；`processTopLevel` 未到达 |
| 6（60–69） | 60 青、61 绿，其余黑 | `sysctl_register_oid_early` 到达，后续新探针未到达 |
| 7（70–79） | 仅 79 红 | `panic_trap_to_debugger` 命中（panic 红块），其余 70–78 未到达 |

slot 51 的品红来自 `startup.c:944`（`PE_lockdown_iokit()` 之后），覆盖了 `prng_random.c:614` 的青色，因此 lto5 已证明 `PE_lockdown_iokit()` 返回；lto4 的 slot 51 青色歧义已消除。

## lto6 panic screen 证据

`payload-patch.log`：`patched kernel.macho: stage 1 blue bar, stage 2 magenta bar, no reset probe, panic screen (0xa16 bytes at 0xfffffff00ada45c8; common funnel at 0xfffffff00ab6ab84)`；`payload-seal.log`：`Source kernel POST integrity field populated; runtime selftests are still required`。

照片显示 panic screen 文本（关键行）：

```
PAC Failure from kernel with IA key while branching to x8 at pc 0xfffffff00b2e3770, lr 0xfffffff00b2e24dc
x8: 0x4b8397b00b3db334 x16: 0x4b8397b00b3db334 x17: 0x000000000000bcad
pc: 0xfffffff00b2e3770 lr: 0xfffffff00b2e24dc esr: 0x0000000072000000
frames ffffff00b6a30a8 ffffff00ada1a30 ffffff00ada0458 ffffff00ad9f874 ffffff00b2e3770 ...
pages=0x0000000001f224b free=0x0000000001f188b
```

对 lto6 `kernel.macho` 符号表解析：

- `pc 0xfffffff00b2e3770` = `IOService::_Dispatch(IOService*, IORPC) + 0x1938`；反汇编 `0xfffffff00b2e3754..0xfffffff00b2e3770`：`adrp x16, ...StateNotificationItemCreate_Impl; add x16, x16, #820; mov x17, #41637 (0xa2a5); pacia x16, x17; mov x8, x16; mov x17, #48301 (0xbcad); blraa x8, x17`。
- `x8` 低 36 位为 `0x00b3db334`，对应 `IOService::StateNotificationItemCreate_Impl`（`0xfffffff00b3db334`）；签名字段 `0x4b8397b` 与认证 discriminator `0xbcad` 不匹配。
- frames 对应 `handle_pac_fail` → `sleh_synchronous` → `fleh_synchronous` → `IOService::_Dispatch` → `IOService::Dispatch` → `OSMetaClassBase::Invoke` → `IOService::StateNotificationItemCreate` → `IOSystemStateNotification::initialize` → `IOService::setPlatform` → `IOPlatformExpert::start` → `IOService::startCandidate` → `probeCandidates` → `doServiceMatch` → `_IOConfigThread::main` → `Call_continuation`。

## 构建与产物

- lto5：`kernel.macho` sha256 `b621e18f413229a3deef2a65de1e5aec87218a637e13e89588f861b0580bd509`，`vendor_boot_lto5.img` sha256 `70f93a9862c67243b5ca3b1f046db8cde6911f420cd28fe3d33282bd96b6cd86`，BOOT_ARGS 553 B，payload `panic_screen=false`。
- lto6：prelink `kernel.macho` sha256 `47b1d510162eb4d09622e9cc6d75ac87b00ebea5d65cacc9866db6cd5cda503c`，payload 内核（panic screen 补丁 + POST 重封）`45a62fdc1f22dc2cb42c6cd47242c68d1a09d8af59e51ea1714084218c6250bc`，`vendor_boot_lto6.img` sha256 `f8aa55495a33d03b42f775e3253a31a3307e3509c9926ce28048704c7620a465`，BOOT_ARGS 553 B，`panic_screen=true`，prelink 仍 `missing={}`、`stubbed={'com.apple.security.Image4':4}`。
- 为让 panic screen 可用所做的修复：`patches/xnu-12377/nuwa-boot-probes.patch` 把 `NUWA_PROBE_FB_FLUSH` 从 `msr SCTLR_EL1/isb` 与 `CPACR` 之间移到 `msr CPACR_EL1` 之后；设备仓 `scripts/patch-xnu-entry-probe.py` 增加 fileset `com.apple.kernel` 的 `LC_SYMTAB` 解析；设备仓 `scripts/xnu-panic-screen.c` 照搬 `Kerfand-UniXNU-fuxi@3646a69` 的字形缩减（91 字形，超范围字符钳到 `?`），使 panic screen 在 clang 14 下为 `0xa16` 字节并适配 `0xa30` 字节 padding。

## 修复补丁与 lto7 状态

- 新增 `patches/xnu-12377/nuwa-iig-member-function-pac.patch`：`iokit/DriverKit/Makefile` 与 `iokit/Tests/TestServices/Makefile` 在 iig 生成 `.iig.cpp` 后调用 `iokit/DriverKit/fix-iig-member-function-pac.py`，把 `SimpleMemberFunctionCast` 在缺少 `__builtin_load_member_function_pointer` 时的 union 回退改为与 `OSMetaClassBase::_ptmf2ptf` 一致的 `auth_and_resign`：用 `__builtin_ptrauth_type_discriminator(typeof(func))` 认证成员函数指针，再用 `__builtin_ptrauth_type_discriminator(cfnty)` 重签。
- lto7 内核与 prelink 已完成（`kernel.macho` sha256 `c18113277f16ac6516cf89b4ed3c4b80ef081df3f36f697a14843bbfc38e1aae`，`missing={}`，4 个 Image4 stub）；实机已越过本 PAC 停点并到达 `bsd_init`/NativeUfs SMMU 新停点，见 `docs/nuwa-ios27-lto7-smmu-observation-20261221.md`。

## 验证状态

- 已验证（设备）：lto5 探针判读；lto6 panic screen 显示与 PAC 失败文本。
- 已验证（主机）：lto5/lto6/lto7 构建与 prelink 日志；lto6 panic 栈符号化；lto7 `kernel.macho` 中 `_Dispatch` 已按 `cfnty` discriminator 签名。
- 尚未验证：lto7 实机行为（panic 是否消失、slot 57+ 是否到达、后续停点）。
