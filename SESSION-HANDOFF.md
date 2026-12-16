# nuwa 会话交接与阶段进度 — 2026-12-16

- **设备**：`<nuwa-serial>`（Xiaomi 13 Pro / `nuwa` / SM8550，iOS 16.7.16 `20H392`，XNU `8796.141.3`，`slot a`）。**强制刷机/重启规则**：每次 `fastboot -s <nuwa-serial> reboot` 前必须先执行 `fastboot -s <nuwa-serial> set_active a`（防止 `slot-retry-count:a` 归零触发 `slot-unbootable:a`；已同步至 `scripts/nuwa-boot-payload-flash.py`）。
- **最新实机里程碑（`main`）**：
  - `3089fc1`（`107612c7…`）：Adreno 740 硬件 Metal 锁屏与桌面实机通过（`z=0/0`、`rbbm=1`、`flt=0`）。
  - `2d99b76`（`4D339BE9…`）：SM8550 3+4+1+L3 EPSS 逐核动态 DVFS + 开机 Boost + Adreno 740 GMU HFI DCVS 实机通过。
  - `3e2c06a`（`2E21EC39…` / `993B530E…`）：**全自动 USB 调试闭环实机打通**（`COM3` 免驱双向日志 + `reboot-fastboot` 零触碰直达 `<nuwa-serial> fastboot`），默认切换 `diag_banner: false` + `diag_sb: false`。
  - `be5f500`（`71F3553C…`）：**DPU 9.2 硬件零拷贝直出实机通过**（`flips=1246 dir=1246 cpy=0`）、**面板 120Hz DCS 切换通过**（`hz120=0`）、OLED 凹曲线背光 LUT、边缘手势 `kEdgeY=180px`。
  - `20b2b85`（`EAD799D7…`）：`mobileactivationd sig5` 清零、`mediaserverd sig11` 修复、`vy=0` 遥测。
  - `c911cf0` / `3d4d9be` / `dfeebb9`：**ADSP 真实电量与温度全通 + `t=7s` 欠压复位根治 + `mediaserverd` 0 崩溃**（`ADSP st=5 bat=6% 3350mV 1417mA 29.6C ... n=31`，`IOSleep(6000)` 错峰 + SMEM 预清零，`CMCapture` 绕过后 `t=114s crashes=0`）。
  - `fdd6b89` / `7658099` / `723387f`：**零菜单自动持久化（`timeout=1`）+ `NuwaUsbDebug` `stopEp0()` 拔插/软重连修复 + 独立 `package/NuwaBootPrefs.c`**（一次性清理壁纸黑缓存 + 写入 `com.apple.purplebuddy.plist` 跳过引导）。
  - `ef88000` / `80ed778` / `fea0f99` / `5c62308` / `d4f7ef1`（`19555E23…`）：**峰值帧率翻倍至 `86.5 FPS`（`w8` 腰斩至 5.1%）**、`madgate_fixup` 移除、**SM8550 `tsens-v2` 测温 + 主动迟滞温控护栏实机通过**（CPU 从 `86.4°C` 稳压至 `54.2°C`，`cap=100%/L8`）。
  - `1d3e644`（`D686F47B…`）：**满血 120Hz 实机突破（`pk=119.7 FPS`、`avg=65.0 FPS`、`w8=0/3781`、`t=307s crashes=0`）** — AMP 2-cluster 大小核调度 + `adt.py` 8 核 `cluster-type` 构建后硬断言、`DEVELOPMENT` 热点裁剪、`NuwaAudio.driver` 第四路 `bindfs` 挂载实机通过（`au=5/0`）、平滑 PI 温控（稳态 `44.7°C`）、默认开启 36 KiB 预映射零分配 `nuwa-panic-fastboot`、WCN7850 8 路投票时钟、`NuwaSpeaker` `ldob15` 上电 + I2C 总线扫描、`timeout=3`、酷态科 10 号实测 9–13W。`display-scale=2` 已实测否决并撤回 `3`。
  - **2026-12-16 晚（`b8012b06…` / `fb7f7233…` / `e38bbbdd…`，Scheme B 复核 PASS，18/18 单测通过）**：**`udid-version = 2` 根治 `data_reset` 后 20 分钟 `lsd` 建库卡死（缩至 ~25s 直进锁屏，0 崩溃）** — 反汇编 20H392 dyld cache 定位 `UniqueDeviceIDData` 缺 `/product/udid-version` 退化查 `WifiAddressData` → `IONetworkController` 每 App 硬等 5s，补 `board.toml` `udid-version = 2` 即彻底消除；落地 `uiReady` 防欠压门控（CPU `!uiReady` 78% 封顶、ADSP/Speaker 门控在 `uiReady` 后错峰、背光 `!uiReady` 压 320 DBV 并在 `uiReady` 后平滑恢复 `backboardd` 记忆亮度 `bl=350/91` + 凸曲线 `u^2.0` OLED LUT）；`NuwaAdsp.cpp` 补 `PAS` 后 1.5s 稳态等待（待充电后复测 `ADSP st=5` 与凸曲线手感）；`scripts/nuwa-boot-payload-flash.py` 强制 `set_active a` 后再 `reboot`。

