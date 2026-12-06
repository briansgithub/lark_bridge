from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "car_buttons.py"
SPEC = importlib.util.spec_from_file_location("car_buttons", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
car_buttons = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(car_buttons)

LOG = """\
=== output attached on COM4 at 2026-12-07 10:00:00 ===
I (1000) output_hfp_ag: CARBTN hfp CIND? (answered call=0 callsetup=0)
>>> 10:00:05 status
>>> 10:00:10 NOTE steering hang-up, no call
I (11000) output_hfp_ag: CARBTN hfp CHUP (hang up / reject)
>>> 10:00:20 fault call_in
W (21000) output_hfp_ag: CARCALL idle -> incoming (laptop): ESP_OK
>>> 10:00:25 NOTE steering pick-up while ringing
I (26000) output_hfp_ag: CARBTN hfp ATA (answer)
W (26010) output_hfp_ag: CARCALL incoming -> active (car ATA): ESP_OK
I (26500) output_hfp_ag: CARBTN hfp CLCC? (calls listed: 1)
>>> 10:00:40 NOTE skip button
I (41000) output_bluetooth: CARBTN avrcp key=0x4b press
I (41100) output_bluetooth: CARBTN avrcp key=0x4b release
>>> 10:00:50 NOTE talk button
"""


class CarButtonsTests(unittest.TestCase):
    def setUp(self):
        self.out = car_buttons.report(car_buttons.parse(LOG.splitlines(True)))

    def test_groups_follow_notes(self):
        lines = self.out.splitlines()
        hang = lines.index("10:00:10 steering hang-up, no call")
        self.assertIn("hfp CHUP", lines[hang + 1])
        self.assertIn("laptop fault call_in", lines[hang + 2])
        self.assertIn("idle -> incoming", lines[hang + 3])
        ring = lines.index("10:00:25 steering pick-up while ringing")
        self.assertIn("hfp ATA", lines[ring + 1])
        self.assertIn("incoming -> active", lines[ring + 2])

    def test_polls_and_releases_are_left_out(self):
        self.assertNotIn("CIND?", self.out)
        self.assertNotIn("CLCC?", self.out)
        self.assertNotIn("key=0x4b release", self.out)
        self.assertNotIn(">>> 10:00:05 status", self.out)

    def test_empty_group_and_counts(self):
        lines = self.out.splitlines()
        talk = lines.index("10:00:50 talk button")
        self.assertEqual(lines[talk + 1], "  (nothing from the car)")
        self.assertIn("     1  hfp CHUP", self.out)
        self.assertIn("     1  hfp ATA", self.out)
        self.assertIn("     1  avrcp key=0x4b", self.out)

    def test_empty_log_says_why(self):
        out = car_buttons.report(car_buttons.parse([]))
        self.assertIn("none: check that the 32UE runs the probe image", out)


if __name__ == "__main__":
    unittest.main()
