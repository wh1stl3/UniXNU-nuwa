# nuwa Stage 2: T1 外设全家桶 + 动态 ROM 兼容门禁（2026-12-18）

- **基线**: `UniXNU-nuwa@f4aa09e`（Stage 1，零 Vulkan `NativeMetal` + `air-cache.nmpack` + 32 原厂 App + AppSync）
- **设备**: Xiaomi 13 Pro (`nuwa`, SM8550, `<nuwa-serial>`, `slot b`), iOS 16.7.16 (`20H392`, XNU `8796.141.3`)
- **`BOOT_ARGS`**: `602 B`（`< 608 B` 硬红线，零新增默认参数；全部外设代码默认开启并支持显式关闭开关）

## 1. 交付项与复用登记

| 项目 | 新增/修改文件 | 参考来源与许可证 | 关键改动 |
| --- | --- | --- | --- |
| **2.1 WCD938x 全双工录音** | `package/adsp/NuwaAdsp.cpp`, `package/nuwa-usb-debug/NuwaUsbDebug.cpp` | 本仓自研 (`BSD-2-Clause-Patent`) | `serveAudioInputSession` 移除输出激活时对活跃录音流的过早打断，支持与双 CS35L41 按需外放全双工共存；新增 `nuwa_adsp_mic_test()` / `COM3 mic-test` |
| **2.2 `NuwaHaptics` 线性马达** | `package/haptics/{NuwaHapticsCore.h,NuwaHapticsProbe.cpp}`, `tests/test_nuwa_haptics.c` | `pubglite55-UniXNU-nuwa/package/{NuwaHapticsCore.h,NuwaHapticsProbe.cpp}` (`BSD-2-Clause-Patent`) | 移植 PM8550B `HAP525_HV`（SPMI `0xF000`/`0xF100`, 130 Hz X 轴 LRA）驱动；接入 `COM3 status` + `COM3 haptics` 安全短震自检 |
| **2.3 WCN7850 蓝牙 UART14/HCI** | `package/bluetooth/{qbt_geni.h,qbt_geni_regs.h,qbt_geni.c,NuwaBluetoothProbe.cpp}`, `package/wifi/NuwaWifi.cpp`, `profiles/nuwa/{archives.py,kernel-link.py}` | `Kerfand-UniXNU-fuxi/drivers/QcaBluetooth/{include/qbt_geni.h,src/qbt_geni_regs.h,src/qbt_geni.c}` (`GPL-2.0-only`); `pubglite55-UniXNU-nuwa/package/BluetoothProbe.cpp` (`BSD-2-Clause-Patent`); `UniXNU-sm8550-common/kits/Sm8550Platform/Sm8550GeniUart.c` (`BSD-2-Clause-Patent`) | 复用 `NuwaWifi` 已上电的 8 路 WCN7850 VRM 电源（`nuwa_wifi_wcn_ready()`）与 `sm8550_apps_smmu_lock()`，打通 QUP2 UART14 DMA + GIC SPI 493 IRQ、QCA `EDL_GET_APPVER_REQ` (`0xFC00/0x19`)、3.2 Mbps 切速、`HCI_Reset` (`0x0C03`) 与 `HCI_Read_BD_ADDR` (`0x1009`) |
| **2.4 128G–1T 动态 ROM 门禁** | `package/nuwa-data-write/{Gate.h,RetainedPersist.inc}`, `profiles/nuwa/archives.py`, `tests/test_nuwa_dynamic_rom.cpp` | 本仓自研 (`BSD-2-Clause-Patent`) | 消除 `archives.py` 硬编码 256G `nuwaDataIdentity`；新增 `NuwaData::discoverIdentity()` 动态解析任意容量 LUN0 GPT 与 `"userdata"` 分区（槽位 `0..31`） |

## 2. 主机单测（ASan + UBSan）

- `tests/test_nuwa_haptics.c`（`gcc -Wall -Wextra -Werror -fsanitize=address,undefined`）：`TEST_NUWA_HAPTICS PASS (writes=74 taps=1 pulses=2)`
- `tests/test_nuwa_dynamic_rom.cpp`（`g++ -Wall -Wextra -Werror -fsanitize=address,undefined`）：`128G / 256G / 512G / 1T` 四档容量 + 损坏 GPT fail-closed 全部 `PASS`

## 3. 实机验收（`<nuwa-serial>`, `vendor_boot_b`）

| 维度 | 实测遥测 | 结果 |
| --- | --- | --- |
| **WCD938x 麦克风 + 双 CS35L41 外放** | `ADSP mic=7/100/95328/21/1776`（48 kHz 连续采集 100 周期、95,328 非零采样、峰值 1776）；`SPK st=3 act=0 pwr=1/1 otp=69/0:69/0`；`AUD io=1/1 wr=144/147456 pk=2859` | **PASS** |
| **`NuwaHaptics` 线性马达** | `HAPTICS tap_rc=0 st=3 id=277/278 flt=0`（PM8550B `HAP525_HV` 探测通过、触发短震无故障） | **PASS** |
| **WCN7850 蓝牙 UART14/HCI** | `BT st=7 err=0 baud=3200000 soc=40170200 rom=200/43fb rst=1 mac=00:00:00:00:5a:ad irq=8`（UART14 DMA + SPI 493 IRQ、3.2 Mbps、`HCI_Reset` + `Read_BD_ADDR` 全通） | **PASS** |
| **Wi-Fi / BT 并存** | `WIFI st=12 rails=8/8 aspm=1/1/a0002 ctl=sess:1/conn:1/disc:0 dma_fail=0`；`WIFI_SCAN_NOW bss=20` | **PASS** |
| **动态 ROM 持久化** | `DATA st=2 hdr=0 gpt=0/0 lba=38bc3ba | pres=897558 ld=41274 wr=37915 sy=3168 er=0` | **PASS** |
| **全栈零回归** | `crashes=0`、`FPS cur=59.5 pk=60.8`、`flips=447 dir=447 cpy=0`、`VB irq=482 sp=0 flt=0`、`MEM max=9214MB`、`PSCI mode=2 att=107 pd=106 err=0`、`ADSP bat=100% -355mA`（BC 1.2 CDP 净充）、`APPS staged=5/0` | **PASS** |
| **Stage 3 冷启基线打点** | `T_COM3 = 26.91s`、`T_FLIPS2 = 66.20s`、`T_LOCK = 88.72s`、`UFS total verify=3825ms read=61372ms reqs=213510` | **已记录** |

## 4. `NUWA_V1_NODUR` 退出评估结论

- 当前 `NUWA_V1_NODUR` 在 `RetainedPersist.inc` 中使用同步写后无缓存 flush（仅在关机/checkpoint 落盘）以避开 UFS FUA/Cache Flush 对启动与前台 UI 的延迟抖动，实测多轮双启持久化 `er=0` 零损坏。
- **评估结论**：本轮**保持 `NUWA_V1_NODUR` 稳定写路径不动**；退出条件为 Stage 3 多槽中断 UFS（`slots >= 4 + GIC SPI IRQ`）稳定落地后，再在独立实验分支验证周期性异步 `SYNCHRONIZE_CACHE(10)` 的延迟与掉电一致性。

## 5. 后续可深化说明

- `bluetooth_a`/`bluetooth_b` 分区在小米 13 Pro 上为 512 B 扇区 FAT16，后续接入完整 `bluetoothd` 传输层时可为 `NuwaModemFat` 补充 512 B 扇区读路径以加载 `hmtbtfw20.tlv` / `hmtnv20.*` 补丁固件。
- 实耳听语音备忘录录音、实手感受马达震感记入《人工验收总清单》。
