# nuwa (SM8550) iOS 18.6.2 (`22G100`) 摄像头 Phase 3 验收记录与待办

- **设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740，`<nuwa-serial>`，`slot b`，`COM3`）
- **目标系统**：`iPhone14,3` / `D64AP` / iOS 18.6.2 (`22G100`)，分支 `feat/ios-18.6.2-22g100`
- **日期**：2026-12-26
- **相关提交**：
  - 阶段性里程碑：`875f64e`（`feat(nuwa): Phase 3 Front OV32C live preview, Ping-Pong DMA, and dynamic YCbCr refresh`）
  - 最后一轮 Carbon 审计修复（`fix4`）：`9eaa56e`（`feat(nuwa): Camera fix4 (10-bit RAW10, NEON YCbCr, AVFCapture shutter capture)`）
- **最终验收镜像**：`.cache/vendor_boot_ios18_cam_p3_fix4.img`（`96M`，`100663296 B`，SHA-256 `d2217daa438993221a232c46d77021bec8dbe001123de3ca9835061cbd27599a`，零固件/二进制入 Git）
- **构建产物摘要**（仅存 `.cache/`）：
  - `gpuaddon.bin`：`39` entries，`23642672 B`，SHA-256 `c2350c77d8dbbd85ec98c6e5333e9f2db98d83d65b56078f2b22d16af5d1e1fb`（完整保留 `air-cache.nmpack` `28424232 B` 与 `libNuwaLocationdShim.dylib`）
  - `owner-trust.bundle`：`20` modules，`82020 B`，SHA-256 `9f3178a8081e3ae0a5883ec1994c605baa000610c98f88fed744579bd8c81ac5`
  - `NativeAdrenoMetal`（NEON + `dispatch_apply(4)`）：`CDHash=9104e7d124c50b52cd71d2c37742072b955ade07`
  - `H16ISP.mediacapture`（10-bit RAW10）：`243632 B`，`CDHash=e9dc4d262b7a24abfbbe911306d66ec8b1d98a37`

---

## 一、实机验收结果（`fix4` 单轮收口）

### 1. 已验证通过项
| 项目 | 实机证据 | 状态 |
| --- | --- | --- |
| 前摄 `OV32C` 实景实时预览 | `CAM live s=1 done=105..542`、`FRONT510 rd=1 st=1 exp=a20 gain=c00 vts=a36`；画面方向正立、色彩自然无偏绿、无竖向 DMA 撕裂带、无固定几帧回放循环（`snap_cam_fix4_front1.png` / `snap_cam_fix4_front2.png` 手部动作连续变化） | **PASS** |
| 前摄暗光画质改善（10-bit RAW10 + 模拟增益收敛） | 相比 `fix3c` 明显减少雪花噪点与块状伪影（10-bit 解包 + `bl=64` 软 coring + 非过曝 WB + 移除 `Gb-Gr` 棋盘格噪声 + `maxGain 0x1f00 → 0x0c00`） | **PASS（暗光仍有提升空间，见待办）** |
| **前后摄快门拍照并保存至 `Photos.app`** | `board.toml` 注入 `dyld_shared_cache_arm64e.11,260eb14,8516fd97,20008052`（跳过 `_po_photoSettingsAreValid` 并保持 `[sp,#0x70]=NULL`）；实机 `hal_trace code=27 arg=0x0`、`code=28 arg=0xfc00bd0`（**`4032×3024`** 全分辨率前后各落盘 1 张）；`APFS_INVALID_CLASS_COUNT=0`；在 `Photos.app` 直接打开可见 `今天 03:54` 后摄蓝图与 **`今天 03:55` 前摄实拍照片**（`snap_cam_fix4_rear_photo.png` / `snap_cam_fix4_front_photo.png`） | **PASS** |
| 零崩溃与全栈零回归 | `COM3_UP=14.8s`、`ADDN files=39 wr=2 same=37 fail=0`、`crashes=0 failed=0 total=0`、`SPK amps=3 pll=3 err=0`、`halo=1/10101/0/0`、`AUDIO st=60 rc=0`、`WIFI st=17 sta=6`、`BT st=2`、`HAPTICS st=3`、`VPU st=6 state=2`、`IOKIT busy=0`、`THERM cpu=68.3C`（退出后） | **PASS** |

### 2. 主机单测与工作区卫生
- `test_cam_fill_core.sh`：`NUWA_CAM_ALL_HOST_TEST PASS`
- `run_all_tests.sh`：5/5 套全 `PASS`（`NuwaEdgeFilterTests`, `test_nuwa_sensors_host`, `ThermalPolicy + NuwaCpuFreqPolicy`, `NuwaAudioPolicy`, `WifiScanPolicy`）
- `bk check inputs --deny-history`：本地输入无异常（仅外部只读 `../../UniXNU-upstream/out/.../mach.release.bcm2837.unstripped.noctf` 路径提示）
- 仓库内零闭源固件/二进制/凭证，零新增 `-Wno-*`。

---

## 二、遗留待办（`TODO` — 按用户指令收尾后统一记入待办）

1. **取景框居中缩框约 60%**：即使移除 `GeometricDistortionCorrectedRects` 的 `cfgW/cfgH` 覆盖并添加 `GeometricDistortionCorrectionStrength=@1.0`，在 `MinScaleFactor=@0.35` 下前后摄取景框仍保持居中约 60%（`snap_cam_fix4_rear.png` / `snap_cam_fix4_front1.png`），待后续继续定位 `CMCapture` `baseZoomFactorAfterGDC` 或 `VideoScaleFactor` 来源（已知 `MinScaleFactor=@1.0` 时 `snap_cam_fix2b_rear.png` 曾满宽）。
2. **前摄预览帧率与暗光清晰度进一步调优**：当前 `code=20`（`drop20=1`）仍会在高负载时触发，且极暗环境下 `exp=a20 gain=c00`（`avg=17..20, max=35..42`）亮度与锐度仍有提升空间（可评估前摄硬件 digital gain `0x350a..0x350c`、进一步降低 `BWPixelTransferNode` 开销或接入 GPU 去马赛克/降噪）。
3. **Phase 4 后置主摄 `IMX989`（及超广角/长焦 `S5KJN1`）实流点亮与切换**：当前后置（`sensorId=0`）返回 `-4` 并走纯蓝测试帧；后续需从 `payload.bin` 提取 `nuwa` 原厂 `IMX989` 寄存器序列并确认 C-PHY/D-PHY 模式后接入 `CSIPHY2`。
4. **临时诊断日志清理**：`NuwaCameraService.cpp` 与 `NuwaIspCapture.m` 中仍保留 `hb` / `selector 99` / `nuwa_hal_trace` 诊断代码，后续收口时可精简为常驻 `CAM live` 遥测。
