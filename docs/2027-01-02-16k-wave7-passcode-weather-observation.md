# nuwa iOS 18.6.2 (22G100) 原生 16 KiB Wave 7 观测报告：`#21` 锁屏密码全生命周期与 `#66` `Weather.app` 下拉崩溃根治

- **日期**：2027-01-02
- **设备**：`nuwa`（Xiaomi 13 Pro / SM8550 / `<nuwa-serial>` / 仅 `slot b`）
- **基线提交**：
  - `#21` 锁屏密码全生命周期：`b4da61c`
  - `#66` `rust-pac-rewrite` 跳转表 `x16` 保护与 `Weather.app` 下拉崩溃根治：`70394ec`
- **最终 `slot b` 镜像**：`out/current/vendor_boot-0.bin`
  - 大小：`100,663,296 B`（精确 96 MiB，`UNXNFAT1 @ 4096`）
  - SHA-256：`5d1fef59b2fb6df85898900452a656b048477707b094e96fddf2f9fc161060f2`
  - `NativeAdrenoMetal`：`16,298,480 B`，SHA-256 `4737673b8752...`，CDHash `9882de31384c6173efc1bc15b6391df8f46c2ee0`
  - `gpuaddon.bin`：`31,992,312 B`，SHA-256 `b922b6e55065...`
  - `owner-trust.bundle`：`86,388 B`，SHA-256 `c8d93546f17f...`

## 1. `#21` 锁屏密码全生命周期端到端验收（提交 `b4da61c`）

### 根因与修复
1. `stage_common.py` 的 `assemble_tree()` 中清理 `drivers/AppleKeyStoreState` 残留状态；放宽 `kSelVerifyPassword` (`42`) 的 `scalarInputCount` 检查为 `4..5`。
2. `NuwaPasscodeEscapePolicy.h` 逃生路径数组新增 `/private/var/mobile/Library/SpringBoard/LockoutStateJournal.plist`（`NUWA_PASSCODE_ESCAPE_PATH_COUNT = 5u`），并同步更新主机 ASan+UBSan 单测 `tests/test_nuwa_passcode_escape_host.c`。

### `slot b` 端到端实测遥测（镜像 SHA-256 `40424a96ee55ba6f53f8ea32f82b39ad335814b06dc48aca231af94acb603d93`）
1. **设置密码**：设置界面输入 4 位测试密码，零「密码错误」弹窗；`ACM ... pw=1 nes=1`，`AKS_PW: 15:0/12 3:0/1 105:0/3 42:0/4`。
2. **运行期锁屏与解锁**：锁屏再亮屏正确弹出密码页，输入正确密码成功解锁返回设置页；`AKS_PW: 8:0/1 8:0/1 9:0/3`。
3. **冷重启 BFU 解锁**：冷重启进入 BFU 锁屏密码页，输入正确密码成功解锁进入桌面；`AKS_PW: 9:0/3`，`crashes=0`。
4. **无损收尾恢复**：通过 `PASSCODE_CLEAR ok present=3 cleared=3` 并重启恢复 `pw=0` 无锁桌面状态（`ACM st=1 opens=4 calls=11 last=0 c=25 v=0 i=12 o=128 d=0 kb=1/0 pw=0 nes=1`）。

## 2. `#66` `Weather.app` 下拉滚动 `SIGTRAP` 根治（提交 `70394ec`）

### 根因定位链路
1. 符号化崩溃点指向 `VFX.framework` `VFX/TextureCache.swift:235`（`purgeReferenceCount`），当异步纹理上传 `MTLCommandBuffer` 失败导致缓存项停留在 `.loading` 状态时触发 `SIGTRAP`。
2. 将 `Weather` 从 `0009-nuwa-mapkit-linear-and-vfx-memoryless.patch` 的 `nm_v2_is_mapkit_snapshot_proc()` 中移除（保留 `MapKit`/`MapsWidget` 强制 `LINEAR` 以确保 `#65` 负一屏地图小组件无黑花）后，`Weather.app` 仍出现 2 类 Blit 失败：
   - `B2T`（`NM_LAYOUT_TILED_6_3`，`f186 = ASTC_4X4_SRGB`）：`dst_desc.stride_bytes` 为合法 `1024`/`3072`/`4096`，但 `prepare_batch_impl` 内 `dst_tex_stride` 变为 `0x029958C4`（`probe2`）/ `0x042D5C38`（`probe3`）。
   - `T2B`（`LINEAR`，`f115`）：`origin_y=0`，`copy=256x1`，`eff=256x1`，但 `prepare_batch_impl` 内 `origin_x` 变为 `0x029989F8`（`probe2`）/ `0x042D8D6C`（`probe3`）。
   - 两轮不同构建中 `origin_x - dst_tex_stride` 差值恒为 **`0x3134`（`12,596 B`）**。
