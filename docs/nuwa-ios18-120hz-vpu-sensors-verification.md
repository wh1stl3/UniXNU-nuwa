# nuwa (SM8550) iOS 18.6.2 (`22G100` / `D64AP` / `iPhone14,3`) 真 120 Hz + `QcomIris` VPU30 + ADSP 传感器诊断实机验收记录

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`（`UniXNU-nuwa`）  
测试机：`<nuwa-serial>`（`slot b`，12 GB RAM / 256 GB ROM）。**未触碰 `<enuma-serial>` 或 `slot a`。**

---

## 交付镜像锚点
- 镜像：`.cache/vendor_boot_ios18_g123.img`（`100663296 B`，`ramdisk 36150568 B`，原厂 `vendor_boot_b` 头字节级复现通过）
- SHA-256：**`ed48cf449d0665b245b8e8deef78ff846d167ce54ef77a29760c818b4b33575f`**
- 硬约束核验：`BOOT_ARGS < 608 B`、`size_mib = 185`、零新增 `-Wno-*`、`prelink 0 unresolved / 0 stubbed`、未改 UEFI menu timeout、未写入物理 UFS `persist`/`modem*`、零固件/凭证入 Git。

---

## 三大目标实机结果

### 目标 1：真 120 Hz（开机自动生效，线性直扫 `dpu-ubwc=0`）— **通过**
- **根因**：
  1. `AppleARMBacklight.cpp` 最低亮度 `kPanelMinLevel = 200 < 328`（三星 E6 80-nit 1920 Hz PWM 门限），开机后 `CoreBrightness` 下发低亮度导致面板内部 TE 从 `8237 µs` 掉回 `16505 µs`（60.5 Hz）；
  2. `NuwaPanelProbe.cpp` `mdpBoostThread` 升频 `MDP_CLK`（`325 → 390 MHz`）后未重下发 `nuwa_panel_set_mode(120u)`。
- **修复**：
  - `package/AppleARMBacklight.cpp`：`kPanelMinLevel` 由 `200` 抬至 `336`（同步调整 LUT 前 4 档为 `336, 350, 380, 410`）；
  - `package/NuwaPanelProbe.cpp`：`mdpBoostThread` 在等待 VPU 投票 MMCX NOMINAL 并把 `MDP_CLK` 升至 `390 MHz` 后自动调用 `nuwa_panel_set_mode(120u)`。
- **实机证据（无任何手动 `COM3` 命令，开机即得）**：
  - `PANEL mode=120 peak=120Hz sw=1 te_live=8251us te_init=16494->8237us vsync=00180064->00180032 vreg=00180032 dbv=336/328 rc=3`
  - `TE wr=8250/6783us rd=8249us`、`CLK mdp=390MHz`
  - 连续解锁滑动实测：**`DISP fps=111.4 dir_fps=111.4 pk=111.4/111.4 flips=978 SWP2 calls=980 ok=980 rej=0 cpy=0 VB en=1 irq=1044 sp=0 flt=0`**。

### 目标 3：`QcomIris` VPU30 视频硬解（VideoToolbox Paravirt）— **通过**
- **改动**：
  - `scripts/build-nuwa-legacy-display-27.py`：对 `BUILD in ('22G100', '24A446')` 启用仓内 `package/video/QcomIris` + `Sm8550VideoCc` + `Sm8550AppsSmmu` + `NuwaVideoProbe` + `NuwaVideoToolboxProbe` + `IrisMedia` + `VtHost` + `VtParavirt`；
  - `package/NuwaStage1Stubs.cpp`：用 `#ifndef NUWA_VIDEO` 保护 `nuwa_video_diag_dump` / `nuwa_video_status_row`；
  - `package/video/NuwaVideoProbe.cpp`：将 `vpuInitThread` 启动等待门限由 `native_legacy_swapstat[11] < 4u` 放宽为 `< 1u`，开机自动初始化；
  - `vpu30_4v.mbn` 由本地缓存 `.cache/firmware/qcom/sm8550/sheng/vpu30_4v.mbn` 打入 `.cache/ios18-runtime/gpuaddon.bin`（`count=13`, `4.78 MiB`，运行时落盘 `/private/var/ngpu/firmware/qcom/sm8550/sheng/vpu30_4v.mbn`，绝不入 Git）。
