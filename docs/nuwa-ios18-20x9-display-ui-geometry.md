# `nuwa` iOS 18.6.2 (`22G100`) `1284×2856` 20:9 满屏显示与键盘/拨号盘几何修复方案

- **日期**：2026-12-25
- **分支**：`feat/ios-18.6.2-22g100`
- **目标机型**：`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`（`artwork-device-subtype=2778`）
- **物理面板**：`1440×3200`（20:9，Samsung E6 AMOLED）
- **设备**：`<nuwa-serial>`（`slot b`，验完已安全退回 `fastboot`）
- **验收镜像**：`.cache/vendor_boot_ios18_1284x2856.img`（SHA-256 `abdcbec138a3128828a9c7dd1768134decf2a08feed1e7cd7496e84fa075cf07`）

---

## 一、背景与目标

`nuwa` 物理屏为 `1440×3200`（20:9），而 `D64AP`（`iPhone14,3`）原生逻辑画布为 `1284×2778`（19.5:9）。此前两种折中方案各有明显短板：

1. **`1284×2778` QSEED3Lite 满屏拉伸**：键盘/拨号盘原生正常，但纵向存在约 `2.7%` 非等比拉伸；
2. **`1284×2778` 居中黑边直扫（`1440×3116` 等比方案）**：零拉伸，但浅色模式下上下 `42 px`（或四周）黑边观感较差；
3. **直接改为 20:9 逻辑高度（如 `1284×2854`、`1296×2880`）**：满屏无黑边无拉伸，但会触发 `UIKitCore` / `TelephonyUI` / `MobilePhone` / `InCallService` 的精确高度校验失败，导致**系统键盘右侧裁切（`p`、退格、`搜索`）、`123` 键失灵、拨号盘缩为 3.5" 挤缩布局**。

本轮目标：**保持 20:9 满屏零黑边且肉眼零拉伸，同时让系统键盘（含横竖屏与 `123` 键）与电话/通话拨号盘 100% 恢复原生尺寸与布局**。

---

## 二、分辨率选型：为何选择 `1284×2856`（`428×952 pt @3x`）

| 候选分辨率 | `@3x` 点尺寸 | 与 `1440×3200` 纵横比误差 | 是否整除 3 / 偶数 | `SpringBoard` / 状态栏 / `artwork` 影响 | 结论 |
| --- | --- | --- | --- | --- | --- |
| **`1284×2856`** | **`428.0 × 952.0 pt`** | **`0.08%`**（`< 1 px`，肉眼无感） | 是 / 是（2-LM `642+642`） | 保持 `SBHScreenType=13`、`_Split1284_Wide`、`artwork-device-subtype=2778` 原生一致 | **采用** |
| `1284×2854` | `428.0 × 951.333 pt` | `0.02%` | 否（`2854 % 3 = 1`） | 产生 `1/3 pt` 小数点边界，UIKit/安全区/Dock 存在亚像素取整 | 弃用 |
| `1296×2880` | `432.0 × 960.0 pt` | `0.00%` | 是 / 是 | 宽 `432 pt >= 430 pt` 会切入 `SBHScreenType=23`（灵动岛 `DynamicSplit`），与 `D64AP`/`2778` 混用存在额外适配风险 | 备选 |

**核心优势**：`1284×2856` 既具备精确 `@3x` 整数点与偶数宽高（满足 DPU 双 LM 切分与 `scaledSurface()` 约束），又 1:1 保留了 `D64AP` 原生 `1284 px` / `428 pt` 宽度，零状态栏/资源目录副作用。

---

## 三、`22G100` 二进制根因分析

以下偏移与指令均直接基于 `iPhone14,3` / `22G100` 原版镜像（`043-19315-102.dmg` 与 `os-mnt-22g100`）反汇编核实：

### 1. 系统键盘右侧裁切与 `123` 键失灵（`UIKitCore`，`dyld_shared_cache_arm64e.03`）

