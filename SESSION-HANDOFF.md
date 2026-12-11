# nuwa 会话交接 — 2026-12-11

- 设备状态沿用上一条（2026-12-01）：未复查；本轮全程主机侧，未接设备、未建 claim、未 push。
- 构建重构已完成并通过 `reviewer` 有条件接受（PASS WITH CONDITIONS）与 `verifier` 独立冷跑（PASS），已本地提交（未 push）：`UniXNU-nuwa` `main` 包含 `profiles/nuwa/`、`tests/test_nuwa_buildkit.py`、`scripts/clean-out.ps1`、`docs/nuwa-buildkit-refactor-20261211.md`、`porting.toml`、`SESSION-HANDOFF.md`。唯一 buildkit `D:/Code/PortingiOS/buildkit@9c71bd71`，未改。
- `out/latest` 产物（`partial: false`）：`vendor_boot.img` 100,663,296 B `fbad074d71b75d026362c9be7c301646713848e65d6e0d3e7f55dbc5781b18a1`；`kernel.macho` 52,215,808 B `f7662cb8ece11daee9bc5128b1de35059605b122a652e87e3312ebf67ebb4b55`；`payload.img` 67,108,864 B `d2424794fab11406c84204ae62ff2fa4f94505ba185c0b943eb0559de268776c`；`native.macho` 14,067,528 B `38ca0c636d20ae7f58f1fa9a030ad17c3408ba41819a7c1bdf58d043fc87d4d5`。
- 独立冷跑（`verifier`，`--cache off`）：13/13 单测 OK；70 项 `bk check inputs --deny-history` 0 失败；`porting-record.py check` 通过；`native.macho` 与 `kernel.macho` 逐字节复现；`payload.img` (`50b610e0...`) 与 `vendor_boot.img` (`0ba62d85...`) 内部 `PackedRAMDisk`/`root-matching`/CHMH/`unixnu.toml` 回读全部 PASS；12 处核心 hook `BL` 与 `_native_ufs_store_{open,read,write,sync}` 真实定义核验 PASS。
- 待用户手动执行：`scripts/clean-out.ps1 -Apply -IHaveReadTheInventory`（已补 `/XJ` 与子目录 `ReparsePoint` 跳过，大批量删除须用户手动执行）。
- 下一步：用户按需授权上机验证；无当轮授权不得重启或刷写。
