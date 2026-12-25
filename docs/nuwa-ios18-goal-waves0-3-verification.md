# nuwa iOS 18.6.2 (22G100) 波次 0–3 全量验收报告

- **目标设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740），`<nuwa-serial>`，`slot b`，`COM3`
- **目标系统**：`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`
- **活动分支**：`feat/ios-18.6.2-22g100`
- **最终纯净镜像**：`.cache/vendor_boot_ios18_final.img`（`96.00 MiB`，SHA-256 `c1c81e4a696f3d82100c08dae6d585790c1b7b297c4adaec273c9872d0bae2ac`）
- **根文件系统 Overlay 总装**：`scripts/assemble_rootfs_overlay.py` + `profiles/nuwa-ios18/overlay-manifest.json`（`39 entries`，`12` Mach-O 4 KiB CDHash，`air-cache.nmpack` `28424232 B`）

---

## 波次 0：BC1.2 全场景净补电（commit `85e2d85`）

- **根因定位**：`nuwa OS4.0.2.0` ADSP 固件的 `XM_PROP` 枚举相对 `LineageOS/android_kernel_xiaomi_sm8550` 整体偏移 `+1`（`0x5F` = `FAKE_TEMP`，`0x61` = `TYPEC_MODE`，真正的 `XM_PROP_MTBF_CURRENT` 为 **`0x62`**）。
- **关键改动**：
  - `package/ShengBattmgr.h`：`SHENG_BATTMGR_XM_MTBF_CURRENT = 0x62u`
  - `package/ShengBattmgr.c`：`sdp_limit_ua = 900000`，`sheng_battmgr_mtbf_eligible()` 放行 `port==1 || port==0 || (port==3 && icl < 1000000)`，VBUS 下限 `4500000` (4.50 V)，15 s 节流防狂写。
  - `package/ShengBattery.cpp`：保留 `icl=%d/%dmA` 遥测。
- **主机单测**：`TEST_BATTMGR_W0_FINAL PASS (0x62u, 900mA SDP, 4500mV floor, no spam, backoff)`
- **实机双证（跨多次重启与亮屏运行稳定）**：
  - `COM3`：`BAT icl=1500/1394-1397mA`，稳态净补电 `+148 ~ +649 mA`（电量 `85% → 86%`）
  - C2 功率计：`4.771–4.779 V / 1.437–1.438 A / 6.857–6.868 W`，`BC1.2 DCP 1.5A`（对比修复前 `0.479 A / -764 mA` 输入功率提升 **3 倍**）

---

## 波次 1：核心 Bug 与无缝启动交接（commit `af7980b`）

| 项 | 改动与根因 | 实机验收 |
| --- | --- | --- |
| **Bug #1 壁纸 A/B/C** | 撤回 `NativeAdrenoMetal` 8 帧永久 park 与 `board.toml` `wallpaper-freeze=1`，重编并 4 KiB 签名 (`CDHash=e3cd186b…`) | 锁屏壁纸渲染清晰正常；长按进壁纸切换界面完整无空白（#1C 通过）；#1B 切色待人工复核 |
| **Bug #2a 调亮度崩溃** | `AppleARMBacklight.cpp` 新增专用 `panelDsiWorker` 内核线程，避免 `IOWorkLoop` 阻塞 DSI0；`publish(goal)` 80 ms 节流 | 安全区连续 5 次快速拖动（`req=73→759`，`bl=1629→8`），`crashes=0` |
| **Bug #2b 低亮度重启偏蓝偏高** | `NuwaPanelProbe.cpp` 新增 `syncEm16Locked()` 统一 16-pulse gamma 状态机，开机/切 120 Hz 后自动补发 | `bl=8` 最低亮度重启后直接恢复 `dbv=8/328 rc=3`，拍屏柔和不偏蓝 |
| **Bug #3 调亮度音量变** | 离线审计 `NativeIOA2Audio.cpp`（初始化 `100u` 与亮度完全解耦） | 单次干净拖动 `bl=8→1070` 前后音量白条纹丝不动，`AUDIO vol=100`、`BTN irq=0` |
| **Bug #4 圆角半径** | 维持 `display-corner-radius = 42 pt`（`2a00000001000000`） | 壁纸预览卡片圆角与物理屏角自然贴合（待人工复核多任务卡片） |
| **Bug #5 Apple logo 无缝交接** | `scripts/apply_nuwa_dpu_fp16.py` 新增 `_patch_boot_handoff_nonblack()` | 重启抓拍证实纯黑底居中 Apple logo 保持无闪字/无黑屏 |
| **Bug #6 安装菜单移除** | 移除 `board.toml` `[payload.install]`（`data-reset=1`） | 已移除并打包 |

