# HANDOFF: car voice tags (journal 0100, Plan 0102, Gemini 0113) and S31 freeze recovery

_Replaced each session, never appended. Delete it when PR #22 lands and T9 passes. Last update: 2026-12-14 ~02:15 ET._

## Landed on main (5bc8442)
- **PR #15:** a journal stopped on the phone ends cleanly.
- **PR #16 / #18 / #19:** Journal app integration build:
  - boot/update start;
  - Gemini 13;
  - recording UI;
  - contacts;
  - PlanTag tests;
  - no silent background recordings.
- **PR #17:** the Gemini tag 555-0113.
- **PR #20:** the AGENTS.md "before you say done" checklist.
- **PR #21:** the S31 freeze probe:
  - a 5 s SCO probe plus a 2.5 s action reply deadline, so a frozen link restarts in about 7 s instead of 30 s;
  - the 20 s post-session HFP hold.
- **Rig results:**
  - P1b (Plan tag end to end) 16/16, 12-13 18:27: `lark_bridge-evidence/car-1208/car_assist_20261213-182655_report.txt`.
  - T7/T8 (PR #21) passed 12-13 19:30-19:55: `car-1208/car_20261213-19*_s31.log`.

## Open: PR #22, the HFP hold yields to a real phone call
- **Why:** during the 20 s hold, with no Lark mic and call_fwd 0, a real call would land on a headset with no mic.
- **Change:** the hold now ends on a ring, or on any call once the journal's 10 s mask tail is over. Its length stays 20 s.
- **Done:** host tests 21/21.
- **Bench S31:** runs `80ebeed53f91-test-exp` (image and ELF: `lark_bridge-evidence/car-1208/s31_test_80ebeed.*`). 32UE is on `8e788d19ab8e-test`.
- **Blocked:** the rig test `lark_bridge-evidence/bench-1213c/t9_hold_yield_rig.py` has not run:
  - the rig Pi (fake car, `admin@192.168.0.251`) is unreachable from BigBoy, which only has 10.33.33.x on Ethernet with Wi-Fi off;
  - the ring-in case also needs NINE_NUM.
- **Run:**
  - from `%TEMP%\lbclk`: `PHONES_EXTRA_STATE= py -3 <bench-1213c>\run_kit.py <bench-1213c>\t9_hold_yield_rig.py`;
  - it makes 2 GV calls from the 9 Pro to the 7a, 30 s apart.
- **If it passes:** merge #22 and flash a release image.

## Rig kit
`lark_bridge-evidence/bench-1213c/` holds T7/T8 (recovered from Antigravity's transcript) and T9, plus their helpers (`j_dry.py`, `gvnum.py`, `run_kit.py`, `ninenum.py`). They import `car_assist` from `car-1208`, and run_kit runs them with cwd `car-1208`.

## Rules
Take `firmware/tools/rig-lock.ps1` before using the rig, the phones or the boards. S31 builds run in WSL as root (`wsl -d Debian -u root`): the IDF is under /root/esp.
