# Nuwa iOS 16.7.16 (20H392) Wi-Fi 自动重连 + 完全脱离电脑 AppSync 侧载闭环验收（2026-12-19）

## 1. 概要与硬约束核验
- **设备**：Xiaomi 13 Pro (`nuwa`, `<nuwa-serial>`, `slot b`)，iOS 16.7.16 (`20H392`, arm64 非 PAC, 4 KiB 内核页)。
- **硬约束**：
  - `BOOT_ARGS = 602 B < 608 B`（零新增默认 boot-arg；支持 `appsync=0` 应急关闭）；
  - UEFI 菜单倒计时未改动；
  - `d:\Code\PortingiOS\UniXNU/` 零修改；
  - 零 `enuma` 资产跨用；
  - 仓库内零 Apple 二进制提交。

---

## 2. 阶段 1：Wi-Fi 重启自动重连（已提交 `9c9a812`）
### 根因与修复
1. **只读 `MNT_UNION` 根 `CREATE`/`RENAME` 穿透**：移植 `patches/xnu/8796-nuwa-union-ro-create.patch`（源自 `rui12366B-UniXNU-gts7xlwifi/patches/xnu/t970-union-ro-create.patch`，`BSD-2-Clause-Patent`），避免 `wifid`/`securityd` 写入落盘撞 `EROFS`。
2. **持久化目录属主补齐**：`package/NuwaBootPrefs.c` `bp_ensure_wifi_persist_dirs()` 仅在缺失或属主错误时修正 `/private/var/Keychains` (`64:64`)、`/private/var/preferences/SystemConfiguration`、`.../dhcpclient{,/leases}`，不清空已有数据。
3. **`wifid` 缓存扫描与关联时序**：`package/wifi/NuwaWifiNet.cpp` 补齐 `kScanTypeCached`（`nw_wifi_bss_count() > 0` 时 10 ms 补发 `kEvScanDone`）、`kRssiBounds` (`106`)、`kChannelsInfo` (`207`)、`ioctl 383` 与 `kAssocPending`，消除开机首次自动关联竞态；`package/nuwa-usb-debug/NuwaUsbDebug.cpp` 新增只读 `WIFIP` 遥测行。

### 实机两轮连续重启验收
- Boot #1 连接加密 Wi-Fi 后直接重启，Boot #2 不进「设置」自动后台关联拿回 IPv4：`ip=192.168.1.14`、`WIFIP ... scwifi=6395 kc=856064 aks=8 aj=m86:0/0 assoc:1/0/1 pwr_ev:4`、`crashes=0`。

---

## 3. 阶段 2：完全脱离电脑的本机 `.ipa` 侧载闭环
### 架构与组件
1. **用户态 AppSync 钩子 (`/usr/lib/UniXNUAppSync.dylib`)**：
   - `package/appsync/{NuwaAppSync.m,Signing.h,Signing.m}`：仅对 `/private/var/*/*.app`（含 staging）生效，保留系统 App 原生校验；对 `installd`、`MobileInstallationHelperService` 的 `MICodeSigningVerifier` 做运行时属性探测与临时放行，并在原生校验失败且为未加密有效 Mach-O 时调用 `dlopen("/usr/lib/libunixnu-ldid.dylib")` 完成机内 4 KiB 重签；对 `SpringBoard` 的 `FBSSignatureValidationService` `trustStateForApplication:` 返回信任态 `8`。
   - 对 20H392 原厂 `installd` (`608800 B`)、`MobileInstallationHelperService` (`192800 B`)、`SpringBoard` (`110592 B`) 在 `scripts/build_nuwa_ios16_appsync.py` 中做最小 `Foundation -> /usr/lib/UniXNUAppSync.dylib` 替换并 4 KiB 重签，完整保留原 `Identifier` 与 `Entitlements`。
