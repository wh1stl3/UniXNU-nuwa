#!/usr/bin/env python3
"""4-track NUWABIN1 performance harness for nuwa (COM3/COM5).

Improvements over legacy capture_4track_trace.py:
  1. Uses PANEL slp=<0|1>/ and DISP req=<n> (NOT cumulative bl=req/wr) to detect
     screen sleep/wake reliably under nuwa-panel-sleep=1.
  2. Verifies unlocked idle Home via flip delta before sampling, avoiding lock
     screen swipe-into-Camera contamination.
  3. Uses safe 1440x3200 HID coordinates for regular system Apps (Settings,
     Clock, Notes) instead of Weather widget / Camera.
  4. Segments gestures on touch timestamp gaps and reports FIRST (1st) vs
     REPEAT (2nd..N) metrics separately with 8.27 ms frame-multiple buckets.
"""
import argparse
import json
import math
import sys
import time
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nuwa_autotest as nat

# Safe 1440x3200 HID coordinates from Home page 1
SAFE_APPS = {
    "settings": (550, 2240),
    "clock": (890, 1500),
    "notes": (220, 1500),
}


def send_fire(sp, cmd: str, wait: float = 0.05) -> None:
    sp.write((cmd + "\r\n").encode("ascii"))
    if wait > 0:
        time.sleep(wait)


def get_status(sp, timeout: float = 6.0) -> str:
    nat.drain_input(sp, 0.05)
    sp.write(b"status\r\n")
    t = nat.read_text_until(sp, "THERM ", timeout=timeout)
    t += nat.read_text_until(sp, "\n", timeout=2.0)
    return t


def parse_line(text: str, prefix: str) -> str:
    for line in text.splitlines():
        s = line.strip()
        if s.startswith(prefix):
            return s
    return ""


def parse_kvs(line: str) -> dict:
    out = {}
    for tok in line.split()[1:]:
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def parse_int_prefix(val: str, default: int = -1) -> int:
    if not val:
        return default
    head = val.split("/", 1)[0].split(",", 1)[0]
    try:
        return int(head, 0)
    except ValueError:
        return default


def get_disp_state(sp) -> dict:
    st = get_status(sp)
    disp_s = parse_line(st, "DISP ")
    panel_s = parse_line(st, "PANEL ")
    dk = parse_kvs(disp_s)
    pk = parse_kvs(panel_s)
    return {
        "raw": st,
        "disp_line": disp_s,
        "panel_line": panel_s,
        "flips": parse_int_prefix(dk.get("flips", ""), -1),
        "req": parse_int_prefix(dk.get("req", ""), -1),
        "slp": parse_int_prefix(pk.get("slp", ""), 0),
        "dbv": parse_int_prefix(pk.get("dbv", ""), -1),
        "ifpc": parse_kvs(parse_line(st, "IFPC ")),
    }


def ensure_unlocked_home(sp, max_attempts: int = 5) -> dict:
    """Wake panel if sleeping, unlock from lockscreen, and verify idle Home."""
    st = get_disp_state(sp)
    if st["slp"] == 1 or st["req"] <= 0:
        print(f"Panel asleep/dark (slp={st['slp']} req={st['req']}), sending power key...")
        send_fire(sp, "key power 80", 0.2)
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            time.sleep(0.35)
            st = get_disp_state(sp)
            if st["slp"] == 0 and st["req"] > 0:
                break
        time.sleep(0.8)

    for attempt in range(1, max_attempts + 1):
        # Unlock strictly via `key home` per context-brief.md (2026-12-28).
        send_fire(sp, "key home 100", 0.9)
        if attempt == 1:
            send_fire(sp, "key home 100", 0.9)
        s0 = get_disp_state(sp)
        time.sleep(0.6)
        s1 = get_disp_state(sp)
        delta_flips = (s1["flips"] - s0["flips"]) if (s0["flips"] >= 0 and s1["flips"] >= 0) else -1
        print(f"Home gate attempt {attempt}: slp={s1['slp']} req={s1['req']} dbv={s1['dbv']} idle_flips_0.6s={delta_flips}")
        if s1["slp"] == 0 and s1["req"] > 0 and 0 <= delta_flips < 10:
            send_fire(sp, "key home 100", 0.6)
            return s1
        if s1["slp"] == 1 or s1["req"] <= 0:
            send_fire(sp, "key power 80", 1.2)
    return get_disp_state(sp)


