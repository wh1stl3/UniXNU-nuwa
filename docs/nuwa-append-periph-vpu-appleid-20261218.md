# nuwa 追加队列报告：外设速赢 / RTC 持久化 / 深睡与 VPU / Apple ID 审计（2026-12-18）

- **最终固化基线**: `<nuwa-serial>` `slot b`（`BOOT_ARGS = 602 B < 608 B`，UEFI 菜单倒计时未改，`UniXNU/` 只读零脏提交，零 `enuma` 资产跨用）
- **保留能力**: `NativeMetal` + `air-cache.nmpack`（`adrenometal` 一键回退完好）、`Ath12kWifi` + `wpa_supplicant 2.12`、`NuwaAudio.driver`、`UFS` 4 槽读与冷启 `-30.5%` 提速

## 1. 追加阶段 A（已通过方案 B 审查 `PASS`，提交 `9fcc4ec`）

| 项目 | 新增/修改文件 | 参考来源与许可证 | 主机单测 & 实机验收 |
| --- | --- | --- | --- |
| **`NuwaFlash` 双 LED 手电筒** | `package/flash/{NuwaFlashCore.h,NuwaFlashProbe.cpp}`, `tests/test_nuwa_flash.c` | `pubglite55-UniXNU-nuwa/package/{NuwaFlashCore.h,NuwaFlashProbe.cpp}` (`BSD-2-Clause-Patent`) | `TEST_NUWA_FLASH PASS`；实机 `COM3 flash`（限幅 `60 mA / 120 ms` 后强制熄灭）：`FLASH pulse_rc=0 st=2 apid=591 own=0 id=11807 on=0 ma=0 sts=0 err=0` |
| **`ShengChargeAuth` 小米快充 HMAC 认证** | `package/power/ShengChargeAuth.{h,c}`, `package/adsp/NuwaAdsp.cpp`, `tests/test_sheng_charge_auth.c` | `pubglite55-UniXNU-nuwa/package/ShengChargeAuth.{h,c}` (`BSD-2-Clause-Patent`) | `TEST_SHENG_CHARGE_AUTH PASS`；纯整型 freestanding SHA-256/HMAC-SHA256（零内核 FP/NEON）；实机 `AUTH en=1 st=0 err=0`，仅 PD (`usb_type=6|7|8`) 激活，BC 1.2 CDP `-330 mA` 净充零干扰 |
| **PMK8550 只读 RTC 墙钟差值持久化** | `package/power/{NuwaRtcOffsetCore.h,NuwaRtcPersist.cpp}`, `tests/test_nuwa_rtc_offset.c` | 本仓自研 (`BSD-2-Clause-Patent`) | `TEST_NUWA_RTC_OFFSET PASS`；PMK8550 SPMI RTC 严格只读，`/private/var/db/unixnu-rtc-offset`（32 B 魔数 `NUWARTC1` + IEEE CRC32 + `[2023..2040]` 范围校验 + `uptime` 增量防冗余写盘）；实机 Boot #1 `rtc-set 1797606000` 异步落盘 → Boot #2 自动还原 `RTC wall=1797607211 raw=104076 st=2 offset=1797503079 restored=1 saves=0 errs=0`（5s 稳态零重复写盘） |

## 2. 追加阶段 B（`ShengSleep` + SM8550 Iris 3.0 VPU）

| 项目 | 新增/修改文件 | 参考来源与许可证 | 验收与状态 |
| --- | --- | --- | --- |
| **`ShengSleep` 深睡框架 + `KPDPWR_N` 唤醒** | `package/power/{ShengSleep.h,NuwaSleep.cpp}`, `package/nuwa-touch/NuwaButtons.cpp`, `tests/test_sheng_sleep.c` | `pubglite55-UniXNU-nuwa/package/{ShengSleep.h,ShengSleep.cpp}` (`BSD-2-Clause-Patent`) | `TEST_SHENG_SLEEP PASS`；接入 `ArmCpu@d6063448` `armcpu_sleep_register` + PMK8550 PON `INTID 513` 唤醒检查；默认 `platform-sleep=0`（显式 `platform-sleep=1` 启用，不占默认 `BOOT_ARGS`），实机 `SLEEP st=0 entries=0 ... rc=0` 零干扰 OLED `DSI 0x28+0x10` |
| **SM8550 Iris 3.0 VPU 硬件框架** | `package/video/NuwaVideoProbe.cpp`, `profiles/nuwa/{archives.py,kernel-link.py}` (`Sm8550VideoCc.c`) | `pubglite55-UniXNU-nuwa/package/VideoProbe.cpp` (`BSD-2-Clause-Patent`); `UniXNU-sm8550-common/kits/Sm8550Platform/Sm8550VideoCc.c` (`GPL-2.0-only`) | **按防死磕策略 2 轮定位后设为显式 `nuwa-vpu=1`（默认 `0`）**：定位根因为 `mmcx.lvl`/`mxc.lvl` 属 RPMh ARC 资源，需查 `CMD_DB aux_data` 映射 `256 (NOM)` 到硬件 `hlvl` 索引（而非直接写 `256` 原值），未上电即读 `0x0AA00000+0xB0000` 会触发总线 SError 复位。后续专项补齐 `QcomRpmh` ARC 投票 + `Sm8550AppsSmmu` VPU 域 (`0x1940/0x1947`) + `vpu30_4v.mbn` `PAS 9` 即可点亮 |

