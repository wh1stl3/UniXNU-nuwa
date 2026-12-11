# nuwa buildkit 构建重构记录（2026-12-11）

本记录覆盖 `UniXNU-nuwa` 从历史拼装脚本向 `buildkit@9c71bd71` DAG 构建链的重构（`profiles/nuwa/`、`tests/test_nuwa_buildkit.py`、`scripts/clean-out.ps1`）。全程仅在主机侧构建与审计，**未接设备、未执行任何写入或重启、认证仍为 NOT REACHED**。

## 构建链路与等价性修复要点
1. **DAG 节点**：`headers` → `xnu-objects` → `archives` → `kernel-link` → `prelink` → `payload`（并行汇聚 `adt`、`firmware`）→ `vendor-boot`。
2. **启动链调用点与 `NativeUfs` 注册闭合**：
   - `profiles/nuwa/headers.py`：`OPT_IN_PATCHES` 包含 `8796-nuwa-systemos-mount.patch` 与 `8796-nuwa-r14-data-mount.patch`，并在 `iokit/Kernel/IOPlatformExpert.cpp` 注入 `nuwa_halt_install(this)`。
   - `profiles/nuwa/xnu-objects.py`：`kern_exec.o` 传入 `-DXNU_NUWA_SYSTEMOS_MOUNT=1 -DXNU_NUWA_DATA_MOUNT=1`；冷构建前清理 `work`，移除 `check=False` 与 `.filelist` 跳过逻辑。
   - `profiles/nuwa/archives.py`：移除 `nuwa_link_stubs.c` 中的 `nuwa_ufs_handoff_init` 空弱桩，改为编译强符号 `NuwaUfsInit.cpp`（加载 `com.apple.iokit.IOStorageFamily` 后执行 `OSMetaClass::preModLoad(g_kernel_kmod_info.name)` → `__GLOBAL__sub_I_NativeUfs.cpp()` → `OSMetaClass::postModLoad(handle)`），闭合被 `late_transform` 剥离 `__mod_init_func` 后的 `NativeUfs::MetaClass` 注册。
3. **UFS 根卷与 Data 持久化契约**：
   - `profiles/nuwa/archives.py` 移除早期只读观察补丁 `nuwa-ufs-handoff-observe.patch`，直接编译 `ShengUfs-99d8bcd3-git-archive.tar` 原生完整的 `NativeUfs.cpp`。经直接解包核对 `NativeUfs.cpp` 与 `RootCommands.h` 源码，`ShengUfs@99d8bcd3` 原生已实现 `storeMode()`（解析 `sheng-data-persist`）、`hostStoreOpen(first, blocks)`、`native_ufs_store_open`、`native_ufs_store_read`、`native_ufs_store_write`（带 FUA）与 `native_ufs_store_sync`（`hostSyncCache()`），对合法非重叠窗口放行 mode-2 读写。
   - `NativeRamBlock.cpp` 启用 `-DNUWA_DATA_CANDIDATE=1`，与 `BOOT_ARGS` 中的 `sheng-data-persist=2` 对齐；`nuwa_data_mount.c` 绑定 `scratch-data.img` 卷 UUID `B0E0F71F-A265-4038-8F5C-6D3632859DEF`，并编入 `nuwa_systemos.c` 与 `nuwa_systemos_iokit.cpp`。
   - `nuwa_link_stubs.c` 保留 4 个纯观测弱符号（`nuwa_bsd_init_time`、`nuwa_cs_config` 返回 `0xffffffffu`、`nuwa_dyld_flags_value`、`nuwa_dyld_flags_read`）。
4. **BootProgress / Display / HID / Prelink ABI 审计**：
   - `BootProgress` 使用 `package/boot-progress-r13/nuwa_boot_progress_stubs.c` 并在 `BootProgress.c` 注入 `boot_progress_exit_parent(int, int)`、`boot_progress_critical_capture`、`boot_progress_critical_paint`、`boot_progress_sync_draw`；弱桩签名同步修正为 `(int, int)`。
   - `NuwaLegacyDisplay.cpp` 通过 `replay_xnu_cpp` 编译并传入 `-DNUWA_DISPLAY_HOST_CPU_ONLY=1 -DNUWA_DISPLAY_HOST_NO_SOFTWARE_VSYNC=1`，接入 `verify-nuwa-display-host-abi.py` 对象与归档审计；HID 接入 `derive-nuwa-hid-abi.py` `compile_archive` 与 `audit_linked`/`audit_family`。
   - `late_transform` 对缺失/非 local 符号或异常 `__mod_init_func` 重定位直接报错；`prelink.py` 强制覆写 `prelink.json`、保留 `board.toml` roots override 语义并执行 `audit_linked_*`/`audit_emitted_originals`。