def dump_trace(sp, out_path: Path | None) -> dict:
    nat.drain_input(sp, 0.05)
    sp.write(b"trace-dump\r\n")
    ftype, ns_per_1m, _count, payload = nat.read_bin_frame(sp, timeout=25.0)
    if ftype != 2:
        raise ValueError(f"Unexpected NUWABIN1 frame type {ftype}, expected 2")
    doc = nat.trace_bin_to_perfetto_json(ns_per_1m, payload)
    if out_path is not None:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps(doc), encoding="utf-8")
    return doc


def summarize_deltas(dts_ms: list[float], long_stalls_ms: list[float] | None = None) -> dict:
    stalls = [x for x in (long_stalls_ms or []) if x > 150.0]
    if not dts_ms:
        return {"n": 0, "long_stalls": len(stalls), "long_stall_max_ms": round(max(stalls), 2) if stalls else 0.0}
    s = sorted(dts_ms)
    n = len(s)
    avg_ms = sum(s) / n
    avg_fps = 1000.0 / avg_ms if avg_ms > 0 else 0.0
    p50 = s[int(n * 0.50)]
    p95 = s[min(n - 1, int(n * 0.95))]
    p99 = s[min(n - 1, int(n * 0.99))]
    mx = s[-1]
    p99_fps = 1000.0 / p99 if p99 > 0 else 0.0
    k = max(1, math.ceil(n * 0.01))
    low1_ms = sum(s[-k:]) / k
    low1_fps = 1000.0 * k / sum(s[-k:]) if sum(s[-k:]) > 0 else 0.0
    b1x = sum(1 for x in s if x <= 9.5)
    b2x = sum(1 for x in s if 9.5 < x <= 18.0)
    b3x = sum(1 for x in s if x > 18.0)
    return {
        "n": n,
        "avg_fps": round(avg_fps, 2),
        "avg_ms": round(avg_ms, 2),
        "p50_ms": round(p50, 2),
        "p95_ms": round(p95, 2),
        "p99_ms": round(p99, 2),
        "p99_fps": round(p99_fps, 2),
        "low1_ms": round(low1_ms, 2),
        "low1_fps": round(low1_fps, 2),
        "max_ms": round(mx, 2),
        "b1x": b1x,
        "b2x": b2x,
        "b3x": b3x,
        "pct_1x": round(b1x * 100.0 / n, 1),
        "pct_2x": round(b2x * 100.0 / n, 1),
        "pct_3x": round(b3x * 100.0 / n, 1),
        "long_stalls": len(stalls),
        "long_stall_max_ms": round(max(stalls), 2) if stalls else 0.0,
    }


def fmt_stats(label: str, st: dict) -> str:
    if st.get("n", 0) == 0:
        return f"  {label}: NO FRAMES (stalls>150ms={st.get('long_stalls', 0)})"
    return (
        f"  {label}: n={st['n']} avg={st['avg_fps']:.2f}fps ({st['avg_ms']:.2f}ms) "
        f"p50={st['p50_ms']:.2f}ms p95={st['p95_ms']:.2f}ms p99={st['p99_ms']:.2f}ms ({st['p99_fps']:.2f}fps) "
        f"1%low={st['low1_fps']:.2f}fps ({st['low1_ms']:.2f}ms) max={st['max_ms']:.2f}ms "
        f"stalls>150ms={st.get('long_stalls', 0)} | "
        f"1x={st['b1x']}({st['pct_1x']}%) 2x={st['b2x']}({st['pct_2x']}%) >=3x={st['b3x']}({st['pct_3x']}%)"
    )


def segment_gestures(evs: list[dict], gap_ms: float = 200.0, tail_ms: float = 550.0) -> list[tuple[float, float]]:
    touches = sorted(e["ts"] for e in evs if e["cat"] == "touch")
    if not touches:
        return []
    raw = []
    start = prev = touches[0]
    for t in touches[1:]:
        if (t - prev) / 1000.0 > gap_ms:
            raw.append((start, prev + tail_ms * 1000.0))
            start = t
        prev = t
    raw.append((start, prev + tail_ms * 1000.0))
    # Prevent adjacent gesture tail windows from overlapping and double-counting frames.
    segs = []
    for idx, (s, e) in enumerate(raw):
        if idx + 1 < len(raw):
            next_s = raw[idx + 1][0]
            if e >= next_s:
                e = max(s, next_s - 1.0)
        segs.append((s, e))
    return segs


