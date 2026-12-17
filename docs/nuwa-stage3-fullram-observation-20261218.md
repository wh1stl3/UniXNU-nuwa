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
