# nuwa 阶段 3（满血 RAM 动态兼容）实机验证记录（2026-12-18）

## 1. 目标与硬门禁
- 保持 4 KiB 页 XNU bootstrap 安全主窗口 `owned_memory_size = "0x130000000"`（4.75 GiB < 6 GiB 硬上限），不盲抄 iOS 18 的 8 GiB 主窗口。
- 核查 XNU `8796` `pmap_sync_page_attributes_phys` 64-bit PA 补丁：已存在并启用于 `patches/xnu/series`（`8796-zzx-pmap-sync-64bit-pa.patch`）。
- 在 `d:\Code\PortingiOS\UniXNU\drivers\DarwinBoot` 打标签 `pre-darwinboot-20261217`（`3c75734`）后纯净 `git pull --ff-only` 升级至 `59fcf5d`。
- 回移 `window-outside-memory-adoption.patch` 至 XNU `8796`（`patches/xnu/8796-nuwa-window-outside-memory-adoption.patch`，融合 `Denis0x00-UniXNU-j716f` + `UniXNU-upstream@c5e49246` 加固：`ARM_VM_OUTSIDE_RANGES=64`、`_ml_memory_probe_insn` 精确 PC 匹配 + 双向 `below gPhysBase` / `above gPhysBase + mem_size` 8 GiB 簇选择器 + 一键回退开关 `memory-outside=0`）。
- 硬门禁：仅在 `profiles/nuwa/adt.py` 与 `scripts/make-nuwa-adt.py` 输出 `/chosen/darwinboot-memory-outside`（`64 * 16` 字节），绝不输出 `/chosen/darwinboot-memory-excluded`；`profiles/nuwa/payload.py` 保留 `payload-disk-outside=0`。
- 新增 `package/common/NuwaRamTier.h`（8G/12G/16G `max_mem` 分档策略与双向簇选择器）与主机仿真单测 `tests/test_nuwa_stage3_fullram.py`（3/3 PASS，含 `uefi-nuwa/MemoryMapLib.c` 0 字节重叠审计）。

## 2. 审查结论
- 独立静态审查（方案 B 审查，未经 `deep_reviewer`，`3a0346f3-9fc5-45e6-8317-5ebb1ff14de2`）：
  - 初审关闭 3 项阻断（`NuwaUsbDebug.cpp` 弱符号声明顺序与重复变量、`profiles/nuwa/adt.py` 补齐 `darwinboot-memory-outside`、`tests/test_nuwa_stage3_fullram.py` 补充检查）后 **PASS**。
  - 双向采纳增量复审（`8796-nuwa-window-outside-memory-adoption.patch`、`NuwaRamTier.h`、`test_nuwa_stage3_fullram.py`、`NuwaAdsp.cpp` 清理未用 `lastScreenOff`）：**PASS**。

## 3. 固件与构建产物
- `uefi-nuwa`（直编 EDK2，接入 `DarwinBoot@59fcf5d`，校验 `DarwinBoot.efi` 含 `darwinboot-memory-outside`）：
  - `SILICIUM_UEFI.fd` SHA-256：`43d7f1b49784f6aa3f396b6c85846de140fb30a25d2f31403dce2f6fca629693`（已同步至 `profiles/nuwa/profile.json`）
  - 临时验证/刷机镜像：`out/boot-stage3-darwinboot-59fcf5d.img`（1,507,328 B）

## 4. 实机验证（`<nuwa-serial>`，`slot b`）

### 4.1 临时启动长稳验证（`fastboot -s <nuwa-serial> boot out/boot-stage3-darwinboot-59fcf5d.img`）
- 连续运行 **3.6 小时（`t=12961s`）** 零崩溃：
  - `UniXNU live diagnostics t=12961s crashes=0 exits=8`
  - `MEM  max=9214MB out=4350MB ref=0 tier=12G bo_cap=256MB`（主窗口 4864 MB + 动态采纳窗外 DRAM 4350 MB，拒绝页 `ref=0`，总可用 RAM 达 `9214 MB` / 9.0 GiB，命中 `12G` 档位）
  - `DISP flips=541 lat=541 ret=542 dir=541 cpy=0 dpu=80000003`
  - `USB  cfg=1 dtr=1 ... hp=2/1/1/4/3/2/0`（热拔插重连成功并自动命中 BC 1.2 CDP）
  - `ADSP st=5 bat=89% 4305mV -250mA 34.0C usb=1/4837mV/828mA(max900/icl900/lim1500/m2/t1,3/b3,0/mtbf0,0)`
  - `WIFI st=12 ... aspm=1/1/a0002`、`SPK st=3 ... act=0 pwr=2/2 otp=69/0:69/0`、`MTL op=13 nr=7 c=7003 s=6/0 e0`、`AES rc=1 kat=1 reg=1 done=16`