def _split_deltas(ts_list: list[float]) -> tuple[list[float], list[float]]:
    dts = []
    stalls = []
    for i in range(1, len(ts_list)):
        dt = (ts_list[i] - ts_list[i - 1]) / 1000.0
        if dt <= 150.0:
            dts.append(dt)
        else:
            stalls.append(dt)
    return dts, stalls


def analyze_trace(label: str, doc: dict, seg_gap_ms: float = 200.0, tail_ms: float = 550.0) -> dict:
    evs = doc["traceEvents"]
    cats = Counter(e["cat"] for e in evs)
    # Strictly use confirmed retireSwap events (dpu_op1 / legacy dpu); exclude auxiliary op2/op3/op4 markers.
    dpu_aux = sorted((e["ts"], e.get("name", "dpu_op1"), e.get("args", {})) for e in evs if e["cat"] == "dpu")
    dpu_val = [x for x in dpu_aux if "op2" in x[1]]
    dpu_flip = [x for x in dpu_aux if "op3" in x[1]]
    dpu_vb = [x for x in dpu_aux if "op4" in x[1]]
    dpu_ret = [x for x in dpu_aux if ("op1" in x[1]) or (x[1] == "dpu")]
    dpu = [x[0] for x in dpu_ret]
    all_dts, all_stalls = _split_deltas(dpu)

    segs = segment_gestures(evs, gap_ms=seg_gap_ms, tail_ms=tail_ms)
    first_dts: list[float] = []
    first_stalls: list[float] = []
    repeat_dts: list[float] = []
    repeat_stalls: list[float] = []
    per_seg = []
    for idx, (s, e) in enumerate(segs):
        sd = [t for t in dpu if s <= t <= e]
        deltas, stalls = _split_deltas(sd)
        per_seg.append((idx + 1, summarize_deltas(deltas, stalls)))
        if idx == 0:
            first_dts.extend(deltas)
            first_stalls.extend(stalls)
        else:
            repeat_dts.extend(deltas)
            repeat_stalls.extend(stalls)

    res = {
        "label": label,
        "events": len(evs),
        "cats": dict(cats),
        "segments": len(segs),
        "all": summarize_deltas(all_dts, all_stalls),
        "first": summarize_deltas(first_dts, first_stalls),
        "repeat": summarize_deltas(repeat_dts, repeat_stalls),
    }
    print(f"=== {label} (events={len(evs)}, cats={dict(cats)}, segments={len(segs)}) ===")
    print(fmt_stats("ALL   ", res["all"]))
    print(fmt_stats("FIRST ", res["first"]))
    print(fmt_stats("REPEAT", res["repeat"]))
    for idx, st in per_seg:
        if st["n"] > 0:
            print(f"    seg#{idx}: n={st['n']} avg={st['avg_fps']:.1f}fps p50={st['p50_ms']:.2f}ms p99={st['p99_ms']:.2f}ms 1%low={st['low1_fps']:.1f}fps max={st['max_ms']:.2f}ms stalls={st['long_stalls']} 1x={st['pct_1x']}% 2x={st['pct_2x']}% >=3x={st['pct_3x']}%")
    # Correlate 2x/3x long frames with gesture phase, cadence spacing, DPU ops, and cpu_dvfs/gpu
    gpu_evs = sorted((e["ts"], e.get("name", ""), e.get("args", {})) for e in evs if e["cat"] == "gpu")
    dvfs_evs = sorted((e["ts"], e.get("name", ""), e.get("args", {})) for e in evs if e["cat"] == "cpu_dvfs")

    # Touch segment bounds (first_touch, last_touch) for phase classification
    touch_ts = sorted(e["ts"] for e in evs if e["cat"] == "touch")
    touch_spans = []
    if touch_ts:
        ts0 = prev = touch_ts[0]
        for tt in touch_ts[1:]:
            if (tt - prev) / 1000.0 > seg_gap_ms:
                touch_spans.append((ts0, prev))
                ts0 = tt
            prev = tt
        touch_spans.append((ts0, prev))

    def classify_phase(t_us: float) -> str:
        for ts0, ts1 in touch_spans:
            if ts0 <= t_us <= ts1 + tail_ms * 1000.0:
                rel_ms = (t_us - ts0) / 1000.0
                dur_ms = (ts1 - ts0) / 1000.0
                if rel_ms <= 50.0:
                    return "start_50ms"
                if rel_ms <= dur_ms:
                    return "active_drag"
                if rel_ms <= dur_ms + 350.0:
                    return "inertia_mid"
                return "inertia_tail"
        return "outside"

    phase_counts = Counter()
    cause_counts = Counter()
    steady_slow_idx = []
    slow_frames = []
    for i in range(1, len(dpu)):
        dt_ms = (dpu[i] - dpu[i - 1]) / 1000.0
        if 9.5 < dt_ms <= 150.0:
            t_cur = dpu[i]
            t_prev = dpu[i - 1]
            phase = classify_phase(t_cur)
            phase_counts[phase] += 1
            if phase in ("active_drag", "inertia_mid"):
                steady_slow_idx.append(i)
            g_last = None
            for gt, gn, ga in gpu_evs:
                if gt <= t_cur:
                    g_last = (round((t_cur - gt) / 1000.0, 1), gn, ga)
                else:
                    break
            d_last = None
            for dt_ts, dn, da in dvfs_evs:
                if dt_ts <= t_cur:
                    d_last = (round((t_cur - dt_ts) / 1000.0, 1), dn, da)
                else:
                    break
            cause = "unknown"
            if dpu_val and dpu_flip:
                f_in = [x for x in dpu_flip if t_prev <= x[0] <= t_cur]
                v_in = [x for x in dpu_val if t_prev <= x[0] <= t_cur]
                vb_in = [x for x in dpu_vb if t_prev <= x[0] <= t_cur]
                max_fw = max((x[2].get("arg0", 0) for x in f_in), default=0)
                if max_fw >= 6000:
                    cause = "gpu_fence_late"
                elif not v_in:
                    cause = "ca_cpu_late"
                elif f_in and vb_in:
                    f_t = f_in[-1][0]
                    near_vb = min(abs(f_t - x[0]) / 1000.0 for x in vb_in)
                    cause = "phase_miss_te" if near_vb <= 1.2 else "other_dpu"
                else:
                    cause = "other_dpu"
                cause_counts[cause] += 1
            slow_frames.append((round(dt_ms, 2), phase, cause, g_last, d_last))
    if slow_frames:
        spacing = Counter(
            steady_slow_idx[k] - steady_slow_idx[k - 1]
            for k in range(1, len(steady_slow_idx))
            if 1 <= (steady_slow_idx[k] - steady_slow_idx[k - 1]) <= 40
        )
        print(f"  SLOW_FRAMES(9.5..150ms): count={len(slow_frames)} phases={dict(phase_counts)}")
        if cause_counts:
            print(f"  SLOW_CAUSES: {dict(cause_counts)}")
        if spacing:
            print(f"  STEADY_2X_SPACING_TOP8: {spacing.most_common(8)}")
        top_slow = sorted(slow_frames, key=lambda x: x[0], reverse=True)[:5]
        print("  top5:")
        for dt_ms, ph, cu, gl, dl in top_slow:
            print(f"    dt={dt_ms:.2f}ms phase={ph} cause={cu} gpu={gl} dvfs={dl}")
    return res