- **主机单测**：`TEST_PANEL_EM16 PASS (initial low DBV, 120Hz resync, wake low DBV, forbidden band)`

---

## 波次 2：开机时间与运行期性能对照

### 开机时间（均大幅超越硬红线）
| 版本 | `COM_UP`（红线 `<= 24.9 s`） | `LOCKSCREEN_READY`（红线 `<= 90.2 s`） | `ADDN wr` |
| --- | :---: | :---: | :---: |
| `w1b` | **16.0 s** (-8.9 s) | **81.9 s** (-8.3 s) | `0` |
| `w2a` | **11.7 s** (-13.2 s) | **81.7 s** (-8.5 s) | `0` |
| `final`（总装纯净版） | **11.6 s** (-13.3 s) | **81.5 s** (-8.7 s) | `0` |

### 六大场景帧时间量化对照（`NUWABIN1` `CRC=True`）

| 场景 | 版本 | DPU 帧 | Dur (ms) | Avg FPS | p50 (ms) | p99 (ms) | 1% Low | j16 | j33 |
| --- | --- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `s1_lockscreen` | `w1b` | 238 | 2773.7 | 85.44 | 9.05 | 36.15 | 27.66 | 48 | 6 |
| `s1_lockscreen` | `w2a` | 202 | 2165.7 | 92.81 | 9.13 | 40.83 | 24.49 | 10 | 4 |
| `s2_unlock` | `w1b` | 99 | 956.9 | 102.41 | 9.04 | 49.48 | 20.21 | 6 | 2 |
| `s2_unlock` | `w2a` | 87 | 1149.5 | 74.81 | 9.20 | 41.18 | 24.28 | 26 | 3 |
| `s3_app_launch` | `w1b` | 71 | 857.5 | 81.63 | 9.05 | 81.24 | 12.31 | 14 | 3 |
| `s3_app_launch` | `w2a` | 154 | 2059.7 | 74.28 | 9.04 | 72.25 | 13.84 | 17 | 5 |
| `s4_multitask` | `w1b` | 169 | 1981.0 | 84.81 | 9.05 | 27.37 | 36.54 | 22 | 1 |
| `s4_multitask` | `w2a` | 149 | 2229.1 | 66.39 | 9.09 | 140.01 | 7.14 | 31 | 8 |
| `s5_cc` | `w1b` | 215 | 2448.8 | 87.39 | 9.09 | 18.77 | 53.28 | 62 | 0 |
| `s5_cc` | `w2a` | 131 | 2181.2 | 59.60 | 9.08 | 154.52 | 6.47 | 37 | 2 |
| `s6_swipe10x` | `w1b` | 405 | 3938.9 | **102.57** | 9.11 | **18.99** | **52.65** | 51 | **0** |
| `s6_swipe10x` | `w2a` | 231 | 3259.6 | 70.56 | 9.26 | 57.42 | 17.42 | 55 | 6 |

- **结论**：`w2a` 抬高 `gBoostMaxMc=82C` / `touch=90%` / `cooldown=75%/400ms` / `boost mem_tier=2` 后触发开机瞬态 `THERM cpu=82.5C (cap=45%/L7)` 与运行期 `78.9C (cap=78%/L7)` 热反噬，已回退并保留 **`w1b` 黄金热平衡**（连续活跃滚动指标 `pk=120.4 avg=103.1 low1=85.1`，`s6_swipe10x` 零 `j33`）。

---

## 波次 3：解耦、清场、启动界面方案与快充闭环

