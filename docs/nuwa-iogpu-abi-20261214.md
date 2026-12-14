# 20H392 GPU Phase 0 内核 ABI 取证（2026-12-14）

状态：**self-checked（主机侧静态派生与核对，未独立复核；无设备操作、无运行时实例化、无 Metal/桌面/Adreno 声明）**。

## 1. 输入与复算

| 项 | 值 |
| --- | --- |
| donor kernelcache | `out/apple-inputs/kernelcache.decompressed`（50,937,856 B，SHA-256 `2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221`） |
| 固定 prelink slide | `-0x1000000` |
| xnu-8796 DWARF 交叉核对 | `out/current/xnu-objects-0.bin`（`mac_vfs.o`、`IOService.cpo`、`IOUserClient.cpo`，SHA-256 `6d9c3662...85608f`） |
| 派生脚本 | `scripts/derive-nuwa-iogpu-abi.py` |
| 产物（`out/` 被 gitignore） | `out/nuwa-iogpu-abi-20261214/report.json` |

复算（WSL，`cwd = UniXNU-nuwa`）：

```sh
PATH="/opt/unixnu-linux/llvm/bin:/opt/unixnu-linux/bin:$PATH" \
  python3 -B scripts/derive-nuwa-iogpu-abi.py
```

当前清洁内核 `out/current/prelink-0.bin`（`abe51e74...`）已按 `-0x1000000` 纳入 `com.apple.iokit.IOGPUFamily`（`0xfffffff004544440`）与 `com.apple.security.sandbox`（`0xfffffff0042365c0`），未纳入 `com.apple.AGXG10P`。

## 2. 五项内核侧 ABI 结论（donor VA，linked = + -0x1000000）

### 2.1 `IOAcceleratorES`（`com.apple.iokit.IOGPUFamily`）

- **大小与虚表**：实例 **136 B**、`__ZTV15IOAcceleratorES`（`0xfffffff006fc9e68`，vptr `0xfffffff006fc9e78`，linked `0xfffffff005fc9e78`），共 **168 槽**；与内核 `__ZTV9IOService`（168 槽 / xnu-8796 136 B）相比仅 `[0, 1, 7]` 不同，**0 个运行期虚函数覆盖**（`operational_overrides = []`）。
- **`gMetaClass` / `getMetaClass`**：`gMetaClass` 位于 `__PRELINK_DATA`/`__DATA,__common` `0xfffffff007bb6448`（linked `0xfffffff006bb6448`，初始为 0）；`getMetaClass` 在 `0xfffffff006b452b4`；`MetaClass::alloc`（slot 13，`0xfffffff006b452f4`）返回 `0`（抽象基类）。
- **`C2` / `D2` 链**：`C2`/`C1` 别名 `0xfffffff006b45228`、`0xfffffff006b45248` 调用 `__ZN9IOServiceC2EPK11OSMetaClass` 并写入 vptr；非删除析构 `D2`（`0xfffffff006b45268`）及 `D1`（`vptr[0] = 0xfffffff006b4526c`）尾调 `__ZN9IOServiceD2Ev`；`D0`（`vptr[1] = 0xfffffff006b45270`）调用 `IOService::D2` 后尾调 `_OSObject_typed_operator_delete`。

### 2.2 `IOGPU`（`com.apple.iokit.IOGPUFamily`）

- **大小与虚表**：继承 `IOAcceleratorES`，实例 **704 B**（`0x2c0`）；`__ZTV5IOGPU`（`0xfffffff006fca458`，vptr `0xfffffff006fca468`，linked `0xfffffff005fca468`），共 **214 槽**。
- **继承覆盖与纯虚槽**：前 168 槽覆盖 `[0, 1, 7, 14, 81, 82, 86, 87, 111, 141]`（7 个运行期覆盖 `[14, 81, 82, 86, 87, 111, 141]`）；10 个纯虚槽（`___cxa_pure_virtual`）为 **`[170, 174, 189, 192, 194, 195, 196, 199, 201, 204]`**。
- **构造/析构/工厂**：`gMetaClass = 0xfffffff007bb6470`（linked `0xfffffff006bb6470`），`getMetaClass = 0xfffffff006b45370`，`MetaClass::alloc`（`0xfffffff006b453b0`）返回 NULL；受保护 `C2` `0xfffffff006b45344`、受保护 `D2` `0xfffffff006b45364`；抽象 `D1`/`D0`（`0xfffffff006b45368`/`c`）为 `brk #0x1` 陷阱。
- **`start`（slot 86，`0xfffffff006b45590`）与 `newUserClient`（slot 141，`0xfffffff006b46e50`）**：
  - 首个纯虚钩子为 **slot 194**（`configureDevice(IOService *)`，`0xfffffff006b456b8`，`x0=this, x1=provider -> bool`）。
  - slot 41 读取 `"model"`（`OSData`、`>4094` 截断为 `4095 + NUL`）；`IOCoreSurfaceRoot` 匹配并无限等待（`UINT64_MAX`）；slot 192 输出配置结构体至 **`this + 472`**，校验四项字段：`accelName`（`+0`/实例 `+472` 非空）、`numEventChannels`（`+24`/实例 `+496` 非零）、`waitForGPUTimeoutSeconds`（`+84`/实例 `+556` 非零）、`maxSchedulerPriorityCount`（`+124`/实例 `+596 <= 8`）。
  - `newUserClient` 在 `type & 0xffff == 1` 时存类型于 `this + 372` 并调用 **slot 198** 分配 `IOGPUDeviceUserClient`（再调 `0xfffffff006b2d0dc` 传入 `task` 与 `type >> 16`）。

