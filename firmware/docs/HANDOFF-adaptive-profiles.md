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

## Where things are

- Repo `briansgithub/lark_bridge`, branch `claude/car-ux-features`, PR #4 (open).
  Worktree on BigBoy: `C:\Users\user1\Desktop\Projects\lark_bridge-car-ux`.
- **Unpushed:** `9c7b185 feat(s31): page and keep only the profiles that are usable` and
  this file. Push them first (`git push origin claude/car-ux-features`).
- Ignore the phantom `M firmware/output/main/output_bluetooth.h`: it is a line-ending-only
  change with an empty diff. Don't stage it.
- Bench scripts and logs: `C:\Users\user1\Desktop\Projects\lark_bridge-evidence\phase0\`
  (`adaptive_run.py` / `adaptive_run2.py` scenario runners, `s31cmd.py`, `pxsnap.sh`).
  Car capture: `lark_bridge-evidence\car-test\car_capture.py`.

## Done and verified on the bench

| Commit | What |
|---|---|
| 8596c84 | S31 controller crash fix (tlsf double free during sniff). `bt_extra/lb_no_sniff.c` wraps `BTM_SetPowerMode` and `BTM_SetLinkPolicy`. Soak: 3 reboots + 10 HFP cycles, 0 sniff, 0 crashes. |
| c5b58b4 | Lark signal stats (`sig_n/sig_nz/sig_peak`), test hooks `fault hfp_hold/hfp_release`, Phase 0 results in the plan. |
| 3b8b480 + a0b872e | Phase 1: `s31/main/presence_policy.h` (pure state machine), `presence.c` (1 s observer task), host test `s31/host_tests/test_presence_policy.c`, `presence{}` object in S31 `status`. |
| 9c7b185 | S31 side of Phases 2–3: the reconnect worker (`adaptive_profiles_step` in `bt_gateway.c`) pages only wanted profiles and drops unwanted ones; new ready bit `BRIDGE_READY_PHONE` (bit 7) sent to the 32UE; Kconfig `LARKBRIDGE_S31_ADAPTIVE_PROFILES` (default y); test hooks `fault mic_off / mic_on / mic_auto`. |

Bench results for 9c7b185 (Pixel 9 Pro + rig as car):
- With the rig blocked, the phone was released 10 s later; it reconnected 7 s after the rig returned.
- With the mic forced off, HFP dropped after 10 s while A2DP stayed.
- With the mic forced on, HFP returned in about 2.5 s.
- No crashes.

Logs: `phase0\adaptive_run1.log`, `adaptive_run2.log`.

Phase 0 facts that matter:
- **Lark TX detection:** off or out of range gives exact zeros. On and quiet gives at least 67% non-zero samples, even with its noise filter on. The detector threshold is at least 10% non-zero per 1 s window.
- **Pixel when the S31 drops HFP (no call):** A2DP stays and the phone never reopens HFP by itself. Its connection policy (the user's toggles) is untouched.

## Remaining work (in order)

1. **Push** 9c7b185 and this file. Add the 9c7b185 bench results to the plan under Phases 2/3.
2. **32UE side of Phase 2** (`firmware/output/main/`):
   - When the car is connected and the S31's `BRIDGE_READY_PHONE` bit has been clear for 30 s, release the car: disconnect A2DP source and HFP AG (`output_hfp_ag_disconnect()`), then stop paging it.
   - Page the car again as soon as the bit returns. A fresh boot always pages, and the 2-min boot listen window stays as it is.
   - The S31's flags arrive in `output_policy` (`remote_ready_flags`, set via `output_control.c`). Add a locked accessor, gate the `BT_STATE_WAITING` paging in `bluetooth_worker()` (`output_bluetooth.c`), and add a host test in `output/host_tests` if the logic is non-trivial.
   - Keep the deadlock guard: the S31 keeps an inbound phone 60 s with no car, and the 32UE pages the car when it sees a phone.
   - **Exit:**
     - Turn the Pixel's Bluetooth off (`adb shell cmd bluetooth_manager disable`). The 32UE should release the rig within about 30 s.
     - Turn it back on (`enable`). The phone connects to the S31 and the 32UE pages the rig. Everything should be back within about 20 s.
     - If Android does not auto-connect on enable, record that and decide whether the S31 should page the phone for a while after boot or after the car returns.
3. **Phase 4: the 15 s mic-loss rule in a real call.**
   - **Beep:** on `S31_PRESENCE_EV_GRACE_START` (logged in `presence.c`), play a short beep on the car speakers. Find how the test-image tone hook injects audio into the path to the 32UE and add a production equivalent. Optionally add a distinct tone when HFP returns.
   - **Mid-call HFP drop:** this test is NOT done yet. It needs Brian to place a call (or use adb `am start -a android.intent.action.CALL -d tel:<number>` only if Brian gives a number). During the call, run `fault mic_off`. Expect the beep after about 2 s and HFP dropped at 15 s. Check that the call moves to the phone earpiece (`adb shell dumpsys telecom`, audio route) and music is unaffected. Run `fault mic_on` within 15 s and expect a cancel.
   - **Blind spot:** without HFP, the S31 cannot see calls. Test whether Android moves an active call onto a newly connected HFP device: start a call in car-only mode, then run `fault mic_on`. If it does, keep or strengthen `S31_PRESENCE_REARM_MS` (60 s) and consider not adding HFP while A2DP is streaming call audio. Document the result in the plan.
4. **Release builds:** build both boards as `release` (S31 and output) and confirm they compile.
5. **Phase 5: car test.**
   - Give Brian the images to flash, plus a checklist covering every transition (TX on/off before and during a call, car on/off).
   - He runs `car_capture.py` on the laptop; analyse the logs from `lark_bridge-evidence`.
   - Update `firmware/docs/HANDOFF.md`, the qualification matrix and the PR #4 description.
   - Delete this file when everything has landed.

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
