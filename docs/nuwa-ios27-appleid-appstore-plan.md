# nuwa iOS 27.0.1（24A446 / D94AP）Stage 3：原生 Apple ID / iCloud / APNs / App Store 静态适配方案

> 本文档为纯离线静态审计与构建记录（手机保持 `fastboot` 零耗电）。
> 严格遵守隔离红线：**严禁跨用 `enuma` 资产、严禁把任何个人凭证 / 密钥 / `.p12` / `credential.bin` 写入 Git、严禁修改只读参考仓**。

## 一、开源参考来源与许可登记

| 组件 | 来源 | 许可 | 用途 |
| --- | --- | --- | --- |
| `nuwa-ldid.c`（源自 `fuxi-ldid.c`） | `Kerfand-UniXNU-fuxi/package/fuxi-ldid.c` | `MIT` | 零依赖 4 KiB ad-hoc Mach-O 重签工具（支持 thin 64-bit / FAT，保留 XML slot 5 与 DER slot 7 `0xfade7172`） |
| `NuwaAppleID.mm`（源自 `FuxiAppleID.mm`） | `Kerfand-UniXNU-fuxi/package/FuxiAppleID.mm` | `MIT` | 按进程角色隔离的 `mobileactivationd` / `akd` / `accountsd` / `appleaccountd` / `appstored` / `itunesstored` / `amsaccountsd` / `Preferences` / `AppStore` 兼容 dylib |
| `redwood_anisetted.mm` / `redwood_anisette_util.h` / `com.redwood.anisetted.plist` | `nx789j-hakios-ios26/userland/` | `MPL-2.0` | 设备端纯软件回环 Anisette 服务（`127.0.0.1:6969`，零虚拟机常驻依赖） |
| `redwood_fpdec.{c,h}` | `nx789j-hakios-ios26/userland/` | `MPL-2.0` | App Store `cryptid=1` 原地解密器（仅依赖 CommonCrypto / libSystem，0 PrivateFrameworks） |
| `apple-auth` `v0.1.3`（+ `apple-auth-store-v1-md.patch`） | `https://github.com/apple-auth/apple-auth` | `MIT` | Clean-room C++20 ADI provisioning / OTP 库 |
| `mbedtls` `v3.6.2` | `https://github.com/Mbed-TLS/mbedtls` | `Apache-2.0` | `apple-auth` 底层密码学库 |

## 二、`24A446` 系统卷实测守护进程清单（离线挂载 `/tmp/ios27-sys-mnt` 审计）

| LaunchDaemon Label | 运行用户 | 真实可执行文件路径（`24A446`） | 体积 | MachServices 数 | Entitlements 数 | Keychain 组摘要 |
| --- | --- | --- | ---: | ---: | ---: | --- |
| `com.apple.akd` | `mobile` | `/System/Library/PrivateFrameworks/AuthKit.framework/akd` | 4,859,072 B | 13 | 123 | `apple, ichat (+9)` |
| `com.apple.apsd` | `mobile` | `/System/Library/PrivateFrameworks/ApplePushService.framework/apsd` | 2,150,848 B | 2 | 47 | `apple, com.apple.apsd` |
| `com.apple.cloudd` | `mobile` | `/System/Library/PrivateFrameworks/CloudKitDaemon.framework/Support/cloudd` | 156,592 B | 3 | 57 | `com.apple.cloudd, com.apple.PublicCloudStorage (+1)` |
| `com.apple.itunescloudd` | `mobile` | `/System/Library/PrivateFrameworks/iTunesCloud.framework/Support/itunescloudd` | 2,461,472 B | 13 | 77 | `apple` |
| `com.apple.ckdiscretionaryd` | `mobile` | `/System/Library/PrivateFrameworks/CloudKitDaemon.framework/Support/ckdiscretionaryd` | 129,920 B | 1 | 7 | `-` |
| `com.apple.appstored` | `mobile` | `/System/Library/PrivateFrameworks/AppStoreDaemon.framework/Support/appstored` | 7,771,216 B | 19 | 141 | `apple` |
| `com.apple.mobile.installd` | `_installd` | `/usr/libexec/installd` | 928,064 B | 1 | 27 | `-` |
| `com.apple.fairplayd.H2` | `mobile` | `/usr/sbin/fairplayd.H2` | 18,196,720 B | 4（含 `com.apple.fairplayd`） | 12 | `-` |
| `com.apple.fairplaydeviceidentityd` | `mobile` | `/usr/libexec/fairplaydeviceidentityd` | 6,608,272 B | 1 | 18 | `-` |
| **`com.apple.appleaccountd`** | `mobile` | **`/usr/libexec/appleaccountd`** | 5,437,376 B | 13 | 78 | `com.apple.inheritance.cryptoaccess` |
| `com.apple.accountsd` | `mobile` | `/System/Library/Frameworks/Accounts.framework/accountsd` | 89,584 B | 4 | 122 | `apple, appleaccount (+5)` |
| `com.apple.amsaccountsd` | `mobile` | `/System/Library/PrivateFrameworks/AppleMediaServices.framework/amsaccountsd` | 3,818,624 B | 6 | 98 | `apple, com.apple.asd (+2)` |
| `com.apple.mobileactivationd` | `root` | `/usr/libexec/mobileactivationd` | 4,658,208 B | 2 | 33 | `lockdown-identities, com.apple.mfiaccessory` |
| `com.apple.cdpd` | `mobile` | `/System/Library/PrivateFrameworks/CoreCDP.framework/cdpd` | 74,400 B | 1 | 29 | `apple, com.apple.certificates (+5)` |
| `com.apple.SecureBackupDaemon` | `root` | `/System/Library/PrivateFrameworks/CloudServices.framework/Helpers/com.apple.sbd` | 642,416 B | 2 | 30 | `com.apple.sbd, com.apple.lakitu` |

