#!/usr/bin/env python3
"""Rebuild bsd/netinet/{tcp_log,udp_log}.o leaf objects with XNU 11417
DEVELOPMENT network log spam silenced while keeping runtime sysctl switches.

Zero extra warning-suppression flags; zero full xnu-objects rebuild required.
"""

import json
import os
from pathlib import Path
import subprocess


UNITS = (
    ("tcp_log", "bsd/netinet/tcp_log.c"),
    ("udp_log", "bsd/netinet/udp_log.c"),
)


def replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise ValueError(f"{label} source anchor expected 1 match, got {count}: {old.splitlines()[0]}")
    return text.replace(old, new, 1)


def stage_tcp_log(text: str) -> str:
    text = replace_once(
        text,
        "#if (DEVELOPMENT || DEBUG)\n"
        "#define TCP_LOG_ENABLE_DEFAULT \\\n"
        "    (TLEF_CONNECTION | TLEF_DST_LOCAL | TLEF_DST_GW | \\\n"
        "    TLEF_DROP_NECP | TLEF_DROP_PCB | TLEF_DROP_PKT | \\\n"
        "    TLEF_SYN_RXMT | TLEF_LOG)\n"
        "#else /* (DEVELOPMENT || DEBUG) */\n"
        "#define TCP_LOG_ENABLE_DEFAULT \\\n"
        "    (TLEF_CONNECTION | TLEF_DST_LOCAL | TLEF_DST_GW | \\\n"
        "    TLEF_DROP_NECP)\n"
        "#endif /* (DEVELOPMENT || DEBUG) */\n",
        "#define TCP_LOG_ENABLE_DEFAULT 0 /* nuwa #46: quiet by default; use sysctl net.inet.tcp.log.enable */\n",
        "tcp_log.c:TCP_LOG_ENABLE_DEFAULT",
    )
    return replace_once(
        text,
        "#if (DEVELOPMENT || DEBUG)\n"
        "#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT (0xfffffffe & ~BIT(IFNET_FAMILY_LOOPBACK))\n"
        "#else /* (DEVELOPMENT || DEBUG) */\n"
        "#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT 0\n"
        "#endif /* (DEVELOPMENT || DEBUG) */\n",
        "#define TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT 0 /* nuwa #46: quiet by default */\n",
        "tcp_log.c:TCP_LOG_THFLAGS_IF_FAMILY_DEFAULT",
    )


def stage_udp_log(text: str) -> str:
    return replace_once(
        text,
        "#if (DEVELOPMENT || DEBUG)\n"
        "#define UDP_LOG_ENABLE_DEFAULT \\\n"
        "    (ULEF_CONNECT | ULEF_DST_LOCAL | ULEF_DST_GW)\n"
        "#else /* (DEVELOPMENT || DEBUG) */\n"
        "#define UDP_LOG_ENABLE_DEFAULT \\\n"
        "    (ULEF_CONNECT | ULEF_DST_LOCAL | ULEF_DST_GW)\n"
        "#endif /* (DEVELOPMENT || DEBUG) */\n",
        "#define UDP_LOG_ENABLE_DEFAULT 0 /* nuwa #46: quiet by default; use sysctl net.inet.udp.log.enable */\n",
        "udp_log.c:UDP_LOG_ENABLE_DEFAULT",
    )


def _rewrite_compile_args(arguments: list[str], orig_src: str, new_src: str) -> list[str]:
    out: list[str] = []
    skip_next = False
    replaced = False
    for arg in arguments:
        if skip_next:
            skip_next = False
            continue
        if arg == "-MJ":
            skip_next = True
            continue
        if arg == orig_src:
            out.append(new_src)
            replaced = True
        else:
            out.append(arg)
    if not replaced:
        raise ValueError(f"original source path not found in compile arguments: {orig_src}")
    return out


def rebuild_net_log_objects(obj_dir: Path, work_dir: Path, env: dict[str, str] | None = None) -> list[Path]:
    """Rebuild tcp_log.o and udp_log.o in-place using their recorded .o.json flags."""
    bsd_dev = obj_dir / "bsd" / "DEVELOPMENT"
    work_dir.mkdir(parents=True, exist_ok=True)
    run_env = dict(os.environ if env is None else env)
    transforms = {
        "tcp_log": stage_tcp_log,
        "udp_log": stage_udp_log,
    }
    expected_syms = {
        "tcp_log": "_tcp_log_enable_flags",
        "udp_log": "_udp_log_enable_flags",
    }
    rebuilt: list[Path] = []
    for unit, _rel in UNITS:
        meta_path = bsd_dev / f"{unit}.o.json"
        if not meta_path.is_file():
            raise FileNotFoundError(f"Missing compile database fragment: {meta_path}")
        raw = meta_path.read_text(encoding="utf-8").strip().rstrip(",")
        entry = json.loads(raw)
        orig_src = entry["file"]
        cwd = Path(entry["directory"])
        out_obj = cwd / entry.get("output", f"{unit}.o")
        src_text = Path(orig_src).read_text(encoding="utf-8")
        patched_text = transforms[unit](src_text)
        staged_src = work_dir / f"{unit}.c"
        staged_src.write_text(patched_text, encoding="utf-8")

        argv = _rewrite_compile_args(list(entry["arguments"]), orig_src, str(staged_src))
        subprocess.run(argv, cwd=str(cwd), env=run_env, check=True)
        if not out_obj.is_file():
            raise RuntimeError(f"Expected rebuilt leaf object missing: {out_obj}")

        nm_bin = "/opt/unixnu-linux/CommandLineTools/usr/bin/nm"
        if not Path(nm_bin).is_file():
            nm_bin = "nm"
        nm = subprocess.run([nm_bin, str(out_obj)], capture_output=True, text=True, check=True)
        sym = expected_syms[unit]
        if sym not in nm.stdout:
            raise RuntimeError(f"Missing expected sysctl backing symbol {sym} in {out_obj}")
        rebuilt.append(out_obj)
    return rebuilt
