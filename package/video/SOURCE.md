# `package/video` — Provenance & Licenses

1. `QcomIris/` (`include/*.h`, `src/*.c`, `kernel/IrisMedia.{h,cpp}`):
   - Source: `pubglite55-UniXNU-nuwa/drivers/QcomIris/`
   - License: `GPL-2.0-only`
2. `QcomIris/shim/` (`iris_instance.h`, `linux/types.h`) & `QcomIris/kernel/{VtWire.h,VtHost.cpp,VtParavirt.cpp}`:
   - Source: `pubglite55-UniXNU-nuwa/drivers/QcomIris/`
   - License: `BSD-2-Clause-Patent`
3. `QcomIris/deps/linux/drivers/media/platform/qcom/iris/` (`iris_vpu_buffer.c`, `iris_vpu_buffer.h`, `iris_hfi_gen1_defines.h`, `iris_hfi_gen2_defines.h`):
   - Source: Linux `v7.3.3` (`d50d994bffa3c7c6db2d8bc4c5f0c55e3f46b0cd`, fetched & SHA-256 verified via `QcomIris/tools/fetch-sources.py`)
   - License: `GPL-2.0-only`
4. `QcomRpmh.{h,c}`, `QcomMdt.{h,c}`, `QcomScm.h`, `AppsSmmuLock.h`, `NuwaVideoProbe.cpp` (adapted from `VideoProbe.cpp`), `NuwaVideoToolboxProbe.cpp` (adapted from `VideoToolboxProbe.cpp`):
   - Source: `pubglite55-UniXNU-nuwa/package/`
   - License: `BSD-2-Clause-Patent` / `GPL-2.0-only` (`NuwaVideoToolboxProbe.cpp`)
5. `Sm8550VideoCc.{h,c}`, `Sm8550AppsSmmu.{h,c}`:
   - Source: `UniXNU-sm8550-common/kits/Sm8550Platform/`
   - License: `GPL-2.0-only`
