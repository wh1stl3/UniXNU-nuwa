"""Unit tests for Wave 12 statistical corrections in nuwa_perf_4track.py."""
import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import nuwa_perf_4track as p4  # noqa: E402


class TestNuwaPerf4TrackStats(unittest.TestCase):
    def test_true_low1_vs_p99(self):
        # 99 frames at 8.26 ms, 1 worst frame at 25.0 ms -> p99=25 or with 200 frames:
        # 198 frames at 8.26 ms, 1 frame at 16.67 ms (p99=16.67, idx=198), 1 frame at 25.0 ms.
        dts = [8.26] * 198 + [16.67, 25.0]
        st = p4.summarize_deltas(dts)
        self.assertEqual(st["n"], 200)
        self.assertAlmostEqual(st["p99_ms"], 16.67, places=2)
        self.assertAlmostEqual(st["p99_fps"], 59.99, places=1)
        # k = ceil(200 * 0.01) = 2 -> avg of [16.67, 25.0] = 20.835 ms -> ~48.0 fps
        self.assertAlmostEqual(st["low1_ms"], 20.84, places=2)
        self.assertAlmostEqual(st["low1_fps"], 48.0, places=1)
        self.assertLess(st["low1_fps"], st["p99_fps"])

    def test_long_stalls_explicitly_reported(self):
        st = p4.summarize_deltas([8.26, 8.26, 16.52], long_stalls_ms=[210.5, 180.0])
        self.assertEqual(st["n"], 3)
        self.assertEqual(st["long_stalls"], 2)
        self.assertAlmostEqual(st["long_stall_max_ms"], 210.5, places=1)
        line = p4.fmt_stats("REPEAT", st)
        self.assertIn("stalls>150ms=2", line)
        self.assertIn("1%low=", line)

    def test_segment_gestures_no_overlap(self):
        # Two touch gestures separated by 300 ms (>200 ms gap, <550 ms tail).
        evs = [
            {"cat": "touch", "ts": 100_000.0},
            {"cat": "touch", "ts": 150_000.0},
            {"cat": "touch", "ts": 450_000.0},
            {"cat": "touch", "ts": 500_000.0},
        ]
        segs = p4.segment_gestures(evs, gap_ms=200.0, tail_ms=550.0)
        self.assertEqual(len(segs), 2)
        self.assertLess(segs[0][1], segs[1][0])

    def test_retire_swap_only_excludes_aux_dpu(self):
        evs = [
            {"cat": "touch", "ts": 1_000.0},
            {"cat": "dpu", "name": "dpu_op1", "ts": 10_000.0},
            {"cat": "dpu", "name": "dpu_op2", "ts": 11_000.0},
            {"cat": "dpu", "name": "dpu_op3", "ts": 12_000.0},
            {"cat": "dpu", "name": "dpu_op4", "ts": 13_000.0},
            {"cat": "dpu", "name": "dpu_op1", "ts": 18_260.0},
            {"cat": "dpu", "name": "dpu_op1", "ts": 218_260.0},  # 200 ms long stall
        ]
        buf = io.StringIO()
        with redirect_stdout(buf):
            res = p4.analyze_trace("TEST", {"traceEvents": evs})
        self.assertEqual(res["all"]["n"], 1)
        self.assertEqual(res["all"]["long_stalls"], 1)
        self.assertAlmostEqual(res["all"]["avg_ms"], 8.26, places=2)


if __name__ == "__main__":
    unittest.main()