- **实机证据**：
  - **`VPU st=6 state=2 err=0 fw=0 rpmh=7 cc=0 irq=2 rec=0 | VTPV st=2/1 op=0 msg=0 ref=0 sess=0 in=0 out=0 dir=0/0 e=0(0:0) d=0`**
  - `fw=0`（VPU30 固件加载 + PAS 9 鉴权通过）、`state=2`（HFI READY）、`irq=2`（SPI 174 中断正常）、`VTPV st=2/1`（VideoToolbox Paravirt 服务已发布）、`vt_host_errors=0`、`crashes=0`。

### 目标 2：ADSP 传感器 QRTR `0x190`（3 轮止损，保留精确诊断证据）
- **新增诊断**：`NuwaSensorProbe.cpp` 导出常驻 `FRPC_TRACE` 至 `COM3 adsp`（`NuwaUsbDebug.cpp`）。
- **实机诊断结论**：
  - 第 1 轮 `FRPC_TRACE` 抓到 `rx(11:-1/0) rx(22:-2147482610/0) open=0/0`，定位 `INIT_ATTACH_SNS`（1 inbuf）的 `invoke_buf`/`phy_page` 偏移错误（误用 `64/96` 而非 `16/24`）；
  - 第 2 轮修正 `INIT_ATTACH_SNS` 偏移为 `16/24` 后，`OPEN(adsp_default_listener)` 成功返回 **`open=b2981f00/0`**（`rx(72:0/0)`），但随后的 `LISTENER_NEXT2` 返回 `rx(52:-1/0)` 导致 ADSP 侧 `sns_registry` 崩溃（`crash: err_qdi.c:1211:EF:sensor_process:0x4:sns_registry:0x6b:sns_registry_sensor.c:32`），并连带影响 ADSP 上的 `UCSI`/`BAT`/`AUDIO`；
  - 第 3 轮按止损策略回退 `INIT_ATTACH_SNS` 偏移（保留 `FRPC_TRACE`），确认 ADSP 恢复 100% 稳定（`ADSP st=13 err=0`，`SENS st=3 err=0 pers=1/325`），不阻塞目标 1 与目标 3 交付；后续单开一轮对齐 `LISTENER_NEXT2` 的 `invoke_buf`/`phy_page` 布局即可闭环 `q190=1`。

---

## 全栈零回归与主机单测
- **主机单测**：`tests/test_nuwa_panel_120hz.cpp` **5/5 PASS**；`package/sensors/tests/test_nuwa_sensors_host.c` **PASS**。
- **`bk check inputs --deny-history`**：仅报出 1 项既有 `profile.json` 外部历史路径（`fileset-reference/mach.release.bcm2837.unstripped.noctf`），其余全部输入 `OK`。
- **实机零回归**：`crashes=0 failed=6 total=215`、`ADDN files=13 wr=0 same=13 fail=0 err=0`、`AUDIO st=60 rc=0 ioa2=1/0`、`SPK amps=3 pll=0 err=0`、`MIC_TEST rc=0 frames=95664 nz=93898 peak=270`、`UCSI st=9 ready=1 pd=5 chg=2 err=0`、`PSCI mode=2 att=77 pd=77 err=0`、`THERM 62.0/48.7/49.3°C`、`MEM max=9198MB`、`DATA st=2 gib=210 er=0`、`WIFI st=17`、`BT st=3`、`HAPTICS st=3`、`FLASH st=2`、`IOKIT busy=0 (quiet)`。
- **设备状态**：测完按 `BAT ma=-618 < 0` 策略自动执行 `COM3 reboot-fastboot`，`<nuwa-serial>` 当前安全停在 `fastboot`（`100% / 4413 mV`）。
