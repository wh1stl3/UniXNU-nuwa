# nuwa (SM8550) iOS 18.6.2 (`22G100`) Stage 3 离线就绪与上机交接清单

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`

## 已在主机侧全部完成（零凭证入库 / 零凭证入镜像）
1. **4 个 `22G100` `arm64e` 4K 签名产物**（位于 `.cache/stage3-22g100/`，已在 `macos-vm` 用 `iPhoneOS18.6.sdk` 构建并通过 `codesign --force --sign - --pagesize 4096`）：
   - `nuwa-ldid`（`69056 B`, `CDHash=cdc52c3f3c7744a931ba53610ec298b04353ad96`）
   - `redwood_fpdec`（`109584 B`, `CDHash=71a35baa6e772864927c469d5d2260413783154c`）
   - `redwood_anisetted`（`824864 B`, `CDHash=450cd4f35ef1807a75d21a7bd2e1a65fe4719bce`）
   - `libNuwaAppleID.dylib`（`193424 B`, `CDHash=ae2a2d756b652b3be5c17a4ab499482a36b310b9`）
2. **`22G100` `xpc/launchd.plist` 瘦身接线**（从 `043-19235-102.dmg` 提取，`628 -> 629` jobs，加入 `/System/Library/LaunchDaemons/org.unixnu.anisetted.plist`）：
   - `launchd.plist`（`1111194 B`）+ 4K 分离签名 `launchd.plist.sig`（`8938 B`, `CDHash=2df4155532720331ea08965272822019457013ed`）
3. **`gpuaddon.bin` 与 `owner-trust.bundle`（`size_mib = 185` 不扩容）**：
   - `.cache/ios18-runtime/gpuaddon.bin`：`count=12`, **`4.00 MiB`**（`259f68f880453edcc767df82cdbd3f4d843754eaf4f8cf7f36f6b432e1d5d729`），同时包含 `NativeAdrenoMetal` + `NuwaBacklightMode.dylib`（120 Hz）+ 4 个 Stage 3 产物 + `xpc/launchd.plist(.sig)`；
   - `.cache/ios18-runtime/owner-trust.bundle`：`7` modules, `81272 B`（`9fed0b48307b1c5f5034453a346d1ac6b73dd92f4c48437a192d451a372266dc`）。
4. **内核已包含修复（正常自动回 `fastboot`，绝不再用 `reboot = None` 驻留镜像）**：
   - `50e6e33`: `nuwa_lasthang_capture_lockless(NUWA_LH_REASON_PANIC)` 自动把 `boot_progress_panic_text[2048]` 写入 `ramoops`，下次启动通过 `COM3 lasthang` / `COM3 prevlog` 直接读取完整 panic 现场；
   - `7cb8ca8`: 修复 `IOAudio2Bindings.S` 中 `IOAudio2Device` `init`（slot 21）与 `free`（slot 14）反写；
   - `nuwa-appleid-compat-inject.patch` 审计通过（覆盖 `akd` / `appleaccountd` / `appstored` / `itunesstored` / `AppStore`）。

## 手机回到 `fastboot` 后的上机步骤
1. 刷入 `.cache\vendor_boot_ios18_s3.img` 到 **`<nuwa-serial> slot b`**（**严禁触碰 `<enuma-serial>` 或 `slot a`**），`set_active b` 并 `reboot`。
2. `COM3 status` 确认：
   - `AUDIO` `ioa2=1/...`、`SPK amps=3 pll=0 err=0`；
   - `DISP` 120 Hz 滑动 `pk > 100`、`ADDN files=12 same=12`；
   - `crashes=0`、Stage 2A 指标（`UCSI`、`PSCI`、`VB`、`THERM`、`MEM 9198MB`、`DATA st=2 gib=210 er=0`）零回归。
3. 在 Settings 连接 Wi-Fi 确保联网与时间同步。
4. 通过 `COM3` 运行时推送已准备好的本地凭证（**严禁入 Git 或镜像**）：
   - `D:\Code\PortingiOS\credentials\SC_Info.sidb` → 设备 `/private/var/hakios/fairplay/`（`0600`）
   - `D:\Code\PortingiOS\credentials\MAC_ADDR.txt` → 按 `redwood_anisetted` 运行配置目录放置（`0600`）
5. 验证 `127.0.0.1:6969` `redwood_anisetted` 在线、Settings 登录 Apple ID / iCloud、App Store 登录并下载免费 App 验证 `redwood_fpdec` + `nuwa-ldid` + `appsync` 自动解密重签与打开。
