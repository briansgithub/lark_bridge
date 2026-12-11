from __future__ import annotations

import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "car_report.py"
SPEC = importlib.util.spec_from_file_location("car_report", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
car_report = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(car_report)


def stat(up_s, wanted="a2dp_hfp", hfp=3, a2dp=2, car=True, mic=True, in_call=False,
         grace_ms=0, beeps=0, rearm=False, reset="poweron", recycles=0, strikes=0,
         conn_exists=0):
    return {"t": "stats", "up_ms": int(up_s * 1000), "reset": reset,
            "presence": {"car": car, "mic": mic, "in_call": in_call, "wanted": wanted,
                         "grace_ms": grace_ms, "beeps": beeps, "rearm": rearm},
            "bt": {"hfp_state": hfp, "a2dp_state": a2dp, "recycles": recycles,
                   "conn_exists": conn_exists, "intentional_disconn_count": strikes,
                   "reconnect_suppressed": False}}


def run(stats, extra=b""):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "car_s31.log"
        body = b"=== s31 attached on COM3 at 2026-12-05 10:00:00 ===\n" + extra
        body += b"".join(json.dumps(s, separators=(",", ":")).encode() + b"\n" for s in stats)
        path.write_bytes(body)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = car_report.main(["car_report.py", str(path)])
        return rc, out.getvalue()


def run_with_output(stats, out_lines):
    with tempfile.TemporaryDirectory() as tmp:
        s31, ue = Path(tmp) / "car_s31.log", Path(tmp) / "car_output.log"
        s31.write_bytes(b"".join(json.dumps(s, separators=(",", ":")).encode() + b"\n" for s in stats))
        ue.write_bytes(b"\n".join(out_lines) + b"\n")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = car_report.main(["car_report.py", str(s31), str(ue)])
        return rc, out.getvalue()


def ue_stat(up_s, heap_min, pauses):
    return json.dumps({"t": "stats", "role": "output", "up_ms": up_s * 1000, "reset": "poweron",
                       "heap": {"free": 51000, "min": heap_min},
                       "a2dp": {"heap_pause": pauses}}, separators=(",", ":")).encode()


class CarReportTests(unittest.TestCase):
    def test_output_heap_guard_is_a_note_but_alloc_failure_is_a_problem(self):
        stats = [stat(t, hfp=0, a2dp=2) for t in range(1, 5)]
        rc, out = run_with_output(stats, [ue_stat(1, 40000, 0), ue_stat(2, 12100, 1)])
        self.assertEqual(rc, 0, out)
        self.assertIn("heap-guard pauses 1", out)
        rc, out = run_with_output(stats, [ue_stat(1, 40000, 0),
                                          b"E (1907881) BT_OSI: malloc failed (caller=0x4013f675 size=4112)",
                                          ue_stat(2, 248, 0)])
        self.assertEqual(rc, 1)
        self.assertIn("allocations failed 1 times", out)
        self.assertIn("32UE heap low (248 bytes)", out)

    def test_clean_drive_passes(self):
        stats = [stat(t, wanted="none", hfp=0, a2dp=0, car=False) for t in range(1, 4)]
        stats += [stat(t, hfp=0, a2dp=0) for t in range(4, 8)]
        stats += [stat(t) for t in range(8, 12)]
        rc, out = run(stats)
        self.assertEqual(rc, 0, out)
        self.assertIn("settled a2dp_hfp in 4.0 s", out)

    def test_mid_call_mic_loss_reports_beep_and_move(self):
        stats = [stat(t, in_call=True) for t in range(1, 5)]
        stats += [stat(t, in_call=True, mic=True, grace_ms=15000 - (t - 5) * 1000, beeps=1)
                  for t in range(5, 18)]
        stats += [stat(t, in_call=True, wanted="a2dp", hfp=0, beeps=1, rearm=True)
                  for t in range(18, 21)]
        rc, out = run(stats)
        self.assertEqual(rc, 0, out)
        self.assertIn("beep (mic lost in a call)", out)
        self.assertIn("call moved to the phone 15.0 s after the mic loss", out)

    def test_crash_reboot_and_panic_fail(self):
        stats = [stat(t) for t in range(100, 104)] + [stat(t, reset="panic") for t in range(1, 3)]
        rc, out = run(stats, extra=b"assert failed: olc_acl_sniff.c 279\n")
        self.assertEqual(rc, 1)
        self.assertIn("S31 rebooted (reset=panic)", out)
        self.assertIn("panic/assert", out)

    def test_power_cycle_is_not_a_problem(self):
        stats = [stat(t) for t in range(100, 104)] + [stat(t) for t in range(1, 4)]
        rc, out = run(stats)
        self.assertEqual(rc, 0, out)
        self.assertIn("S31 restarted (reset=poweron)", out)

    def test_strike_slow_settle_and_flapping_fail(self):
        stats = [stat(1, wanted="a2dp", hfp=0), stat(2, wanted="a2dp_hfp", hfp=0)]
        stats += [stat(t, hfp=0) for t in range(3, 30)]          # 28 s > 20 s target
        stats += [stat(30)]
        for t in range(31, 37, 2):                               # three unrequested drops
            stats += [stat(t, hfp=0), stat(t + 1)]
        stats += [stat(40, strikes=1)]
        rc, out = run(stats)
        self.assertEqual(rc, 1)
        self.assertIn("slow: a2dp_hfp took 28.0 s", out)
        self.assertIn("HFP flapping", out)
        self.assertIn("user-disconnect strike", out)

    def test_recycle_after_conn_exists_is_a_note(self):
        stats = [stat(1, hfp=0, a2dp=0, wanted="a2dp_hfp"),
                 stat(2, hfp=0, a2dp=0, recycles=1, conn_exists=6),
                 stat(3, recycles=1, conn_exists=6)]
        rc, out = run(stats)
        self.assertEqual(rc, 0, out)
        self.assertIn("BT stack recycle (0 -> 1)", out)
        rc, out = run([stat(1), stat(2, recycles=1)])
        self.assertEqual(rc, 1, out)


if __name__ == "__main__":
    unittest.main()
