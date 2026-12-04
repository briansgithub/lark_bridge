# Handoff: adaptive profiles ("LarkBridge shows itself as only what's connected")

For the next agent. Written 2026-12-03. Delete this file when the work lands.

## Goal

Finish `firmware/docs/plan-adaptive-profiles.md` (read it first; it is the spec) and
get every phase's exit criteria passing on the bench, then hand Brian a car test.

| Connected to LarkBridge | Phone sees | Calls | Music |
|---|---|---|---|
| Car + live Lark mic | Headset (HFP + A2DP) | LarkBridge | Car |
| Car only | A2DP only | Stay on the phone | Car |
| Mic only, or nothing | Paired but idle (released) | Phone | Phone |

Mic lost mid-call: keep the call 15 s (beep on the car speakers at the start, cancel if
the mic returns), then drop HFP only so the call moves to the phone. No automatic return
mid-call.

## Where things are (updated 2026-12-04 overnight)

- Repo `briansgithub/lark_bridge`, branch `claude/car-ux-features`, PR #4 (open).
  Worktree on BigBoy: `C:\Users\user1\Desktop\Projects\lark_bridge-car-ux`. All commits
  below are pushed. Pushing works with the saved `gh` keyring login (no device code needed).
- Uncommitted, not ours: Codex's edit to `plan-adaptive-profiles.md` (Phase 2 retry notes)
  and an editor swap file `firmware/docs/.HANDOFF-adaptive-profiles.md.swp`. Commit or drop
  them only with Brian's say-so.