def ifpc_delta(a: dict, b: dict) -> str:
    parts = []
    for k in ("off", "on", "fw", "ret", "fail", "ito"):
        va = parse_int_prefix(a.get(k, ""), -1)
        vb = parse_int_prefix(b.get(k, ""), -1)
        if va >= 0 and vb >= 0:
            parts.append(f"{k}={vb - va:+d}")
    pra = a.get("pr", "")
    prb = b.get("pr", "")
    if "/" in pra and "/" in prb:
        try:
            pa0, ra0 = (int(x, 0) for x in pra.split("/", 1))
            pa1, ra1 = (int(x, 0) for x in prb.split("/", 1))
            parts.append(f"pau={pa1 - pa0:+d} res={ra1 - ra0:+d}")
        except ValueError:
            pass
    return " ".join(parts)


def run_app_scroll10x(sp, app_name: str, out_path: Path | None) -> tuple[dict, dict, dict]:
    x, y = SAFE_APPS[app_name]
    send_fire(sp, f"tap {x} {y} 60", 2.0)
    st0 = get_disp_state(sp)
    send_fire(sp, "trace-start", 0.15)
    for i in range(10):
        if i % 2 == 0:
            send_fire(sp, "swipe 720 2200 720 900 260", 0.62)
        else:
            send_fire(sp, "swipe 720 900 720 2200 260", 0.62)
    send_fire(sp, "trace-stop", 0.2)
    doc = dump_trace(sp, out_path)
    st1 = get_disp_state(sp)
    return doc, st0, st1