## 3. 追加阶段 C：Apple ID / 本地 Anisette 认证审计结论（防死磕沉淀）

1. **当前 `nuwa` iOS 16.7.16 (`20H392`) 状态**：
   - `AppleKeyStoreState` 已在内核常驻，`SoftwareAES` (`AES rc=1 kat=1 reg=1 done=16`) 正常服务 `AppleImage4`/`wifid`/Keychain 底层加密；
   - `mobileactivationd` 当前仍持续 sig5（缺少有效硬件激活证书）；`akd` / `adid` / `appstored` 依赖有效 Anisette（GSA OTP）与 FairPlay `kbsync`/Mescal 签名。
2. **`pubglite55-UniXNU-nuwa` 参考架构差异（iOS 27 → iOS 16.7 `20H392`）**：
   - `fuxi-anisetted.mm`（2,175 行）依赖外部 C++20 库 `apple-auth`（`<apple_auth/core.hpp>`, `<apple_auth/store_core.hpp>`）与 `MbedTLS v3.6.2`；
   - `FuxiAppleID.mm`（2,811 行）面向 `arm64e` iOS 27，依赖内核 `FUXI_P_LCOMPAT` 将 dylib 注入 `mobileactivationd`/`akd`/`accountsd`/`appstored` 等 12 个系统进程，且内含 iOS 27 私有 ObjC selector 偏移；
   - **评估结论**：超出单轮无值守安全范围，按防死磕策略保持 `slot b` 稳定镜像零污染，下轮独立专项工程化移植步骤如下：
     1. 在 `macos-vm` 拉取 MIT `apple-auth` + `MbedTLS v3.6.2` 交叉编译 `arm64-apple-ios16.0`（非 PAC）4 KiB 签名 `nuwa-anisetted`，以 `launchd.plist` 叠加层 + `ValidTrustCaches` 门禁常驻 `127.0.0.1:6969`；
     2. 精简 `FuxiAppleID.mm` 为 iOS 16 `20H392` 最小兼容层（仅保留 Activation + Keychain + Anisette URL hook），经 `DYLD_INSERT_LIBRARIES` 注入 `akd`/`mobileactivationd`/`appstored`。

## 4. 最终 `slot b` 全栈零回归实机汇总（`<nuwa-serial>`）

- **内核与显示**：`crashes=0`、`FPS cur=59.8 pk=60.5`、`flips=474 dir=474 cpy=0`、`VB en=1 irq=509 sp=0 flt=0`、`MEM max=9214MB out=4350MB`、`BOOT_ARGS = 602 B`
- **冷启与存储**：`UFS total verify=2109ms read=39217ms`（较 Stage 2 基线 `-37.7%` 读盘 / `-46.2%` 校验 / 锁屏墙钟 `-30.5%`）、`DATA st=2 er=0`
- **无线与外设**：`WIFI st=12 aspm=1/1/a0002 ctl=sess:1/conn:1/disc:0 bss=20`、`BT st=7 baud=3200000 soc=40170200 rst=1`、`HAPTICS st=3 id=277/278 err=0`、`FLASH st=2 apid=591 on=0 err=0`、`AUTH en=1 st=0 err=0`、`RTC wall=1797607217 restored=1 saves=0 errs=0`、`SPK st=3 act=0`、`ADSP mic=7/100/95328/21/1793`、`APPS staged=5/0`
- **独立审查**：方案 B 审查（未经 `deep_reviewer`）。
