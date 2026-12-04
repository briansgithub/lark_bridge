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

## Results 2026-12-04 (Pixel 7a, because Brian was away and the 9 Pro had no adb)

The 7a has no SIM, so calls were Discord voice calls: the Emojis server, General voice channel. To pair the 7a, the S31's bond storage (NVS) was backed up, erased, and restored afterwards. The backup is in `lark_bridge-evidence\nvs-backup-9pro-20261204\`. The 9 Pro bond is back (`peer_bound: true`), and the 7a has forgotten LarkBridge.

- **Phone-retry test, 3/3 PASS:** recovery took 9.7, 7.7 and 7.7 s against the 20 s target, with no strikes.
  - The orphan-ACL condition (0x0b) did not recur with the 7a, so e9e89c6's recycle path is still unexercised on hardware. It can still be checked with the 9 Pro.
  - Reports: `_approve\larkbridge-test-phone-retry-claude.result.txt`, plus the `lark_bridge-evidence\larkbridge-bench-oveb8f69-*` folders.
- **Mid-call, mic lost (case A), PASS:**
  - The beep plays 3.1 s after the loss.
  - HFP drops about 15 s after the loss (17.3 s measured, including polling).
  - Call audio moves to the phone earpiece, and A2DP stays connected.
- **Mid-call, mic back within the grace (case B), PASS:** the grace is cancelled and HFP stays up for the rest of the call.
- **Blind spot (case C), observed:** start a call in car-only mode, then the mic comes back.
  - HFP reconnects and Android moves the live call onto LarkBridge (`bt_sco_hs`).
  - This is likely the wanted behaviour (the mic came back, so the call goes to the car). Brian should confirm.
- **709e804:** open HFP call audio (SCO) now counts as a call, so VoIP apps without call indicators still get the 15 s grace. Discord happened to send indicators too.
- Logs: `phase0\midcall2.log` (cases B and C), `phase0\midcall_a1.log` (case A). Scripts: `phase0\midcall.py`, `midcall_a.py`, `ui7a.py`.
- Release images of 709e804 for the car test, with SHA256SUMS: `lark_bridge-evidence\release-709e804\`.

## Hardening run 2026-12-04 (Pixel 7a + Discord, rig as car)

Scripts and logs: `lark_bridge-evidence\phase0\` (`bench.py` shared helpers; `cases.py`,
`recovery.py`, `mic_flap.py`, `soak2.py`). Discord join/leave is now reliable (about 5 s):
open the voice channel from the verified channel list, tap Join only when it is green, leave
with the red hang-up button (force-stop leaves a ghost in the channel).

| Test | Result |
|---|---|
| Calls: car gone (A), car back (B), call ends in grace (C), call starts after mic loss (D), back-to-back (E), phone BT off/on (F); 3 runs each | 18/18 pass (F3 counted one strike: BT-off can send 0x13, the same code as Settings > Disconnect; by design, the phone reconnects itself) |
| Recovery: S31 crash, S31 reset, 32UE reset, both reset; 3 runs each | 12/12 pass. Headset back in 18-20 s (S31), 7-8 s (32UE), 17 s (both); no strikes, no recycles, bond kept |
| Flaky mic, no call (0.5-20 s on/off) | ≤10 s: no change at all. 20 s: HFP flapped every 40 s, **fixed in b0bbf24** (now settles to A2DP after one cycle) |
| Flaky mic in a call | Call always kept. 5 s flicker beeped 12 times in 2 min, **fixed in 51de6af** (2 beeps). 20 s: one beep, call moved at 15 s (correct). The 0.5 s case is a test artefact (forced mic is sampled once a second; the real Lark is judged over the whole window) |
| `fault conn_exists` while connected | ignored, as designed (5e241cc) |
| Host: presence fuzz (3000 x 4000 ticks) | pass; catches planted bugs |
| Release images | no test-fault strings |
| 8 h random soak (`soak8h.log`) | running |

New code: 5e241cc (recycle/0x0b stats, `fault conn_exists`), fa52233 (fuzz test), e1b04b7
(`tools/car_report.py`), ab99e3b (`docs/car-checklist-adaptive.md`), 698cd23 (portable-core CI
fix: `M_PI` under strict C11), b0bbf24 (slow return for a flaky mic), 51de6af (one beep per
minute).

**Findings for Brian (decisions):**
1. **Car lost mid-call** (car BT drops while the bridge stays powered): HFP is kept by the spec,
   so the call stays on LarkBridge with no speaker until it ends. Proposal: treat it like mic
   loss (move the call to the phone after the 10 s car-absent debounce).
2. **Call starts on the phone, then the car or mic comes back** (cases B, F and the earlier C):
   HFP reconnects and Android moves the live call into the car. The S31 cannot see a call
   without HFP. Probably wanted; it does break "no automatic return mid-call".
3. **32UE heap dip:** min free fell to 10.8 KB once, when the car dropped while music was
   streaming (free 55-63 KB otherwise, no leak over 20 min). The soak watches for it again.

## Remaining work

1. **Optional with the 9 Pro:** rerun `_approve\larkbridge_test_phases_claude.py --phone-retry` (default phone = 9 Pro) to see whether its earlier 0x0b orphan recurs and the recycle clears it.
2. ~~Real Lark TX check~~ **PASS 2026-12-04:** TX on → mic live in 1.2 s, HFP up 4.8 s after switch-on; TX off → HFP dropped 11 s later, A2DP kept (`lark_bridge-evidence/phase0/txwatch.out`).
3. **Real phone call** on the 9 Pro with the Lark TX turned off mid-call, as a final confirmation of the beep and the call move.
4. **Car test (Brian):**
   - Flash `release-709e804`, run `car_capture.py`, and walk the checklist in the plan's Phase 5.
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