def print_long_gaps(label: str, doc: dict, threshold_ms: float = 150.0) -> None:
    dpu_ts = sorted(e["ts"] / 1000.0 for e in doc.get("traceEvents", []) if e.get("cat") == "dpu")
    if len(dpu_ts) < 2:
        return
    gaps = [round(dpu_ts[i] - dpu_ts[i - 1], 1) for i in range(1, len(dpu_ts)) if (dpu_ts[i] - dpu_ts[i - 1]) > threshold_ms]
    if gaps:
        print(f"  LONG_GAPS(>{threshold_ms:.0f}ms) [{label}]: count={len(gaps)} top={sorted(gaps, reverse=True)[:10]}")
    else:
        print(f"  LONG_GAPS(>{threshold_ms:.0f}ms) [{label}]: count=0")


def run_home_swipe10x(sp, out_path: Path | None) -> tuple[dict, dict, dict]:
    st0 = get_disp_state(sp)
    send_fire(sp, "trace-start", 0.15)
    for i in range(10):
        if i % 2 == 0:
            send_fire(sp, "swipe 1180 1600 260 1600 240", 0.85)
        else:
            send_fire(sp, "swipe 260 1600 1180 1600 240", 0.85)
    send_fire(sp, "trace-stop", 0.15)
    doc = dump_trace(sp, out_path)
    st1 = get_disp_state(sp)
    return doc, st0, st1


def run_today_swipe(sp, out_path: Path | None) -> tuple[dict, dict, dict]:
    """Swipe from Home page 1 into Today View and scroll vertically."""
    send_fire(sp, "key home 100", 0.6)
    st0 = get_disp_state(sp)
    send_fire(sp, "trace-start", 0.15)
    # Enter Today View
    send_fire(sp, "swipe 200 1600 1240 1600 260", 0.90)
    # Scroll up/down inside Today View
    for i in range(4):
        if i % 2 == 0:
            send_fire(sp, "swipe 720 2200 720 900 260", 0.75)
        else:
            send_fire(sp, "swipe 720 900 720 2200 260", 0.75)
    # Exit back to Home
    send_fire(sp, "swipe 1240 1600 200 1600 260", 0.80)
    send_fire(sp, "trace-stop", 0.15)
    doc = dump_trace(sp, out_path)
    st1 = get_disp_state(sp)
    return doc, st0, st1


def run_app_library_swipe(sp, out_path: Path | None) -> tuple[dict, dict, dict]:
    """Swipe past last Home page into App Library and page back/forth."""
    send_fire(sp, "key home 100", 0.6)
    # Advance to page 2 (assuming 2 home pages; extra swipe hits App Library)
    send_fire(sp, "swipe 1180 1600 260 1600 220", 0.55)
    st0 = get_disp_state(sp)
    send_fire(sp, "trace-start", 0.15)
    for i in range(6):
        if i % 2 == 0:
            send_fire(sp, "swipe 1180 1600 260 1600 240", 0.85)
        else:
            send_fire(sp, "swipe 260 1600 1180 1600 240", 0.85)
    send_fire(sp, "trace-stop", 0.15)
    doc = dump_trace(sp, out_path)
    st1 = get_disp_state(sp)
    send_fire(sp, "key home 100", 0.5)
    return doc, st0, st1


def run_app_launch(sp, app_name: str, count: int, out_path: Path | None) -> tuple[dict, dict, dict]:
    x, y = SAFE_APPS[app_name]
    st0 = get_disp_state(sp)
    send_fire(sp, "trace-start", 0.15)
    for _ in range(count):
        send_fire(sp, f"tap {x} {y} 60", 1.8)
        send_fire(sp, "swipe 720 3080 720 1100 220", 0.9)
    send_fire(sp, "trace-stop", 0.15)
    doc = dump_trace(sp, out_path)
    st1 = get_disp_state(sp)
    return doc, st0, st1


