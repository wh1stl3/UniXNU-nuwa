# nuwa iOS 18.6.2 (`22G100`) 最新实机崩溃记录（待办）

- 日期：2026-12-26
- 设备：`<nuwa-serial>`（`slot b`，`COM3`，`nuwa` / SM8550）
- 采样：`COM3 crash`（`NuwaUsbDebug` 崩溃摘要）；原始 `.ips` 已拉取到 `.cache/`，**含设备标识，不入 Git**。

## COM3 摘要

```
crashes=2 failed=68 total=788
CRASH[0] p61 backboardd sig6 PC1a9290ee0 LR1a9290e64 E92000007 F209bf47c8 +1e73c000 bt 0
CRASH[1] p52 softwareupdated sig11 PC19e84c290 LR19e84ed08 E92000005 Faabb2fdc0 +1e73c000 bt ae5c00019e84eb94 5859800100173ad8 ee488001c7d65f08 2a71000000000000
REASON terminating due to uncaught exception of type NSException
```

## CrashReporter 原始文件（仅存 `.cache/`）

| 文件 | 大小 | SHA-256 |
| --- | ---: | --- |
| `backboardd-2026-12-25-121455.ips` | 227,720 B | `34AABF9B6D4BF89E152374D64608A6715F57F875399E1DB98611CA8B9181727A` |
| `softwareupdated-2026-12-26-115521.ips` | 107,533 B | `AF83382C9A19A704CE173D1CB69CD02C55280050F1FB0A1BB91479BBACC6D800` |

## 解析摘要

### 1. `backboardd`（`SIGABRT`）

- `exception`: `EXC_CRASH` / `SIGABRT`（termination `Abort trap: 6`，`indicator` 同）
- `faultingThread`: 19，队列 **`com.apple.CoreBrightness.SliderCommitTelemetry`**
- 关键帧：`__pthread_kill` → `pthread_kill` → `abort` → `objc_exception_throw` → `_CF_forwarding_prep_0`（`CoreBrightness` 侧）→ 未捕获 `NSException`
- 场景：`设置 → Apple 账户 → 手动登录` 输入邮箱与密码点击「继续」转圈期间（`crashes` 从 0 → 2，`backboardd` 中止后触发 UI 重启，`SpringBoard`/`Preferences` 以新 PID 恢复）。

### 2. `softwareupdated`（`SIGBUS`）

- `exception`: `EXC_BAD_ACCESS` / `SIGBUS`，`KERN_PROTECTION_FAILURE at 0x0000000ff81fe6a8`
- `faultingThread`: 0（主线程），`objc_release` ← `objc_autoreleasePoolPop` ← `main`
- 关联：`crashes` 在打开/尝试 App Store 与 Settings 登录期间出现；需确认是否与 `22G100` stock 行为或注入库相关（`softwareupdated` 不在注入白名单）。

## 待办（TODO）

1. 用 `22G100` dSYM/符号化对 `backboardd` 的 `CoreBrightness` 栈帧与 `NSException` 类型做离线还原；核查是否与 `AppleARMBacklight`/`display-corner-radius`/最低亮度 `dbv=8`/自动调光或 `SpringBoard` 交互有关。
2. 还原 `softwareupdated` `objc_release` 野指针调用链（image 23 对应框架）与 `App Store` 启动/自动更新检查的相关性。
3. 记录可复现路径并评估是否影响 Apple ID / iCloud 登录态保持；与 Apple ID 主线解耦，作为独立专项处理。
4. 修复后回归 `crashes=0` 并复核 `ADDN files=39 wr=0 same=39 fail=0`、`THERM`、`BAT` 等基线。
