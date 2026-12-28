# nuwa iOS 18.6.2 (22G100) Wave 1–4 实机验收报告（2026-12-28）

- **目标分支**：`feat/ios-18.6.2-22g100`
- **最终纯净镜像**：`.cache/vendor_boot_ios18_w4a_clean.img`（`96 MiB`，SHA-256 `1f6cbc8cf07dbfeced6535bf9784b611ad520670da061f18f23f9712d057908d`）
- **二进制核验**：`nuwa-ls-drop: False`、`native_ufs_store_read_desc: True`

## 1. 各波次结果总览

| 波次 | 对应 Issue | 状态 | 关键证据 |
| --- | --- | --- | --- |
| Wave 1 | `#37` App 内滑动卡顿 | **已闭环并删除** | 修复 `air-v3` 共享缓存沙盒访问（`Caches/com.apple.backboardd/air-v3`）、`thread_group_mark_ui_critical` 覆盖 `Preferences`/`iconservicesagent`/`MobileSafari`/`MobileNotes`、亮屏 `IFPC` 窗口 `500 ms → 1500 ms`；`APP_SCROLL10X_SETTINGS` **`ALL avg=109.74 fps, p50=8.26 ms, 1x=93.7%, LONG_GAPS=0`**、`REPEAT avg=109.13 fps`；`HOME_SWIPE10X` **`REPEAT avg=108.90 fps, p50=8.27 ms, p99=16.61 ms, 1%low=60.20 fps`**（峰值段 `115.3 fps`） |
| Wave 2 | `#36` 联网系统自带 App | **已闭环并删除** | `NuwaAppleID.mm` 修复 `-[AMSURLProtocolHandler shouldEnableReversePushForTask:]` 返回 `AMSPromise<AMSBoolean *> *`（真 `arm64e` `libNuwaAppleID_w2d.dylib` `CDHash=0f74e383…`）+ `redwood_anisetted` + `nuwa-sandbox-anisette-ro.patch` + `nuwa-appleid-compat-inject.patch`；实机 `COM5 snap` 验证 **地图 / 播客 / Apple Music / 天气（城市预报）/ App Store（Today 12月28日实况，无遮挡 `w2d_appstore_dismiss.png`）** 全部在线且 `crashes=0`（注：天气桌面小组件“天气不可用”与“我的位置 --”系无 GPS/未打通 Wi-Fi WLOC 定位所致，非联网故障） |
| Wave 3 | `#9` LaunchServices `.csstore` 持久化 | **已复核并安全回退** | `w3_ltpo` Boot 1 `LOCKSCREEN_READY=44.3s` 仍复现桌面仅剩设置/电话（同 `enuma` `375881a` 与 `nuwa` `s9_final_v2`）；立即移除 `nuwa-ls-persist.patch` 并清理 `kern_exec.o`/`bind_vfsops.o`，在 `w4a_clean` 上确认 **50+ 系统 App 100% 恢复**（`w4a_clean_boot1_unlocked.png`） |
| Wave 4A | `#31` UFS 4.0 零拷贝 16 槽读 / 8 槽写 | **已实机验收通过** | 新增 `ShengUfs-nuwa-ufs4-zerocopy.patch`（`kUcdStride=4096`/`kMaxPrds=192`、迭代 `hostRead4k`/`hostWrite4k`、`hostWriteRuns` 8 槽写、`storeDescIO` 16 槽读 / 8 槽写）+ `RamBlock-nuwa-ufs4-zerocopy.patch`（`DirectWriteRun`/`DirectHasWritev`、512 KiB 物理连续 `IOBufferMemoryDescriptor` 缓冲池、页对齐直通）；实机 **`zc=19978/32279`、`long=w/871..1024`、`poison=0/0/0`、`coh=1/1`、`DATA st=2 er=0`**，干净冷启压至 **`79.3s`** |
| Wave 4B.1 | `#31` E6 LTPO 动态降刷策略 | **已实机验收通过** | 新增 `package/NuwaPanelLtpoPolicy.h`（不含原厂 DTBO 缺失的 `0x55` ACL；`DBV<=325` 保持 16 脉冲 PWM）并接入 `NuwaPanelProbe.cpp`；ASan+UBSan 20,000 步 fuzz 单测 PASS；实机 `slp_err=0`（6× 熄亮屏通过） |
| Wave 4B.2 | `#31` DPU 9.0 4 层硬件直扫 | **安全暂缓（记入 `#31`）** | `derive-nuwa-display-abi.py` 尚未推导 `iOS 18.6.2 22G100` `IOMFBSwapIORequest` 多层偏移，为保护 `SWP2 rej=0 cpy=0` 不强行套用 iOS 27 偏移 |

## 2. 最终干净镜像实机验收（`vendor_boot_ios18_w4a_clean.img` `slot b`）

- **冷启**：`COM5` `25.7s`、`BOOT1_LOCKSCREEN_READY=79.3s`、50+ 系统 App 完整恢复（`w4a_clean_boot1_unlocked.png`）。
- **4 轨 `NUWABIN1`**：
  - `HOME_SWIPE10X`：`REPEAT avg=108.90 fps`、`p50=8.27 ms`、`p99=16.61 ms`、`1%low=60.20 fps`、`1x=90.4%`、`>=3x=0.9%`；`IFPC off=+0 fail=+0 pau=+0 res=+0`。
  - `APP_SCROLL10X_SETTINGS`：`ALL avg=109.74 fps`、`p50=8.26 ms`、`1x=93.7%`、`LONG_GAPS=0`、`FIRST avg=91.82 fps`、`REPEAT avg=109.13 fps`；`IFPC off=+0 fail=+0 pau=+0 res=+0`。
- **120s 深度睡眠 + 3× 唤醒**：`asleep_ms=152420` 零重启、`SLEEP st=1 phase=2 entries=6 pwr_wakes=5 spur=0 rc=0 bt_g=1`、`IFPC st=1 gx=0x3`、`THERM 40.4/40.4/40.2°C`、`PANEL slp=1/6/5/0`（`slp_err=0`）。
- **外设与存储零回归**：`UFS zc=19978/32279 poison=0/0/0 coh=1/1`、`DATA st=2 er=0`、`SWP2 ok=3512 rej=0`、`DISP pk=113.9/113.9 cpy=0`、`HID poll=0 irq=1 cid=3640 ttw=2/0/6`、`UCSI st=9 poll=5/0ms`、`WIFI st=17 sta=6 err=0`、`BT st=2 lext=924 drop=0`、`AUDIO st=60 rc=0 ioa2=1/2 vol=100 pk=826`、`ADSP st=13 err=0`、`BAT 100% / 4468 mV`、`crashes=0 failed=9 total=363`。

## 3. 离线门禁

- 主机 C 单测（`clang -O2 -Wall -Wextra -Werror -fsanitize=address,undefined`）：
  - `test_nuwa_panel_ltpo_host.c`: `TEST_NUWA_PANEL_LTPO PASS (20000 fuzz steps)`
  - `test_nuwa_ufs_window_host.c`: `TEST_NUWA_UFS_WINDOW PASS (peak=24/31)`
- `bk check inputs --deny-history`：全部本地输入 `OK`（含两份 Wave 4A 补丁与 `NuwaPanelLtpoPolicy.h`；仅存量 `fileset-reference` 指向历史路径）。
- `drivers/Ath12kWifi`、`drivers/QcomDwc3`、`buildkit` 均干净无修改，零新增 `-Wno-*`。
