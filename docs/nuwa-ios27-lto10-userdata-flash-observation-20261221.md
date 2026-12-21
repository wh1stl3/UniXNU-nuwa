# nuwa iOS 27.0.1 24A446：静态启动链审查、lto10 配置修复、iOS27 SHNGROOT v2 根镜像与刷写（2026-12-21）

## 结论

- 静态审查在 lto9 之后确认了三个确定阻塞点：设备 userdata 仍是 iOS16 根镜像（与 iOS27 root policy 容量不匹配）、Data 持久 store 首启未初始化、ADT 缺 `persistent_data = true` 而带 `ephemeral-storage=1`；另发现 defconfig 的 Data UUID 过期。
- 已补齐配置：`board.toml` 增加 `[payload.install]`（`data-reset=1`）与 `[payload.adt] persistent_data = true`；`configs/nuwa_ios27_defconfig` 的 `CONFIG_XNU_OWNER_DATA_VOLUME_UUID` 同步为 `0BAA9208-4C2C-44A5-A57A-B134ABD0F66E`。重建 lto10 payload/vendor_boot（内核代码未变）。
- 已在 `macos-vm` 上由 24A446 原始解密盘生成 iOS27 SHNGROOT **v2** 根镜像（OS、SystemOS、OS.vroot、SystemOS.vroot 四条目），本地 SHA-256 与 VM 一致；通过 64 个 Android sparse 分片写入 `userdata`（每片 `Writing OKAY`、exit 0），并将 `vendor_boot_lto10.img` 写入 `vendor_boot_b`（`Writing OKAY`、exit 0）。
- 设备 `<nuwa-serial>` 仍留在 fastboot；分区只完成 bootloader 写入确认，未做分区回读；首启（需在 UniXNU 菜单选择 Install and boot）与后续普通 Boot 持久化均尚未验证。

## 静态审查发现（按启动顺序）

1. **userdata 根镜像与 iOS27 policy 不匹配**：设备原有 userdata 为 2026-11-15 写入的 iOS16 镜像（8,446,279,680 B，OS 窗口 5,635,081,728 B / SystemOS 2,743,074,816 B）；lto9/lto10 内核的 `root-policies.bin` 是 iOS27 两个 544 B header-only 策略（OS 10,223,616,000 B / SystemOS 6,023,020,544 B）。`NativeUfsBlock::configureVerification()` 按窗口容量选 policy，会报 `no capacity-matching policy` 并以 `root window preparation failed` 失败；header-only policy 还要求 manifest v2 的 `<window>.vroot` 数据对象。
2. **Data store 首启未初始化**：`data-persist=2` 且 `runtime/data.dbr` 是 100 GiB 大种子（逻辑 107,374,182,400 B，`isBig`），空白 store 在 `data-reset` 未给时 `Overlay::open()` 返回 `Kept`，`direct=false`，大种子拒绝写入；`native_owner_data_prepare()` 读写挂 `/private/var` 会失败（`offline scratch Data mount failed`）。需要菜单的 Install 入口带 `data-reset=1` 初始化 `SHNGDATA`。
3. **ADT 标记临时存储**：原 lto9 ADT 含 `/chosen/ephemeral-storage=1`（存在 Data seed 且未设 `persistent_data` 时由 `devicetree.py` 写入）；已加 `persistent_data = true` 去掉该属性。
4. **defconfig Data UUID 过期**：原 defconfig 为 `2A5E9027-…`，实际 `runtime/data.dbr` 的 APFS 卷 UUID 为 `0BAA9208-4C2C-44A5-A57A-B134ABD0F66E`；lto9 的 `.config`/内核已由 `bind_seed` 自动改写为后者，本次同步 defconfig。
5. 已核对无需改动：`root-policies.bin` 在 payload/ADT 中；内核编入 root UUID `E3F4AED0-4454-4D5B-833C-E27E99C4F67B` 与 cache UUID `8B599D21-9ABD-4050-8BA2-C61349890BED`；ADT 有 `root-matching`；`BootWatchdogPolicy.c` 的 `PE_builtin_boot_args` 已含 `owner-staged-apps=1 owner-dataprotect=1 …`；data seed 含 `24A446` 与 `SetupDone`。

## lto10 配置与产物

- `board.toml`：新增 `[payload.install]`（title `Install and boot`、confirm `ERASE all iOS user data and install again?`、confirm_titles `["Erase Data, skip Hello, boot"]`、confirm_args `["data-reset=1"]`）；`[payload.adt]` 增加 `persistent_data = true`。
- `configs/nuwa_ios27_defconfig`：`CONFIG_XNU_OWNER_DATA_VOLUME_UUID="0BAA9208-4C2C-44A5-A57A-B134ABD0F66E"`。
- 重建 payload/vendor_boot（WSL，`unixnu build payload` + `ramdisk.encode` + `unixnu vendor_boot`）：
  - prelink `kernel.macho` sha256 `f4d512138c15d0ce5414f455ab5f31c4eccd436615d23a7d45b948e6ce2d76c0`（与 lto9 相同）
  - payload 内核 sha256 `e82201e244e62afadb5859837952e317564d9332733932957866083a8ba9f41e`（与 lto9 相同）
  - ADT sha256 `fbfe1821036e08519164b79006aaee8baa9bb2f33fdc56ec337cbff4354ea5a6`，14,868 B；`ephemeral-storage` 已消失，`root-matching`/`RootPolicies`/`PackedRAMDisk` 存在
  - payload sha256 `b5aa137807030737c406b451ec33182d9e5b19dd01f718c7b5556fa7c8004003`
  - `vendor_boot_lto10.img` sha256 `18d94bebf6a2d4ffb82d220fb2f37af02e1e7bde8f489566d13debaa12c8c0d9`，100,663,296 B
  - `unixnu.toml` 含 `xnu`（默认）与 `install`（`data-reset=1`）两个 xnu 入口；kernel_args 553 B 不变。

