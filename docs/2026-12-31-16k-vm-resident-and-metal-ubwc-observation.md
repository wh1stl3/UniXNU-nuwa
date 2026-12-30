# 2026-12-31 — `#58` `vm_resident.c:3044` 根治（5/5 冷启）、16K `NativeMetal` 共享磁盘缓存启用与 UBWC `16 px` 对齐守卫观测

## 1. 摘要与产物

- **活动分支**：`UniXNU-nuwa` `main`（基于 `548bd21`）；`UniXNU-sm8550-common` 与 `uefi-nuwa` 保持各自 `feat/ios-18.6.2-22g100` HEAD（未改动）。
- **构建产物（均精确 `100,663,296 B`，`partial=false`）**：
  - `fix58`（`#58` 双重修复隔离验收）：`.cache/vendor_boot_ios18_16k_fix58.img`，SHA-256 `f09bb08cb0253dcbf1f4a54e98f170db37991d1edb4923b5e8df2d7a0b477870`
  - `fix58_nmcache`（最终刷入 `slot b`）：`.cache/vendor_boot_ios18_16k_fix58_nmcache.img`，SHA-256 `714efd17f24c3885e6b4437742ffa534c7246827aaf85a8a9186700cc244a316`
- **增量构建耗时**：`fix58` 全量 XNU 补丁重编 `17m24s`（含 `stage_xnu_objects.py` 离线头文件缓存）；`fix58_nmcache` 复用 `xnu-objects`/`xnu-headers`/`upstream-archives`/`board-storage`/`board-bootprogress`，`4m30s` 完成 `payload-base` + `board-display` → `vendor_boot`。

## 2. 主线一：`#58` `vm_resident.c:3044` 根因修复与 5/5 连续冷启

- **精确根因**：`xnu-11417.140.69/osfmk/vm/vm_kern.c` 的 `kmem_metadata_init()` 中，左端 `kmem_init_meta_front(meta_left, i, 0)` 先 populate `kmem_meta_range[i]` 第 0 页，右端 `kmem_init_meta_front(meta_right, i, 1)` 在未判断是否同页的情况下再次调用 `kernel_memory_populate()`。在 16K（`PAGE_SIZE=16384`、`sizeof(struct kmem_page_meta)=24`）下，当 `kmem_ptr_chunks <= 681`（`ptr_range_size <= 170.25 MiB`）时左右端同落第 0 页，直接触发 `vm_resident.c:3044 Assertion failed: vm_page_lookup(object, offset) == VM_PAGE_NULL`。且 `nuwa-4k-zone-va-budget.patch` 原先排除了 `!__ARM_16K_PG__`，使非 `ARM_LARGE_MEMORY` 的 16K 布局仍保留 `ZONE_MAP_VA_SIZE=24 GiB` 挤压 `kmem_ranges`。
- **双重修复**：
  1. `patches/xnu-11417/nuwa-4k-zone-va-budget.patch`：对所有非 `ARM_LARGE_MEMORY`（含 4K 与 16K）统一设 `ZONE_MAP_VA_SIZE=16 GiB`，释放 `+8 GiB` 内核 VA（`ZONE_MAP_MAX=8 GiB` 不变）。
  2. 新增 `patches/xnu-11417/nuwa-16k-kmem-meta-front-same-page.patch`（已加入 `patches/xnu-11417/series`，`profile.json` 通过 `patched-source` 自动消费）：在 `kmem_init_meta_front()` 阻止右端与 `min_address` 同页时重复 populate。
  3. 新增纯 C11 策略头 `package/NuwaKmemMetaPolicy.h` 与宿主 ASan+UBSan 单测 `tests/test_nuwa_kmem_meta_host.c`（已接入 `scripts/run_host_c_tests.sh`）。
- **实机连续 5 次冷启压测（`fix58`，仅刷 `nuwa` `slot b`，`fastboot -s fe5ed56e`）**：
  - Boot 1–5 全部通过：`MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384 comp=2 kf=0x11060`、`ADDN files=40 same=40 fail=0`、`WIFI st=17 err=0`、`BAT 100%`、`LAST_HANG none`、`crashes=0`，零 `vm_resident.c:3044` panic。

## 3. 主线二：16K `NativeMetal` 共享磁盘缓存与 UBWC `16 px` 对齐守卫

