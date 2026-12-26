# nuwa iOS 18.6.2 (22G100) Apple ID / NAC Relay 对齐与实机进展（2026-12-27）

## 1. 改动范围（均在 `feat/ios-18.6.2-22g100`，零二进制 / 零 nonce / 零 PII 入 Git）
- [`userland/NuwaAppleID.mm`](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/userland/NuwaAppleID.mm)：
  - 移除硬编码 `192.168.1.25:16969/absinthe-sign` 与 UDP `192.168.1.2:19999`；改写 `nuwa_relay_absinthe_sign()` 读取 `/private/var/hakios_sapd/nac_signer.conf`（5s 缓存、`S_ISREG`、禁组/其他写位、仅 loopback/RFC1918 IPv4 与合法 nonce 校验），以非阻塞 TCP + `poll()` 调用 `POST /nac`（`X-Nac-Nonce` + raw body → raw sig `1..32768 B`，2..15s 退避）。
  - 新增受限脱敏诊断日志 `/private/var/tmp/nuwa_appleid_diag.log`（`0644`、`fchown(501,501)`、上限 `128 KiB / 1024 行`，仅记录状态码、host/path、`x-apple-reason-code`、数字 `ec/status/failureType/messageCode`、长度与 hook 命中，绝不打印 nonce/body/signature/PII）。
  - **工作区待重编说明**：`userland/NuwaAppleID.mm` 当前已提前写入下轮用的 `akd` 缓存目录日志路径（`/private/var/mobile/Library/Caches/com.apple.akd/nuwa_appleid_diag.log`）与 `ani_ok/ani_fail` 诊断，**尚未重编进 `nac3`**。
  - 修正 `AIASSession` swizzle selector 为 `22G100` 实际符号：`requestWithURL:data:clientInfo:proxiedClientInfo:companionClientInfo:appleITeamId:appleIClientId:additionalHeaders:`；移除 `Request.cpd` 内硬编码 `X-Apple-I-SRL-NO = @"0"` 注入。
  - 修正 `nuwa_anisette_base_url()` 尾部路径剥离，新增 loopback 重试、503/timeout 退避与 60s GSA 身份缓存（`/reprovision` 时失效）；`ani == nil` 时不再写入 `kNuwaMdLuFallback` 伪造值。
  - 补齐 `AKAnisetteProvisioningService` 14 项 XPC hook 与 `AKAnisetteProvisioningController` 缺失方法；修正 `AKStrongDeviceIdentitySigner` selector；新增 `AKAppleIDSession appleIDHeadersForRequest:` 并移除死代码 `nuwa_patch_ak_headers`（`"<macOS;13.1;22C65>"`）；将假 `FUXIAPSTOKEN` 替换为 `AKAppleIDPushHelperService._publicAPSToken` fast-nil 防护。
  - 将 `accountsd` 拆分独立分支补充 `kRoleAbsinthe`（不触碰 `appstored`/`itunesstored`/`amsaccountsd`/`AppStore` 业务逻辑）；修正 `AADeviceProvisioningSession` 为 `deviceProvisioningInfo`；挂载 `22G100` 两参 `AAURLSessionContext _additionalAbsintheHeadersForData:completion:`、`URLSession:task:getAppleIDHeadersForResponse:completionHandler:` 及 `AARequest`/`AALogin*Request`/`aa_addDeviceIDHeader`/`AAResponse`/`AALoginAccountResponse`。
- [`package/BootWatchdogPolicy.c`](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/BootWatchdogPolicy.c)：
  - 暖启快路径前确保 `/private/var/hakios_sapd`（`root:wheel 0755`）存在；
  - 移除 `ux_fix9` 引入的 `touch-split=1`（消除 `22G100` `IOUserHIDEventDriver` 双设备竞态导致的触摸丢失）。
- [`package/nuwa-usb-debug/NuwaAutotestCore.c`](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/nuwa-usb-debug/NuwaAutotestCore.c)：read-only 白名单加入 `/private/var/tmp/nuwa_appleid_diag.log` 与 `/private/var/hakios_sapd`。
- [`package/nuwa-usb-debug/NuwaUsbDebug.cpp`](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/nuwa-usb-debug/NuwaUsbDebug.cpp)：新增白名单 `fw-open`/`fw-hex`/`fw-close`（精确限定 `/private/var/hakios_sapd/nac_signer.conf`，拒 `..` / 非 regular 文件，`O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW`，`root:wheel 0644`）。
- [`profiles/nuwa-ios18/overlay-manifest.json`](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/profiles/nuwa-ios18/overlay-manifest.json)：同步 `libNuwaAppleID.dylib` 元数据与 CDHash。