### 3.1 `gpuaddon.bin` 解耦（commit `e6aff47`）
- 导出拆分至 `.cache/overlays/{gpu-nativemetal(7),wireless(11),video(1),camera(13),system(7)}/`（严禁入 Git）。
- 新增 `profiles/nuwa-ios18/overlay-manifest.json` 与 `scripts/assemble_rootfs_overlay.py`，每次从零确定性组装 `gpuaddon.bin` + `owner-trust.bundle`（自动校验全部 12 个 Mach-O 4 KiB CDHash 与 `air-cache.nmpack` 非空）。
- 收口移除 4 个旧叠加脚本：`stage_nuwa_2b_wireless_addon.py`、`stage_nuwa_backlight_mode_addon.py`、`stage_nuwa_stage3_addon.py`、`stage_nuwa_video_addon.py`，清理 `.cache/ios18-runtime/` 下全部历史 `.bak-*` / `.orig-*` 副本。

### 3.2 清场清单
- 保留系统运行必需逻辑、串口命令与 panic ramoops 自动回落兜底；已清理 4 个废弃叠加脚本、`.cache/ios18-runtime/` 历史备份副本，确保零多余二进制/调试文件入 Git。

### 3.3 XNU 后启动界面（极简增量脏区细进度条方案）
- 调研确认 `uefi-nuwa/.cache/upstream-unixnu-10edc1e/.../UniXNULib/Logo.c` 为 UEFI 阶段 4×4 SSAA 矢量 Logo；XNU 进入后当前已实现纯黑底居中 Apple logo 零闪字零黑屏保持。
- **推荐可选实施方案（开机增量 `<= 0.5 s`）**：
  1. 静态底图与 Logo 保持 UEFI 帧缓冲**绘制 0 次**（零重复全屏刷写）；
  2. 仅在 Logo 下方 `y ≈ 2050 px` 绘制一条 `360×6 px` 暗灰圆角轨道，进度填充使用**增量脏区绘制**（仅写入新增宽度像素并仅对该矩形调用 cache clean）；
  3. 仅由 4 个里程碑事件驱动更新（`vfs_mountroot` 25% → `ADDN` 50% → `launchd` 75% → `FLIPS>=1` 95%），不跑高帧率动画轮询；
  4. 首帧非黑接管瞬间零开销停画并原子切至 DPU 直扫。

### 3.4 实体 PD/PPS 与小米私有快充软件闭环
- 离线核查 `package/ShengChargeAuth.c`（双电芯主从认证 + VDM 1–5 + session seeds + HMAC 挑战响应）、`package/NuwaUcsi.c` / `NuwaUcsiCore.h`（UCSI 1.2/2.0 初始化、PD/PPS 状态、DFP Host 角色切换）、`package/ShengBattmgr.c`（`0x62u` MTBF 限流 + VBUS/热控保护门禁）。
- **主机单测全绿**：`TEST_CHARGE_UCSI_W3 PASS`、`TEST_BATTMGR_W0_FINAL PASS`、`TEST_PANEL_EM16 PASS`（`/usr/bin/clang -O2 -Wall -Wextra -Werror -fsanitize=undefined`）。

---

## 人工核验清单

| # | 项目 | 操作步骤 | 预期结果 |
| --- | --- | --- | --- |
| 1 | 实体 PD/PPS 与小米私有快充头 | 插入支持 PD/PPS 或小米私有快充的实体充电头 + C2 功率计 | 观察 C2 电压/电流爬升与协议显示，机身无异常发热 |
| 2 | 低亮度重启恢复 | 拉低亮度至最低 → 重启进锁屏 | 开机后不偏蓝，亮度柔和且与手动拉高再拉低一致 |
| 3 | 启动交接视觉无缝度 | 重启观察 Apple logo → 锁屏 | 无文字刷屏、无明显闪黑，平滑切换至锁屏 |
| 4 | 壁纸与切色（#1A/B/C） | 解锁 → 长按锁屏进壁纸界面 → 自定义切换动态壁纸颜色 | 预览不空白、动态层不闪烁不消失 |
| 5 | 圆角贴合度 | 打开任意 App 后上滑进多任务查看卡片四角 | 卡片与过渡圆角和小米 13 Pro 物理屏角自然贴合 |
| 6 | 调亮度不改音量与听感 | 打开控制中心来回拖动亮度条并播放提示音 | 音量条与实际音量不变；外放听感无明显破音 |