- Ignore the phantom `M firmware/output/main/output_bluetooth.h` (line endings only).
- Bench scripts and logs are in `lark_bridge-evidence\phase0\`:
  - `soak.py`: unattended Phase 2-3 soak.
  - `adaptive_run*.py`: scenario runners.
  - `goertzel.py`: tone detector for rig recordings.
- Phone-retry bench test:
  - `_approve\larkbridge-test-phone-retry.cmd` is Codex's, pinned to f2da45d.
  - `_approve\larkbridge_test_phases_claude.py --phone-retry` is a copy pinned to e9e89c6. It finds the Pixel 9 Pro on adb by model and writes its report to `_approve\larkbridge-test-phone-retry-claude.result.txt`.
- Release images for the car test are in `lark_bridge-evidence\release-474cd42\`, with SHA256SUMS.

## Done and verified on the bench

| Commit | What |
|---|---|
| 8596c84 | S31 controller crash fix (tlsf double free during sniff). |
| c5b58b4 | Lark signal stats, `fault hfp_hold/hfp_release`, Phase 0 results. |
| 3b8b480 + a0b872e | Phase 1 presence model + host tests. |
| 9c7b185 | S31 side of Phases 2-3 (page/keep only wanted profiles, `BRIDGE_READY_PHONE`, `fault mic_off/on/auto`). |
| 8f0fdff (Codex) | 32UE releases the car after sustained phone absence; pages it again when the phone returns. |
| f2da45d (Codex) | S31 retries the phone for 60 s after a deliberate car release. Bench run 2 FAILED (see e9e89c6). |
| e9e89c6 | Fix for the f2da45d failure (details below). **Not yet bench-verified: needs the Pixel 9 Pro on adb.** |
| fc81fbd | Phase 4 beep (details below). Verified on the rig tap (0.4 s 880 Hz burst). |
| 474cd42 | Restored the executable bit that 8ec5557 dropped from `scripts/bootstrap/70-verify.sh`. |

**e9e89c6 details:**
- Why f2da45d failed: the Pixel's Bluetooth came back mid-page and the controller kept an orphaned, half-open ACL. Every later page hit HCI 0x0b inside L2CAP's own retry loop.
- The existing recycle path was unreachable, because the masked HFP looked "up".
- The fix: `bt_extra/lb_acl_watch.c` counts 0x0b via `--wrap=l2c_link_hci_conn_comp`. The worker then recycles the stack (HCI_Reset) after a full page of 0x0b with no real profile up.

**fc81fbd details:**
- A 400 ms 880 Hz beep at -12 dBFS is mixed into the car output when the mid-call grace starts.
- Adds `fault beep`, a `presence.beeps` stat and the host test `test_beep.c`.
- The beep is only audible while something is routed: the 32UE mutes its output when idle. A call always routes.

Release builds of 474cd42 compile for both boards. Build the 32UE WITHOUT the S31 AEC overlays: `LB_EXTRA_DEFAULTS` is S31-only.

Overnight soak: 25 cycles of mic off/on and rig block/unblock, on the S31 test image of e9e89c6 plus the beep. Result: **25/25 cycles passed, 0 crashes, 0 stack recycles** (about 76 s per cycle: mic off → A2DP only in about 12 s, mic on → headset in about 6-8 s, car gone → phone released in about 37 s, car back → headset in about 20 s). Log: `phase0soak1.log`.

## Remaining work (in order)

1. **Phone-retry test (needs adb to the Pixel 9 Pro).**
   - Wireless debugging was off all night; the port reporter saw port 37461 refusing connections.
   - With it on, run `py -3 -B -u _approve\larkbridge_test_phases_claude.py --phone-retry`. It builds and flashes e9e89c6 and toggles the Pixel's Bluetooth.
   - Pass = both links back within 20 s and no new strike. Repeat 3 times.
   - If the orphan recycle fires (`hit 0x0b` in s31.log), recovery takes about 5 s (boot hold) plus a page.
   - If that misses the 20 s target, also delay the first retry page by about 6 s after the car-release bit appears. That lets the Pixel's Bluetooth finish starting before we page it.
2. **Mid-call test (needs Brian on a call).**
   - During a call on LarkBridge, run `fault mic_off`. Expect:
     - the beep at about 2 s;
     - HFP dropped at 15 s, with the call on the phone earpiece (`adb shell dumpsys telecom`);
     - music unaffected.
   - Run `fault mic_on` within 15 s and expect a cancel.
   - Blind-spot check: start a call in car-only mode, run `fault mic_on`, and see whether Android moves the active call to LarkBridge.
   - Record both results in the plan.
3. **Real Lark TX check (Brian):** TX off → HFP drops after about 10 s; TX on → HFP comes back.
4. **Car test (Brian):**
   - Flash `release-474cd42`, or a newer release after item 1.
   - Run `car_capture.py` and walk the checklist in the plan's Phase 5.
   - Then update `firmware/docs/HANDOFF.md`, the qualification matrix and the PR #4 description, and delete this file.

Known design choices (see the plan's Phase 1 notes):
- During a call only HFP is frozen; A2DP follows the car.
- The beep plays at 2 s of silence; the call moves at 15 s from the signal loss.
- After a mid-call drop, HFP returns only after 60 s of live mic.

## Bench how-to (BigBoy)

- **Boards** (each powered only by its own USB cable, so a replug is a cold boot):
  - S31 = COM3, faces the phone; IDF v6.1-rc1, USB-JTAG console.
  - 32UE = COM4, faces the car; IDF v6.0.2.
- **Build** (Git Bash; WSL Debian, native IDF as root):
  ```
  export LB_SOURCE_COMMIT=$(git rev-parse --short HEAD) LB_SOURCE_DIRTY=1 \
    LB_EXTRA_DEFAULTS="sdkconfig.aec-fd;sdkconfig.aec-uplink" \
    WSLENV=LB_SOURCE_COMMIT:LB_SOURCE_DIRTY:LB_EXTRA_DEFAULTS MSYS_NO_PATHCONV=1
  wsl -d Debian -u root -- bash /mnt/c/Users/user1/Desktop/Projects/lark_bridge-car-ux/firmware/tools/build_native_wsl.sh s31 test
  ```
  - Use `output` instead of `s31` for the 32UE, and `release` instead of `test` for release images.
  - The AEC overlays are Brian's chosen S31 config (echo-cancelled call mic).
  - Switching between test and release forces a full rebuild.
  - C: has about 19 GB free. A "No space left on device" error happened once and was transient; just retry.
- **Flash:**
  - S31: `py -3 -m esptool -p COM3 write-flash 0x10000 firmware/s31/build/larkbridge_s31_gateway.bin`
  - 32UE: `py -3 -m esptool --chip esp32 -p COM4 -b 921600 write-flash 0x10000 firmware/output/build/larkbridge_output.bin`
- **Host tests:**
  ```
  wsl -d Debian -u root -- bash -lc 'cmake -S <repo>/firmware/s31/host_tests -B /tmp/ht && cmake --build /tmp/ht && ctest --test-dir /tmp/ht'
  ```
  The same pattern works for `output/host_tests`. `tools/build_firmware.py host` also exists.
- **Serial:** open ports with DTR and RTS released (`s.dtr=False; s.rts=False` before `open()`), or you reset or boot-strap the boards.
  - Console commands: `status`, `fault <kind>` (test image only), and `sinks` / `pair` on the 32UE.
  - Look for `"presence":{...}` in the S31 status.
- **Rig (fake car)**, a Raspberry Pi:
  - SSH: `ssh -i ~/.ssh/id_ed25519_rig -o IdentitiesOnly=yes admin@192.168.0.251`. Check that `hostname` is `larkbridge-rig` first.
  - The 32UE's address is `88:F1:55:29:E5:42`.
  - `bluetoothctl block <addr>` / `unblock <addr>` simulates the car leaving and returning.
  - If the rig's BT is down: `sudo modprobe -r hci_uart && sudo modprobe hci_uart`.
  - Brian lets agents change the rig freely.
- **Pixel 9 Pro** over wireless adb: the last address was `10.33.33.242:42427`; the port changes, so ask Brian if it fails. Use `phase0/pxsnap.sh` for dumpsys snapshots.
- **Lark transmitter:** only Brian can switch it. Use `fault mic_off/mic_on/mic_auto` instead, and ask him only for final real-TX confirmation.

## Gotchas hit this session

- **Python on Windows:**
  - Always use `encoding='utf-8'` (or `PYTHONUTF8=1`) when rewriting files. A cp1252 failure mid-write emptied the plan doc once, which is why a0b872e exists.
  - Use `newline=''` to keep LF line endings.
  - When generating C from heredocs, check that `\n` escapes survive.
- WSL `find /` hangs walking `/mnt/c`, so search `/root` and `/opt` only.
- WSL git cannot read this worktree; run git from Windows Git Bash.

## Rules (from `C:\Users\user1\Desktop\Projects\AGENTS.md` and Brian's global AGENTS.md)

- Stage exact paths only; never `git add .` / `-A`.
- Ask before `reset --hard`, `clean -f`, discarding work or force-pushing.
- Never claim an unrun check passed.
- If blocked (adb, a phone call, TX switching, a car test), tell Brian at once with the single quickest unblock action, using `system-scripts\shared\notify\agent-alert.ps1 -Message "..."`.
- Keep working on everything that doesn't depend on the blocked step.
- End with Buds / Roses / Thorns / 2 Questions.
