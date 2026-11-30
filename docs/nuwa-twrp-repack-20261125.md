# nuwa TWRP boot 主机重打包（2026-11-25）

状态：self-checked；仅主机文件操作，未访问设备，未刷写、重启或修改 userdata。

## 输入及原始头字段

| 字段 | 原厂 boot_a.img | TWRP 镜像 | 新镜像 |
|---|---:|---:|---:|
| magic | ANDROID! | ANDROID! | ANDROID! |
| kernel_size | 40417792 | 0 | 40417792 |
| ramdisk_size | 0 | 80494888 | 80494888 |
| os_version 原始 uint32 | 0 | 503318076 (0x1e00063c) | 503318076 (0x1e00063c) |
| header_size | 1584 | 1580 | 1584 |
| reserved[4] | 0,0,0,0 | 0,0,0,0 | 0,0,0,0 |
| header_version | 4 | 4 | 4 |
| cmdline | 空字符串 | 空字符串 | 空字符串 |
| signature_size（偏移 1580） | 0 | 0 | 4096 |
| page_size | 4096 | 4096 | 4096 |

v3/v4 boot header 没有 page_size 字段；4096 是格式固定页大小，并非从头部读到的字段。TWRP 声明版本 4、header_size 却为 1580（v3 长度），偏移 1580 的零不属于其声明的头范围；新镜像由 mkbootimg 生成标准 1584 字节 v4 头。TWRP 原始 os_version 解码为 15.0.0 / 2099-12，原样保留该编码，不把它视为可信发行日期。两个 boot 镜像 cmdline 均为空，故保留空值；不推断 vendor_boot、bootconfig 或其他位置的参数。

输入：

- `D:/Documents/MiUnlock/P-nuwa-ota_images-v4.0.7-OS4.0.0.24.XMBCNXM-user-17.0/images/boot_a.img`，100663296 字节，SHA-256 `f41e4d04a5176999ac81c6a9e0838f4f31a5ff264eca94fa210b4bd09e17a3f9`。
- `D:/Download/ChromeDownload/twrp-3.7.1_12-v9.0_A16-nuwa-skkk.img`，104857600 字节，SHA-256 `bc6b688320fe9d1b41c3294c3ec84254e8c0619ded4068d71ce024729c74f55c`。

## 方法与验证

复用 `uefi-nuwa/Resources/Scripts/mkbootimg.py`（uefi-nuwa commit `121df32d292df1499fb75638bfc19e1a041bd2a9`；文件版权 Android Open Source Project，Apache-2.0）。从各源偏移 4096 分别提取 kernel 和 ramdisk；指定 header v4、TWRP 原始 os_version 解码值及空 cmdline。未提供签名密钥；此版本工具写入 4096 字节全零 boot signature，并非有效签名。未生成 AVB footer。

产物 `out/nuwa-twrp-repack-20261125/twrp-nuwa-repacked.img`：120926208 字节，SHA-256 `89156dcfb96aa7b11cf58c1671835d214a748b8514fef98b8a7b2c95d411ddd7`。

`out/nuwa-twrp-repack-20261125/repack.py` 记录提取、打包及检查；`report.json` 保存结果。主机 self-check：magic、v4 头、两个长度、os_version/cmdline 保留、kernel 与 ramdisk 分别对源逐字节比较，以及总大小 ≤ 192 MiB 均为 true。

## 限制

- 192 MiB 仅为题设上限，**不是已测设备 boot 分区容量**；新镜像大于输入 boot_a 文件的 100663296 字节，不能据此认定可装入目标分区。
- 未确认混合版本 kernel 与 TWRP ramdisk、vendor_boot、DTB、模块、bootconfig 的兼容性；未测试启动或恢复。
- 全零 boot signature、无 AVB footer；认证和 bootloader 接受情况未知。产物不是刷写或启动授权；启动链改动须按项目规则审查。

独立 verifier 可复跑：`C:/Users/Administrator/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/python.exe out/nuwa-twrp-repack-20261125/repack.py`（会重建该 out 目录下的提取片段、镜像和 report），再检查记录中的哈希；独立复跑尚未进行。