### 关键 `24A446` 路径与实机差异（相对 `fuxi` 补丁 & `23G90`）
1. **`appleaccountd` 路径变更**：`fuxi-appleid-compat-inject.patch` 写的是 `/System/Library/PrivateFrameworks/AppleAccount.framework/Support/appleaccountd`，但 `24A446` 实机路径为 **`/usr/libexec/appleaccountd`**。内核注入白名单必须修正。
2. **`AppStore.app` 不在 `/Applications/AppStore.app`**：系统卷 `/Applications/AppStore.app/AppStore` 不存在，实际经 `owner-staged-apps=1` 由 `/private/var/staged_system_apps` 提供，或被用户重新安装到 `/private/var/containers/Bundle/Application/`。内核注入规则须同时匹配 `/private/var/staged_system_apps/.../AppStore.app/AppStore` 与容器路径后缀。
3. **`bk54` 实机 `klog` 捕获的 `fairplayd` 沙盒拒绝**：`Autobox: itunesstored(197) deny(1) mach-lookup com.apple.fairplayd`（`com.apple.fairplayd.H2.plist` 实际已注册 `com.apple.fairplayd` 等 4 个 MachService，`fairplaydeviceidentityd` 亦已驻留）。后续上机需核查 `itunesstored` 对 `com.apple.fairplayd` 的访问授权。
4. **`bk54` 实机基线已在线进程**：`akd`、`apsd`、`cloudd`、`itunescloudd`、`appstored`、`installd`、`fairplaydeviceidentityd`、`Preferences` 均已在 `bk54` 正常驻留，且 `akd` 已发起 HTTPS 连接。
5. **额外需纳入 `nuwa` 适配的守护进程**：`cloudd`（`akpu->cku`、Persona 归一化、`icloud-content.com` 禁 HTTP/3）、`cdpd`（抑制无 SEP 交互式硬件修复弹窗）、`com.apple.sbd`（标准 PCS 33 组身份）。

## 三、去掉侧载（AppSync 运行时）vs 保留 App Store 解密信任

按用户指示「考虑到之后要做 Apple ID 和 App Store，可以把侧载代码去掉」，精确划分边界如下：

- **可移除的纯侧载部分**：
  - `patches/xnu-12377/sheng-appsync-runtime.patch`：在 `native_gpu_addon_prepare()` 挂载 `/private/var/ngpu/appsync/{lib,libexec,helper,coreservices}` 覆盖 `installd`、`MobileInstallationHelperService`、`SpringBoard` 与 `unixnu-appinst` —— 这些仅服务于脱机 `.ipa` 侧载（`IPAInstaller` + `UniXNUAppSync.dylib`），App Store 路线不需要。
- **必须保留的信任底层（App Store 解密重签必需）**：
  - `patches/xnu-12377/sheng-appsync-user-trust.patch`（`appsync_trust_user_code()`）：在 `ubc_cs_blob_add()` 注册 `/private/var/.../*.app/*` 的已校验 CDHash 到 `kTCTypeEngineering` 运行时 trust cache，并在 `exec_mach_imgact()` 清除 `load_result.platform_binary` 位。**SM8550 未启用 `CONFIG_SPTM` / `PMAP_CS_PPL_MONITOR`，路径完整就绪。**
  - 当 App Store 下载的 `cryptid=1` 应用经 `redwood_fpdec` 原地解密并用 `nuwa-ldid` 4 KiB ad-hoc 重签（保留 XML slot 5 与 DER slot 7）后，必须依赖此内核路径才能正常启动而不被 AMFI 拦截或触发平台进程 `EXC_GUARD`。

