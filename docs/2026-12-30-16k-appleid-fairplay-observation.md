# 2026-12-30 原生 16 KiB 主线 Apple ID（`HTTP 433` 5 处根因修复）与 FairPlay 评估观测

> 本文档严格脱敏：不包含任何 Apple ID 邮箱/密码/2FA/token/OTP/MID、APNs 私钥/证书、`nac_signer.conf` nonce、真实设备序列号（统一记作 `<nuwa-serial>`）、内网 IP（统一记作 `<mac-mini-lan>`）、Wi-Fi SSID 或二进制提取物。

## 1. 本轮镜像与签名信息

- **镜像**：`.cache/vendor_boot_ios18_ubwc5_appleid16k.img`（`100,663,296 B`，SHA-256 `4c683e88d8d0e72abfb5d12aef763aafe108e8118d6eb1bea720df4d07e34a01`）
- **`libNuwaAppleID.dylib`（16 KiB 页重签，`-Wall -Wextra -Werror`）**：
  - `331,392 B`
  - SHA-256 `840f69c8312f33a1d48b11b854d2fbefb6d970cc35520527e39320b7b93c89fe`
  - `CDHash=81fca0a1e252f18fb8e113a7581e79d749538f4c`
- **Overlay 与 Trust Bundle**：
  - `OVERLAY_OK entries=40 mach_o_cdhashes=13 air_cache=26234765 addon_bytes=23730656 trust_bytes=83812`
  - `gpuaddon.bin` SHA-256 `ecab6ccb23e4786ed5cf4e26ea0568272f1b8970296717a68099ad018e6cc38e`
  - `owner-trust.bundle` SHA-256 `17448636dd1196dd038e76b21080ab241717a52cc3339202ccc83d874d9cb096`

## 2. `HTTP 433` 离线审计与 5 处根因修复

针对 `rc6` 仍出现 `gsa.apple.com/grandslam/GsService2/fetchAuthMode` `HTTP 433` 的现象，完成代码审计并一次性修复 5 处根因：

1. **修复 `t_nuwa_ns_task` 反转守卫（`userland/NuwaAppleID.mm`）**：
   - 原 `nuwa_ns_data_task` 与 `nuwa_ns_data_task_comp` 在调用 `nuwa_align_ns_task_req(req)` 前先执行 `++t_nuwa_ns_task`，导致 `nuwa_align_ns_task_req` 入口 `t_nuwa_ns_task > 0` 直接早退，`NSURLSession` 出站 GSA 对齐、BAA 剥离与 `/auth/v1/native/fast` 重写此前 100% 处于死代码状态。改为先判定 `t_nuwa_ns_task == 0` 再自增。
2. **`nuwa_ak_baa_attestation_data()` 同步补齐时间/时区/区域**：
   - 在 `AKAttestationData` 字典中同步写入 `X-Apple-I-Client-Time`、`X-Apple-I-TimeZone` 与 `X-Apple-Locale`，避免 `433` 重试时保留陈旧时间戳。
3. **GSA 硬件头剥离与 XML plist `HTTPBody` `Request.cpd` 对齐**：
   - 在 `userland/NuwaAppleIDCore.h` 新增 `nuwa_header_should_strip_on_gsa()`（剥离 `x-apple-baa*`、`x-apple-i-device-type`、`x-mme-nas-e`、`x-apple-i-srl-no`、`x-apple-i-mlb`、`x-apple-i-rom`），停止在 GSA 请求中注入 `X-Apple-I-SRL-NO`，并在 `nuwa_align_ns_task_req()` 中新增 `nuwa_align_gsa_plist_body()` 对齐 `Request.cpd`。
4. **挂钩 `-[NSMutableURLRequest ak_addLocalUserUUIDHashHeader]`**：
   - 在 GSA/iCloud 请求上使用缓存 `lu` 覆盖 `X-Apple-I-MD-LU`。
5. **加固 `nuwa_ak_urlsess_req_or_hdrs` 并增加零 PII 线路诊断**：
   - 即使 `hasMd == true` 也始终对齐 `X-Apple-I-TimeZone`（`UTC`）/ `X-Apple-Locale`（`en_US`）并剥离 BAA 与硬件头；新增 `NSTaskWire` / `reqor_wire` 脱敏日志（仅含域名、脱敏路径、布尔标志与字节长度）。

## 3. `#56` FairPlay 本地封装评估（暂缓启用）

- ARMv8 硬件 AES 指令（`gARM_FEAT_AES=1`）与 `SoftwareAES`（`0x899/0x89c/0x8a4`）已在 16K 主线就绪；
- `profiles/nuwa-ios18/os-profile/profile.toml` 尚未 prelink `com.apple.driver.FairPlayIOKit`，且 `BootWatchdogPolicy.c` 仍禁用 `com.apple.fairplayd.A2`/`H2`；
- 按最小变更纪律，暂缓至 Apple ID 登录闭环通过后再评估启用。

## 4. 实机 16K 验证与门禁结果

- **刷机与冷启**：仅刷 `nuwa` `slot b`（`<nuwa-serial>`）；第 1 次启动在约 `26.3s` 回退 `fastboot`（已知偶发 `#58`），第 2 次冷启 `COM5_UP elapsed=16s` 正常进系统。
- **核心健康指标（`COM5 status` / `rtc` / `crash` / `last-hang`）**：
  - `ADDN files=40 wr=1 same=39 fail=0 err=0`
  - `MEM max=10154MB out=0MB ref=0 tier=12G bo_cap=256MB pg=16384/16384/16384`
  - `DATA st=2 er=0 why=ok`、`WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`SENS st=5 err=0`、`ACM st=1 kb=1/2 pw=0`
  - `BAT pct=100% mv=4464 ma=0`、`THERM cpu=55.8C gpu=53.8C ddr=54.1C`
  - `RTC wall=1798639192 raw=70532 st=2 restored=1 saves=3 errs=0`
  - `LAST_HANG none`、`crashes=0 failed=12 total=292`（打开「设置 → Apple 账户」登录页后）
- **守护进程与脱敏日志**：
  - `/private/var/hakios_sapd/` 含 `nac_signer.conf`（`127 B`，指向 `<mac-mini-lan>:19836`）与 `apns_identity.p12`（`1,693 B`）；
  - `redwood_nacd.log`：`CONF preserving user-managed`、`READY listening on http://127.0.0.1:19836`、`APNS existing identity valid (issuer='Apple iPhone Device CA' days_remaining=364)`；
  - `apsd` 诊断日志：`apsd identity=LOADED bytes=1693 idx=0`、`install done`；
  - `akd` 诊断日志：`install done`、新钩子命中 `NSTaskWire host=gsa.apple.com path=/grandslam/GsService2/lookup/v2 md=0 baa=0 hw=0 cpd=0 blen=0`、`ani_ok rinfo=84215040 ci=80 did=36`，本轮无 `433`。
- **主机门禁**：
  - `bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：`inputs: 245 unique files, 0 failures, 0 historical dependencies`、`PASS inputs`；
  - `porting-record.py check --device .`：`nuwa: 14 structured areas checked`、`PASS`；
  - Python 单测：`Ran 5 tests in 0.005s, OK`；
  - C ASan+UBSan+`-Werror` 宿主单测：`ALL_34_PASS`（含新增断言的 `test_nuwa_appleid_conf_host`）。

## 5. 待用户现场终验

当前手机停在「设置 → Apple 账户」登录弹窗（零崩溃），等待用户亲自输入私有 Apple ID、密码与双重认证码完成第一步验证（登录 → iCloud → App Store 免费 App 下载 → 退出登录）。