### 4.2 刷入 `boot_b` 冷启验证（`fastboot flash boot_b` → `set_active b` → `reboot`）
- 25 秒内自动枚举 `COM3`，`t=67s` 到达锁屏：
  - `UniXNU live diagnostics t=67s crashes=0 exits=6`
  - `MEM  max=9214MB out=4350MB ref=0 tier=12G bo_cap=256MB`
  - `DISP flips=23 lat=23 ret=23 dir=23 cpy=0 dpu=80000003`
  - `WIFI st=12 ... aspm=1/1/a0002`、`SPK st=3 ... otp=69/0:69/0`、`MTL op=9 nr=5 c=582 s=8/0 o=SpringBoar r=P4 e0`、`AES rc=1 kat=1 reg=1 done=16`
- 验证完成后立即经 `COM3` `reboot-fastboot` 停机至 `fastboot`（`slot b`）省电待命。

## 5. 《5 分钟人工验收清单》实机验收与现场热修复（`1f5016a`）
- **真熄屏与唤醒（三星 E6 OLED `DSI 0x28+0x10` / `0x11+0x29`）**：**PASS**
  - 实按电源键熄屏，`klog` 确认 `[565.700279]: nuwa-backlight: setProperties req=0 goal=0 ms=184` → `[566.053499]: nuwa-backlight: DSI 0x28+0x10 standby enter rc=0`；
  - 息屏稳态 `bl=0/0`、`iova=b8000000`、`flips=21740→21740`（0 帧空转）、`CPU d0:672 d1:844 d2:1132 gpu:220(L1)`、CPU 温度由 `64.4°C` 降至 `47.5°C`、净充电流由亮屏静置 `-161 mA` 提升至 **`-248 ~ -287 mA`**（约 `1.23 W` 净充）；唤醒后 `DISP fps=60.5 dir=cpy0` 画面正常。
- **双 CS35L41 按需上下电实耳听感**：**PASS**
  - 用户实耳验收确认外放听感正常；`COM3` `SPK act=0 pwr=7/7 otp=69/0:69/0`、`AUD io=9/9 wr=1318/1549312`，已完成 7 次上下电闭环，空闲自动断电。
- **BC 1.2 Hub 闪电标口热拔插与充电功率**：**PASS**
  - 实机反复物理拔插 5 次（`USB hp=2/1/1/4/6/5/0`），每次均自动恢复 `COM3` 并稳定命中 BC 1.2 CDP（`t1,3/b3,0`、`4836–4840 mV / 828 mA ≈ 4.01 W`、`max900/icl900/lim1500`）。
- **现场暴露 3 项体验问题已即时修复并通过实机验收（`1f5016a`，独立方案 B 审查 `PASS`，主机单测全过）**：
  1. **UI 电量卡在初始 `80%` 不随充电上涨**：对照 `pubglite55-UniXNU-nuwa/package/ShengBattery.cpp`，在 `NuwaBattery.{h,cpp}` 补齐 `AppleRawExternalConnected`、`InstantAmperage`、`NominalChargeCapacity`、`FullyCharged`、将 `setAmperage(-t.currentMa)` 符号对齐 Apple 约定并无条件 `updateStatus()` → 刷机实测 UI 与 `ADSP` 同步准确显示 **`89%`**。
  2. **热重启偶发不枚举 `COM3`**：在 `NuwaUsbDebug.cpp` 将开机 SE0 断开窗由 `150 ms` 增至 `450 ms`，软重连改为真实挂钟 `4 s` 周期（最多 6 次、每次 `450 ms` SE0）→ 刷机冷启零拔插自动枚举 `COM3` 并命中 BC 1.2 CDP（`-179 mA` 亮屏净充、`crashes=0`）。
  3. **按电源键熄屏瞬间偶发秒亮**：保留全程曲面边缘防误触（`NuwaTouchProbe.cpp`）与轻点/双击唤醒前提下，在 `FuxiButtonsCore.h` 补齐对称 8 ms 按下消抖 + 电源键释放后 200 ms 死区（新增单测 `tests/test_nuwa_buttons_debounce.cpp` PASS），并在 `NuwaBacklight.cpp` / `NuwaTouchProbe.cpp` 新增 `DSI 0x28+0x10` 进入后 500 ms 保护窗。
- 实测结束后设备留在系统内继续 BC 1.2 CDP 净充电（`89%`、`-179 mA`、`crashes=0`）。

