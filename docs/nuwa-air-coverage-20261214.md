# 20H392 AIR 覆盖率分析：metal2vulkan / AirNir（2026-12-14）

状态：**self-checked, offline（主机侧静态规则交叉与 LLVM IR 取证，未独立复核；未构建或运行 `metal2vulkan` / `air_nir` 编译器，无设备操作、无刷机、无 `git commit`）**。

## 1. 输入、参考范围与复算命令

| 项 | 值 |
| --- | --- |
| 目标镜像 | `iPhone10,3` / `iOS 16.7.16`（`20H392`），`t8015`（`AGXMetalA11`） |
| 只读输入（GPU-A 产物） | [nuwa-metal-20h392-report.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-metal-20h392-20261214/nuwa-metal-20h392-report.json)（SHA-256 `f82c626f467b365f6a214f44ba165c4da910128c6a3b18e3fab405f84c6321f3`）、[air-modules.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-metal-20h392-20261214/air-modules.json)（SHA-256 `d54b53c51ff0ed29a6d336b603308015cf4aa1f5260d3f6143580c965dc9c742`）、`metallibs/`（142 个文件） |
| 覆盖率分析脚本 | [analyze-nuwa-air-coverage.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/analyze-nuwa-air-coverage.py) |
| JSON 输出（`out/` 被 gitignore） | [coverage-summary.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-air-coverage-20261214/coverage-summary.json)、[intrinsics-matrix.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-air-coverage-20261214/intrinsics-matrix.json)、[priority-frameworks.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-air-coverage-20261214/priority-frameworks.json) |
| `metal2vulkan` 源码状态 | **`bridge_source_present_in_workspace = false`**：`metal2vulkan` Rust crate 源码未提交/检出在当前工作区（`UniXNU/.cache/gpu-reference/metal2vulkan` 不存在）。规则依据为工作区内 [NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm)、[NativeMetalBridge.rs](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/bridge/NativeMetalBridge.rs)、[patches/](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/bridge/patches)（30 个补丁，含 `0008-llvm-bitreverse.patch` 与 `0010-core-image-kernel-libraries.patch`）以及 [gpu-metal-vulkan-inputs.json](file:///d:/Code/PortingiOS/UniXNU/scripts/data/gpu-metal-vulkan-inputs.json) 固定的上游提交 `steelbrain/metal2vulkan@624bab3918de5b978e1101517abca2b4fa426565` |
| 离线编译器基线参考 | [kits/AirNir](file:///d:/Code/PortingiOS/UniXNU/kits/AirNir)、[build-air-nir-host.py](file:///d:/Code/PortingiOS/UniXNU/scripts/build-air-nir-host.py)、[check-air-library-compiler.py](file:///d:/Code/PortingiOS/UniXNU/scripts/check-air-library-compiler.py)、[MetalVulkanProbe.rs](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/tools/MetalVulkanProbe.rs) |

复算命令（WSL，`cwd = /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa`）：

```sh
python3 -B -m py_compile scripts/analyze-nuwa-air-coverage.py
python3 -B scripts/analyze-nuwa-air-coverage.py --pretty
```

## 2. 总体覆盖率结论

### 2.1 语料规模与 `kits/AirNir` 基线

- **20H392 语料总量**：142 个 `.metallib` 文件（`mtlb` 130、`agx_runtime_blob` 5、`macho_applegpu` 4、`empty_mtlb` 3），**16,903** 个成功解码的 AIR bitcode 模块，**1,017** 个不重复 `air.*` intrinsic，共 **155,161** 次模块-intrinsic 出现。
  - Stage 分布：`kernel` 7,621、`visible` 5,283、`fragment` 1,769、`vertex` 1,080、`ci` 1,064、`library` 83、`intersection` 3。
  - Triple 分布：`air64-apple-ios16.7.0` 16,498、`air64-apple-ios16.4.0` 309、`air64-apple-ios15.0.0` 69、`air64_v25-apple-ios16.0.0` 14、`air64-apple-ios14.0.0` 13。
- **`kits/AirNir` 基线**：仅支持 `air.fma.v2f32` 与 `air.fast_saturate.f32`（2 / 1,017，对应 774 次模块出现），且硬性要求 `air64-apple-ios17.7.0` + `air.version == 2.6.0` + vertex/fragment + 无全局变量/函数常量/纹理/采样器/多基本块控制流。**20H392 通过门控的模块为 0 / 16,903**（即使忽略 triple 与 stage，也仅有 3,273 个模块只包含其子集，其中非空 `air.*` 调用仅 13 个模块），与 [gpu.md](file:///d:/Code/PortingiOS/UniXNU/docs/zh/porting/gpu.md#L144) 一致，运行时应走 `metal2vulkan` 的 AIR → SPIR-V → NIR → IR3 路径。

### 2.2 `metal2vulkan` 对 1,017 个 `air.*` Intrinsic 的覆盖矩阵

| 维度 | `supported` | `unsupported` | `unknown` | 合计 |
| --- | ---: | ---: | ---: | ---: |
| 不重复 `air.*` intrinsic | **996 (97.94%)** | **19 (1.87%)** | **2 (0.20%)** | **1,017** |
| 模块-intrinsic 出现次数 | **153,807 (99.13%)** | **54 (0.03%)** | **1,300 (0.84%)** | **155,161** |

按 lowering 约束细分（`coverage-summary.json`）：

| `lower_category` | 不重复数 | 模块出现次数 | 说明 |
| --- | ---: | ---: | --- |
| `supported_unconditional` | 858 | 149,940 | 直接解码并 lower（含 36 个 `i64` 算术，在 `!shaderInt64` 下可通过 `u32x2` 展开） |
| `supported_vk_feature_gated` | 74 | 724 | 需 Vulkan 特性或 workgroup 模拟：`Group` subgroup/quad 59（668）、`IndirectCommand` 8（26，需 BDA+Int64）、非 motion `Intersect` 6（18）及 `get_null_intersection_function_table` 1（12，需 `VK_KHR_ray_query`） |
| `supported_stage_gated` | 46 | 1,922 | 受限于 stage：`air.wg.barrier`（1,093）、显式 `Imageblock` 与 `write_imageblock_slice` 15、`Derivative` 16、`Fragment`（`discard_fragment`/`get_num_samples`）2 |
| `supported_canon_gated` | 14 | 814 | 需规范化消解：`is_uniform.*` 8（742，仅允许喂给被丢弃的 `llvm.assume`）、`AsyncCopy` 4（32，Kernel 字面参数）、`get_function_pointer_visible_function_table` / `is_null_visible_function_table` 2（40，需经 `MTLLinkedFunctions` devirt） |
| `supported_frontend_or_tile_gated` | 4 | 407 | `air.{load,store}.implicit_imageblock.{f32,v4f16}`；`metal2vulkan` 仅在 `TileRenderPipeline` 支持，且 [NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm#L2469-L2476) 显式禁用 tile shader |
| `unsupported_not_representable` | 14 | 38 | 全部为 motion ray tracing `air.intersect.*`（Vulkan `rayQuery` 不可表达，见于 `Applications/MTLReplayer.app/default.metallib`） |
| `unsupported_undecoded_feature:Imageblocks` | 5 | 16 | 全部为多采样 imageblock（`UNDECODED_FEATURES -> Feature::Imageblocks`，见于 `CoreRE.framework/default.metallib`） |
| `unknown_unlisted` | 2 | 1,300 | `air.floor.f64`（650）、`air.fmin.f64`（650），经直接 IR 验证均为未被引用的死 `linkonce_odr` 辅助函数（见第 4 节） |

按 AIR 族别（21 组，`air_family`）：`Math` 470（88,147）、`Convert` 205（35,326）、`Texture` 145（21,181）、`Group` 59（668）、`Atomic` 19（1,200）、`Pack` 17（174）、`Derivative` 16（185）、`SimdMatrix` 13（73）、`IsUniform` 8（742）、`IndirectCommand` 8（26）、`Imageblock` 7（604）、`BoolReduce` 6（2,039）、`AsyncCopy` 4（32）、`FunctionConstant` 4（1,126）、`Fragment` 3（214）、`FunctionTable` 3（52）、`Sync` 2（1,997）、`SimdgroupSize` 1（3）均 **100% 在解码/lowering 语法内**；仅 `Intersect`（20 中 6 支持、14 motion 不支持）、`UndecodedFeature`（5 个 MSAA imageblock 不支持）、`UnlistedUnknown`（2 个死 `f64` helper）存在缺口。

### 2.3 16,903 个模块的就绪度分布

| 模块就绪分类 | 模块数 | Stage 细分与说明 |
| --- | ---: | --- |
| `standalone_stage_intrinsics_supported` | **10,251** | `kernel` 7,406、`fragment` 1,768、`vertex` 1,077（全部 intrinsic 均可直接翻译，部分含 `CNST` 运行时函数常量） |
| `supported_vk_feature_gated` | **169** | `kernel` 165、`vertex` 3、`fragment` 1（依赖 Vulkan subgroup/quad、ray query 或 BDA+Int64） |
| `visible_link_or_stitch_only` | **5,283** | `visible`（`TYPE=4`，需经 `MTLLinkedFunctions` 链接或 `MTLCompilerService` 拼接） |
| `ci_kernel_requires_stitching` / `..._dead_f64_present` | **1,064** | `ci`（414 纯净 + 650 含死 `linkonce_odr` `f64` helper；`file_type=1`/`TYPE=5`，需 CoreImage DAG 拼接） |
| `dynamic_library_export` | **83** | `library`（`TYPE=3`：`CoreImage.metallib` 69 + `libtracepoint_rt_ios.metallib` 14） |
| `tile_kernel_blocked_in_frontend` | **8** | `kernel`（`QuartzCore` 4 + `CoreRE` 4，前端禁用 `supportsTileShaders`） |
| `unsupported` | **45** | `MTLReplayer.app/default.metallib` 41（`intersection` 3 + `kernel` 38）+ `CoreRE.framework/default.metallib` 4（`kernel` 4） |

## 3. 锁屏 / `backboardd` / `SpringBoard` 优先框架深度评估

重点关注到达锁屏交互所需的渲染、合成与 UI 相关框架（汇总于 [priority-frameworks.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-air-coverage-20261214/priority-frameworks.json)）：

### 3.1 `QuartzCore.framework/default.metallib`（141 模块）

- 容器属性：单切片 thin `MTLB` v2.7（`file_type=0` executable，141 个模块全部为 `air64-apple-ios16.7.0`；`CNST` 标记 6 个模块）。
- Intrinsic 覆盖：**120 / 120（100%）** 在 `metal2vulkan` 语法内（111 unconditional、6 stage-gated、2 vk-feature-gated、1 frontend/tile-gated）。
- 模块就绪度：
  - **134 / 134 全部 vertex（39）与 fragment（95）模块**均为 `standalone_stage_intrinsics_supported`。经 `llvm-dis` 14.0.0 验证，全部 141 个唯一 bitcode 模块均无 `llvm.*` intrinsic，无非 `linkonce_odr` 的 `double` 函数，无任何 `unsupported` / `unknown` intrinsic。
  - **2 个常规 kernel + 1 个 subgroup kernel**：`kernel` 共 7 个模块，其中 2 个无门控通过；`compute_apl_fast` 使用 `@air.simd_sum.v3f32`（需 subgroup 或 workgroup 模拟）。
  - **4 个 tile kernel 被前端策略阻止**：`tile_downsample_1/2/4/8` 在 `!air.kernel` 中使用 `!"air.imageblock", !"implicit"` 与 `@air.load.implicit_imageblock.v4f16`。[NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm#L2469-L2476) 不提供 tile shader / Apple4+ 家族，预热或渲染若触发将跳过/拒绝，不阻碍非 tile 主路径。

### 3.2 `RenderBox.framework/default.metallib`（47 模块）

- 容器属性：`MTLB` v2.7 `executable`（18 `vertex` + 29 `fragment`，`air64-apple-ios16.7.0`，其中 **34 / 47** 含 `CNST` 运行时函数常量）。
- 覆盖与 IR 核对：**66 / 66（100%）** intrinsic 受支持（63 unconditional + 3 fragment stage-gated：`air.discard_fragment` 18 模块、`air.fwidth.f32` 6 模块、`air.fwidth.f16` 2 模块），**47 / 47（100%）** 模块 `standalone_stage_intrinsics_supported`。`llvm-dis` 验证所有模块仅使用 `llvm.fmuladd.*` 与 `llvm.lifetime.{start,end}.p0i8`，无 `double` 强定义。
- 运行时注意：需通过 `MTLFunctionConstantValues`（及 `PrimeShaders` 中的 `zeroRestFunction` 机制）注入 34 个函数的常量；另外 [NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm#L4517-L4521) 已针对 `/RenderBox.framework/` 保留 Apple3+ 家族查询屏蔽，RenderBox 动态 `custom_blend` 亦依赖 `newLibraryWithStitchedDescriptor:` 拼接路径。

### 3.3 `CoreImage` 生态（23 个 `.metallib`，共 2,583 模块）

含 `CoreImage.framework/` 下 20 个文件、`CoreImage/PortraitFilters.cifilter/` 下 2 个文件以及 `CCPortrait.bundle/CoreImageKernels.ci.metallib`：

1. **可直接编译的 `executable` kernel 库（6 个，403 模块，100% intrinsic 支持）**：
   - `CoreImage/default.metallib`（58 kernel，`CNST`: 3，103/103 intrinsic，58/58 standalone）
   - `PortraitFilters/default.metallib`（36 kernel，66/66 intrinsic，36/36 standalone）
   - 4 个 `*_archive.metallib`（`air64-apple-ios16.4.0`：`photo_style_archive` 19、`portrait_filters_archive` 75、`portrait_filters_fullsize_archive` 187、`redeye_repair_archive` 28）：309 个模块中 289 个 standalone、20 个使用 `air.simd_shuffle_down.v2f32`（`supported_vk_feature_gated`）。
2. **`ci_kernels`（`file_type=1`，`TYPE=5` `!air.ci`：6 个库，共 1,047 模块，加 `CoreUI/default.metallib` 17 模块共计 1,064）**：
   - `ci_filters.metallib`（550）、`ci_stdlib.metallib`（192）、`ci_stdlib_h.metallib`（192）、`CIPortraitBlurV2.metallib`（36）、`CIPortraitBlurV3.metallib`（7）、`CCPortrait/CoreImageKernels.ci.metallib`（64）。
   - `0010-core-image-kernel-libraries.patch` 已放行 `file_type=1` 容器加载并将 `TYPE=5` 条目从普通函数表隐藏；前端通过 `externFunctionNames` 与 `newLibraryWithStitchedDescriptor:` 经 `MTLCompiler.framework`（`codeGenRequest(14)`）动态拼接成标准 `MTLB` 再交给 `metal2vulkan`。其中 `ci_stdlib{,_h}` 含 192 个共享模块的 `air.store.implicit_imageblock.v4f16`（tile 专用，仅 tile 拼接路径会用到）。
3. **可拼接 `visible` 库（6 个，`TYPE=4`，1,070 模块）**：
   - `ci_filters_stitchable`（505）、`ci_stdlib_stitchable`（194）、`ci_stdlib_stitchable_h`（194）、`CIPortraitBlurStitchableV2`（35）、`CIPortraitBlurStitchableV3`（7）、`portrait_filters`（135）。全部可通过拼接或 `MTLLinkedFunctions` 消解（`ci_stdlib_stitchable{,_h}` 各有 1 个函数提及 `store.implicit_imageblock.v4f16`）。
4. **动态库 `CoreImage.metallib`（`file_type=2` `dynamic`，`TYPE=3`，69 模块，`MTLB` v2.6，`air64-apple-ios15.0.0`）**：
   - **31 / 31 intrinsic 全支持**，但 [NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm#L4249-L4252) 当前对 `MTLLibraryTypeDynamic` 返回 `MTLLibraryErrorUnsupported`，且未暴露 `newDynamicLibrary:`；若 20H392 运行时尝试加载 `CoreImage.metallib` 为动态库而非使用其他打包库，需要补接 `metal2vulkan::DynamicLibrary` 前端暴露。
5. **AppleGPU 专用 Mach-O（4 个 `*_archive_bin.metallib`）**：0 个 AIR 模块，Adreno 路径不使用。

### 3.4 其余 UI / 锁屏相关 `.metallib`

| 路径（均 `MTLB` v2.7，`air64-apple-ios16.7.0`） | 模块数 | Stage | 覆盖率与状态 |
| --- | ---: | --- | --- |
| `AppleMetalGLRenderer.bundle/default.metallib` | 274 | vertex 3 / fragment 271 | 21/21 intrinsic，274/274 standalone |
| `PrivateFrameworks/SiriUICore.framework/default.metallib` | 20 | kernel 1 / vertex 9 / fragment 10 | 48/48 intrinsic（`CNST`: 1），20/20 standalone |
| `PrivateFrameworks/CoreUI.framework/default.metallib` | 17 | ci 17 | 12/12 intrinsic，须经 CI DAG 拼接 |
| `PrivateFrameworks/LocalAuthenticationPrivateUI.framework/default.metallib` | 12 | kernel 4 / vertex 7 / fragment 1 | 19/19 intrinsic，12/12 standalone |
| `PrivateFrameworks/MediaCoreUI.framework/default.metallib` | 11 | vertex 5 / fragment 6 | 11/11 intrinsic，11/11 standalone |
| `PrivateFrameworks/PridePoster.framework/default.metallib` | 8 | kernel 2 / vertex 3 / fragment 3 | 21/21 intrinsic，8/8 standalone |
| `PrivateFrameworks/ClockKitUI.framework/default.metallib` | 3 | kernel 3 | 14/14 intrinsic，3/3 standalone |
| `PrivateFrameworks/TextInputUI.framework/default.metallib` | 2 | vertex 1 / fragment 1 | 1/1 intrinsic，2/2 standalone |
| `UIKit.framework/PlugIns/com.apple.UIKit.ColorPicker.appex/default.metallib` | 2 | vertex 1 / fragment 1 | 2/2 intrinsic，2/2 standalone |

## 4. 全部 `unsupported` 与 `unknown` Intrinsic 明细（21 / 1,017）

全语料 155,161 次模块-intrinsic 出现中，**没有任何一个缺失 intrinsic 落入 `QuartzCore`、`RenderBox` 或核心桌面 UI 路径的常规着色器**。

### 4.1 全部 19 个 `unsupported` Intrinsic（共 54 次出现，45 个模块）

1. **14 个 Motion Ray-Tracing Intrinsic（38 次出现，全部位于 `Applications/MTLReplayer.app/default.metallib` `kernel`）**：Vulkan `rayQuery` 不支持图元/实例运动模糊光追（`NotRepresentable`）：
   - 出现 4 次（5 个）：`air.intersect.instancing.instance_motion`、`air.intersect.instancing.primitive_motion`、`air.intersect.instancing.primitive_motion.instance_motion`、`air.intersect.instancing.triangle_data.instance_motion`、`air.intersect.instancing.triangle_data.primitive_motion.instance_motion`
   - 出现 2 次（9 个）：`air.intersect.instancing.triangle_data.primitive_motion`、`air.intersect.instancing.triangle_data.world_space_data.instance_motion`、`air.intersect.instancing.triangle_data.world_space_data.primitive_motion`、`air.intersect.instancing.triangle_data.world_space_data.primitive_motion.instance_motion`、`air.intersect.instancing.world_space_data.instance_motion`、`air.intersect.instancing.world_space_data.primitive_motion`、`air.intersect.instancing.world_space_data.primitive_motion.instance_motion`、`air.intersect.primitive_motion`、`air.intersect.triangle_data.primitive_motion`
   - 同在 `MTLReplayer` 的 3 个 `intersection` stage 模块亦为 `unsupported`。
2. **5 个多采样 Imageblock Intrinsic（16 次出现，全部位于 `CoreRE.framework/default.metallib` `kernel`，4 个模块）**：在 `metal2vulkan-air` 中列为 `UNDECODED_FEATURES -> Feature::Imageblocks`：
   - `air.get_imageblock_num_colors`（4）
   - `air.get_color_coverage_mask`（3）
   - `air.get_imageblock_samples`（3）
   - `air.store.implicit_imageblock.mask.f32`（3）
   - `air.store.implicit_imageblock.mask.v4f16`（3）

### 4.2 全部 2 个 `unknown` Intrinsic（各 650 次出现，已被 IR 验证为死代码）

- `air.floor.f64`（650 次）与 `air.fmin.f64`（650 次），仅出现在 3 个 `ci_kernels` 单模块库中：`CoreImage/ci_filters.metallib`（550 条目共享 1 个 bitcode 模块）、`CCPortrait.bundle/CoreImageKernels.ci.metallib`（64 条目共享 1 个模块）、`CoreImage/CIPortraitBlurV2.metallib`（36 条目共享 1 个模块）。
- **LLVM IR 实证（`llvm-dis` 14.0.0）**：对上述 3 个库去重后的全部 bitcode 模块进行定义与调用图检查：
  - `non_linkonce_double = 0`（无任何非 `linkonce_odr` 函数签名使用 `double`）；
  - `@air.floor.f64` 与 `@air.fmin.f64` 仅在 `linkonce_odr` 函数 `@_Z13_target_floord` 和 `@_Z11_target_mindd` 内调用；
  - 从全部非 `linkonce_odr` 定义出发的传递调用图结果显示 `reachable_from_strong = False`，即二者在规范化裁剪死 `linkonce_odr` 函数后会直接消除，不触发翻译失败。

## 5. Step (3) 主机侧离线编译尝试与阻塞点

- **执行结果**：`attempted = false`，`feasible_without_device_in_current_env = false`（未完成对 `QuartzCore/default.metallib` 等模块的实际 SPIR-V / NIR 编译抽样验证）。
- **具体阻塞**：
  1. **本机 Windows / WSL 环境缺少依赖**：无 Rust `1.98` 工具链（`cargo`/`rustc`）与 `spirv-val`（[MetalVulkanProbe.rs](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/tools/MetalVulkanProbe.rs) / [probe-metal-vulkan-host.py](file:///d:/Code/PortingiOS/UniXNU/scripts/probe-metal-vulkan-host.py) 所需）；无 LLVM `23.1.3`（WSL 仅装有 Ubuntu LLVM `14.0.0`，[build-air-nir-host.py](file:///d:/Code/PortingiOS/UniXNU/scripts/build-air-nir-host.py#L46-L47) 强制检查 `23.1.3`）；无 Apple iOS SDK / Xcode，且工作区未检出 `metal2vulkan` 源码。
  2. **macOS VM（`wh1stl3@192.168.194.129`）当前子代理环境不可认证**：TCP 22 端口可达，但 `MACVM_PW` 环境变量在 Windows 与 WSL 中均为未设置（`False`），无密码 SSH key 认证返回 `Permission denied (publickey,password,keyboard-interactive)`。

## 6. 对 20H392 锁屏图形路径的适配工作量估计

就 AIR 翻译器核心而言，**`metal2vulkan` 对到达锁屏（`backboardd` / `SpringBoard` / `QuartzCore` / `RenderBox` / `CoreUI` / `PridePoster` / `SiriUICore` / `TextInputUI` / `LocalAuthenticationPrivateUI`）几乎无需新增任何 `air.*` intrinsic 实现**。真正需要投入的适配集中在桥接前端与 20H392 OS 接口对齐：

1. **ObjC ABI 与驱动发现适配（必须，中等工作量）**：
   - 如 [nuwa-metal-20h392-20261214.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-metal-20h392-20261214.md#L60-L68) 与 [NativeBridgeMetalFrontend.mm](file:///d:/Code/PortingiOS/UniXNU/drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm#L4578) 所示，目前 iOS 17 前端硬编码校验 `_MTLDevice` 实例大小为 `536` 字节，而 20H392 为 **`528` 字节 / 523 个实例方法**；同时核对 `AGXMetalA11` dyld cache 发现契约与 `IOAcceleratorES` ABI。
2. **20H392 上 `MTLCompiler.framework` 拼接与 `CoreImage.metallib` 确认（小至中等工作量）**：
   - 验证 iOS 16.7.16 的 `MTLCompiler.framework` 能否正常响应 `NativeBridgeMetalFrontend.mm` 的 `codeGenRequest(14)` 请求格式（尤其核对 `nums`/`ptfm`/`arid` 尾标在 iOS 16 `MTLCompilerObject::stitchFunctionDag` 上的兼容性，供 `CoreImage` 与 `RenderBox` `custom_blend` 使用）。
   - 若 20H392 启动链路中 `CoreImage` 实际调用 `newDynamicLibrary:` 加载 `CoreImage.metallib`（`file_type=2`, `TYPE=3`），需在 `NativeBridgeMetalFrontend.mm` 补接 `metal2vulkan::DynamicLibrary` 接口。
3. **20H392 着色器预热清单与包格式兼容（小工作量）**：
   - 为 20H392 生成专属 `prime-list.txt`（[gpu.md](file:///d:/Code/PortingiOS/UniXNU/docs/zh/porting/gpu.md#L149-L165)），避免扫描 `agx_runtime_blob`（5 个）与 `macho_applegpu`（4 个）；`QuartzCore/default.metallib` 为单切片 thin `MTLB`，`NativeMetalBridge.rs::air_slice` 已原样兼容；预期跳过 `tile_downsample_1/2/4/8`。
4. **主机实编抽样回归（环境就绪后立即补齐）**：
   - 接入 `MACVM_PW` 在 macOS VM 上按 [probe-metal-vulkan-host.py](file:///d:/Code/PortingiOS/UniXNU/scripts/probe-metal-vulkan-host.py) 编译 `MetalVulkanProbe`，对 20H392 提取出的 `QuartzCore`（141 模块）与 `RenderBox`（47 模块）实测翻译并通过 `spirv-val`，把本文结论从静态规则核对推进到 SPIR-V 验证通过。
