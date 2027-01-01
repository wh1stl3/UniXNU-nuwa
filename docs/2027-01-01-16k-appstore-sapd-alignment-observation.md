# 2027-01-01 16K Apple ID / App Store 方案对齐与 `buyProduct` `ft=2071` 实证观测

状态：**已刷机验证阶段性成果**（设备 `<nuwa-serial>` / `slot b`，`crashes=0`）；Apple ID 设置登录・退登・重登・App Store 自动登录与零 VM FairPlay `auto_enroll` 均保持稳定；`buyProduct` `ft=2071` 已完成全客户端项排障并收敛至服务端风控 / `type=1` 触发。

## 1. 最终基线与门禁
- **镜像**：`.cache/vendor_boot_ios18_sapd_final.img`（`100,663,296 B`，SHA-256 `2cdfd6c43eae33af57b201dac47b78f5f8f5dba3c25b719c75d68dddedde8e07`）
- **签名模块**：`libNuwaAppleID.dylib`（`pagesize=16384`，`CDHash=361a2bd7123eff16ac06536b1735368881b1f8b7`，`base-owner-trust.bundle` 97 modules）
- **`redwood_anisetted`**：基于 `UniXNU/AppleAuthStore 5dcd67f` + `apple-auth v0.1.6`（`RW_FPDEC_DEFAULT_LDID_PATH` 指向 `/private/var/ngpu/wifi-bin/nuwa-ldid`，状态目录 `/private/var/hakios_sapd/adi_v16`，`pagesize=16384`）
- **`nuwa-sapd`**：机内 `arm64e` PAC-safe Unicorn 2.1.1（`127.0.0.1:8099`，`crashes=0`，输出合法 501 B SAP v1 签名，`sig=668` 被苹果 `MZAuth` 接受）
- **门禁**：
  - `bk check inputs`：`298 unique files, 0 failures`
  - `porting-record check`：`15 structured areas checked`
  - `run_host_c_tests.sh`（ASan+UBSan+`-Werror`）：`HOST_C_TESTS_OK pass=54 skip=0 total=54`
  - Python `unittest`：`12/12 OK`
  - 编译约束：`-Wall -Wextra -Werror`，零新增 `-Wno-*`

## 2. 本轮对齐与加固改动
1. **`userland/inject_store26.m`**：
   - 移除 `hook_mescal_sigDataErr` / `hook_mescal_session_signErr` 中 1 字节假签名 `"\0"` 回落（对齐 `enuma 4dbf2d0`）；`rw_sapd_sign` 增加非主线程 `3×300ms` 冷启动重试。
   - 移植 `hackios-payfix` 风格的 `rw_auth_native_guard` 本地熔断保护：交互请求（`AppStore`/`Preferences` 非静默）限制 `3/30s`（`20s` 冷却），后台进程（`com.apple.amsaccountsd`、`SeymourServices`、`itunescloudd`）限制 `1/300s`（`300s` 冷却），并遵守服务端 `Retry-After`（`15–180s` 钳制）。
   - 移植 `AppleAuthStoreCompat.mm` Part 6：`installd` `MIInstallableBundle finalizeInstallationWithError:` 同步 FairPlay 解密与 `nuwa-ldid` 重签回调（同时兼容 `.fpdec_armed` 与 `.rw_fpdec_armed`）。
   - 对齐 `AppleAuthStoreCompat.mm`：`AMSAnisette type=2`（`rw_fetch_store_amd_headers()`）仅返回 `X-Apple-AMD` 与 `X-Apple-AMD-M`（不附带 `X-Apple-AMD-RINFO`）；`rw_fetch_local_kbsync()` 使用 `force_store_guid = false`（统一 40 位 `deviceGUID`）；移除临时覆盖 `buyProduct` `X-Apple-ActionSignature` 的 `rw_rewrite_appstored_buy_request()`。
   - 修复 `auth_native` 响应头 `Set-Cookie` 名称诊断解析：改用 Foundation `NSHTTPCookie cookiesWithResponseHeaderFields:forURL:`（正确处理多 Cookie 与 `Expires` 逗号，并将 `-<6位+数字>` 脱敏为 `-<D>`）。
2. **`userland/redwood_anisetted.mm`、`userland/nuwa-sapd.mm`、`userland/nuwa-sapd-http.h`**：
   - 接入 `redwood_fp_enroll` 零 VM 机内机器授权，实机 `POST commerce/machine/authorize` 返回 `HTTP 200`，成功写入 2 把 FairPlay 凭据（`last_status="enrolled"`, `last_keys_written=2`）。
3. **最终清理**：移除 `v16`/`v17` 临时诊断探针（`FINAL_WIRE`、`22G100_ABI`、`BUYSIG_AMS`），保留上述全部功能修复与准确 `Set-Cookie` 名称脱敏日志。

## 3. `buyProduct` `ft=2071`（`BadPasswordToken`）与小红书 `4989 B` 授权窗实证排障（`v7`–`v17`）

| 验证项 | 版本 / 实验 | 实机证据 | 结论 |
| --- | --- | --- | --- |
| 跨进程 Keychain `passwordToken` 同步 | `v9`–`v16` | `accountsd` 刚换出的 `ptok=52(...)` 在下一秒即被 `appstored` 作为 `X-Token` 发出 | **已排除** |
| `guid=12` vs `guid=40` | `v13` vs `v14` | `v13`（`BUYSIG guid=40->12`）11 次与 `v14`（统一 40 位）5 次均返回 `ft=2071` | **已排除** |
| `X-Apple-ActionSignature` 覆盖与 `X-Apple-AMD-RINFO` | `v14` vs `v15` | `v14`（`sig=668`）与 `v15`（`sig=0`、无 `RINFO`）均返回 `ft=2071` | **已排除** |
| 22G100 `AppleMediaServices` 方法 ABI | `v17` | `22G100_ABI` 13/13 选择器存在且签名编码与 23G90 一致（仅 `signatureFromRequest:type:bag:error:` 为 `MISSING`） | **已排除** |
| 原厂 bag 驱动 Mescal 签名 | `v17` | `BUYSIG_AMS bag=cached t1=empty(0) t2=empty(0) sig=0` | **已排除**（bag 不要求该头） |
| 退出重登刷新全套会话 Cookie + `cred=2` | `v16` | 苹果返回 `ra=none` 并下发全套 `Set-Cookie`（`mz_at0`、`mz_at_ssl`、`mt-tkn`、`X-Token`）；30s 内 `FINAL_WIRE` 带齐 24 头 + 16 Cookie（`qguid=40 bguid=40 kb=284 bs=1`）仍返回 `ft=2071` | **已排除** |
| 后台风暴与 `cluster=sketchy` `Retry-After` | `v7`–`v16` | `http=200 len=0` 携带 `ra=1575–3280s`；`rw_auth_native_guard` 已阻断无限续期 | **已控住，但 `ra=none` 下仍 `2071`** |

### 剩余未闭环分叉点
1. **账号 / 出口 IP / `cluster=sketchy` 服务端风控**（当前所有 `/auth/v1/native/fast` 均命中 `cluster=sketchy`）：需用参考设备或换账号/网络对照验证。
2. **`AMSAnisette type=1`（`X-Apple-MD` / `X-Apple-MD-M`）**：`FINAL_WIRE` 中始终 `md=0/0`（`404`，苹果未下发 `X-Apple-Action: SP`）。

## 4. 隐私声明
- 本文及代码提交均不含任何 Apple ID、密码、2FA、DSID、token、Cookie 值、真实序列号（统一用 `<nuwa-serial>`）、内网 IP、Wi-Fi SSID 或二进制镜像。
