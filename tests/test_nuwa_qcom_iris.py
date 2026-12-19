#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host ASan+UBSan tests for QcomRpmh, QcomMdt, and QcomIris core/HFI/session/MMU."""

from pathlib import Path
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]
VID = REPO / "package/video"
IRIS_INC = VID / "QcomIris/include"
IRIS_SRC = VID / "QcomIris/src"
IRIS_SHIM = VID / "QcomIris/shim"
IRIS_LINUX = VID / "QcomIris/deps/linux/drivers/media/platform/qcom/iris"
SMMU_INC = REPO / "../../UniXNU/kits/ArmSmmu4K/include"

C_TEST = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "QcomRpmh.h"
#include "QcomMdt.h"
#include "QcomScm.h"
#include "QcomIrisHfi.h"
#include "QcomIrisVpu.h"
#include "QcomIrisIova.h"

int main(void) {
  // 1. QcomRpmh ARC level lookup (NOM=256 -> hlvl index) & TCS encoding.
  QcomRpmhResource res = {};
  res.address = 0x10000u;
  res.levels[0] = 0u;
  res.levels[1] = 64u;
  res.levels[2] = 128u;
  res.levels[3] = 256u;
  res.levels[4] = 320u;
  res.level_count = 5u;
  uint32_t lvl = 0u;
  assert(qcom_rpmh_level_index(&res, 256u, &lvl) == QcomRpmhOk);
  assert(lvl == 3u);
  assert(qcom_rpmh_level_index(&res, 1000u, &lvl) == QcomRpmhOk);
  assert(lvl == 4u);

  const QcomRscLayout layout = qcom_rsc_layout(0x00030000u);
  QcomRpmhWrite writes[16];
  uint32_t addr = res.address, val = lvl;
  unsigned n = qcom_rpmh_active_request(&layout, 2u, &addr, &val, 1u, writes, 16u);
  assert(n > 0u && n <= 16u);
  assert(qcom_rpmh_finish(&layout, 2u, writes, 16u) > 0u);

  // 2. QcomScm PAS 9 function id & arginfo encoding.
  assert(qcom_scm_fn(QCOM_SCM_SVC_PIL, QCOM_SCM_PAS_INIT_IMAGE) != 0u);
  assert((qcom_scm_args(2u, QCOM_SCM_VAL, QCOM_SCM_RW, 0u) & 0xfu) == 2u);

  // 3. QcomIris IOVA allocator + HFI queue region sizing.
  assert(qcom_iris_uc_region_size() >= QCOM_IRIS_QUEUE_BYTES);
  struct qcom_iris_iova iova = {};
  qcom_iris_iova_init(&iova, 0x10000000u, 0x20000000u);
  uint32_t a1 = qcom_iris_iova_alloc(&iova, 0x10000u, 0x10000u);
  assert(a1 != 0u && (a1 & 0xffffu) == 0u);
  uint32_t a2 = qcom_iris_iova_alloc(&iova, 0x20000u, 0x10000u);
  assert(a2 != 0u && a2 >= a1 + 0x10000u);
  assert(qcom_iris_iova_free(&iova, a1, 0x10000u));
  assert(qcom_iris_iova_free(&iova, a2, 0x20000u));
  assert(iova.allocated == 0u);

  // 4. QcomMdt rejects empty/invalid ELF safely.
  QcomMdtImage img = {};
  assert(qcom_mdt_parse(&img, 16u, NULL, NULL) != QcomMdtOk);

  printf("NUWA_QCOM_IRIS_HOST_TESTS_PASS\n");
  return 0;
}
'''


def main():
    with tempfile.TemporaryDirectory() as d:
        c_path = Path(d) / "test_iris.c"
        exe_path = Path(d) / "test_iris"
        c_path.write_text(C_TEST, encoding="utf-8")
        srcs = [
            str(c_path),
            str(VID / "QcomRpmh.c"),
            str(VID / "QcomMdt.c"),
            str(IRIS_SRC / "IrisHfi.c"),
            str(IRIS_SRC / "IrisIova.c"),
            str(IRIS_SRC / "IrisBuffers.c"),
            str(IRIS_SRC / "IrisSystem.c"),
            str(IRIS_LINUX / "iris_vpu_buffer.c"),
        ]
        subprocess.run(
            [
                "clang", "-std=gnu11", "-O1", "-g",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                "-I", str(VID),
                "-I", str(IRIS_INC),
                "-I", str(IRIS_SHIM),
                "-I", str(IRIS_LINUX),
                "-I", str(IRIS_SRC),
                "-I", str(SMMU_INC),
                *srcs, "-o", str(exe_path),
            ],
            check=True,
        )
        out = subprocess.check_output(["setarch", "x86_64", "-R", str(exe_path)], text=True)
        assert "NUWA_QCOM_IRIS_HOST_TESTS_PASS" in out
        print(out.strip())


if __name__ == "__main__":
    main()
