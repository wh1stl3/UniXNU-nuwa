# nuwa 16K iOS 18.6.2 (`22G100`) Apple ID / iCloud 登录打通观测（`#15`）

- 日期：2026-12-31
- 仓库/分支：`UniXNU-nuwa` `main`
- 目标设备：Xiaomi 13 Pro（`nuwa` / `SM8550` / `<nuwa-serial>`，仅刷 `slot b`）
- 隐私声明：本文档仅记录脱敏路径、HTTP 状态码、数字错误码与字节长度，不含任何账号/邮箱/密码/2FA 码/令牌/nonce/私网 IP/真实序列号/二进制。

## 一、核心改动

1. **直接移植已验证参考实现**（保留上游开源许可声明）：
   - 将 `nx789j-hakios-ios26` 已验证的 `userland/inject_store26.m` 与 `userland/redwood_anisette_util.h` 移植为 `nuwa` 的 `libNuwaAppleID.dylib`（`arm64e`，`--pagesize 16384`，`-Wall -Wextra -Werror`，零 `-Wno-*`）。
   - 保留 `userland/NuwaAppleIDCore.h` 供主机 C 单测使用。
2. **禁用冲突守护进程 `com.apple.adid`**（`package/BootWatchdogPolicy.c`）：
   - 对齐 `nx789j`，将 `com.apple.adid` 加入 `lite_jobs[]` 禁用列表，消除 `:6969` 超时/失败时回落原生路径触发 `MidService/finishMachineProvisioning` 污染 `redwood_anisetted` `X-Mme-Device-Id` 的碰撞。
3. **针对 `22G100` 的最小必要适配**（均在 `userland/inject_store26.m`）：
   - `rw_anisette_configured_url()` 缺省回退 `http://127.0.0.1:6969`（30s 单调缓存）；
   - 无 `libsubstrate.dylib` 环境通过 `__DATA,__interpose` 接管 `SecItemAdd` / `SecItemUpdate` 复用 `rw_adjust_kc_dict()`，并对 `Preferences` 同步开启 `g_needs_kc_compat = true`；
   - `rw_build_ak_baa_attestation_data()` 在 `AKBAAAttestationData` 缺失（`22G100`）时回退 `AKAttestationData`；
   - `rw_trigger_anisette_reprovision()` 冷却时间戳改为请求返回后更新，且 `nat_att_req` / `svc_att_req` / `svc_att_dev` / `apc_erase` / `svc_erase_dev` 失败时直接返回 `NSError` 禁止回落 `adid`；
   - 修复 `hook_svc_set_time_adj` 的 `22G100` 单参 `void (^)(NSError *)` ABI；
   - 补齐 `AKStrongDeviceIdentitySigner _shouldExcludeHostVIPForRequestData:completion:`、`AKNativeAnisetteService _shouldAddBAAHeaders` / `_isClientAllowedForBAA`、`AKAnisetteProvisioningController attestationDataForRequestData:completion:`、`AKAppleIDSession` 三参 `URLSession:task:getAppleIDRequestOrHeadersForResponse:completionHandler:`、`NSMutableURLRequest ak_addLocalUserUUIDHashHeader`；
   - 拦截 `ak_addDevice{SerialNumber,MLB,ROM}Header` 在 GSA 请求上真删 `X-Apple-I-SRL-NO` / `MLB` / `ROM`（根治 `HTTP 433` `ec=-29004`）；
   - `rw_nac_signer_parse_conf()` / `rw_nac_bridge_sign()` 支持配置中已指定的 RFC1918 地址走 `POST /nac`（直连 `<mac-mini-lan>:19836` `nac_http_bridge.py`），`127.0.0.1` 保持 framed-JSON `nac-sign`；
   - 独立零隐私诊断日志：`akd` 写入 `/private/var/mobile/Library/Caches/com.apple.akd/redwood_akd_diag.log`，其他进程写入 `/private/var/tmp/nuwa_appleid_diag.log`（48 KB 自动截断），新增 `akd_433` 与 `Preferences` `AKResp`/`AuthResp` 脱敏观测。

## 二、构建与门禁

- `libNuwaAppleID.dylib`：`425,520 B`，`16 KiB` `arm64e`，SHA-256 `1ab7a83e4f0673202d48acac329a162a3e2c8f0c6eb1acb842919432c717a06f`，`CDHash=31f66fd7889250274670fdf275daf5ab5da2aa16`
- `OVERLAY_OK entries=40 mach_o_cdhashes=13 air_cache=26234765 addon_bytes=23795840 trust_bytes=84256`
- `vendor_boot_ios18_wave4_appleid_v4_redwood.img`：`100,663,296 B`，SHA-256 `8b2612a6d3d8a6a0f91fdfe8bb2b1b31c9db283fa2108cb0b98d00cdb7fb8b0a`
- `bk check inputs --deny-history`、`porting-record.py check`、`HOST_C_TESTS_OK pass=54 skip=0 total=54`、Python `unittest 12/12` 全绿。

## 三、实机验收结果（`COM5` + 用户现场实测）

- **排障里程碑**：
  - v6 剥离 `X-Apple-I-SRL-NO` 后彻底消除 `HTTP 433 ec=-29004`（`"This action could not be completed due to possible environment mismatch"`），跑通 `fetchAuthMode` → `AIASSession op=init/complete` → `GsService2/validate` → 2FA 验证码提交；
  - v8 定位机内 `redwood_nacd v1.1.0` 在首次 Unicorn JIT 调用时因 `16 KiB` W^X 权限触发 `SIGBUS`（`sig10 ESR=0x9200004f`）；
  - v9 启用配置化 RFC1918 `POST /nac` 中继后正式登录成功。
- **脱敏日志实证**：
  - `[Preferences] nac_relay http=200 in=694 out=1221`
  - `[Preferences] AATokenExchResp ep=signin_v2_login http=200 bytes=29382 keys=status,delegates,dsid mm_st=0 mm_len=140 ck_len=144`
  - `[Preferences] AALoginAccountResp ep=signin_v2_login http=200 status=0 nac=1`
  - `[Preferences] AAHttp200 path=setup.icloud.com/setup/account/getPhoto bytes=107577`
- **用户现场实测**：
  - 设置 → Apple 账户 **登录成功**；
  - **退出登录正常**、**重新登录正常**；
  - **App Store 自动登录成功**。
- **系统健康**：`ADDN files=40 wr=1 same=39 fail=0 err=0`、`DATA st=2 er=0 why=ok`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`SENS st=5`、`ACM st=1 pw=0`、`BAT 100% (+219 mA)`、`THERM 62.4C`、`LAST_HANG none`（认证相关进程零崩溃）。

## 四、待跟进子项（下一阶段）

1. **iCloud 存储空间行卡顿**：点击/停留在 iCloud 存储空间那一行时界面明显卡顿，往下滑后恢复（同时观察到后台 `accountsd` `signin/v2/login` 仍有 `http=400 nac=1` / `absinthe_sign http=0` 重试）。
2. **App Store 已购应用云下载图标与「获取」回弹**：已自动登录，但已拥有应用不显示云下载图标，点击「获取」直接回弹（关联 `#56` FairPlay / `appstored` 下载链路）。
3. **100% 零虚拟机端侧 NAC**：修复机内 `redwood_nacd` 在 `16 KiB` 页大小下首次 Unicorn JIT `SIGBUS`（`sig10 ESR=0x9200004f`）。