## iOS27 SHNGROOT v2 根镜像

- 在 `macos-vm`（`192.168.194.130`）用 `~/ios27-rt/ipsw-24A446/` 的解密原始盘：OS `043-69909-664.dmg`（10,223,616,000 B，sha256 `4b8719fe44a2b80cba9e108ebcec91b6b8a03a3c3ffe353befce3b100f2e6f25`）、SystemOS `043-68526-711.dmg`（6,023,020,544 B，sha256 `f6d10101770604271c332d27290a48558ceb34f041c4020aae07ee6ca80dbb1b`）。
- 由 v1 镜像（16,247,685,120 B）运行 `build-unixnu-root-image.py`（来源 `pubglite55/UniXNU-nuwa@5de8849` `scripts/build-unixnu-root-image.py`，BSD-2-Clause-Patent；策略目录 `UniXNU-nuwa/scripts/policies/ios-27.0.1-24A446`，OS header sha256 `9087349d…`、SystemOS header sha256 `d781655c…`，与仓库内 header 相同）追加 `.vroot` 对象并重写 manifest：
  - 镜像大小 16,375,611,392 B
  - 镜像 sha256 `61f1af1110f91817ac28bba344fe6c64f46442706a0b9f90776f097823c2f29b`
  - manifest sha256 `9e7d341d9ecac1b5b93629d78ce923111df46030b0411da86f601bcfa3e74977`（与 pubglite55 记录的 iOS27 manifest `9e7d341d…4977` 一致）
  - 条目：OS @ `1048576` size `10223616000`；SystemOS @ `10224664576` size `6023020544`；OS.vroot @ `16247685120` size `79872000` sha256 `d1febc15…`；SystemOS.vroot @ `16328425472` size `47054848` sha256 `8c8454c2…`
- 已传回本机 `C:\Users\Public\userdata-ios27-24A446-v2.img`，本地 SHA-256 与 VM 一致；报告 `C:\Users\Public\userdata-ios27-24A446-v2.json`。Apple 镜像仅在本地 `out/`/`C:\Users\Public`，未入 Git。

## 设备门禁与刷写

- 设备：`fastboot devices` 唯一 `<nuwa-serial> fastboot`；`getvar product`=`nuwa`；`current-slot: b`；`slot-unbootable:b: no`；`partition-size:userdata`=`0x3804BBB000`（240,597,577,728 B）；`partition-size:vendor_boot_b`=`0x6000000`；`max-download-size`=`805306368`。
- `fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto10.img`：`Sending 'vendor_boot_b' (98304 KB) OKAY`，`Writing 'vendor_boot_b' OKAY`，exit 0。
- userdata 首试 `fastboot -s <nuwa-serial> -S 256M flash userdata C:\Users\Public\userdata-ios27-24A446-v2.img` 因 32 位 fastboot 读入 16 GB 文件触发 `std::bad_alloc`，未写入；改用 `make-sparse-pieces.py`（`pubglite55/UniXNU-nuwa` workspace 脚本）切成 64 个 244 MiB Android sparse 分片（每片含绝对块偏移与 DONT_CARE），逐片 `fastboot -s <nuwa-serial> flash userdata piece-XX.simg`：64/64 exit 0，日志中 48 片（17–64）`Writing 'userdata' OKAY`、0 FAILED（1–16 仅检查 exit 0，未逐条保存日志）。分片位于 `D:\Code\PortingiOS\nuwa\out\userdata-ios27-sparse\`，日志 `C:\Users\Public\userdata_flash.log`。
- 刷写后设备仍在 fastboot（`<nuwa-serial>`、`product: nuwa`、`current-slot: b`）；未执行 `reboot`，未做分区回读。

## 下一步

1. `fastboot reboot` 后在 UniXNU 菜单选择 `Install and boot` → `Erase Data, skip Hello, boot`（音量键选择、电源键确认），初始化 userdata 末尾的 `SHNGDATA`；拍摄 panic/slot 结果。
2. 首启成功后正常选择 `Boot` 复测持久化；如仍停，按 panic screen 文本与 slot 继续定位。

## 验证状态

- 已验证（主机/VM）：lto10 payload/ADT/vendor_boot 构建与哈希；iOS27 v2 根镜像生成、窗口/table hash 与 manifest 校验、本地 SHA-256 一致。
- 已验证（设备）：vendor_boot_b 与 userdata 分片的 bootloader 写入确认（OKAY/exit 0）；仅写入确认，未回读。
- 尚未验证：lto10 首启、Install 菜单项、Data store 初始化、根卷挂载、launchd/锁屏/桌面与重启持久化。