## 接入/适配清单进度

| 项目 | 状态 | 当前说明 / 证据 |
|---|---|---|
| 智能调频（含开机 Boost） | **已实机通过** | `NuwaCpuFreq.cpp` + `NuwaGpuProbe.cpp`，`4D339BE9…` 实机验证。 |
| 轻量温控护栏（`tsens-v2`） | **已实机通过** | `5c62308` + `d4f7ef1`：只读 `tsens0/1/2` `TM` 窗口 + `80°C/88°C/95°C` 迟滞限频联动 CPU/GPU，`19555E23…` 实测 `THERM cpu=54.2C gpu=47.9C ddr=48.5C cap=100%/L8`。 |
| 全自动调试（USB + `reboot-fastboot`） | **已实机通过** | `3e2c06a` + `fdd6b89`：`stopEp0()` + `DCTL.RunStop` 自动软重连 + `DPU/FENCE/THERM` 遥测。 |
| 撤掉 Banner + 编译宏控制埋点/Hook | **已实机通过** | `3e2c06a`：`NUWA_DIAG_BANNER=0` + `NUWA_DIAG_HOOKS=0`。 |
| DPU 零拷贝 | **已实机通过** | `be5f500`：`1514/1514` 帧 100% 硬件直出（`cpy=0 map=3/0`）。 |
| 120Hz / 120fps | **峰值已达 `86.5 FPS`，待补 avg/1% low 与 P0 收尾** | `ef88000`（`ringIdle 50µs`）将峰值从 `47.7` 提至 `86.5 FPS`、`w8` 降至 5.1%；待补 `avg`/`low1` 统计、裁剪 `DEVELOPMENT` 调度/UPL 调试热点（+ 待用户目视验收 `display-scale=2` 底部黑带）。 |
| 零菜单自动持久化 | **已实机通过** | `fdd6b89`：`timeout=1` 单默认项，`RetainedPersist.inc` + `NativeRamBlock.cpp` 自动区分新建/续用，18/18 单测通过。 |
| 真实电量与温度 | **已实机通过** | `c911cf0` + `3d4d9be` + `dfeebb9`：实测 `ADSP st=5 bat=6% 3350mV 29.6C`，`IOSleep(6000)` 错峰消除 `t=7s` 低电复位。 |
| 快充 | **ADSP `pmic_glink` 已活，待插 PD 头实测** | 待用户值守时外接 PD/QC 墙插实测 18–33W 功率。 |
| 壁纸 | **待用户目视验收** | `wp=5/0` + `NuwaBootPrefs.c` 清理旧 `.cpbitmap` 黑缓存 + `com.apple.purplebuddy.plist` 跳过引导已刷入 `19555E23…`。 |
| 音量键 UI HUD | **`au=5/0` 已挂载，音量条已亮，待补 `PropertiesChanged` 回调** | 控制中心音量条已不再灰显；查明 `NuwaAudioDriver.c` `drvInitialize` 未保存 `inHost`、`drvSetData` 未回调 `PropertiesChanged`，待在 macOS VM 重编 `NuwaAudio.driver` 并刷新 overlay/trustcache。 |
| 外放（双 CS35L41） | **Stage 1 骨架已入库（`7c49c22`）** | `QUPv3_2 SE0` `fw=303`、`pin=3` 已确认，排除 `fn=2`（`ibi_i3c`）；待查 `fn=1` `ios=0` 读出 `0x00035A40` 后接 ADSP AudioReach GPR。 |
| Wi-Fi（WCN7850 `17cb:1107`） | **Stage 1 骨架已入库（`7c49c22`，默认关闭）** | 8 路 RPMh VRM + 111 项 QMP v6.5 PHY 已写完；待补全 `gcc-sm8550.c` PCIe0/NoC 投票时钟后开启 `nuwa-wifi=1` 枚举 `17cb:1107` 并接 `Ath12kWifi`。 |
| 图标 | **待抓 `iconservicesagent` 收尾** | `CoreUI` `09,375dc00` 已移除；待放开 `nuwa-lite` 观察。 |
| `text-fixup` 收敛为 plist | **已移除 `CoreUI` + `madgate_fixup`** | `80ed778` 移除 2 条 `madgate_fixup`（`crashes=0`）；独立 `package/NuwaBootPrefs.c` 已承接启动期 plist。 |
| 厂商级调频 + AMP 大小核 + `DEVELOPMENT` 热点裁剪 | **排期靠后（已审计）** | `MAX_CPU_CLUSTERS=2` + `__ARM_AMP__` + `DEVELOPMENT` 调试热点裁剪将在一次 XNU 重编中打包落地；完整 OEM DVFS/IFPC 排在功能收齐后。 |
| 桌面图标只有底板（双层修复） | **方案已锁定，待当前包验收后做** | 1) `profiles/nuwa/payload.py:77` 改为 `"nuwa-lite=1" if variant.get("gpu") else "nuwa-lite=2"`（不再禁用 `iconservicesagent`）；2) `nuwa_watchdog_policy.c:190-192` 将 `systemgroup.com.apple.lsd.iconscache/Library/Caches` 从 `0:0 0755` 放开为 `0777`（`iconservicesagent` 以 `_iconservices` 运行防 `EACCES`），并在 `NuwaBootPrefs.c` 补一次性旧 `com.apple.IconsCache` 清理。 |
| 熄屏加速充电（亮/熄屏温控联动） | **排在图标修复之后** | 监听 `bl == 0`（熄屏）压低 CPU/GPU 上限降底噪，并结合 `pmic_glink` 区分亮/熄屏 `BATT_CHG_CTRL_LIM` 温控档位（亮屏保守、熄屏放宽、45°C 红线兜底）。 |
| 麦克风（Microphone） | **待启动** | SM8550 ADSP / AudioHAL 录音通路与 `NuwaAudio.driver` 输入设备接入。 |
| 前置摄像头（Front Camera） | **待启动** | SM8550 CCI / CSIPHY / CAMSS 前摄传感器探测与 `mediaserverd` / `CMCapture` 通路接入。 |
| 后置摄像头（Rear Camera） | **待启动** | SM8550 CCI / CSIPHY / CAMSS 后摄主摄/副摄传感器探测与 `mediaserverd` / `CMCapture` 通路接入。 |
| 基带与蜂窝网络（Baseband / Cellular） | **待启动** | SM8550 MPSS / QMI / QRTR / IPA 基带适配，目标打通**短信、通话、双卡与 4G/5G 上网**（`CommCenter` 接入）。 |
| 同步上游代码并验证功能等价 | **最终验收目标** | 所有清单项完成后同步上游 `UniXNU`（含 `NativeLatchSchedule.h` 等）并做全项功能等价验收。 |