2. **机内 4 KiB 重签引擎 (`/usr/lib/libunixnu-ldid.dylib`)**：
   - `scripts/build_nuwa_ios16_ldid.py` 在 `macos-vm` 使用 `arm64-apple-ios16.0` 目标静态链接 `OpenSSL 3.5.5` + `libplist` + `Procursus ldid` + `ldid-library.cpp`（`-Wl,-exported_symbol,_unixnu_ldid_sign_bundle -Wl,-dead_strip` + `strip -x`），产物 `2,815,312 B`（`zlib` 压缩后 `1,183,755 B`，顺利装入 `payload-0.bin` 剩余空间）并 4 KiB 签名登记进 `kernel.macho.trustcache`。
3. **机内脱离电脑安装器 (`/Applications/IPAInstaller.app`)**：
   - `package/appsync/IPAInstaller/{main.m,Info.plist}`：原生 ObjC/UIKit 应用，支持通过 `UIDocumentPickerViewController` 从「文件」/ Safari 下载目录选择任意 `.ipa`，亦在 `Info.plist` 注册 `CFBundleDocumentTypes` 支持 Safari/「文件」"用 IPAInstaller 打开"；内置基于 `zlib` 的 `Payload/*.app/Info.plist` `CFBundleIdentifier` 解析，复制临时副本调用 `LSApplicationWorkspace` 安装并 `sync()` 落盘、自动清理临时副本。
4. **命令行/守护进程与重启持久化 (`/usr/libexec/unixnu-appinst` / `org.unixnu.appinstd`)**：
   - `package/appsync/appinst.m`：保留 CLI `unixnu-appinst [BUNDLE_ID] FILE.ipa`，并新增 `--daemon 18444`（经 `launchd.plist` 注册为 `org.unixnu.appinstd`，带 `KeepAlive.PathState=/usr/libexec/unixnu-appinst` 随 `appsync=0` 自动停用）。
   - 因 `NuwaBootPrefs.c` `bp_trigger_mi_rescan_v2()` 每次开机会清理 `.csstore` 以保证 `/Applications` 38 个原厂 App 稳定上桌面，本机安装在 `/private/var/containers/Bundle/Application/` 的第三方 App 会在 `org.unixnu.appinstd` 后台线程（`reconcile_thread`，开机后 +15s/+35s/+60s/+90s/+120s）自动检测 `applicationIsInstalled: == NO` 并通过 `LSApplicationWorkspace installApplication:withOptions:error:` 无损重注册，实现跨重启保留图标与数据容器。
   - `NuwaBootPrefs.c`：`bp_ensure_installd_dirs()` 确保 `/private/var/installd/Library/Caches/com.apple.mobile.installd.staging` 属主为 `_installd` (`33:33`)；`bp_mount_cryptex_os_view()` 挂载 `/usr/lib`、`/usr/libexec`、`MobileInstallationHelperService.xpc`、`SpringBoard.app` 及 `/Applications` 的 `MNT_UNION` 叠加层。
5. **主机辅助脚本（可选）**：
   - `scripts/resign_ipa_4k.py`：修复在清理 `_CodeSignature` 前提取原 entitlements 并自动补齐 `application-identifier`。
   - `scripts/nuwa_sideload_ota.py`：支持 `--push <DEVICE_IP>` 一键 4K 重签并直推 `unixnu-appinst --daemon`，亦保留 `--ota` 局域网 HTTPS OTA 模式（注：iOS 16 无 SEP 环境下，设置内安装 OTA CA 描述文件会触发 `Enter Passcode`，故推荐直接使用机内 `IPAInstaller.app` 或 `--push`）。

---