5. **ADT / Payload / 清理安全**：
   - `adt.py` 显式设置 `packed_data_ramdisk = True`（输出 16 字节零值 `/chosen/memory-map/PackedRAMDisk`，无 `RAMDisk`）与 `root_match_volume_uuid = "DADD93F8-DBBF-4B17-A1DF-0F11E64172F7"`（生成 `/chosen/root-matching`），并注入 `/defaults/no-effaceable-storage = 1` 与 `/chosen/display-scale = 3`。
   - `payload.py` 补全与基线一致的 `BOOT_ARGS`；trustcache 使用与 `board.toml` 一致的单模块 bundle `087-86698-044.dmg.trustcache.bundle`（`367e0515...`，与 `8796-nuwa-exec-policy-skip` 及空 ADT `TrustCache {0,0}` 绕过边界一致）。
   - `scripts/clean-out.ps1` 增加子目录 `ReparsePoint` 递归检查与 `robocopy /XJ`。

## 独立验证与审查结论
- **审查结论（`reviewer`，方案 C Antigravity 复审）**：**有条件接受（PASS WITH CONDITIONS）**，准许进入 `verifier` 独立冷跑与本地提交（不构成任何设备刷写/重启授权；单模块 trustcache 与实机运行时持久化尚未上机验证，认证 NOT REACHED）。
- **独立冷跑验证（`verifier`）**：**PASS**（使用独立 `--cache-root` / `--work-root` / `--out` 与 `--cache off` 冷跑全链路，耗时 2m21s，`partial: false`，临时目录已清理）：
  - `unittest`：13/13 OK（exit 0）
  - `bk check inputs --deny-history`：70 unique files, 0 failures, 0 historical dependencies（exit 0）
  - `porting-record.py check`：`14 structured areas checked`（exit 0）
  - `native.macho`（`14,067,528 B`，`38ca0c636d20ae7f58f1fa9a030ad17c3408ba41819a7c1bdf58d043fc87d4d5`）与 `kernel.macho`（`52,215,808 B`，`f7662cb8ece11daee9bc5128b1de35059605b122a652e87e3312ebf67ebb4b55`）与 `out/latest` **逐字节一致**。
  - `payload.img`（`67,108,864 B`，`50b610e0b86c175b9e44590192a9dbed21f16a10babe582325d02f3abdcc8699`）与 `vendor_boot.img`（`100,663,296 B`，`0ba62d8573659dceb5e1436bddd8ed7d320278c9e658b31d99e0903ad7c47585`）字节数一致；外层哈希因 `devicetree.py` `os.urandom(256)` 及 `mformat`/`mcopy` 时间戳/卷序列号而异，内部载荷、`PackedRAMDisk`（16 B 全零，无 `RAMDisk`）、`root-matching`、CHMH（`963e928b...`）与 `unixnu.toml` 回读全部 PASS。
  - 独立解包核查 `ShengUfs@99d8bcd3` 源码确认 `hostStoreOpen`/`native_ufs_store_*` 原生实现；独立解码 `native.macho`/`kernel.macho` 确认全部 12 处 `BL` 调用点与 `_native_ufs_store_{open,read,write,sync}` 真实指令定义。
- `python3 -B -m unittest -v tests/test_nuwa_buildkit.py`：13/13 OK（含 `PackedRAMDisk` 与 `root-matching` 断言）。
- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -B -m bk check inputs --profile profiles/nuwa/profile.json --deny-history`：70 unique files, 0 failures, 0 historical dependencies (`PASS inputs`)。
- `python3 -B profiles/nuwa/build.py --to vendor-boot --json`：exit 0，`partial: false`。
  - `native.macho` (`kernel-link-0.bin`)：14,067,528 B，SHA-256 `38ca0c636d20ae7f58f1fa9a030ad17c3408ba41819a7c1bdf58d043fc87d4d5`
  - `kernel.macho` (`prelink-0.bin`)：52,215,808 B，SHA-256 `f7662cb8ece11daee9bc5128b1de35059605b122a652e87e3312ebf67ebb4b55`
  - `payload.img` (`payload-0.bin`)：67,108,864 B，SHA-256 `d2424794fab11406c84204ae62ff2fa4f94505ba185c0b943eb0559de268776c`
  - `vendor_boot.img` (`vendor-boot-0.bin`)：100,663,296 B，SHA-256 `fbad074d71b75d026362c9be7c301646713848e65d6e0d3e7f55dbc5781b18a1`
- `__TEXT_EXEC,__text` 只读 ARM64 `BL` 指令解码核验：
  - `_nuwa_halt_install`：`0xfffffff0079ca614`，1 处（`0xfffffff00790a8c0`）
  - `_nuwa_ufs_handoff_init`：`0xfffffff0079b1268`，1 处（`0xfffffff00790a8cc`）
  - `__GLOBAL__sub_I_NativeUfs.cpp`：`0xfffffff0079b1200`，1 处（`0xfffffff0079b12d0`，位于 `_nuwa_ufs_handoff_init` 内）
  - `_nuwa_data_mount_prepare`：`0xfffffff0079bb2e0`，1 处（`0xfffffff0076e5adc`）
  - `_nuwa_systemos_prepare`：`0xfffffff0079c4160`，1 处（`0xfffffff0076e5ad0`）
  - `_boot_progress_exit_parent`（1 处）、`_boot_progress_critical_capture`（1 处）、`_boot_progress_critical_paint`（1 处）、`_boot_progress_sync_draw`（3 处）、`_nuwa_pmgr_run`（1 处）、`_native_legacy_display_probe`（1 处）、`_native_legacy_display_late_probe`（1 处）。
