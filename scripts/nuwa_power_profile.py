#!/usr/bin/env python3
"""5-scenario power & efficiency proxy profiler for nuwa over COM5.

Uses the read-only COM5 `pwr` and `top-cpu` commands (plus `status` for PSCI/THERM/BAT)
to capture T0 -> scenario -> T1 deltas for:
  1. screen_off_idle   (Wi-Fi + BT online, >= 120 s)
  2. screen_on_idle    (fixed DBV, >= 60 s)
  3. swipe_120hz       (fixed DBV, continuous Home/Settings swipes)
  4. video_1080p60     (QcomIris VPU30 + Wi-Fi + speaker, >= 60 s)
  5. app_switch        (fixed DBV, Settings/Clock/Notes launch & App Switcher)
"""
import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nuwa_autotest as nat


def _parse_kv(line: str) -> dict:
    out = {}
    for tok in line.split()[1:]:
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def _nums(val: str) -> list:
    if not val:
        return []
    out = []
    for part in val.split("/"):
        try:
            out.append(int(part, 0))
        except ValueError:
            out.append(0)
    return out


def read_pwr(sp, timeout: float = 4.0) -> dict:
    nat.drain_input(sp, 0.05)
    sp.write(b"pwr\r\n")
    text = nat.read_text_until(sp, "PWR_END", timeout=timeout)
    snap = {"raw": text, "cpu_bands": {}, "ts_ns": 0}
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("PWR_TS "):
            kv = _parse_kv(s)
            snap["ts_ns"] = int(kv.get("ns", "0"))
        elif s.startswith("PWR_BAT "):
            kv = _parse_kv(s)
            snap["bat"] = {k: int(v) for k, v in kv.items()}
        elif s.startswith("PWR_CPU "):
            kv = _parse_kv(s)
            snap["cpu_tot_ns"] = int(kv.get("tot_ns", "0"))
            snap["cpu_mhz"] = _nums(kv.get("mhz", ""))
            snap["cpu_busy_ns"] = _nums(kv.get("busy_ns", ""))
            snap["sched_diag"] = [int(x) for x in kv.get("sd", "0").split(",")]
        elif s.startswith("PWR_CPUB"):
            idx = int(s[8])
            kv = _parse_kv(s)
            snap["cpu_bands"][idx] = _nums(kv.get("b", ""))
        elif s.startswith("PWR_MEM "):
            kv = _parse_kv(s)
            snap["mem_tier"] = int(kv.get("tier", "0"))
            snap["l3_mhz"] = int(kv.get("l3_mhz", "0"))
            snap["mem_ns"] = _nums(kv.get("mem_ns", ""))
            snap["l3_ns"] = _nums(kv.get("l3_ns", ""))
        elif s.startswith("PWR_GPU "):
            kv = _parse_kv(s)
            snap["gpu_tot_ns"] = int(kv.get("tot_ns", "0"))
            snap["gpu_busy_ns"] = int(kv.get("busy_ns", "0"))
            snap["gpu_opp"] = int(kv.get("opp", "0"))
            snap["gpu_bw"] = int(kv.get("bw", "0"))
            snap["ifpc_off_ns"] = int(kv.get("ifpc_off_ns", "0"))
            snap["ifpc_on_ns"] = int(kv.get("ifpc_on_ns", "0"))
        elif s.startswith("PWR_GOPP "):
            kv = _parse_kv(s)
            snap["gpu_opp_ns"] = _nums(kv.get("o", ""))
        elif s.startswith("PWR_PANEL "):
            kv = _parse_kv(s)
            snap["panel_div"] = int(kv.get("div", "1"))
            snap["panel_dbv"] = int(kv.get("dbv", "0"))
            snap["panel_div_ns"] = _nums(kv.get("d_ns", ""))
        elif s.startswith("PWR_IRQ "):
            kv = _parse_kv(s)
            snap["irq"] = {k: int(v) for k, v in kv.items()}
        elif s.startswith("PWR_VPU "):
            kv = _parse_kv(s)
            snap["vpu_sess"] = int(kv.get("sess", "0"))
            snap["vpu_frames_out"] = int(kv.get("frames_out", "0"))
    return snap


