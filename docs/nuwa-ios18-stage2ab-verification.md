# nuwa (SM8550) iOS 18.6.2 (`22G100` / `D64AP` / `iPhone14,3`) Stage 2A + 2B 实机验收记录

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`（三仓统一：`UniXNU-nuwa` / `UniXNU-sm8550-common` / `uefi-nuwa`）  
测试机：`<nuwa-serial>`（`slot b`，12 GB RAM / 256 GB ROM）。**未触碰 `<enuma-serial>` 或 `slot a`。**

---

## 版本与镜像锚点

| 阶段 | Commit | `vendor_boot_b` 镜像 | SHA-256 | `prelink` | `BOOT_ARGS` |
| --- | --- | --- | --- | --- | --- |
| iOS 27 回退锚点 | `faae9e7` (`milestone/ios-27.0.1-24a446`) | `backups/ios27-24a446/vendor_boot_b_bk71.img` | `46D48D22BDFEF67A80E502197A2EFC55BBA9496A7678C3C667FC31AEA341E1A0` | — | `605 B` |
| Stage 1 | `f525e29` | `.cache/vendor_boot_ios18_s1.img` | `451687431aff0e8d2c59a71c706d775eed315952e1400424686165859c689224` | `0 unresolved / 0 stubbed` | `572 B` |
| Stage 2A | `95a635e` | `.cache/vendor_boot_ios18_s2a.img` | `e883646b6309a7afcbf5d09fd7527e2e85d54683772a15c86b279d20164d7b4c` | `0 unresolved / 0 stubbed` | `572 B` |
| Stage 2B | `54c6327` | `.cache/vendor_boot_ios18_s2b.img` | `298fb90a2af6636d81eb9d76173b10c684a7ee176c51b4526944686d546c8cc2` | `0 unresolved / 0 stubbed` | `572 B` |

---

## Stage 1 → Stage 2A → Stage 2B 实机量化对比

| 指标 | Stage 1 (`f525e29`) | Stage 2A (`95a635e`) | Stage 2B (`54c6327`) |
| --- | --- | --- | --- |
| **用户态崩溃 (`crash`)** | `crashes=4`（含 `mobileassetd sig10`） | — | **`crashes=0 failed=11 total=290`** |
| **USB-C PD (`UCSI`)** | stub | `st=9 ver=0x0110 ready=1 conn=1 pd=5 chg=2 err=0 vbus=1 rx=125 tx=108 ntf=17` | `st=9 ver=0x0110 ready=1 conn=1 pd=5 chg=2 err=0 vbus=1 rx=126 tx=109 ntf=17` |
| **电池与 MTBF 保活** | `mtbf=6/5/0/1500mA` | `mtbf=8/7/0/1500mA usb=1/4888mV` | `mtbf=7/6/0/1500mA usb=1/4921mV` |
| **CPU PSCI 深睡** | stub | `mode=2 ready=1 att=1595 pd=1587 inl=7 err=0` | `mode=2 ready=1 att=188 pd=188 inl=0 err=0` |
| **硬件 VBlank (`VB`)** | stub | `en=1 arm=1 irq=2488 sp=0 flt=0`（锁屏 `arm=0`） | `en=1 arm=1 irq=2646 sp=0 flt=0` |
| **真熄屏待机 (`SLEEP`)** | 未测试 | `phase=2 entries=1 bl=0/0 dbv=0/328 usb_inh=1 rc=0` | `st=2 phase=1`（待机功能保持） |
| **温度 (`THERM`)** | `74.2 / 65.2 / 65.7°C` | `50.6 / 47.1 / 47.7°C` | `64.4 / 49.9 / 50.9°C`（`cap=100%/L8`） |
| **亮屏电流 (`BAT ma`, PC USB)** | `-1815 mA` | `-574 ~ -916 mA` | `-544 mA`（idle）/ `-1870 mA`（首启） |
| **显示直扫 (`DISP` / `SWP2`)** | `fps=58.4 pk=60.8 flips=852 cpy=0` | `fps=60.6 pk=60.8 flips=1330 dir=1330 cpy=0 ok=1333 rej=0` | `fps=60.7 pk=60.8 flips=1326 dir=1326 cpy=0 ok=1329 rej=0` |
| **NativeMetal (`GPU5`)** | `PhotosP1 x3028 c3021 f7` | `iconseP0 x3258 c3249 f0` | `iconseP0 x3010 c3003 f0` |
| **音频 (`AUDIO` / `SPK`)** | stub | stub | **`SPK amps=3 pll=0 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2`**, **`AUDIO st=60 rc=0 map=0xb0e00f18 mic=9 ioa2=0/0`** |
| **ADSP 传感器 (`SENS`)** | `st=1`（未 attach） | `st=1` | **`st=3 err=0 pers=1/325 rpc=2/0 chip=lsm6dso_0,ak0991x_0_platform,bmp5_0_platform,bmp5_0,tcs3720`** |
| **Wi-Fi / BT / 马达 / 闪光灯** | `WIFI st=17` / `BT st=3` / `HAPTICS st=3` / `FLASH st=2` | 同左 | 同左（`err=0`） |
| **内存与持久化 (`MEM` / `DATA`)** | `9198MB` / `gib=210 er=0` | `9198MB` / `gib=210 er=0` | **`9198MB` / `gib=210 pres=217575 ld=43335 wr=106402 er=0`** |

---

## 遗留项与 Stage 3 准备
1. **Stage 3 凭证已就绪（严禁入 Git）**：`D:\Code\PortingiOS\credentials\MAC_ADDR.txt` 与 `SC_Info.sidb`。下一步构建 `22G100` `libNuwaAppleID.dylib` + `org.unixnu.anisetted`（`127.0.0.1:6969`）进行原生 Apple ID / App Store 接入。
2. **外设后续精细化**：
   - `NativeIOA2Audio` 用户态音频服务需要补齐 `22G100` ABI 表（当前 `AUDIO st=60 rc=0` 与双 `CS35L41` 功放硬件层已就绪，`ioa2=0/0`）；
   - `120 Hz` 桌面滚动帧率调优（当前 `DISP pk=60.8`，`PANEL` 与 `VB` 均运行在 `120 Hz`）；
   - `ADSP Sensors` QRTR `0x190` 发现（当前 `rpc=2/0` 已 attach `sensors_pd`，`q190=0`）；
   - Weather 小组件离线无网络/无 `locationd` 白块（`NativeAdrenoMetalV2-ios18.mm` 已含 `RenderBox` 排除 `MTLGPUFamilyApple3` 修复）。