- 调用链：`UIKeyboardGetKBStarName`（`0x1858d2f18`）→ `0x1858d4b20` → Riven 动态键盘推导函数 `0x1858d3824`（`.03+0x4d3824`）。
- 函数调用 `_UIScreenReferenceBoundsSizeForType(type)` 枚举 7 个现代机型 `_UIScreenType`（其中 Type `15` = `428.0 × 926.0 pt` 对应 `D64AP`），并对 `-[UIKBScreenTraits keyboardScreenReferenceSize]` 执行**宽高双精确 `fcmp`**。
- Type `15` 判定块（`0x1858d3af0..0x1858d3afc`，`.03+0x4d3af0..0x4d3afc`）：
  ```asm
  1858d3af0: fcmp  d0, d13             ; width == 428.0 ?
  1858d3af4: cset  w8, eq              ; w8 = (width == 428.0)
  1858d3af8: fcmp  d1, d14             ; height == 926.0 ?
  1858d3afc: csel  w19, wzr, w8, ne    ; f3 13 88 1a -> 高度 != 926.0 时清零 w19
  ```
- 当高度为 `952.0 pt` 时，`w19 = 0` 且汇总标志 `w22 = 0`：
  - 竖屏（`0x1858d3be8` `tbz w22, #0`）与横屏（`0x1858d3ccc` `tbz w22, #0`）均跳入旧版 `414 pt` fallback，跳过 `derivedKBStarPrefixName`（`iPhone-Caymen` / `iPhone-LandscapeTruffle`）与动态宽度计算，导致 `p`、退格、`搜索` 被裁切且 `123` 键在 keyplane 切换重入 `setFrame:` 时失效。
- 扫描 `UIKitCore` `__text` 全量确认 `keyboardScreenReferenceSize`（`0x1873188e0`）共有 10 处调用（7 处在 `0x1858d3824` 该白名单块内，其余为 `0x1858d31ac` 兜底、`0x1858d465c` 自身委托与 `0x18647b938` 宽度读取），无其他 `926.0` 硬判断。

### 2. 拨号盘、紧急呼叫与来电键盘挤缩（`TelephonyUI`、`MobilePhone`、`InCallService`）

- **`TelephonyUI.framework`（`dyld_shared_cache_arm64e.21`）**：
  - `-[UIScreen(TelephonyUI) screenSizeCategory]`（`0x1c2e151bc..0x1c2e152a4`）：读取 `.21+0x15bd430` 处的 `double 926.0`（`0000000000f08c40`）；不匹配时回退至 `11`（放大）或 `0`（`TPNumberPadButton` 掉到 `75 pt`、`0 pt` 间距）。
  - `+[TPUIConfiguration screenSize]`（`.21+0x158d4c4`、`0x158d544`）：检查 `cmp w20, #2778`（`9f6a2b71`）。
- **`Applications/MobilePhone.app/MobilePhone`**：
  - `+[PHUIConfiguration screenSize]`（文件偏移 `0x5f4b8`、`0x5f58c`）：`iPhone14,3` 分支与回退分支均执行 `cmp w20, #2778`（`9f6a2b71`），不匹配时变为 Zoomed `15` 或 `0`（3.5" iPhone 4S 布局）。
- **`Applications/InCallService.app/InCallService`**：
  - `+[PHUIConfiguration screenSize]`（文件偏移 `0x460d8`、`0x461ac`）：同样两处 `cmp w20, #2778`（`9f6a2b71`）。

---

## 四、踩坑记录：为何不能改全局 `_UIScreen*ForType` 表

初版尝试在 `board.toml` 的 `text_fixups` 中直接改写 `UIKitCore` 全局常量表：

- `dyld_shared_cache_arm64e.03+0x188f020`（`_UIScreenPixelSizeForType[15]` `2778 → 2856`）
- `dyld_shared_cache_arm64e.03+0x188f330`（`_UIScreenReferenceBoundsSizeForType[15]` `926.0 → 952.0`）

**实机结果**：内核与 DPU 正常启动（`DPU v0=0b280282/00000000/0c8002d0`），但 `SpringBoard` 在启动期连续抛出未捕获 ObjC 异常，陷入 `CFRunLoopRunSpecific → objc_exception_rethrow → abort` 的 `SIGABRT` 崩溃循环（`consecutiveCrashCount: 12`）。

**原因**：`_UIScreenReferenceBoundsSizeForType`（`0x18553118c`）在 `UIKitCore` / `SpringBoard` / `FrontBoard` 中共有 **21 处调用**，直接改动全局 Type `15` 常量会破坏屏幕类型初始化与 `FBSDisplayConfiguration` 断言。

---

## 五、最终外科手术式 `text_fixups` 方案

保留全局 `_UIScreen*ForType` 常量表不动，改用 [board.toml](../board.toml) 中 `/chosen/text-fixups`（内核 [native-text-fixup.patch](../patches/xnu-11417/native-text-fixup.patch) 页验签后原字节匹配替换）精确修补以下 **8 处**：

