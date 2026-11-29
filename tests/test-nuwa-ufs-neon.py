#!/usr/bin/env python3
"""Test the neutral UFS status row and the generated diagnostic labels.

Host-only: no kernel, package or device is built.  The old UFS survey rows and
their reads stay removed; cid/phase and the other status fields remain visible.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from generate_nuwa_postevent import generate as generate_postevent
from generate_r35_display_diag import generate, margin_display_header


def test_waitchain_layout(renderer, header, tmp):
    """Run the generated banner's real prefix, selection and margin helpers."""
    banner = renderer.index("static void crash_banner(")
    geom_start = renderer.index("  unsigned cols=display.width/", banner)
    prefix_start = renderer.index("  char rows[64][120];", geom_start)
    prefix_end = renderer.index("\n  if(__atomic_exchange_n(&exit_lock", prefix_start)
    select_start = renderer.index("static unsigned bp_banner_priority(")
    select_end = renderer.index("static unsigned bp_pix_rows(", select_start)
    header_start = header.index("#ifndef BP_MARGIN_ROWS\n")
    header_end = header.index("static void bp_clear(", header_start)
    assert "n=priority+bp_banner_select(rows+priority,n-priority,budget-priority);" in renderer
    assert "bp_row_y(&display,fit-n+i)" in renderer
    assert "line(37+i,evidence[i]" in renderer
    prelude = r'''
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Provider.h"
#include "Neon.h"
#define BP_COLS 120
static int PE_parse_boot_argn(const char *, void *out, size_t) {
  *static_cast<uint32_t *>(out) = 1;
  return 1;
}
extern "C" unsigned nuwa_ufs_neon_rows(char (*)[120], unsigned) __attribute__((weak));
#define NUWA_NEON_SETUP
#include "RetainedNeon.inc"
#undef NUWA_NEON_SETUP
#include "RetainedNeon.inc"
struct bp_display { unsigned width, height, scale; };
'''
    mocks = r'''
static_assert(BP_MARGIN_ROWS == 3u);
static void bp_v1_rows(char rows[3][BP_COLS]) {
  strcpy(rows[0],"D1"); strcpy(rows[1],"D2"); strcpy(rows[2],"D3");
}
static void bp_rg_row(char *row, size_t n) { snprintf(row,n,"RG"); }
static void bp_sb_row(char *row, size_t n) { snprintf(row,n,"SB 25:RUN"); }
volatile uint32_t nuwa_container_ready __attribute__((weak));
unsigned nuwa_ucrt_row(char *, size_t) __attribute__((weak));
unsigned nuwa_ucrt_row(char *, size_t) { return 0; }
unsigned nuwa_container_snapshot_row(unsigned, char *) __attribute__((weak));
unsigned nuwa_container_snapshot_row(unsigned, char *) { return 0; }
unsigned nuwa_mcm_row(char *, size_t) __attribute__((weak));
unsigned nuwa_mcm_row(char *, size_t) { return 0; }
// Suppress unrelated rows while testing UFS placement and margin geometry.
[[maybe_unused]] static unsigned nuwa_madf_row(char *, unsigned, unsigned) { return 0; }
[[maybe_unused]] static unsigned nuwa_sbu_rows(char (*)[120], unsigned, unsigned, unsigned) { return 0; }
[[maybe_unused]] static unsigned nuwa_sbf_row(char *, unsigned) { return 0; }
[[maybe_unused]] static unsigned nuwa_sbt_row(char *, unsigned, unsigned) { return 0; }
[[maybe_unused]] static unsigned bp_cli_row(char *, unsigned) { return 0; }
unsigned nuwa_dsv_row(char *, size_t) __attribute__((weak));
unsigned nuwa_dsv_row(char *, size_t) { return 0; }
[[maybe_unused]] static unsigned bp_bk_row(char *, unsigned, unsigned) { return 0; }
static unsigned nuwa_waitchain_rows(char (*rows)[120], unsigned cap, unsigned cols) {
  assert(cap >= 4 && cols == 79);
  strcpy(rows[0],"SBW 25 RECV"); strcpy(rows[1],"SBW1 >48");
  strcpy(rows[2],"SBW2 >51"); strcpy(rows[3],"SBW! t=1");
  return 4;
}
'''
    begin = r'''
static void test(unsigned requested_fit) {
  struct bp_display display = {1422, (requested_fit+6)*42, 3};
  [[maybe_unused]] unsigned now = 0;
'''
    end = r'''
  assert(fit == requested_fit && priority == 8 && n == 10 && !sgd_omitted);
  assert(!strcmp(rows[0],"D1") && !strcmp(rows[1],"D2") &&
         !strcmp(rows[2],"D3") && !strcmp(rows[3],"RG"));
  assert(!strcmp(rows[4],"SBW 25 RECV") && !strcmp(rows[5],"SBW1 >48") &&
         !strcmp(rows[6],"SBW2 >51") && !strcmp(rows[7],"SBW! t=1"));
  assert(!strcmp(rows[8],"IO cid=N261126A s=1 old=? rsr=?"));
  assert(!strcmp(rows[9],"SB 25:RUN"));
  n=priority+bp_banner_select(rows+priority,n-priority,budget-priority);
  assert(n == (budget < 10 ? budget : 10));
  if (budget >= 9) assert(!strcmp(rows[8],"SB 25:RUN"));
  if (budget >= 10) assert(!strcmp(rows[9],"IO cid=N261126A s=1 old=? rsr=?"));
  unsigned cell=14u*display.scale;
  unsigned title=bp_row_y(&display,fit-n-1);
  unsigned first=bp_row_y(&display,fit-n);
  assert(title >= 3u*cell && first == title+cell);
  for (unsigned i=0; i<n; ++i) {
    unsigned y=bp_row_y(&display,fit-n+i);
    assert(y == first+i*cell && y+cell <= display.height-3u*cell);
  }
  if (fit > 37) {
    assert(bp_row_y(&display,37) == 40u*cell);
    assert(bp_row_y(&display,37)+cell <= display.height-3u*cell);
  }
}
int main() {
  assert(neonBegin());
  test(20); // budget 8: the protected prefix fills the banner
  test(22); // budget 9: SB takes precedence over the IO row
  test(70); // budget 24: both SB and IO fit
  puts("UFS + SBW banner: 3-row margins, actual selection, budgets 8/9/24");
}
'''
    source = (prelude + header[header_start:header_end] + mocks +
              renderer[select_start:select_end] + begin +
              renderer[geom_start:prefix_start] + renderer[prefix_start:prefix_end] + end)
    src, exe = tmp / "waitchain-layout.cpp", tmp / "waitchain-layout"
    src.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I", ROOT / "package/nuwa-data-write", src, "-o", exe], check=True)
    subprocess.run([exe], check=True)


