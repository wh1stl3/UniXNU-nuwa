# nuwa (SM8550) iOS 18.6.2 (`22G100`) 上游底座对齐与跨版本清理验收记录

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`（`UniXNU-nuwa` / `UniXNU-sm8550-common` / `uefi-nuwa`）  
测试机：`<nuwa-serial>`（`slot b`，12 GB RAM / 256 GB ROM）。**未触碰 `<enuma-serial>`、`slot a`、冻结分支/标签（`main`、`feat/ios-27.0.1-24a446`、`milestone/*`）或只读基座/`buildkit/`。**

---

## 回退锚点（开工前留存）
- 文件：`backups/ios18-22g100/vendor_boot_b_pre_upgrade_9ec3c9a.img`
- SHA-256：`C4118DE2B0D55D9508E5506376E337447543245DBA581FCB5CAB8EAAEC36B2E0`（未入 Git）

---

## 阶段 1：上游对齐与择优替换（commit `fa14aef`）

### 同步与替换清单
| 上游仓 | 版本 / PR | 处理方式 |
| --- | --- | --- |
| `UniXNU/NativeMetal` | **`349bfcf`**（PR #111 `ca-triple-buffer` 默认开启、PR #114 `air-cache` `stat`、PR #115 跳过 iOS `F_FULLFSYNC`、PR #112） | 在 `macos-vm` 保留 3 处 `#if __IPHONE_26_0` 兼容宏重编 `22G100` `NativeAdrenoMetal.bundle`，4 KiB 签名（`CDHash=5da3e2d71cc17302c776f0618b4f06dfd50c7ad9`）；本地重打包 `.cache/ios18-runtime/gpuaddon.bin`（`count=13, 5015744 B, sha256=895bb9e1…`）并追加至 `owner-trust.bundle`（`7 → 8 modules, 81324 B, sha256=f325541a…`）。零固件/凭证入 Git。 |
| `UniXNU/Ath12kWifi` | **`aa9a1b0`**（PR #23 WCN7850 AWDL 硬件数据面/BA 状态机 + PR #26 STA ROC 退避） | 更新 submodule gitlink `61c3fac → aa9a1b0`；补齐 [WifiScan.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/WifiScan.h) `SHENG_WIFI_SCAN_FREQUENCIES` `32u → 64u`、[WifiNet.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/WifiNet.cpp) `gEvents` 尾部 `nullptr`、[build-ath12k-wifi.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/build-ath12k-wifi.py) 导出 `_nw_wifi_m3_request` / `_nw_wifi_m3_state` / `_nw_wifi_teardown_pending`。注：`tools/prepare.sh` 中 `ath12k-dp-bank-profile-null.patch` hunk #2 通过构建期 `git apply` shim 兼容（未改动上游源码）。 |
| `UniXNU/UniXNU-sm8550-common` | **`69cbd21`**（9 kits / 31 files） | Fast-forward `507be68 → 69cbd21`；`test_sm8550_kits.cpp` **PASS**。将 `scripts/build-nuwa-legacy-display-27.py` 指向 `kits/Sm8550Platform/{bus,ipc,trustzone}/` 并删除 `UniXNU-nuwa/package/` 下 **26 个**完全一致或被上游超集覆盖的本地冗余文件（`AppsSmmuLock.h`、`MhiBoot.{c,h}`、`WifiPcieTables.h`、`QcomGlink.{c,h}`、`QcomMdt.{c,h}`、`QcomQmp.{c,h}`、`QcomQrtr.{c,h}`、`QcomRpmh.{c,h}`、`QcomScm.h`、`QcomSmem.{c,h}`、`QcomSmp2p.{c,h}`、`nuwa-touch/SmmuBypass.h`、`video/{AppsSmmuLock.h,QcomMdt.{c,h},QcomRpmh.{c,h},QcomScm.h}`），同步修正 [NuwaUsbDebug.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/nuwa-usb-debug/NuwaUsbDebug.cpp) 第 36 行 `#include "SmmuBypass.h"`。 |

### 阶段 1 实机验收（`vendor_boot_ios18_p1.img`，SHA-256 `e6e6adad092684126a37962f07bb392c884abd7d9891fbe99a87e2e93e7caf77`）
- **`crashes=0 failed=7 total=222`**
- **`ADDN files=13 wr=3 same=10 fail=0 err=0`**、`GPU5 S backboF1 x113 c112 f0 l4/0 g30 u0`
- **`PANEL mode=120 peak=120Hz sw=1 te_live=8252us te_init=16506->8250us dbv=336/328 rc=3`**、`CLK mdp=390MHz`
- **`VPU st=6 state=2 err=0 fw=0 rpmh=7 irq=2 rec=0 | VTPV st=2/1 e=0(0:0)`**
- **`SPK amps=3 pll=0 err=0`**, **`AUDIO st=60 rc=0 ioa2=1/0`**
- **`WIFI st=17 mhi=20 pwr=1 sta=0 bss=-1 m3=0/0/0`**（MHI 正常拉起）
- **`BT st=3`**, **`HAPTICS st=3`**, **`FLASH st=2`**, **`FTS active id=36:40`**, **`HID st=5 ok=312 err=0`**
- **`UCSI st=9 ready=1 pd=5 chg=2 err=0`**, **`PSCI mode=2 att=64 pd=63 err=0`**, **`THERM cpu=55.4C gpu=46.3C ddr=46.9C`**
- **`ADSP st=13 err=0`**, **`SENS st=3 err=0 rpc=1715/1710 ERR: (none) l9=1`**
- **`MEM max=9198MB`**, **`DATA st=2 gib=210 er=0`**, **`IOKIT busy=0 (quiet)`**

---

## 阶段 2：`feat/ios-18.6.2-22g100` 跨版本残留大扫除（commit `eff06da`）

### 清理前后文件数对比
| 阶段 | `UniXNU-nuwa` 跟踪文件数 | 变化 |
| --- | --- | --- |
| 清理前基线（`9ec3c9a`） | **`2141`** | — |
| 阶段 1 上游去重后（`fa14aef`） | **`2115`** | `-26`（替换本地重复 kit） |
| **阶段 2 跨版本清理后（`eff06da`）** | **`509`** | **`-1606`（总计 `-1632`，`-76.2%`，`-266,087` 行）** |

- 严格按 `board.toml`、`configs/nuwa_ios18_defconfig`、`profiles/nuwa-ios18/`、`scripts/build-nuwa-legacy-display-27.py` 及 `build-report.json` 实际编译依赖推导白名单（**未将 `porting.toml` 历史路径当编译依赖**）。
- 已清理：`patches/xnu/`（iOS 16 `8796-*`）、`patches/xnu-12377/`（iOS 27）、`profiles/nuwa-ios27/`、`configs/nuwa_ios27_defconfig`、`scripts/policies/ios-27.0.1-24A446/`、`*-24A446*.json`、`*-26C5035r.json`、旧 `scripts/`（`chmh`/`r8..r35`/`ios16`/`amnm` 等）、旧 `package/`（`boot-progress-r12/r13`、`nuwa-data-write`、`nuwa-waitchain`、`nuwa-aks`、`nuwa-systemos`、`nuwa_aes_bindings_20h392.S` 等）、失效 `tests/` 及非 iOS 18 `docs/`。
- 已移除 [build-nuwa-legacy-display-27.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/build-nuwa-legacy-display-27.py) 中的 `24A446` 死分支，并同步清理 `profiles/nuwa-ios18/profile.json` 中 13 个已替换/废弃条目。

### 阶段 2 硬门禁与实机验收
- **`bk check inputs --deny-history`**：全部本地输入 **`OK`**（仅保留既有的外部 `fileset-reference` `HISTORY` 路径）。
- **活跃主机单测**：`test_nuwa_sensors_host` 与 `test_sm8550_kits`（9 kits / 31 files）**100% PASS**。
- **干净从零重编**：`vendor_boot_ios18_p2.img`（SHA-256 `79d9074ded37d416a332831f18009bdca48f2194cc97ae755620369fe407dfd1`）一次通过。
- **实机零回归（`<nuwa-serial> slot b`）**：`crashes=0 failed=6 total=215`、`PANEL mode=120 te_live=8246us dbv=336/328`、`VPU st=6 state=2 fw=0 | VTPV st=2/1`、`AUDIO st=60 rc=0 ioa2=1/0`、`SPK amps=3 err=0`、`WIFI st=17 mhi=20`、`BT st=3`、`HAPTICS st=3`、`FLASH st=2`、`FTS active id=36:40`、`UCSI st=9`、`PSCI mode=2 att=52 pd=52 err=0`、`THERM 60.5/49.5/50.1°C`、`ADSP st=13 err=0`、`SENS st=3 err=0 ERR: (none)`、`ADDN files=13 same=13`、`MEM 9198MB`、`DATA st=2 gib=210 er=0`、`IOKIT busy=0 (quiet)`。
- **设备状态**：已安全停在 **`fastboot`**（`battery-voltage: 4357 mV`，`slot b`）。