def read_status_extra(sp, timeout: float = 5.0) -> dict:
    nat.drain_input(sp, 0.05)
    sp.write(b"status\r\n")
    text = nat.read_text_until(sp, "=== END STATUS ===", timeout=timeout)
    out = {}
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("PSCI "):
            out["psci_line"] = s
            for tok in s.split():
                if tok.startswith("pd="):
                    out["psci_pd"] = int(tok[3:])
                elif tok.startswith("mode="):
                    out["psci_mode"] = int(tok[5:])
        elif s.startswith("THERM "):
            out["therm_line"] = s
        elif s.startswith("UFS "):
            for tok in s.split():
                if tok.startswith("ah8="):
                    out["ufs_ah8"] = tok[4:]
        elif s.startswith("IFPC "):
            out["ifpc_line"] = s
    return out


def read_top_cpu(sp, timeout: float = 5.0) -> dict:
    nat.drain_input(sp, 0.05)
    sp.write(b"top-cpu\r\n")
    text = nat.read_text_until(sp, "=== TOP_CPU END ===", timeout=timeout)
    procs = {}
    for line in text.splitlines():
        parts = line.strip().split(None, 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            procs[f"{parts[0]}:{parts[2]}"] = int(parts[1])
    return procs


def _pct_dist(d_list: list) -> list:
    tot = sum(d_list)
    if tot <= 0:
        return [0.0] * len(d_list)
    return [round(x * 100.0 / tot, 1) for x in d_list]


def diff_pwr(t0: dict, t1: dict, st0: dict, st1: dict, tc0: dict, tc1: dict) -> dict:
    dt_s = max(0.001, (t1.get("ts_ns", 0) - t0.get("ts_ns", 0)) / 1e9)
    cpu_tot = max(1, t1.get("cpu_tot_ns", 0) - t0.get("cpu_tot_ns", 0))
    gpu_tot = max(1, t1.get("gpu_tot_ns", 0) - t0.get("gpu_tot_ns", 0))
    mem_d = [max(0, b - a) for a, b in zip(t0.get("mem_ns", []), t1.get("mem_ns", []))]
    l3_d = [max(0, b - a) for a, b in zip(t0.get("l3_ns", []), t1.get("l3_ns", []))]
    gopp_d = [max(0, b - a) for a, b in zip(t0.get("gpu_opp_ns", []), t1.get("gpu_opp_ns", []))]
    pdiv_d = [max(0, b - a) for a, b in zip(t0.get("panel_div_ns", []), t1.get("panel_div_ns", []))]
    ifpc_off = max(0, t1.get("ifpc_off_ns", 0) - t0.get("ifpc_off_ns", 0))
    ifpc_on = max(0, t1.get("ifpc_on_ns", 0) - t0.get("ifpc_on_ns", 0))
    ifpc_tot = ifpc_off + ifpc_on
    cpu_busy_pct = [round(max(0, b - a) * 100.0 / cpu_tot, 1)
                    for a, b in zip(t0.get("cpu_busy_ns", []), t1.get("cpu_busy_ns", []))]
    cpu_band_pct = {}
    for d in (0, 1, 2):
        bd = [max(0, b - a) for a, b in zip(t0.get("cpu_bands", {}).get(d, []), t1.get("cpu_bands", {}).get(d, []))]
        cpu_band_pct[f"d{d}"] = _pct_dist(bd)
    irq_ps = {}
    for k, v1 in t1.get("irq", {}).items():
        v0 = t0.get("irq", {}).get(k, 0)
        irq_ps[k] = round(max(0, v1 - v0) / dt_s, 1)
    top_deltas = []
    for k, v1 in tc1.items():
        dv = v1 - tc0.get(k, 0)
        if dv > 0:
            top_deltas.append((dv, k))
    top_deltas.sort(reverse=True)
    top8 = [{"proc": k, "delta_ticks": dv} for dv, k in top_deltas[:8]]
    return {
        "duration_s": round(dt_s, 2),
        "bat_t0": t0.get("bat", {}),
        "bat_t1": t1.get("bat", {}),
        "cpu_busy_pct": cpu_busy_pct,
        "cpu_band_pct": cpu_band_pct,
        "mem_tier_pct": _pct_dist(mem_d),
        "l3_tier_pct": _pct_dist(l3_d),
        "gpu_busy_pct": round(max(0, t1.get("gpu_busy_ns", 0) - t0.get("gpu_busy_ns", 0)) * 100.0 / gpu_tot, 1),
        "gpu_opp_pct": _pct_dist(gopp_d),
        "ifpc_off_pct": round(ifpc_off * 100.0 / ifpc_tot, 1) if ifpc_tot else 0.0,
        "panel_div_pct": _pct_dist(pdiv_d),
        "panel_dbv": t1.get("panel_dbv", 0),
        "irq_per_s": irq_ps,
        "psci_pd_delta": max(0, st1.get("psci_pd", 0) - st0.get("psci_pd", 0)),
        "vpu_fps": round(max(0, t1.get("vpu_frames_out", 0) - t0.get("vpu_frames_out", 0)) / dt_s, 1),
        "therm_t0": st0.get("therm_line", ""),
        "therm_t1": st1.get("therm_line", ""),
        "ufs_ah8": st1.get("ufs_ah8", ""),
        "top8_cpu": top8,
    }


def _send(sp, cmd: str, wait: float = 0.08) -> None:
    sp.write((cmd + "\r\n").encode("ascii"))
    if wait > 0:
        time.sleep(wait)


def run_scenario(sp, name: str, duration: float, dbv: int) -> dict:
    print(f"=== SCENARIO: {name} ({duration}s) ===", flush=True)
    if name == "screen_off_idle":
        _send(sp, "key power 80", 1.0)
        time.sleep(5.0)
    elif name in ("screen_on_idle", "swipe_120hz", "app_switch", "video_1080p60"):
        _send(sp, "key home", 0.8)
        _send(sp, f"bl {dbv}", 0.5)
        time.sleep(3.0)

    t0 = read_pwr(sp)
    st0 = read_status_extra(sp)
    tc0 = read_top_cpu(sp)

    end = time.monotonic() + duration
    if name == "screen_off_idle" or name == "screen_on_idle" or name == "video_1080p60":
        while time.monotonic() < end:
            time.sleep(min(2.0, max(0.1, end - time.monotonic())))
    elif name == "swipe_120hz":
        i = 0
        while time.monotonic() < end:
            if i % 2 == 0:
                _send(sp, "swipe 1150 1550 260 1550 180", 0.85)
            else:
                _send(sp, "swipe 260 1550 1150 1550 180", 0.85)
            i += 1
    elif name == "app_switch":
        coords = [(550, 2240), (890, 1500), (220, 1500)]
        i = 0
        while time.monotonic() < end:
            x, y = coords[i % len(coords)]
            _send(sp, f"tap {x} {y} 60", 1.8)
            _send(sp, "swipe 720 3150 720 1800 350", 1.2)
            _send(sp, "key home", 1.0)
            i += 1

    t1 = read_pwr(sp)
    st1 = read_status_extra(sp)
    tc1 = read_top_cpu(sp)

    if name == "screen_off_idle":
        _send(sp, "key home", 1.0)
        _send(sp, "key home", 1.0)

    res = diff_pwr(t0, t1, st0, st1, tc0, tc1)
    res["scenario"] = name
    print(json.dumps({k: v for k, v in res.items() if k != "top8_cpu"}, indent=2), flush=True)
    bat1 = res["bat_t1"]
    if bat1.get("pct", 100) < 25 or bat1.get("ma", 0) < -100:
        print(f"WARNING BAT: pct={bat1.get('pct')} ma={bat1.get('ma')}", flush=True)
    return res


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM5")
    ap.add_argument("--scenario", default="screen_off_idle,screen_on_idle,swipe_120hz,app_switch")
    ap.add_argument("--duration", type=float, default=0.0)
    ap.add_argument("--dbv", type=int, default=600)
    ap.add_argument("--out-dir", required=True)
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    defaults = {
        "screen_off_idle": 120.0,
        "screen_on_idle": 60.0,
        "swipe_120hz": 30.0,
        "video_1080p60": 60.0,
        "app_switch": 40.0,
    }
    sp = nat.SerialPort(args.port)
    try:
        results = {}
        for name in [x.strip() for x in args.scenario.split(",") if x.strip()]:
            dur = args.duration if args.duration > 0 else defaults.get(name, 30.0)
            res = run_scenario(sp, name, dur, args.dbv)
            results[name] = res
            (out_dir / f"{name}.json").write_text(json.dumps(res, indent=2) + "\n", encoding="utf-8")
        (out_dir / "summary.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    finally:
        sp.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