def main(build=None):
    inc = (ROOT / "package/nuwa-data-write/RetainedNeon.inc").read_text()
    driver = (ROOT / "scripts/build-nuwa-display-native.py").read_text()
    core = (ROOT / "package/boot-progress/BootProgressCore.h").read_text()
    assert re.search(r"#define\s+BP_COLS\s+120\b", core)
    for name in ("boot-progress", "boot-progress-r12"):
        renderer = (ROOT / "package" / name / "BootProgress.c").read_bytes()
        assert b"build_tag[0]" not in renderer
        assert b'" UniXNU live diagnostics  t=%us  crashes=%u exits=%u"' in renderer
    builder = runpy.run_path(str(ROOT / "scripts/build-boot-progress-nuwa.py"))
    assert builder["PINS"]["BootProgress.c"] == sha256(
        (ROOT / "package/boot-progress/BootProgress.c").read_bytes()).hexdigest()
    for gone in ("NEON HC", "NEON DEV", "NEON LU", "NEON MS", "NEON PL",
                 "probeNeon", "neonPre", "neonDesc", "neonMedia", "neonHc"):
        assert gone not in inc, gone
    assert 'snprintf(rows[0], 120, "%s s=%u old=? rsr=?", NuwaNeon::Identity, phase);' in inc
    assert "neonBegin" in inc and "nuwa_ufs_neon_rows" in inc
    for gone in ("probeNeon", "neonPre", "__atomic_load_n(&neonPhase"):
        assert gone not in driver, gone
    assert "probeUfsDescriptors();" in driver
    if build is not None:
        build_renderer = (build / "BootProgress.c").read_text()
        assert "nuwa_ufs_neon_rows(evidence,6)" in build_renderer and "line(37+i,evidence[i]" in build_renderer
        if "nuwa_waitchain_rows(rows+n,budget-n,cols)" in build_renderer:
            assert "nuwa_ufs_neon_rows(rows+n,64-n)" in build_renderer
            assert "bp_cr_rows(rows+n,budget-n)" in build_renderer
        else:
            assert "nuwa_ufs_neon_rows(rows,budget)" in build_renderer
            assert "bp_cr_rows(rows+neon,budget-neon)" in build_renderer
        assert not re.search(r'"NEON (HC|DEV|LU|MS|PL)', build_renderer)
        assert '"[nuwa-r35] t=' not in build_renderer
        assert '"[%s] %s",build_tag' not in build_renderer

    r35 = ROOT / "out/nuwa-cfx-r35l-copy-20261128"
    source = (r35 / "BootProgress.c").read_bytes()
    for smp in (False, True):
        for pix in (False, True):
            renderer = generate(source, mg_reset=True, smp_observe=smp, pixsig=pix)
            for gone in (b'"[nuwa-r35] t=', b'build_tag[0]?"  [":"",build_tag',
                         b'" LIVE rc=%s aff=%s %.8s'):
                assert gone not in renderer, gone
            assert b'"t=%us m=%llu np=%d' in renderer
            if smp:
                assert b'" LIVE rc=%s aff=%s %us C%u E%u"' in renderer
            else:
                assert b'" UniXNU live diagnostics  t=%us  crashes=%u exits=%u"' in renderer

    texts = []
    for v1 in (False, True):
        for sb_threads in (False, True):
            text, _ = generate_postevent(generate(source, mg_reset=True, pixsig=True),
                                         v1_nodur=v1, sb_threads=sb_threads)
            for gone in (b'"[V1-NODUR]', b'"[%s] %s",build_tag', b'" FUA-EXP-nodur"'):
                assert gone not in text, gone
            assert (b'NUWA-V1-DIAG-20261128' in text) == v1
            if v1:
                assert text.count(b"bp_v1_status_suffix(data,sizeof data);") == 2
                assert b'"DATA0 not run dur=?"' in text
                assert text.index(b"static void bp_v1_status_suffix(char *,size_t);") < text.index(
                    b"bp_v1_status_suffix(data,sizeof data);")
            texts.append(text)

    packer = runpy.run_path(str(ROOT / "scripts/package-nuwa-crashcap.py"))
    for function, marker, legacy in (
            ("require_retained_diagnostics", b"NUWA-V1-DIAG-20261128\0",
             b"[V1-NODUR] DATA0 not run\0"),
            ("require_ufs_status", b"IO cid=N261126A\0",
             b"NEON build=ufs-neon-20261126 cid=N261126A\0")):
        check = packer[function]
        check(marker, audit_only=False)
        check(legacy, audit_only=True)
        for kernel, audit_only in ((b"", False), (legacy, False), (b"", True)):
            try:
                check(kernel, audit_only=audit_only)
            except SystemExit:
                pass
            else:
                raise AssertionError(f"{function} accepted {kernel!r}, audit_only={audit_only}")

    harness = r'''
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Provider.h"
#include "Neon.h"
static unsigned requested;
static int PE_parse_boot_argn(const char *, void *out, size_t) {
  *static_cast<uint32_t *>(out) = requested;
  return requested != 0;
}
#define NUWA_NEON_SETUP
#include "RetainedNeon.inc"
#undef NUWA_NEON_SETUP
#include "RetainedNeon.inc"
int main() {
  char rows[1][120] = {};
  assert(!neonBegin() && !nuwa_ufs_neon_rows(rows, 1));
  requested = 1;
  assert(neonBegin() && !nuwa_ufs_neon_rows(rows, 0));
  assert(nuwa_ufs_neon_rows(rows, 1) == 1);
  assert(!strcmp(rows[0], "IO cid=N261126A s=1 old=? rsr=?"));
  neonPhase = UINT32_MAX;
  assert(nuwa_ufs_neon_rows(rows, 1) == 1);
  assert(!strcmp(rows[0], "IO cid=N261126A s=4294967295 old=? rsr=?"));
  assert(strlen(rows[0]) < sizeof rows[0]);
  puts(rows[0]);
}
'''
    with tempfile.TemporaryDirectory(prefix="nuwa-status-test-") as directory:
        tmp = Path(directory)
        if build is not None and "nuwa_waitchain_rows(rows+n,budget-n,cols)" in build_renderer:
            layout, header = build_renderer, (build / "BootProgressDisplay.h").read_text()
        else:
            fixture = runpy.run_path(str(ROOT / "tests/test-nuwa-waitchain-renderer.py"))
            layout = fixture["renderer"]()[1].decode()
            header = margin_display_header((r35 / "BootProgressDisplay.h").read_bytes()).decode()
        test_waitchain_layout(layout, header, tmp)
        src, exe = tmp / "status.cpp", tmp / "status"
        src.write_text(harness)
        subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I", ROOT / "package/nuwa-data-write", src, "-o", exe], check=True)
        subprocess.run([exe], check=True)
        assert b"IO cid=N261126A\0" in exe.read_bytes()
        renderer = tmp / "BootProgress.c"
        for text in texts:
            renderer.write_bytes(text)
            subprocess.run([sys.executable, "-B", ROOT / "scripts/test-nuwa-postevent.py",
                            "--renderer", renderer, "--build-dir", r35,
                            "--r35-dir", r35, "--source-only"], check=True)
    print("status row and generated diagnostic labels: PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path, nargs="?")
    parser.add_argument("base", type=Path, nargs="?")
    parser.add_argument("--fixtures", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    main(args.build.resolve() if args.build else None)
