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

## 五、等用户恢复人工验证后的最短一键上机测试清单

> **打包原则（控体积红线）**：后续 Stage 3 接入 `libNuwaAppleID.dylib` 时，对 `launchd` 守护进程优先走 **`launchd.plist` `DYLD_INSERT_LIBRARIES` 注入**（或内核 `DYLD_INSERT_LIBRARIES`），**避免整份拷贝重签多 MB 苹果系统二进制撑大 `gpuaddon.bin`**，保持 `board.toml` `size_mib = 185` 稳定不扩容。

1. 核对设备电量 `>= 40%` 并插好稳压电源/USB。
2. 先合入 `nuwa` 版内核 `DYLD_INSERT_LIBRARIES` 注入补丁（含修正 `/usr/libexec/appleaccountd` 与 `/private/var/staged_system_apps/.../AppStore.app/AppStore`，及去掉 `sheng-appsync-runtime.patch` 后确认 `nuwa-gpu-addon-g17p.patch` 上下文干净）。
3. 将 staging 出的 `stage3-24a446` 运行时包打入独立测试版 `vendor_boot_b`（保留 `bk54` 回退镜像）。
4. 启动后依次验收：
   - `127.0.0.1:6969/health` 与 `test-anisette` 返回 200；
   - **设置 → Apple Account** 使用个人账号登录（若首次命中 `X-MMe-Nas-Qualify`，按 `nx789j` 指南临时用一次性 `macos_nac_relay` 登录后立即移除配置）；
   - **设置 → Apple Account → iCloud → 存储空间** 正常加载无 401 循环；
   - 在已关 SIP 的 macOS 15 VM 一次性签发 `apns_identity.p12` 推入设备（`0600 mobile`），验 `apsd` 直连 `courier.push.apple.com:5223` 获取主 Token；
   - 一次性提取个人 `credential.bin` 推入 `/private/var/hakios/fairplay/`（`0600`），从 App Store 下载一款免费 App 验自动解密 + `nuwa-ldid` 4K 重签 + 秒开零闪退；
   - 验收完确认 `Settings`/`Wi-Fi`/`120 Hz`/`THERM` 零回归并记录结果。