## 四、离线构建产物与验证记录

已在 `macos-vm` 完全独立的 `~/nuwa-stage3-24a446/` 目录（**零接触 `enuma` 目录，依赖直接取自官方 `apple-auth@98c862f7` 与 `mbedtls@107ea89d`**）使用 `iPhoneOS27.3-ldcompat.sdk` 交叉编译为 `arm64e`，并经 `nuwa-ldid-host` 统一以 **4 KiB 页（`pageSize=4096`、`CS_ADHOC`）** 重签；产物同步至 `.cache/stage3-24a446/`（不入 Git，**不污染当前 `bk54`/`bk55` 的 `gpuaddon.bin`**）。

| 产物 | 体积 | 架构 / 页大小 | CDHash (SHA-256 前 20 B) | SHA-256 (前 12 位) |
| --- | ---: | --- | --- | --- |
| `nuwa-ldid` | 50,902 B | `arm64e` / `4096` | `b502774d3a2ee757bc19a17efb3d9f7d972c09fa` | `8c031fd242c4` |
| `redwood_fpdec` | 91,434 B | `arm64e` / `4096` | `50c80e7d3c4481426d0545f55937403972dfea72` | `17de3a5f4e43` |
| `redwood_anisetted` | 808,750 B | `arm64e` / `4096` | `1249779ff750f5a8506fbe543b48e7da73f10622` | `f9f6b1390e34` |
| `libNuwaAppleID.dylib` | 175,329 B | `arm64e` / `4096` | `27cf72fbcafe279527b6ef215d07f9dc79381831` | `8ce9e7e62c32` |
| `com.redwood.anisetted.plist` | - | XML plist | `RunAtLoad=false`, `JetsamPriority=100` | `5083f5d34bcc` |

- **自检全部 PASS（`STAGE3_VERIFY_PASS`）**：
  - 全部 4 个二进制均通过 `MH_MAGIC_64` / `arm64e` / `CS_ADHOC` / `pageSize=4096` / **0 个 `PrivateFrameworks` 静态依赖** 校验；
  - `nuwa-ldid` 对真实 `24A446` `ckdiscretionaryd` 样本重签测试通过：完整保留 **XML slot 5（`0xfade7171`, 703 B）** 与 **DER slot 7（`0xfade7172`, 388 B）**；
  - 输出目录零 `.p12`/`.pem`/`.key`/`credential.bin`。
  - 注：`NuwaAppleID.mm` 已剔除 `SpringBoard` 重复 120 Hz hook（由 `NuwaBacklightMode.dylib` 负责），禁用未接入的 `locationd` hook，并为 `cloudd`、`cdpd`、`com.apple.sbd` 补充 `kRoleKeychain`。

## 五、实机接线与验证结果（`bk57`，`2fb9f1988a9c…`）

> **打包原则（控体积红线）**：`libNuwaAppleID.dylib` 与 3 个 Stage 3 工具复用现有 `/usr/lib`（`bluetooth-lib/`）与 `/usr/libexec`（`wifi-bin/`）叠加目录，并通过内核 `nuwa-appleid-compat-inject.patch`（`NUWA_P_LCOMPAT` + `AMFI __mac_syscall call 90`）注入，**零拷贝苹果系统二进制**。`gpuaddon.bin` 仅由 `14,521,360 B` 增至 **`14,950,448 B`（`+419 KB`）**，保持 `board.toml` `size_mib = 185` 与 `BOOT_ARGS = 605 B < 608 B`。

- **已完成接线**：
  - `patches/xnu-12377/nuwa-appleid-compat-inject.patch`（加入 `series`，`xnu-12377.121.6` 零报错）：修正 `/usr/libexec/appleaccountd`、`/usr/libexec/installd`、`/private/var/staged_system_apps/.../AppStore.app/AppStore`（含容器路径）并覆盖 `cloudd`/`ckdiscretionaryd`/`cdpd`/`com.apple.sbd`（保留 `nuwa-no-appleid-fix=1` 退路）。
  - `redwood_anisetted`（`259c8196…`, `808,750 B`）：补齐 `GET /anisette` 路由、默认指向 `/usr/libexec/{redwood_fpdec,nuwa-ldid}`、零凭证启动打等待日志、严格监听 `127.0.0.1:6969`（`poll(-1)` 零空闲唤醒）、以 `org.unixnu.anisetted` 合入 `xpc/launchd.plist`（`730 -> 731`，4K detached sig `CDHash=05d26252…`）。
  - `libNuwaAppleID.dylib`（`ebbf79a1…`, `176,257 B`）：兼容 `redwood_anisetted` 返回格式、移除原 `fuxi` 硬编码 LAN IP `192.168.1.25:16969`、新增 `kRoleInstalld`（`MIExecutableBundle validateSinfWithError:` + `MIInstallableBundle finalizeInstallationWithError:`，无 `.rw_fpdec_armed` 时仅记录等待 `/private/var/hakios/fairplay/credential.bin` 并优雅返回 `YES`）。
  - 打包脚本：`scripts/stage_nuwa_stage3_addon.py`（`gpuaddon.bin` `7aa11458…` / `owner-trust.bundle` `97c7d4b1…`，16 modules）。
