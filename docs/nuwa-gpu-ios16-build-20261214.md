# 20H392 GPU Userspace 构建记录：Turnip + metal2vulkan + AGXMetalA11（2026-12-14）

状态：**self-checked, offline, nothing run on a device（离线脚本/补丁验证 + macOS VM 交叉编译 + 产物 SHA-256 与 Mach-O 静态核对；未独立复核，无设备连接、无刷机、无 `git commit`）**。

## 1. 目标与边界

- **目标镜像**：`iPhone10,3`（`d22ap`，A11 / `t8015`）/ iOS `16.7.16`（`20H392`）。
- **构建目标（`--target ios16`）**：plain `arm64`（非 `arm64e`）、triple `arm64-apple-ios16.0`（Rust `aarch64-apple-ios`）、`MinimumOSVersion = 16.0`、SDK `~/sdks/iPhoneOS16.5.sdk`（`SDKSettings.json` 报告 `Version = 16.4`）。
- **只读与隔离边界**：未修改 `UniXNU/`、`buildkit/`、`enuma/`、`profiles/nuwa/*`、`package/nuwa-*`、`tests/`。全部新脚本与补丁落在 `UniXNU-nuwa/{scripts/gpu,patches/gpu}`，VM 上在独立复制树 `~/nuwa-gpu-ios16` 中打补丁并构建。

## 2. Deliverable (1): `UniXNU-nuwa/scripts/gpu/`

保留 `UniXNU/scripts/` 原件不变，在 [scripts/gpu/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/gpu) 下提供带 `--target ios16` 与 `--root` / `UNIXNU_GPU_ROOT` / `--sdk` 解析的 nuwa 侧构建脚本（全部通过 `python3 -B -m py_compile`）：

| 脚本 | `ios16` 目标参数 | SHA-256 |
| --- | --- | --- |
| [build-turnip-darwin.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/gpu/build-turnip-darwin.py) | `-target arm64-apple-ios16.0`，`-isysroot ~/sdks/iPhoneOS16.5.sdk`，`build/mesa-tu-ios16` | `c31c1dfced600a86b728dd2419415a63544bcac70251742a48ea0bafe6ffd01b` |
| [build-adreno-metal-bridge.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/gpu/build-adreno-metal-bridge.py) | Rust `aarch64-apple-ios`（`+1.98.0` 预编 std），`IPHONEOS_DEPLOYMENT_TARGET=16.0`，`NMB_TARGET=ios16` | `c260387e336efbe1cb0a56a4d148facbdf12de8f2c1938834e6147b91a6d0883` |
| [build-adreno-metal-plugin.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/gpu/build-adreno-metal-plugin.py) | `-target arm64-apple-ios16.0`，`MinimumOSVersion=16.0`，plain `arm64`（`subtype=0`，无 PAC 重写），4 KiB 页 ad-hoc 签名 | `b23733974f16f7234405664520ac12d1f6f7a3665cdca72eb1f7c479e72ab966` |

## 3. Deliverable (2): `UniXNU-nuwa/patches/gpu/`（20H392 源码补丁）

补丁按 [series](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/series)（`82fc97898fa05f740bc31e727af04cc539b91f1c9e9758f4c3dd5347b7e2515b`）应用于 VM 上的 `~/nuwa-gpu-ios16/drivers/AdrenoMetal` 副本，已在 VM 通过 `git -C drivers/AdrenoMetal apply --check --reverse -p3`：

