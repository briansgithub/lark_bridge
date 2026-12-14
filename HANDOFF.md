# HANDOFF: car voice tags (journal 0100, Plan 0102, Gemini 0113) and S31 freeze recovery

_Replaced each session, never appended. Delete it once the ring-in check below is done. Last update: 2026-12-14 ~02:25 ET._

## Landed on main (f8dd370)
- **PR #15:** a journal stopped on the phone ends cleanly.
- **PR #16 / #18 / #19:** Journal app integration build: boot/update start, Gemini 13, recording UI, contacts, PlanTag tests, no silent background recordings.
- **PR #17:** the Gemini tag 555-0113.
- **PR #20:** the AGENTS.md "before you say done" checklist.
- **PR #21:** the S31 freeze probe (a frozen link restarts in about 7 s, not 30 s) and the 20 s post-session HFP hold.
- **PR #22:** the hold ends early when a real phone call appears:
  - on a ring, at any time;
  - on any call once the journal's 10 s mask tail is over.
- **Rig results:**
  - P1b (Plan tag end to end) 16/16, 12-13 18:27: `lark_bridge-evidence/car-1208/car_assist_20261213-182655_report.txt`.
  - T7/T8 (PR #21) passed 12-13 19:30-19:55.
  - T9 (PR #22) 16/16, 12-14 02:20: `lark_bridge-evidence/bench-1213c/t9_run5.txt`.

## Bench state
- S31: test image `80ebeed53f91-test-exp`, the PR #22 source (`lark_bridge-evidence/car-1208/s31_test_80ebeed.*`).
- 32UE: `8e788d19ab8e-test`, with call_fwd 0.
- 9 Pro: Bluetooth was off when I found it at 02:15, so I turned it back off after the tests. With it off, the S31 cannot reach the phone.

## Open
- **The incoming-ring case of PR #22 is untested on hardware.** It needs NINE_NUM, the 9 Pro's own number, from Brian. To run it, add a T9 case where the 7a calls the 9 Pro (`gv7a.call()`) at +5 s after a session ends.
- **If the rig car stops connecting after a network outage:** run `fault reboot` on the 32UE. It reconnects to its saved car within 5 s.

## Rig kit
`lark_bridge-evidence/bench-1213c/` holds T7/T8 (recovered from Antigravity's transcript) and T9, plus their helpers. Run them from `%TEMP%\lbclk`:

`PHONES_EXTRA_STATE= py -3 <bench-1213c>\run_kit.py <bench-1213c>\<script>`

## Rules
- Take `firmware/tools/rig-lock.ps1` before using the rig, the phones or the boards.
- S31 builds run in WSL as root (`wsl -d Debian -u root`): the IDF is under /root/esp.