- **`mac-mini` `~/nuwa-nm-opt/` 重编 16K `NativeAdrenoMetal`（未触碰任何 `enuma*` 目录）**：
  - 根因：原 `/private/var/mobile/Library/Caches/com.nativeadreno.metal/{air-v3,pso-v2,nircache}` 为空是因为 `nm_v2_pick_writable_cache_dir()` 从未探测该跨进程共享目录。
  - 仅在 `~/nuwa-nm-opt/native-metal-upstream/objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm` 的 `nm_v2_pick_writable_cache_dir()` 首选加入 `/private/var/mobile/Library/Caches/com.nativeadreno.metal/<subName>`，保留原有 `6e484f52` 稳定代码路径（零 `libFosl_dynamic.dylib` `SIGBUS` 风险），完成 PAC rewrite + `--pagesize 16384` 重签（`CDHash=bb8163ffceab06f9a974b83930ebf78081c05d49`、`air-cache.nmpack=26,234,765 B`）。
  - 更新 `profiles/nuwa-ios18/overlay-manifest.json` 与 `profiles/nuwa-ios18/profile.json`，通过 `scripts/assemble_rootfs_overlay.py --pagesize 16384` 重打包（`OVERLAY_OK entries=40 mach_o_cdhashes=13`）。
  - **实机验证**：`ADDN files=40 wr=1 same=39 fail=0 err=0`、`METAL_CACHE_DENY_KLOG_HITS=0`；`air-v3/` 立即生成约 175 个两级分片目录与真实 `.nmir3` 着色器缓存文件（如 `air-v3/61/2e/612e952d...d6794d.nmir3` `5,821 B`、`air-v3/0d/cc/0dcc69a9...e2bf4e.nmir3` `2,749 B`）；`pso-v2/` 与 `nircache/` 待后续重度应用/上游合入触发写入。
  - 实拍锁屏画面清晰锐利、色彩准确、零花屏/零色偏。
- **`#31` DPU 9.0 UBWC 4.0 对齐守卫与 `kSsppSrcImgSize` 修复**：
  - `package/NuwaDpu9Backend.cpp`：在 `validateAndPlan()` 对多 LM 分片增加 `16 px` UBWC tile 对齐校验（拒绝 `1284` px `642/slice` 等非 16 px 对齐曲面，防止 `fsr=00000402` / `uerr=3` / 黑屏），在 `native_dpu_retain_ubwc_companion()` 同步拦截非 16 px 对齐宽度的 companion 挂载，在 `programPipeFull()` 对 `L.ubwc.active` 必写 `kSsppSrcImgSize`；保持安全默认 `dpu-ubwc=1`。
  - `package/tests/nuwa_dpu9_backend_host.cpp`：用例 F 覆盖非对齐 `1284×2856` 拒收与对齐 `1440×3200` 放行并断言 `kSsppSrcImgSize`。

## 4. 凉态 4 轨 `NUWABIN1 REPEAT` A/B（修复 `parse_4track.py` 参数后真实解析）

起始温度：`ubwc5` `47.5/46.7/47.7°C`，`fix58_nmcache` `47.9/45.5/46.1°C`（同温凉态）。

| 轨道 | `ubwc5` REPEAT avg / 1x% / p99 / max | `fix58_nmcache` REPEAT avg / 1x% / p99 / max | 备注 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X` | `114.07 fps` / `94.7%` / `16.55 ms` / `41.34 ms` | `108.86 fps` / `91.6%` / `16.58 ms` / `115.69 ms` | 首次启动并发落盘 `air-v3`（`slow=69, gpu_fence_late=69`） |
| `CC_SWIPE` | `113.81 fps` / `96.6%` / `16.60 ms` / `82.72 ms` | `97.27 fps` / `94.8%` / `107.48 ms` / `115.74 ms` | `slow 28 → 11`（2 尾帧拉低均值） |
| `TODAY_VIEW` | `92.61 fps` / `77.5%` / `33.08 ms` / `115.80 ms` | `88.65 fps` / `72.6%` / `33.22 ms` / `90.93 ms` | `slow 97 → 86` |
| `APP_LIBRARY` | `91.16 fps` / `74.2%` / `24.83 ms` / `115.73 ms` | `87.89 fps` / `68.4%` / `24.86 ms` / **`24.88 ms`** | **`max` 由 `115.73ms` 收敛至 `24.88ms`**（`gpu_fence_late=89`） |

测后桌面静置：`THERM cpu=46.7C gpu=45.9C ddr=46.9C`、`BAT 100%/4457mV/ma=0`、`SLEEP entries=3 asleep_ms=66659 spur=0`、`WIFI st=17 err=0`、`ADDN files=40 wr=1 same=39 fail=0`、`DATA st=2 er=0`、`ACM st=1 kb=1/2 pw=0`、`DPU9 reg=1 hbb=16 uerr=0`、`IOKIT busy=0`、`LAST_HANG none`、`crashes=0`。

## 5. 全量 WSL 门禁结果

- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：`PASS`（`289 unique files, 0 failures, 0 historical dependencies`）
- `python3 /mnt/d/Code/PortingiOS/UniXNU-upstream/scripts/porting-record.py check --device /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa`：`PASS`（`14 structured areas checked`）
- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests -p 'test_*.py'`：`11/11 OK`
- `bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=44 skip=0 total=44`**
