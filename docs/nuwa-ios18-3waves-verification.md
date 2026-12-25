# nuwa iOS 18.6.2 (22G100) 三波次验收报告：日用精修 / ADSP `q190=0` 审计 / SM8550 摄像头规划

- **设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740，`<nuwa-serial>`，`slot b`，`COM3`）
- **目标**：`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`（`xnu-11417.140.69`）
- **分支**：`UniXNU-nuwa` `feat/ios-18.6.2-22g100`
- **日期**：2026-12-25

---

## 一、提交清单

| 波次 | 提交 | 摘要 |
| --- | --- | --- |
| Wave 1.1 | `171c59d` | 新增 `package/NuwaAudioPolicy.h`（`30 s` 保活 + 尾部防裁切 + 额外 `-1.64 dB` 峰值余量合计 `-7.66 dB` + 跳过冗余 `HALO_MBOX` 重置），接入 `AudioProbe.cpp` 与 `NuwaCs35Halo.c` |
| Wave 1.2 | `c96f750` | 扩展 `package/WifiScanPolicy.h`（`SHENG_WIFI_RESCAN_MS` `20s→30s`、`SHENG_WIFI_DATA_QUIET_MS=5s`、`sheng_wifi_scan_on_air_ex`）与 `WifiNet.cpp`（活跃数据 RX/TX `>=128 B` 抑制离信道扫描） |
| Wave 1.4 | `3adb390` | 对齐 `profiles/nuwa-ios18/os-profile/profile.toml` `display-corner-radius` 为 `2a00000001000000`（`42 pt`），与 `board.toml` 及实际生成 `kernel.macho.adt` 完全一致 |
| Wave 1.1–3 收口 | 本次提交 | 注册 `package/NuwaAudioPolicy.h` 至 `profiles/nuwa-ios18/profile.json`、沉淀 Wave 2 `q190=0` 审计止损证据、输出 Wave 3 摄像头分阶段实施方案文档与本验收报告 |

---

## 二、波次 1：日用体验 4 项精修实机结果

### 1.1 外放音频收口（`.cache/vendor_boot_ios18_w1_1_audio.img`，`33fefbc6…7ee0c`）
- **根因**：`startOutput()` 未同步 `ioa2OutEpoch`；`serve()` 在 `pendingFrames > 0` 时可能触发 `stopOutput()` 掉电；`cs35_halo_resume()` 每次无条件重写 `HALO_MBOX = 0x0b000001u` 重置 CSPL 包络导致起音先小后大。
- **实机连续 3 次锁屏/唤醒验证**：
  ```
  LOCK_1: SPK amps=3 pll=3 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0 | AUDIO st=60 rc=0 tx=409 rx=405 amps=3/3/0 mic=1 ioa2=1/1 vol=100 pk=378
  LOCK_2: SPK amps=3 pll=3 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0 | AUDIO st=60 rc=0 tx=1286 rx=1282 amps=3/3/0 mic=1 ioa2=1/2 vol=100 pk=438
  LOCK_3: SPK amps=3 pll=3 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0 | AUDIO st=60 rc=0 tx=2165 rx=2161 amps=3/3/0 mic=1 ioa2=1/3 vol=100 pk=444
  ```
- **结论**：3/3 连续锁屏音全部命中递增、零丢音、零错误，`pk` 收敛至 `378–444`（柔和峰值保护），`UFS rv=840/3287 (3.91 槽/批)`、`crashes=0`。

### 1.2 Wi-Fi 稳态与延迟（`.cache/vendor_boot_ios18_w1_2_wifi.img`，`777fc801…544fe`）
- **实机遥测**：`WIFI st=17 mhi=21 pwr=1 sta=6 err=0`（全程零断联、零周期重关联）。
- **连续 20× Ping `192.168.1.5`**：**`Sent = 20, Received = 20, Lost = 0 (0% loss)`**，**`min=3ms, avg=3ms, max=8ms`**。