| 补丁 | 改动内容与 20H392 实证依据 | SHA-256 |
| --- | --- | --- |
| [0001-ios16-mtldevice-528-and-language-version.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/0001-ios16-mtldevice-528-and-language-version.patch) | `NativeBridgeMetalFrontend.mm`：在 `__IPHONE_OS_VERSION_MIN_REQUIRED < 170000` 下，将默认语言版本设为 `MTLLanguageVersion3_0`；`newLibraryWithStitchedDescriptor:` 不再追加 macOS/iOS 27 的 `'nums'`/`'ptfm'`/`'arid'` 尾标（经 20H392 `MTLCompilerObject::stitchFunctionDag` @ `0x1bbe1dfc0` 反汇编核对：循环读取 `numf` 个 `'bitc'` 后即进入图拼接，不读 `'nums'`/`'ptfm'`/`'arid'`）；`native_bridge_metal_open` 校验 `_MTLDevice` 实例大小为 `528` B（与 [nuwa-metal-20h392-20261214.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-metal-20h392-20261214.md#L25) 及最终二进制 `0x52824: cmp x0, #0x210` 一致）。 | `dc2e189bd27bc584e0cd06ceef5765ace5e3fed8829581bb8571fc6cb526cb80` |
| [0002-ios16-a11-target-families.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/0002-ios16-a11-target-families.patch) | `bridge/NativeMetalObjects.rs`：新增 `const fn target_is_ios16()`（读取 `option_env!("NMB_TARGET") == "ios16"`）；`ios16` 下 `TARGET_FAMILIES` 设为 `[Apple1, Apple2, Apple3, Apple4, Common1, Common2]`（6 项，与 20H392 `-[AGXA11FamilyDevice featureProfile]` @ `0x209e20f10` 返回 `5` 及 `_MTLDevice::initGPUFamilySupport` @ `0x181a1ea28`/`0x181a1f030` 添加 `Apple4..1 + Common1..2` 一致；最终二进制 `_nmb_device_family_waivers` 汇编实见 `cmp x20, #0x6`）。 | `3e027af88945433d74b44a7b95762410d499b2770e787640bcebea81577ce3c8` |
| [0003-ios16-quartzcore-and-renderbox.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/0003-ios16-quartzcore-and-renderbox.patch) | `NativeAdrenoMetalPlugin.mm`：把 24A446 专用内存读取/分支补丁限制在 `#if defined(__arm64e__)`，并在 `#elif < 170000` 设置 20H392 QuartzCore 环境变量 `CA_DISPLAY_EDR_HEADROOM=1`、`CA_FORCE_FP16_FRAMEBUFFER=0`、`CA_ALLOW_EDR_MIRRORING=0` 与 `CAEnableDeepFramebuffer=false`（20H392 无 `CA_FP16_MIN_HEADROOM`，`CADeviceIsVirtualized` 检查 `ChipID == 0xfe00` 而非 `d22ap` `0x8015`）。`NativeBridgeMetalFrontend.mm`：`quartzCoreCallers()` 切换到 20H392 `QuartzCore`（base `0x188284000`）偏移：`kDrawReturnOffset=0x47f64`（`MetalContext::draw` `0x1882cbf60` 调用 `create_pipeline_state` `0x188380b94` 返回地址）、`kCtxFlags0=0x1e0` / `kCtxFlags1=0xb14`（实见于 `0x1882c9dc4`/`0x1882c9dd0`）、`kDebugOptionsOffset=0x1e1df7762-0x188284000`（`_ca_debug_options[82..84]` = `CA_DISABLE_GENERIC_SHADERS..CA_DISABLE_PRECOMPILED_PIPELINES`）；保留 `RenderBox.framework` `Apple3+` 屏蔽注释以保持其走 `Common3` 兼容路径。 | `940e03314aaee456e2e30796a8f244ce16eb1608921169e5bb81648155e6611e` |

## 4. Deliverable (3): macOS VM 实编结果与环境说明

构建主机：`wh1stl3@192.168.194.129`（macOS `15.8.3` `24H241` x86_64，Apple Clang `17.0.0`，CommandLineTools `ld64 1167.5`，Rust `1.98.0-x86_64-apple-darwin` + `aarch64-apple-ios`，`meson 1.9.1`，`ninja`，`bison`，`glslangValidator`，`~/sdks/iPhoneOS16.5.sdk`）。说明：Windows 经 VMware `VMnet8` 可直连 `ssh.exe`/`scp.exe`（WSL 默认网络无法路由 `192.168.194.129:22`）。

| 步骤 | 命令（VM `cwd = ~/nuwa-gpu-ios16`） | 结果 | 实测输出与校验 |
| --- | --- | --- | --- |
| Turnip (`mesa`) | `python3 scripts/gpu/build-turnip-darwin.py --target ios16` | **PASS** | 基于 pinned `mesa@85fda3b36405bcaea8bffc64aa4f2651dc90770d` 与全部 17 个 `patches/mesa/*.patch`（通过 `validate_recorded_patches`）；产出 `libvulkan_freedreno.dylib` `17,911,568` B，导出 `_vk_icdGetInstanceProcAddr` 与 `_tu_darwin_*`，`LC_BUILD_VERSION` = `IOS minos 16.0 sdk 16.4`，plain `arm64`。 |
| Bridge (`metal2vulkan`) | `python3 scripts/gpu/build-adreno-metal-bridge.py --target ios16` | **PASS** | 基于 pinned `metal2vulkan@624bab3918de5b978e1101517abca2b4fa426565` 与全部 30 个 `drivers/AdrenoMetal/bridge/patches/*.patch`；LTO release 静态库 `libadreno_metal_bridge.a` `222,527,352` B，thin `arm64`。 |
| Plugin + Daemon | `python3 scripts/gpu/build-adreno-metal-plugin.py --target ios16 --no-replay` | **PASS** | 5 个 smoke shader 编译生成 `NativeTurnipShaders.h`（SPIR-V magic `0x07230203`）；`NativeAdrenoMetal`（`18,741,488` B，thin `arm64`，`IOS minos 16.0`，`MinimumOSVersion=16.0`）、stripped `libvulkan_freedreno.dylib`（`17,328,656` B）、`adrenoprobed`（`129,424` B，thin `arm64`，5 项 entitlements）均完成 4 KiB 页 ad-hoc 签名并通过 `codesign --verify --strict`。CDHashes：`431e2fd18afa5ff2ea2bd5c0e3a12c36f3d7de6a`（bundle）、`57d0c7192c5e92ca182e0da2a8def97f518851f4`（daemon）、`2bfbd9fc5310b83639c613e8a6517bddf3dfa301`（turnip）。 |

### 工具链与覆盖边界（诚实标注）

1. **`--no-replay` 模式**：本次插件构建传入 `--no-replay`（省略 `TurnipReplay.h` 离线前缀回放数据），因为 `gen-turnip-replay.py` 依赖主机侧 `--target host` Turnip 构建与 `/opt/homebrew/include` 下的 Vulkan 头文件（该 VM 无 Homebrew）。
2. **`spirv-val` / `glslc` 包装器**：VM 上既有的 `~/bin/glslc` 实为 `glslangValidator -V` 包装器，而 `~/bin/spirv-val` 为占位 `exit 0` 脚本；因此 5 个 smoke shader 经过了 `glslangValidator` 编译生成 SPIR-V，**未经过真实的 `spirv-val` 校验**。
3. **仅离线构建，未上机验证**：`NativeAdrenoMetal` 依赖 `IOKit.framework/Versions/A/IOKit` 等 SDK TBD install-name 仅做链接检查；`CA_DISPLAY_EDR_HEADROOM` 等环境变量在 `QuartzCore` `init_debug` (`0x1e1df76f0`) 若早于插件加载运行时的生效范围，以及 `MTLCompiler.framework` 实际拼接与渲染输出，均须在后续内核驱动就位后的实机阶段验证。
4. **`NativeAdrenoMetal.dSYM`（约 `200 MiB`）**：保留在 VM `~/nuwa-gpu-ios16/build/adreno-metal-plugin16/NativeAdrenoMetal.dSYM`，未拷入 `out/`。

## 5. Deliverable (4): 已回传产物与 SHA-256

全部产物及校验清单已从 VM 拷回 [out/gpu-ios16-20261214/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-ios16-20261214)（被 `.gitignore` 排除，不入库），并在 Windows 侧按 [SHA256SUMS](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-ios16-20261214/SHA256SUMS) 逐文件核对通过：

- `turnip/libvulkan_freedreno.dylib`（`17,911,568` B，unstripped）：`2719f3b202d6683995bc1fc14662d3dbedbc1fd9fd7612c8952dcc3a9c8e255b`
- `turnip/builtin-build-profile.json`（`2,006` B）：`ecc2020b44f60002ceee1c12cc199e9908223c8f36368fed0af7b4d2a69063a1`
- `bridge/libadreno_metal_bridge.a`（`222,527,352` B）：`85ec316a472895efafff66c14347d9ae6e75abd6975259a7b867e7373a8b14ef`
- `plugin/NativeAdrenoMetal.bundle/NativeAdrenoMetal`（`18,741,488` B）：`affb7cfd332006f867a042bd9fa266b1ee093db5974be724f461ce1be7ca45cd`
- `plugin/NativeAdrenoMetal.bundle/libvulkan_freedreno.dylib`（`17,328,656` B，stripped + 4K signed）：`053232ad10533d6d7cf43e4790343d21f5f4e33c1f75005f69f59564d87a8164`
- `plugin/NativeAdrenoMetal.bundle/Info.plist`（`622` B）：`52c9659d7d1da9a46aaed8030634cf466d87e89f0a405eeb9bd8925906b4beae`
- `plugin/adrenoprobed`（`129,424` B）：`7d1a22a6edc3230b66e386811357db5e32e00d5ddee75ef47f869867fe9b9b61`
- `plugin/trust.json`（`412` B）：`9ee684906fa08c6606e8b50606addb70d33b9d59d47175e12a59afa3b1141e43`
- 另含 `plugin/*.plist`、`plugin/NativeAdrenoMetal.bundle/{gpu-build.json,_CodeSignature/CodeResources}`、`bridge/Cargo.{toml,lock}` 与 `logs/{NativeTurnipShaders.h,build-ios16.log,mesa-tu-ios16-configure.log,mesa-tu-ios16-build.log}`，全部完整映射在 `SHA256SUMS`。

## 6. 下一步

1. 若需要真实的 `spirv-val` 校验或 `--replay`（`TurnipReplay.h`）构建支持，在 VM 用户态补装真实 `spirv-tools` 与 `--target host` Turnip + Vulkan 头文件后重跑 `build-adreno-metal-plugin.py --target ios16`。
2. 完成主机侧 `MetalVulkanProbe` 对 20H392 `QuartzCore`/`RenderBox` 模块的真实 SPIR-V 翻译抽样验证（见 [nuwa-air-coverage-20261214.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-air-coverage-20261214.md#L159-L160)）。
3. 待内核侧 `IOGPUFamily` / `Adreno740` 与主线交互前提就位后，再按 `make-gpu-addon.py` 与 `make-owner-trust-bundle.py` 生成基于 20H392 `prime-list.txt` 与 20H392 static/system trust bundle 的挂载载荷。
