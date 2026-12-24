# nuwa (SM8550) iOS 18.6.2 (`22G100` / `D64AP` / `iPhone14,3`) Stage 2B2 + Stage 3 运行时实机验收记录

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`（`UniXNU-nuwa`）  
测试机：`<nuwa-serial>`（`slot b`，12 GB RAM / 256 GB ROM）。**未触碰 `<enuma-serial>` 或 `slot a`。**

---

## 镜像与分辨率变更

| 轮次 | `vendor_boot_b` 镜像 | SHA-256 | 逻辑分辨率 (`board.toml`) | `BOOT_ARGS` |
| --- | --- | --- | --- | --- |
| Stage 3 初版 (`a92c57d`) | `.cache/vendor_boot_ios18_s3.img` | `bf306e31372408e535d006cb1aa236ea866a93b8b812d02eae9b2983cdd06b51` | `1320×2934` | `< 608 B` |
| **Stage 3 `1284×2854` 版** | `.cache/vendor_boot_ios18_s3.img` | **`f8bb2e9df5eadeaf41b9314a5ca2922e0038276993b6669c433588c843aab23d`** | **`1284×2854`**（对齐 `subtype=2778` 428 pt 宽 + 20:9 零拉伸） | `< 608 B` |

- `board.toml`：`fb-logical-w=1320 -> 1284`、`fb-logical-h=2934 -> 2854`（保持 `artwork-device-subtype = 2778`，修复因逻辑宽多 36 px 导致的键盘右移与数字符号键切换错位，同时保持 20:9 零比例拉伸）。

---

## 实机验收指标（`<nuwa-serial> slot b`，27 s 进 `COM3`，`IOKIT busy=0`）

| 项目 | 实机观测值 | 结论 |
| --- | --- | --- |
| **用户态崩溃 (`crash`)** | `crashes=0 failed=6 total=205`（首启 `total=215` 亦 `crashes=0`） | **通过** |
| **Stage 2B2 音频 (`AUDIO`/`SPK`)** | `AUDIO st=60 rc=0 map=0xb0e00e18 amps=3/0/0 mic=1 ioa2=1/0 vol=100`；`SPK amps=3 pll=0 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2`；`audiomxd` 常驻 0 崩溃 | **通过** |
| **硬件麦克风 (`mic-test`)** | `MIC_TEST rc=0 frames=95664 periods=200 nz=94277 peak=360` | **通过** |
| **Stage 3 Addon 与守护进程** | `ADDN files=12 wr=0 same=12 fail=0 err=0`；`redwood_anisetted`、`akd`、`appleaccountd`、`appstored`、`cloudd`、`cdpd`、`accountsd`、`amsaccountsd` 全部常驻 | **通过** |
| **PD 3.0 PPS 快充（实测）** | 接 PD 100W 充电器握手 `PPS 8.0V / 5.00A (POS:6)`，实测 **`7.6279 V × 3.1445 A = 23.9859 W`**（峰值 ~25 W），实机充至 `100% / 4465 mV` | **通过** |
| **分辨率与显示 (`DPU`/`SWP2`)** | `DPU v0=0b260282/00000000/0c8002d0`（`1284×2854` 生效），`SWP2 calls=226 ok=226 rej=0`，`cpy=0`，`VB en=1 irq=430 sp=0 flt=0` | **通过** |
| **120 Hz 滑动 (`FPS`/`PANEL`)** | `PANEL mode=120 peak=120Hz`（`te_live=16511us`），解锁滑动实测 `FPS cur=60.6 pk=60.6 avg=42.3 flips=226` | **待跟进**（仍锁 60 Hz） |
| **Stage 2A 零回归与待机温控** | `UCSI st=9 ready=1 pd=5 chg=2 err=0`、`PSCI mode=2 att=80 pd=80 err=0`、`MEM max=9198MB`、`DATA st=2 gib=210 er=0`、`WIFI st=17`、`BT st=3`、`HAPTICS st=3`、`FLASH st=2`、`SENS st=3 err=0 pers=1/325 rpc=2/0`；静置 10 分钟后 **`THERM 41.6 / 42.0 / 41.8°C`**、`BAT pct=100% mv=4448 ma=-65` | **通过** |

---

## 遗留与下一步
1. **人工交互项（待现场操作）**：在 Settings 连上 Wi-Fi 实测 Apple ID / iCloud 登录，并确认 `1284×2854` 下的键盘与操作时壁纸表现。
2. **Stage 3 App Store 凭证投递**：`NuwaUsbDebug.cpp` 当前无 `COM3` 文件写入命令，且 `redwood_anisetted` / `redwood_fpdec` 读取 `/private/var/hakios/fairplay/credential.bin`（主机 `D:\Code\PortingiOS\credentials\` 当前为 `SC_Info.sidb` 与 `MAC_ADDR.txt`，严禁入 Git/镜像）。
3. **120 Hz 门限**：`NuwaBacklightMode.dylib` 尚未将 `backboardd` 推过 60 Hz 门限（`FPS pk=60.6`），后续单查。
4. **设备收尾状态**：因 PC USB 下 `BAT ma=-65 < 0`，已执行 `COM3 reboot-fastboot` 安全退回 `fastboot`（`100% / 4448 mV`）。
