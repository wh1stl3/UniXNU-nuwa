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
5. 触摸断流专项（见下方修正）：定位 `FTS → HID` 触摸报告通路在 `aid2/aid3/aid4/aid8` 会话期间失效的原因，区分用户态 hook 阻塞（`Preferences`/`akd` 主线程）与内核/IOHID 触摸事件丢失；修复后复核 `HID`/`FTS` 计数语义并更新 `NuwaUsbDebug` 状态行。

## 修正（2026-12-26 晚，用户现场观察）

- 现象重定义：多次所谓「卡死/系统冻结」**不是画面或驱动冻结**——用户明确观察到**屏幕内容/输入光标仍在闪烁，硬按键仍能（较慢地）熄屏/亮屏，但触摸完全无响应**。即属于**触摸输入事件断流**，而非 `backboardd`/`SpringBoard` 画面挂死。
- 因此以下判读作废/降级：
  - `DISP flips` 停止增长只是无触摸输入后 UI 静止的副产物，不能单独作为「合成器冻结」证据；
  - `aid4` 追踪日志（`docs` 记录）：`Preferences`/`accountsd` 进程存活、hook 正常返回；`akurlsess` 回调「未立即到达」后仍在约 158 s 后返回 `ok=1`，无死锁证据；`aid2/aid3` 的「进设置/系统卡死」均应优先归因到触摸断流。
  - 与 `softwareupdated` `SIGBUS`、`backboardd` `SIGABRT` 无已证实因果关系。
- 触摸链路当前可见状态（`COM3 status`，冻结点与正常点近同）：`FTS active id=36:40 hwfw=17:00 fw=0017 cfg=0020`；`HID st=5 ok=0 err=0 off=0 last=0`（内核计数 `nuwa_hid_stage/nuwa_hid_rpt_ok/err/offline`，见 `package/nuwa-usb-debug/NuwaUsbDebug.cpp` 状态打印）。`ok/err/offline` 在触摸可用时也为 0，其计数语义须先核实，再作为触摸健康指标。
- 关联 Apple ID 主线的独立结论（同期通过 `aid7`→`aid9` 实测）：`redwood_anisetted`（nx789j `apple-auth 0.1.3` 版）的 ADI 端点为 `GET /v1/headers`（或 `/`），**没有 `/anisette`**；`/reprovision` 需 18 s 级超时才不截断现场 provisioning；响应为无 `ok` 字段的纯字典（以 `X-Apple-I-MD`/`X-Apple-I-MD-M` 非空判定）。`aid7` 起 `akd` 已能取得 ADI（`ani sync ok`）。