| # | 文件 | 函数 | 文件偏移 | 原字节 → 替换字节 | 语义 |
| --- | --- | --- | --- | --- | --- |
| 1 | `dyld_shared_cache_arm64e.03` | `UIKitCore` `0x1858d3824` | `4d3afc` | `f313881a` → `f303082a` | `csel w19, wzr, w8, ne` → `mov w19, w8`（宽 `428 pt` 即匹配 Type `15`） |
| 2 | `dyld_shared_cache_arm64e.21` | `-[UIScreen screenSizeCategory]` | `15bd430` | `0000000000f08c40` → `0000000000c08d40` | `double 926.0` → `952.0` |
| 3 | `dyld_shared_cache_arm64e.21` | `+[TPUIConfiguration screenSize]` | `158d4c4` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |
| 4 | `dyld_shared_cache_arm64e.21` | `+[TPUIConfiguration screenSize]` | `158d544` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |
| 5 | `MobilePhone` | `+[PHUIConfiguration screenSize]` | `5f4b8` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |
| 6 | `MobilePhone` | `+[PHUIConfiguration screenSize]` | `5f58c` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |
| 7 | `InCallService` | `+[PHUIConfiguration screenSize]` | `460d8` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |
| 8 | `InCallService` | `+[PHUIConfiguration screenSize]` | `461ac` | `9f6a2b71` → `9fa22c71` | `cmp w20, #2778` → `cmp w20, #2856` |

### 相对用户态 `DYLD_INSERT_LIBRARIES` 垫片的优势

- **零新 dylib / 零 4 KiB 重签 / 零 `owner-trust.bundle` 变更 / 零沙盒与 PAC 风险**；
- 内核在 `vm_page_validate_cs_mapped_slow` 后按文件名与原字节校验打补丁，天然覆盖 `InputUI`（OOP 键盘进程）、`SpringBoard`、`Spotlight`、`MobilePhone`、`InCallService` 及所有三方 App；
- 不改密封系统盘，不增加 `BOOT_ARGS`（保持 **`524 B`**）；`text_fixups` 共占 `3（听写）+ 7（VirtualAudio）+ 8（20:9 UI）= 18 / 32` 槽位；
- 仅改动 payload / ADT，重打包仅需 ~18 秒。

---

## 六、实机验收结果（`<nuwa-serial>`，`slot b`）

- **启动与稳定性**：`89.2s` 正常进入锁屏（`flips=95`），全程 **`crashes=0 failed=0 total=0`**，无 `SpringBoard` 异常。
- **UI 实机截图核验（`COM3 snap`）**：
  - **桌面**：满屏 20:9 无黑边，图标与 Dock 比例协调（`snap_2856v2_home_ok.png`）；
  - **系统键盘（字母）**：`q..p`、退格、`搜索` 完整对称，右侧零裁切（`snap_2856v2_kbd.png`）；
  - **`123` 键切换**：点击正常切换至数字/符号键盘（`1..0`、`#+=`、`拼音`、`选定`、`确认`）（`snap_2856v2_123_real.png`）；
  - **电话拨号盘**：圆形数字键大小、行列间距与底部绿色呼叫键完全正常（`snap_2856v2_phone.png`）。
- **全栈遥测（零回归）**：
  - `DISP flips=3180 dir=3180 cpy=0 pk=93.6`、`DPU v0=0b280282/00000000/0c8002d0`（120 Hz 零拷贝 QSEED3Lite 满屏）
  - `ADDN files=26 same=26`、`SPK amps=3 pll=3 halo=1/10101/0/0`、`AUDIO ioa2=1/6 pk=457`
  - `WIFI st=17 sta=6`、`BT st=2`、`VPU st=6 state=2`、`DATA st=2 er=0`、`THERM 47.9/45.5/46.5°C`、`IOKIT busy=0`
- **设备收尾**：检测到 `BAT pct=55% mv=3943 ma=-327`（净掉电），验完立即通过 `COM3` 执行 `reboot-fastboot`，确认 `<nuwa-serial>  fastboot`（`current-slot: b`）。

> 附注：本次 `COM3` 自动化测试中确认 `nuwa_autotest.py tap` 使用物理 `1440×3200` 坐标系，`nuwa_autotest.py key home` 触发电源/锁屏键（`0x1`）。