## 官方固件参考源（只读核查记录）

- **HyperOS 4 正式版完整包（2026-12-16 核查）**：`D:\AndroidPhoneStuff\nuwa-ota_full-OS4.0.2.0.XMBCNXM-user-17.0-181df98945`
  - **版本信息**：`Xiaomi/nuwa/nuwa:17/CP2A.260605.016/OS4.0.2.0.XMBCNXM`（Android 17 正式版，安全补丁 `2026-11-01`）；对比 `OS4.0.0.44.WMBCNXM`（Beta），共 37 个分区中有 27 个底层固件分区哈希变化（仅 `multiimgqti` 一致）。
  - **ADSP / Modem / DSP**：
    - `modem.img`（`374,517,760 B` → `376,664,064 B`）：562 个文件更新（含大量 `adsp.b*` 段）+ 新增 19 个海外运营商 `mcfg_sw.mbn`。
    - `dsp.img`（`67,108,864 B`）：79 个文件中 2 个更新（`adsp/aac_enc_etsi_module.so.1`、`adsp/sns_tppe.so`）。
    - **强约束**：`NuwaAdsp.cpp` 运行时从手机 UFS `modem_a` 分区读取并由 TZ 验签，**严禁单独 `fastboot flash modem` 混刷**；仅当 Android 侧整包 OTA 升级到 `OS4.0.2.0` 同步更新 `tz`/`hyp`/`modem` 后，再同步更新 `.cache/firmware/nuwa-ota/`。
  - **GPU 微码**：`vendor/firmware/a740_sqe.fw` 更新（`75,380 B` `6d3804665433…` → `76,724 B` `96fee336424b…`），`gmu_gen70200.bin`（`66,844 B`，`1a2a419c3904…`）完全一致；暂不替换现有已校验缓存，留作后续 GPU/SQE 排查备选。
  - **后续外设适配参考源**：`bluetooth.img`（`1,257,472 B`，WCN7850 蓝牙固件已更新）、`dtbo.img`（`16 MB`）、`vendor.img`（`760 MB`）、`odm.img`（`1.48 GB`）可作为后续排查双 CS35L41 外放（`ios=7 ack=0/00`）、WCN7850 Wi-Fi/BT、麦克风与相机 CCI 的最新原厂设备树与 `/vendor/etc`、`/vendor/firmware` 只读参考源。