### 2.3 `IOGPUDeviceUserClient`（`com.apple.iokit.IOGPUFamily`）

- **大小与虚表**：继承 `IOUserClient`（xnu-8796 与 20H392 均为 216 B / 186 槽），实例 **304 B**；`__ZTV21IOGPUDeviceUserClient`（`0xfffffff006fc6408`，vptr `0xfffffff006fc6418`，linked `0xfffffff005fc6418`），共 **189 槽**。
- **覆盖与扩展槽**：前 186 槽差异为 `[0, 1, 7, 14, 86, 87, 168, 169, 172]`（6 个运行期覆盖 `[14, 86, 87, 168, 169, 172]`；**slot 185 `getTargetAndTrapForIndex` 未覆盖**）；新增虚槽 `[186, 187, 188]`（`0xfffffff006b2ebd8`、`0xfffffff006b2ed98`、`0xfffffff006b2efac`）。
- **`gMetaClass` / `C2` / `D2` / `free` / `start`**：`gMetaClass = 0xfffffff007bb5fc0`，`getMetaClass = 0xfffffff006b2cfb0`，`C2`/`C1` = `0xfffffff006b2cf24`/`0xfffffff006b2cf44`，`D2` = `0xfffffff006b2cf64`；`free`（slot 14，`0xfffffff006b2d1d4`）按 `[288, 272, 264, 216, 240]` 判空释放；`start`（slot 86，`0xfffffff006b2d170`）以 `IOGPU::gMetaClass` 做 `safeMetaCast` 存 `+248` 并调 slot 186；slot 186 调 `IOGPU` slot 170（shared descriptor 存 `+264`，out `+280`）、`createMappingInTask(..., 0x04001001, ...)` 存 `+272`，并调 `IOGPU` slot 177（分配 `IOGPUDevice` 存 `+288`），失败走 slot 187 清理。

### 2.4 `AGXG10P_B0` 身份（`com.apple.AGXG10P`）

- **`IOKitPersonalities["AGXG10P_B0"]`**：`CFBundleIdentifier = "com.apple.AGXG10P"`、`IOClass = "AGXAcceleratorG10P_B0"`、`MetalPluginName = "AGXMetalA11"`、`IOMatchCategory = "IOAcceleratorES"`、`IOProviderClass = "AppleARMIODevice"`、`IONameMatch = ["gpu,t8015"]`、`IOGLESBundleName = "AppleMetalGLRenderer"`、`IOSourceVersion = "227.6.5"`（同 kext 另含 `AGXG10P_A0` / `MetalPluginName = "AGXMetalG10A0"`）。
- **继承链**：`AGXAcceleratorG10P_B0`（14984 B）→ `AGXAcceleratorG10`（14984 B）→ `AGXFamilyAccelerator`（14976 B）→ `AGXAccelerator`（14976 B）→ `IOGPU`（704 B）→ `IOAcceleratorES`（136 B）→ `IOService`（136 B）。
- **具体 vtable 与锚点**：vptr `0xfffffff006fd4570` 共 390 槽；10 个 `IOGPU` 纯虚槽均落入 `com.apple.AGXG10P` `__TEXT_EXEC`。其中 slot 170（`0xfffffff006b57260`）读 `this + 1024`，slot 189（`0xfffffff006b573b8`）经 slot 251 分配、slot 21 初始化 device，slot 194（`0xfffffff006b92258`）调 `0xfffffff006b57ac0`（含 `"virtual bool AGXAccelerator::configureDevice(IOService *)"` 与 `interrupts`/`RGXRegs`/`FenderRegs`）。