3. **边界探针与反汇编实证**：
   - `probe3` 确认 ObjC 调用前传入 `tp=1024`、`ox=0` 正常，Rust FFI 入口检查（`nmw_RB_*` / `nmw_RT_*`）零触发，错误值发生在 `prepare_batch_impl` 内部。
   - 反汇编发现 LLVM 将 `match op { PlannedOp::... }` 编译为函数内跳转表：
     ```asm
     adr  x9, <base>
     ldrh w10, [x11, x8, lsl #1]
     add  x9, x9, x10, lsl #2
     br   x9
     ```
     并在跨越 `br x9` 时将活跃变量（`dst_tex_stride` / `origin_x`）保存在 **`w16`** 中。
   - 上游 `rust-pac-rewrite.py` 无条件将 `br x9` 改写为 `b _nmb_pac_call_x9`，其 trampoline 执行 `mov x16, x9; xpaci x16; br x16`，**破坏活跃寄存器 `x16`** 并把跳转表目标 PC 写入 `dst_tex_stride` 与 `origin_x`。

### 修复方案
- 新增 `patches/native-metal/0010-nuwa-rust-pac-rewrite-jumptable-fix.patch`：在 `rust-pac-rewrite` 中跳过前一条指令为 64 位 `ADD (shifted/extended register)` 且目标寄存器等于 `reg` 的函数内跳转表 `br xN`（此类分支从不带 PAC 签名，且编译器可能跨其保留 `x16`/`x17`）。
- 重链接结果：`PASS: Rust indirect branches routed through the PAC trampolines: 506 blr, 60 br, 45 br_jt_skipped, 0 x30 left (15 objects)`。
- 反汇编确认 `add x9, x9, x10, lsl #2` 后完整保留 `br x9`（`0xd61f0120`）。

### `slot b` 真机验收结果
- **`#65` 负一屏（Today View）地图小组件**：`COM5 snap` 画面清晰完整，零黑块/花屏，无回归。
- **`#66` `Weather.app`**：
  - 城市列表页连续 10 次下拉刷新与大幅上下滚动：`crashes=0`，画面正常渲染。
  - 动态天气详情页连续下拉刷新与大幅上下滚动（含 `COM5 snap` 确认进入动态详情页并再次执行 10 次连续手势，累计 40 次手势）：`crashes=0`，零 `Weather`/`weatherkit` `SIGTRAP` 崩溃，渲染干净。

## 3. 全量 WSL 门禁结果
1. `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：`HOST_C_TESTS_OK pass=56 skip=0 total=56`
2. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests`：`Ran 14 tests in 7.066s — OK`
3. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：`300 unique files, 0 failures, 0 historical dependencies — PASS inputs`
4. `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：`nuwa: 15 structured areas checked — PASS`

## 4. 最终 `slot b` 外设与 42 s 深度休眠/唤醒零回归
- **休眠前**：
  - `MEM max=10154MB pg=16384/16384/16384`
  - `ADDN files=43 wr=1 same=42 fail=0 err=0`
  - `DPU9 reg=1 hbb=16 uerr=0`
  - `WIFI st=17 err=0 m3=0/0/0`、`BT st=2 rc=0`、`AUDIO st=60 rc=0`、`SENS st=5 err=0`
  - `ACM st=1 kb=1/0 pw=0 nes=1`、`USB_REC l1=0 l2=0 ok=0 exh=0`
  - `SLEEP entries=2 pwr_wakes=2 asleep_ms=63732 spur=0 rc=0`
  - `THERM cpu=64.4C gpu=61.3C ddr=62.1C cap=100%/L8`、`BAT pct=100% mv=4459 ma=+39`
- **42 s 深度休眠唤醒后**：
  - `SLEEP st=1 phase=1 entries=3 pwr_wakes=3 wifi_m3=0 usb_inh=3 asleep_ms=112173 spur=0 rc=0`（新增休眠 `48,441 ms`）
  - `USB_REC l1=0 l2=0 ok=0 exh=0 rst=1 susp=0`
  - `DISP pk=118.7/118.8 fps`、`DPU9 reg=1 hbb=16 uerr=0`
  - `WIFI st=17 err=0 m3=0/0/0`、`BT st=2 rc=0`、`AUDIO st=60 rc=0`、`SENS st=5 err=0`
  - `ACM st=1 kb=1/0 pw=0 nes=1`
  - `THERM cpu=53.4C gpu=52.6C ddr=53.3C cap=100%/L8`
  - `BAT pct=100% mv=4474 ma=+724`
  - `LAST_HANG none`、`crashes=0`
