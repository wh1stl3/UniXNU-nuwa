#!/usr/bin/env python3
"""Cross-compile UniXNU/Ath12kWifi (Linux v7.0.14 ath12k + mac80211 + cfg80211) for nuwa (arm64-apple-ios16.0).

Adapted from pubglite55-UniXNU-nuwa/scripts/build-ath12k-wifi.py (BSD-2-Clause-Patent) for WSL Linux LLVM 24.
Usage: build-nuwa-ath12k-wifi.py [module_dir] [output_dir]
"""
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
DEFAULT_MODULE = DEVICE / ".bk-cache/ath12k-work/Ath12kWifi"
DEFAULT_OUT = DEVICE / ".bk-cache/ath12k-work/out-ios16"

LLVM_BIN = Path("/opt/unixnu-linux/llvm/bin")
CLANG = str(LLVM_BIN / "clang")
LLVM_NM = "/usr/bin/llvm-nm"
LLVM_OBJCOPY = "/usr/bin/llvm-objcopy"
TRIPLE = "arm64-apple-ios16.0"


def main() -> None:
    module = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else DEFAULT_MODULE.resolve()
    out = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else DEFAULT_OUT.resolve()
    out.mkdir(parents=True, exist_ok=True)
    (out / "build-report.json").unlink(missing_ok=True)
    raw = out / "raw"
    raw.mkdir(exist_ok=True)

    if not (module / "out/ath12k-src/mac.c").is_file():
        subprocess.run(["bash", str(module / "tools/prepare.sh")], cwd=module, check=True)

    resource = subprocess.run([CLANG, "-print-resource-dir"], check=True, capture_output=True, text=True).stdout.strip() + "/include"
    flags = [
        "-target", TRIPLE, "-mkernel", "-O2", "-g0", "-ffreestanding", "-fno-builtin",
        "-fno-common", "-fno-strict-aliasing", "-fwrapv", "-fno-stack-protector",
        "-Wno-incompatible-pointer-types", "-Wno-error", "-fno-delete-null-pointer-checks",
        "-mgeneral-regs-only", "-momit-leaf-frame-pointer", "-std=gnu11", "-w",
        "-DCONFIG_CFG80211=1", "-DCONFIG_MAC80211=1", "-DCONFIG_ATH12K_DEBUG=1",
        "-DCONFIG_MAC80211_STA_HASH_MAX_SIZE=0", '-DCONFIG_MAC80211_RC_DEFAULT=""',
        f"-fmacro-prefix-map={module}=ath12k",
        "-nostdinc", "-isystem", str(module / "shim/libc"), "-isystem", resource,
        "-include", "lx_pci.h",
        "-I", str(module / "shim/include"), "-I", str(module / "include"),
        "-I", str(module / "out/pinned"), "-I", str(module / "src"),
        "-I", str(module / "out"),
    ]
    trees = {
        "ath12k": ["-I", str(module / "out/ath12k-src"), "-I", str(module / "out/ath12k-src/wifi7")],
        "mhi": ["-I", str(module / "out/mhi-src")],
        "qmi": ["-I", str(module / "out/os-src")],
        "mac80211": ["-I", str(module / "out/mac80211")],
        "cfg80211": ["-I", str(module / "out/cfg80211")],
        "generated": ["-I", str(module / "out/cfg80211")],
        "crypto": ["-I", str(module / "shim/crypto"), "-I", str(module / "out/crypto")],
    }

    jobs = []
    for line in (module / "tools/sources.txt").read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        tree, _, name = line.partition(":") if ":" in line else ("", "", line)
        if tree == "ath12k":
            src = module / "out/ath12k-src" / name
        elif tree == "mhi":
            src = module / "out/mhi-src" / name
        elif tree == "qmi":
            src = module / "out/os-src" / name
        elif tree in ("mac80211", "cfg80211", "crypto"):
            src = module / "out" / tree / name
        elif tree == "generated":
            src = module / "out" / name
        else:
            src = module / name
        obj = out / (("w7_" if "/wifi7/" in str(src) else (tree + "_" if tree else "")) + src.stem + ".o")
        extra = trees.get(tree, trees["ath12k"] if name.startswith("src/") else [])
        if name.startswith("src/nw_cfg80211_"):
            extra = trees["cfg80211"]
        if name == "src/nw_fils.c":
            extra = trees["mac80211"]
        if name == "src/nw_crypto_mac80211.c":
            extra = trees["crypto"] + trees["mac80211"]
        if tree == "crypto" and name == "aes-siv.c":
            extra = [*extra, "-Daes_siv_encrypt=nw_aes_siv_encrypt", "-Daes_siv_decrypt=nw_aes_siv_decrypt"]
        jobs.append((src, obj, extra))

    def build_one(job):
        src, obj, extra = job
        raw_obj = raw / obj.name
        dep = raw_obj.with_suffix(".d")
        ident = raw_obj.with_suffix(".inputs.json")
        cmd = [CLANG, "-c", *extra, *flags, "-MD", "-MF", str(dep), str(src), "-o", str(raw_obj)]
        if raw_obj.exists() and ident.exists():
            rec = json.loads(ident.read_text())
            if (
                rec.get("schema") == 1
                and rec.get("command") == cmd
                and rec.get("object_sha256") == hashlib.sha256(raw_obj.read_bytes()).hexdigest()
                and all(
                    Path(p).is_file() and hashlib.sha256(Path(p).read_bytes()).hexdigest() == d
                    for p, d in rec.get("dependencies", {}).items()
                )
            ):
                return raw_obj
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.stderr.write(r.stderr)
            raise SystemExit(f"compile failed: {src}")
        hdrs = shlex.split(dep.read_text().replace("\\\n", "").partition(":")[2])
        ident.write_text(json.dumps({
            "schema": 1,
            "command": cmd,
            "object_sha256": hashlib.sha256(raw_obj.read_bytes()).hexdigest(),
            "dependencies": {str(Path(p).absolute()): hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in hdrs},
        }, sort_keys=True) + "\n")
        return raw_obj

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 8) as pool:
        raw_objects = list(pool.map(build_one, jobs))

    keep = {
        "_nw_wifi_start", "_nw_wifi_step", "_nw_wifi_stop", "_nw_wifi_stats",
        "_nw_wifi_set_events", "_nw_wifi_scan", "_nw_wifi_scan_frequencies",
        "_nw_wifi_bss_count", "_nw_wifi_bss_get", "_nw_wifi_connect",
        "_nw_wifi_disconnect", "_nw_wifi_tx", "_nw_wifi_status_get", "_nw_wifi_where",
        "_nw_wifi_power", "_nw_wifi_tx_packet", "_nw_wifi_link_state",
        "_nw_wifi_tx_reasons", "_nw_wifi_buffer_stats_get",
        "_nw_wifi_buffer_pool_configure", "_nw_wifi_buffer_pool_trim",
        "_nw_wifi_irq_mode", "_nw_wifi_irq_pending", "_nw_wifi_wait_ms", "_nw_wifi_poll",
        "_nw_wifi_control_transport_set", "_nw_wifi_control_attach",
        "_nw_wifi_control_detach", "_nw_wifi_control_receive",
        "_nw_wifi_control_writable", "_nw_wifi_control_stats_get",
        "_nw_wifi_set_platform", "_nw_wifi_phy_status_get",
        "_nw_wifi_mhi_suspend", "_nw_wifi_mhi_resume",
        "_nw_awdl_mgmt_rx_hook",
    }

    objs = [o for _, o, _ in jobs]
    names = set()
    for ro in raw_objects:
        r = subprocess.run([LLVM_NM, "-g", "--defined-only", str(ro)], check=True, capture_output=True, text=True)
        for line in r.stdout.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2] not in keep:
                names.add(parts[2])

    mapping = out / "rename.txt"
    mapping.write_text("".join(f"{n} _nwk{n}\n" for n in sorted(names)))

    def rename_one(obj: Path):
        shutil.copyfile(raw / obj.name, obj)
        subprocess.run([LLVM_OBJCOPY, f"--redefine-syms={mapping}", str(obj)], check=True)

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 8) as pool:
        list(pool.map(rename_one, objs))

    (out / "build-report.json").write_text(json.dumps({
        "runtime": "mainline",
        "triple": TRIPLE,
        "object_count": len(objs),
        "renamed_symbols": len(names),
        "source_identity": json.loads((module / "out/source-identity.json").read_text()),
    }, indent=2) + "\n")
    print(f"BUILT {len(objs)} Ath12kWifi objects ({len(names)} symbols isolated with _nwk) -> {out}")


if __name__ == "__main__":
    main()