def main() -> int:
    ap = argparse.ArgumentParser(description="nuwa 4-track NUWABIN1 perf benchmark")
    ap.add_argument("--port", default="COM3")
    ap.add_argument("--mode", choices=["default", "home", "today", "app-library", "app-launch", "app-scroll"], default="default")
    ap.add_argument("--app", choices=sorted(SAFE_APPS.keys()), default="settings")
    ap.add_argument("--launches", type=int, default=5)
    ap.add_argument("--out-dir", default="")
    ap.add_argument("--tag", default="run")
    args = ap.parse_args()

    out_dir = Path(args.out_dir) if args.out_dir else None
    sp = nat.SerialPort(args.port, 115200)
    try:
        st_home = ensure_unlocked_home(sp)
        print("--- STATUS_HOME ---")
        for p in ("CPU ", "IFPC ", "GPU5 ", "BAT ", "THERM ", "UFS ", "SWP2 ", "DISP ", "PANEL ", "WIFI ", "VB "):
            ln = parse_line(st_home["raw"], p)
            if ln:
                print(ln)

        if args.mode in ("default", "home"):
            sw_path = (out_dir / f"trace_{args.tag}_home_swipe10x.json") if out_dir else None
            doc_sw, sw0, sw1 = run_home_swipe10x(sp, sw_path)
            print(f"IFPC_DELTA_SWIPE: {ifpc_delta(sw0['ifpc'], sw1['ifpc'])}")
            print("THERM_AFTER_SWIPE:", parse_line(sw1["raw"], "THERM "))
            analyze_trace(f"HOME_SWIPE10X_{args.tag}", doc_sw, seg_gap_ms=200.0, tail_ms=550.0)
            print_long_gaps(f"HOME_SWIPE10X_{args.tag}", doc_sw)

        if args.mode == "today":
            td_path = (out_dir / f"trace_{args.tag}_today.json") if out_dir else None
            doc_td, td0, td1 = run_today_swipe(sp, td_path)
            print(f"IFPC_DELTA_TODAY: {ifpc_delta(td0['ifpc'], td1['ifpc'])}")
            print("THERM_AFTER_TODAY:", parse_line(td1["raw"], "THERM "))
            analyze_trace(f"TODAY_VIEW_{args.tag}", doc_td, seg_gap_ms=200.0, tail_ms=550.0)
            print_long_gaps(f"TODAY_VIEW_{args.tag}", doc_td)

        if args.mode == "app-library":
            al_path = (out_dir / f"trace_{args.tag}_app_library.json") if out_dir else None
            doc_al, al0, al1 = run_app_library_swipe(sp, al_path)
            print(f"IFPC_DELTA_APPLIB: {ifpc_delta(al0['ifpc'], al1['ifpc'])}")
            print("THERM_AFTER_APPLIB:", parse_line(al1["raw"], "THERM "))
            analyze_trace(f"APP_LIBRARY_{args.tag}", doc_al, seg_gap_ms=200.0, tail_ms=550.0)
            print_long_gaps(f"APP_LIBRARY_{args.tag}", doc_al)

        if args.mode == "app-scroll":
            sc_path = (out_dir / f"trace_{args.tag}_scroll_{args.app}.json") if out_dir else None
            doc_sc, sc0, sc1 = run_app_scroll10x(sp, args.app, sc_path)
            print(f"IFPC_DELTA_SCROLL: {ifpc_delta(sc0['ifpc'], sc1['ifpc'])}")
            print("THERM_AFTER_SCROLL:", parse_line(sc1["raw"], "THERM "))
            analyze_trace(f"APP_SCROLL10X_{args.app.upper()}_{args.tag}", doc_sc, seg_gap_ms=200.0, tail_ms=550.0)
            print_long_gaps(f"APP_SCROLL10X_{args.app.upper()}_{args.tag}", doc_sc)
        elif args.mode in ("default", "app-launch"):
            time.sleep(0.5)
            ap_path = (out_dir / f"trace_{args.tag}_app_{args.app}.json") if out_dir else None
            doc_ap, ap0, ap1 = run_app_launch(sp, args.app, args.launches, ap_path)
            print(f"IFPC_DELTA_APP: {ifpc_delta(ap0['ifpc'], ap1['ifpc'])}")
            print("THERM_AFTER_APP:", parse_line(ap1["raw"], "THERM "))
            # App launch + home swipe form pairs (~1.8s + 0.9s). Segment on tap vs swipe gap > 400ms.
            analyze_trace(f"APP_LAUNCH_{args.app.upper()}_{args.tag}", doc_ap, seg_gap_ms=1200.0, tail_ms=1500.0)
            print_long_gaps(f"APP_LAUNCH_{args.app.upper()}_{args.tag}", doc_ap)
    finally:
        sp.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