- **实机验证（`<nuwa-serial> slot b`，双启测完即回 `fastboot` `3828 mV`）**：
  - `bk check inputs --deny-history`：`189 unique files, 0 failures`；`bk57` 首启 `ADDN files=25 wr=6 same=19 fail=0 err=0`，二次重启 `wr=0 same=25 fail=0 err=0`。
  - **14 个 Stage 3 进程全部常驻且 PID 前后不变（0 崩溃循环）**：`redwood_anisetted[64]`、`accountsd[35]`、`amsaccountsd[90]`、`apsd[125/126]`、`itunescloudd[150/142]`、`akd[165/157]`、`appstored[169/165]`、`appleaccountd[171/168]`、`installd[188/176]`、`cloudd[182/181]`、`itunesstored[200/190]`、`cdpd[210/196]`、`com.apple.sbd[289/285]`、`fairplaydeviceidentityd[218]`。
  - `klog` 捕获 `[nuwa-appleid-inject] pid=190 itunesstored -> /usr/lib/libNuwaAppleID.dylib`、`pid=196 cdpd -> /usr/lib/libNuwaAppleID.dylib`；`fairplayd` 拒绝日志来源于 `com.apple.fairplayd.H2` 暂留 `lite_jobs[]` 禁用列表（因 `KeepAlive: True`，可在人工实测时用 `enable-jobs=com.apple.fairplayd.H2` 放开）。
  - **全栈零回归（`bk57_unlocked.png`）**：解锁桌面与天气/日历小组件/Liquid Glass Dock 正常无白块、`PANEL mode=120 te=16485->8237us`、`SWP2 ok=352 rej=0`、`ZERO org.unixnu.metal denials`、`WIFI sta=6 bss=19`、`BT st=2`、`UCSI st=9 pd=5`、`BAT port=1 lim=3/0 mtbf=6/5/0/1500mA`、`VPU st=6`、`AES rc=1`、`IOKIT busy=0`、`DATA st=2 gib=206 er=0`、`PSCI pd=135/135 err=0`。

## 六、人工提供 `credential.bin` / `apns_identity.p12` 后的最短验收清单

1. **FairPlay 解密凭证（App Store 下载必需）**：将从个人账号提取的 `arm64e` `credential.bin` 放置到 `/private/var/hakios/fairplay/credential.bin`（权限 `0600`，属主 `root:wheel` 或 `0:0`；目录 `/private/var/hakios/fairplay/` `0700`）。放入后 `redwood_anisetted` 会自动生成 `/private/var/containers/Bundle/Application/.rw_fpdec_armed` 武装 `installd` 自动解密重签。
2. **APNs 推送证书（可选，iCloud 推送必需）**：在已关 SIP 的 macOS 15 VM 一次性签发后放置：
   - `/private/var/hakios_sapd/apns_identity.p12`（`0600 mobile:mobile`）
   - `/private/var/hakios_sapd/apns_identity.pass`（`0600 mobile:mobile`）
3. **ADI 持久化目录（自动创建）**：`/private/var/hakios_sapd/adi/`（`0700`，`redwood_anisetted` 首次 `GET /` 或 `/anisette` 时懒初始化）。
4. **人工上机验证步骤**：
   - 验证 `http://127.0.0.1:6969/health` 与 `/anisette` 返回 200；
   - **设置 → Apple Account** 登录个人账号（必要时按 `nx789j` 指南一次性处理 `X-MMe-Nas-Qualify`）；
   - 如需验证原生 `fairplayd.H2`，在启动参数临时追加 `enable-jobs=com.apple.fairplayd.H2`；
   - 从 **App Store** 下载一款免费 App，核查 `redwood_fpdec` + `nuwa-ldid` 4K 解密重签与首次打开零闪退（`/var/log/redwood_fpdec.log` 与 `/private/var/anisetted.log`）。