### 1.3 续航 / 休眠 / VPU30 零拷贝核查
- **VPU30 零拷贝**：确认 `package/video/QcomIris/kernel/VtHost.cpp:728-731` 默认 `vt-direct=1`（无需额外 `BOOT_ARGS`）。
- **亮屏静置（20 s）**：`PSCI mode=1 att=17 pd=17 err=0`、`THERM cpu=73.4°C gpu=51.4°C ddr=52.1°C`、`BAT usb=1/4898mV pct=49% mv=3849 ma=-2034`。
- **熄屏待机（20 s）**：**`PSCI mode=2 att=16619 pd=16591 err=0`**、**`THERM cpu=45.5°C (-27.9°C) gpu=42.4°C ddr=42.6°C`**、**`BAT usb=1/4939mV pct=49% mv=3890 ma=-239`**。

### 1.4 过渡动画圆角半径（`display-corner-radius`）
- 字节级核验生成产物 `kernel.w11.macho.adt` 确认实际生效值已是 **`2a00000001000000`**（`42 pt`，小米 13 Pro `140px@1440px ≈ 41.6 pt@1284px`）。
- 已同步对齐 `profiles/nuwa-ios18/os-profile/profile.toml:95`（原为 `a000000003000000` / `53.33 pt`），消除配置文件歧义。
- 实机截屏验证桌面壁纸渐变平滑、零黑斑、零闪烁。

---

## 三、波次 2：ADSP 传感器 `q190=0` 审计与止损
详见 [nuwa-ios18-sensors-fastrpc-progress.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-ios18-sensors-fastrpc-progress.md)：
- 代码审计 `UniXNU-sm8550-common/kits/Sm8550Platform/ipc/QcomQrtr.c` 确认已完整实现 `QCOM_QRTR_RESUME_TX`（`7`）与 `QCOM_QRTR_NEW_SERVER`（`4`）。
- 实机遥测：
  - `ADSP st=13 err=0 smp=0x6 items=0x30c qmp=0x1704 msg=4963/4860 ch=0x400f`
  - `QRTR st=3 rx=19 tx=11 lr=7 la=7 bad=0 un=0`
  - `SENS st=3 err=0 pers=1/325 wr=0 rpc=1718/1714 q190=0 ov=2 chip=lsm6dso_0,ak0991x_0_platform,bmp5_0_platform,bmp5_0,tcs3720`
- 按止损原则完整保留 `ADSP st=13 err=0` 与 `AUDIO st=60 rc=0` 稳态基线，未对 ADSP/FastRPC 主链做冒险改动。

---

## 四、波次 3：SM8550 摄像头离线对齐与分阶段方案
详见 [nuwa-ios18-camera-bringup-plan.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-ios18-camera-bringup-plan.md)：
- 完成 `pubglite55-UniXNU-nuwa/camera/`（`BSD-2-Clause-Patent`）与 `Kerfand-UniXNU-fuxi/package/FuxiCamSensorProbe.cpp`（`BSD-2-Clause-Patent` / `scyx2611/fuxi-ios` `MIT`）许可归属与硬件差异对照。
- 因本地仓库尚未包含 `nuwa` 原厂实机 `dtbo` 中的摄像头 PMIC 电压表，严格禁止猜测电压上电或照搬 `fuxi` 引脚；保持 `com.apple.cameracaptured` 默认禁用、零默认 `BOOT_ARGS` 改动、零闭源固件入 Git。

---

## 五、收口验证与设备状态
- **5 组主机单测全 `PASS`**（`-O2 -Wall -Wextra -Werror`）：`NuwaEdgeFilterTests`、`test_nuwa_sensors_host`、`ThermalPolicy + NuwaCpuFreqPolicy`、`NuwaAudioPolicy`、`WifiScanPolicy`。
- **`bk check inputs --deny-history`**：全部本地输入 `OK`（仅存既有 `profile.json` 历史占位路径 `fileset-reference`）。
- **子模块卫生**：`drivers/Ath12kWifi` 与 `drivers/QcomDwc3` 保持 100% 干净零修改。
- **设备状态**：`<nuwa-serial>` 末次 `BAT` 遥测为净放电（`usb=1/4904mV pct=48% mv=3864 ma=-1124`），按新收尾规则自动安全停在 **`fastboot`**（`slot b`）。