## 4. 来源与许可台账
| 组件 / 文件 | 上游来源 | 许可 |
| --- | --- | --- |
| `package/appsync/{NuwaAppSync.m,Signing.h,Signing.m,appinst.m}`、`package/appsync/IPAInstaller/*` | `UniXNU-upstream/scripts/appsync/`、`pubglite55-UniXNU-nuwa/package/NuwaAppSync.m`（基于 AppSync Unified by Karen/あけみ & Linus Yang） | `GPL-3.0-or-later` |
| `/usr/lib/libunixnu-ldid.dylib`（由 `scripts/build_nuwa_ios16_ldid.py` 构建） | `UniXNU-upstream/scripts/appsync/{ldid-library.cpp,ldid-adhoc.patch,signer-sources.json}`（`ProcursusTeam/ldid` `AGPL-3.0-or-later`、`libimobiledevice/libplist` `LGPL-2.1-or-later`、`openssl/openssl` `Apache-2.0`） | `AGPL-3.0-or-later` |
| `scripts/{build_nuwa_ios16_appsync.py,build_nuwa_ios16_ldid.py,nuwa_sideload_ota.py,resign_ipa_4k.py}` | `UniXNU-upstream/scripts/appsync/macho.py,signer.py`、`pubglite55-UniXNU-nuwa/scripts/build-appsync.py` | `BSD-2-Clause-Patent` |
| `patches/xnu/8796-nuwa-union-ro-create.patch` | `rui12366B-UniXNU-gts7xlwifi/patches/xnu/t970-union-ro-create.patch` | `BSD-2-Clause-Patent` |

---

## 5. 3 步使用说明（完全脱离电脑）
1. 在手机 **Safari**（或「隔空投送」/「文件」）下载任意已解密的 arm64 iOS `.ipa` 到「文件 → 下载项」（无需经过电脑重签）。
2. 在桌面打开 **IPAInstaller**，点击 **Select .ipa from Files** 选择该 `.ipa`（或在「文件」中长按 `.ipa` → 共享 → 用 **IPAInstaller** 打开）。
3. 等待几秒显示绿色 **Installed ...! Return to Home Screen to launch.** 后回到桌面即可直接启动该 App，重启后自动保留。

> 可选电脑端推送：`python3 scripts/nuwa_sideload_ota.py <App.ipa> --push <设备IP>`（默认端口 `18444`）。

---

## 6. 实机端到端验收证据（`<nuwa-serial>`, `slot b`）
- **构建产物**：`bk build --profile profiles/nuwa/profile.json` 退出 `0`（`partial=false`），`BOOT_ARGS = 602 B < 608 B`，`kernel.macho.trustcache` 收录 43 模块（末尾模块 8 条 AppSync/ldid/IPAInstaller/launchd CDHash）。
- **脱离电脑安装非 4K `.ipa`**：
  - 在 `macos-vm` 构建默认 16 KiB 签名的 `NuwaOnDevice16K.ipa`（`org.unixnu.nuwaondevice`，未经 `resign_ipa_4k.py` 处理）；
  - 手机 Safari 从临时局域网页面下载后立即关闭主机 HTTP 服务并删除防火墙规则；
  - 桌面冷启 `IPAInstaller` → 选中 `NuwaOnDevice16K.ipa` → 机内 `libunixnu-ldid.dylib` 在 `installd` 内完成 4 KiB 重签并提示绿色 `Installed NuwaOnDevice16K.ipa!`；
  - 桌面出现 `NuwaOnDevice` 图标，点击冷启动进入蓝色 `On-Device 4K Resign OK / org.unixnu.nuwaondevice` 界面，`COM3 status` 显示 `APPS staged=5/0 appsync=1`、`crashes=0`。
- **重启持久化 & 全栈零回归**：
  - `COM3 reboot` 后不经任何手动干预，`GET http://192.168.1.14:18444/apps` 自动返回 `org.unixnu.nuwahello installed=1` 与 `org.unixnu.nuwaondevice installed=1`；
  - 桌面第 2 页仍保留 `NuwaHello`、`IPAInstaller`、`NuwaOnDevice`，再次点击 `NuwaOnDevice` 正常进入蓝色界面；
  - 全栈状态：`crashes=0`、`APPS staged=5/0 appsync=1`、`WIFI ip=192.168.1.14`、`WIFIP scwifi=6487 kc=868352 aks=8 assoc:1/0/1`、`PANEL mode=121 te=16493->8246us`、`BT st=7 qbt=2/0/1/1`、`ADSP st=5`、`FTS s4/4`、`HID st=5 ok=67 err=0`、`GPU8 flt=0`、`DATA st=2 er=0`、`BOOT_ARGS = 602 B`。