### 2.5 `com.apple.security.sandbox`（`mpo_iokit_check_open*` 与 slot-7 遍历）

- **布局来源**：`xnu-8796` `mac_vfs.o` DWARF 给出 `mac_policy_conf`（`mpc_name=0x0`、`mpc_fullname=0x8`、`mpc_ops=0x20`）与 `mac_policy_ops`（`mpo_iokit_check_open_service=0x648`、`mpo_iokit_check_open=0x9e8`）。
- **策略表与 open 钩子**：`policy_conf = 0xfffffff006ef8d38`（`__DATA_CONST`，`"Sandbox"` / `"Seatbelt sandbox policy"`），`policy_ops = 0xfffffff006ef8d98`：
  - `mpo_iokit_check_open`（`ops+0x9e8` = `0xfffffff0064c5f4c`，linked `0xfffffff0054c5f4c`）：存 `x1`（client）至 `[sp, #192]`，以 `w1 = 62`、`x2 = sp` 调评估器 `0xfffffff0064bcbe0`。
  - `mpo_iokit_check_open_service`（`ops+0x648` = `0xfffffff0064c1e30`，linked `0xfffffff0054c1e30`）：存 `x1` 至 `[sp, #192]`、存 `w2`（open type）至 `[sp, #216]`，以 `w1 = 63`、`x2 = sp` 调同一评估器 `0xfffffff0064bcbe0`。
- **`getMetaClass` slot-7 类继承遍历**：位于 `0xfffffff0064b93f0`（176 B，linked `0xfffffff0054b93f0`，由 `0xfffffff0064ccb3c` 调用）；先对 `__ZN15IORegistryEntry9metaClassE` 做 `safeMetaCast`，再调虚槽 7 `getMetaClass`（`ldr x8,[x0]; ldr x8,[x8,#56]; blr x8`），循环调用 `OSMetaClass::getClassName`（`0xfffffff0064b9444`）、`_strncmp` 与 `OSMetaClass::getSuperClass`（`0xfffffff0064b9470`），非空回跳 `0xfffffff0064b9440`。

## 3. 与目标参数及 `UniXNU` iOS 17 参考脚本的差异对照

与本轮要求核对的参数（`IOAcceleratorES` 136 B / 168 槽 / 0 运行期覆盖、`IOGPU` 704 B / 214 槽、`IOGPUDeviceUserClient` 304 B / 189 槽、`AGXG10P_B0` `MetalPluginName=AGXMetalA11`、Sandbox `mpo_iokit_check_open*` 与 slot-7 遍历）**全部一致**。

与 `UniXNU/scripts/audit-target-*.py`（面向 iPad7 / iOS 17 donor）对比，20H392（iOS 16.7.16）存在以下具体差异（不可直接跨用 iOS 17 参考脚本里的常量）：

| 项 | nuwa 20H392 | `UniXNU` iOS 17 参考 | 说明 |
| --- | --- | --- | --- |
| `IOGPU` 实例大小 | **704 B** | 736 B | 小 32 B |
| `IOGPU` vtable 槽数 | **214** | 215 | 192 之上少 1 槽 |
| `IOGPU` 纯虚槽号 | **`[170,174,189,192,194,195,196,199,201,204]`** | `[170,174,189,192,195,196,197,200,202,205]` | 194 起整体 `-1` |
| `IOGPU::start` 首纯虚（`configureDevice`） | **slot 194** | slot 195 | 随上述槽位 `-1` |
| `IOGPU::start` 配置结构体输出偏移 | **`this + 472`** | `this + 488` | 偏移 `-16` B；相对字段 `+0/+24/+84/+124` 不变 |
| `IOGPU::newUserClient` 分配槽 / 类型字段 | **slot 198 / `+372`** | slot 199 / `+380` | 槽位 `-1`、偏移 `-8` B |
| `IOGPUDeviceUserClient` 运行期覆盖 | **`[14,86,87,168,169,172]`** | `[14,86,87,168,169,172,185]` | 20H392 未覆盖 slot 185（`getTargetAndTrapForIndex`） |
| `AGX` shared descriptor 字段 / device 分配槽 | **`+1024` / slot 251** | `+1072` / slot 257 | `IOGPUDeviceUserClient` slot 186 均调 `IOGPU` slot 177（`0xf942c508`） |
| Sandbox `mpo_iokit_check_open` 上下文 / 操作号 | **`[sp,#192]` / op `62`** | `[sp,#216]` / op `63` | 20H392 由 `mpo_iokit_check_open_service`（`0x648`）承担 op `63` 与 `[sp,#216]` type |