## 2. 构建产物（仅存本地 `.cache/`）
- `libNuwaAppleID.dylib`（`nac3`）：`269281 B`，arm64e，4 KiB 签名（66 pages）
  - SHA-256：`9a9b2a617c71876e2aa7f8341e4468864ec51eef53f23172abef17c7a88a2ea9`
  - CDHash：`10d6ed8611fda427699b39a0f8aafaa98b672b00`
- `vendor_boot_ios18_appleid_nac3.img`：`96M`
  - SHA-256：`0dbddd62b527566efb2a3de01df5180190c0b5ba99633df62d22da1de7afb5f8`
- Overlay 总装：`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28107310`
- 主机单测：8/8 `ALL_8_TESTS_PASS`（`-O2 -Wall -Wextra -Werror -fsanitize=undefined`）

## 3. 实机 `<nuwa-serial>` (`slot b`) 验收状态
- **开机与健康**：`COM_UP=14.01s`、`LOCKSCREEN_READY=83.2s`、`ADDN files=39 wr=0 same=39 fail=0 err=0`、`crashes=0 failed=8 total=292`、`WIFI st=17 sta=6`、`BAT pct=100% mv=4475 ma=+587mA`、`THERM 51.0/49.1/49.3°C cap=100%/L8`。
- **触摸回归修复**：移除 `touch-split=1` 后，合成 `COM3 tap 720 1600 80` 通过（`HID st=5 ok=2 err=0 ev=0/2 res=ffffffff/0 thr=2`），真手触摸验证通过（`tf=330 thr=233 err=0`），`klog` 零 `createEventForDigitizerCollection` 刷屏。
- **配置投递与持久化**：`COM3 fw-open/fw-hex/fw-close` 写入 `/private/var/hakios_sapd/nac_signer.conf`（`bytes=84 uid=0 gid=0 mode=644 rc=0`，nonce 未打印），重启后持久化确认（`f 84 nac_signer.conf`）。
- **脱敏诊断日志已命中**：
  - `[accountsd] init prog=accountsd / install roles=0x7e / install done`
  - `[Preferences] init prog=Preferences / install roles=0x7a / install done`
  - `[Preferences] AAReqAlign host=setup.icloud.com path=/setup/familykit/childAccountCutOffAge aligned=1`
  - `[Preferences] akurlsess ok=1 http=0 host=setup.icloud.com path=/setup/familykit/childAccountCutOffAge act= rsn=`
  - `[Preferences] AAURLSessionCtx ok=1 http=0 host=setup.icloud.com path=/setup/familykit/childAccountCutOffAge act= rsn=`
- **待用户实操完成项**：设置 → 登录 Apple 账户（输入私有账号密码后验证 `AAAbsintheSigner` relay `http=200`、Mac mini `/tmp/nac_relay.log` `OK`、`aias enter`、`fetchAuthMode` 正常与 `setup.icloud.com/setup/signin/v2/login` HTTP 200）。

## 4. 未完成项与新发现问题（已同步 `ISSUES.md`）
1. **`akd` 沙盒拦截诊断日志写入**：`deny(1)` `/private/var/tmp/nuwa_appleid_diag.log`（`file-write-data`）与 `/private/var/mobile/Library/Logs/nuwa_appleid_diag.log`（`file-write-create`）；已核实 `/private/var/mobile/Library/Caches/com.apple.akd` 存在且在 `NuwaAutotestCore.c` 白名单内（工作区 `userland/NuwaAppleID.mm` 已切至该路径，待下轮编译验证以抓取 `aias enter` / `fetchAuthMode` / 60s 通信 `in/out=56266/107991B` 轨迹）。
2. **Apple Account 登录端到端未闭环**：停在「设置 → 输入邮箱后转圈」，尚未走到 `setup.icloud.com/setup/signin/v2/login` HTTP 200 与 Mac mini `/tmp/nac_relay.log` 新增 `nuwa` 签名 `OK`。
3. **偶现输入失灵与 `GPU4 H116/H176` 共现**：已移除 `BootWatchdogPolicy.c` 中 `touch-split=1` 消除双设备竞态，但 `nac3` 仍观测到两次无触摸（一次 `H116` 时 `FTS tf=0` 且 `BTN irq=0` 同停；一次 `H176` 时前段正常 `tf=1497`、`BTN irq=21`，后反馈触摸失灵硬按键正常）。
4. **`nac2` 运行期偶现 1 次 `softwareupdated` `sig11` 崩溃**。
