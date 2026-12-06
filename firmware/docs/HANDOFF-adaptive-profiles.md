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
- Release images for the car test (current): `lark_bridge-evidence\release-e3f8d2a\`, with `SHA256SUMS.txt`. Older sets (superseded): `release-52867ac` (no 32UE heap guard), `release-474cd42`, `release-709e804`, `release-dfb8781`.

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

The 7a has no SIM, so calls were Discord voice calls: the Emojis server, General voice channel. To pair the 7a, the S31's bond storage (NVS) was backed up, erased, and restored afterwards. The backup is in `lark_bridge-evidence\nvs-backup-9pro-20261204\`. The hardening run below paired the 7a again; the 9 Pro bond was restored from that backup afterwards (`peer_bound: true`), and the 7a has forgotten LarkBridge.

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
| Release images (`release-e3f8d2a`, S31 with AEC overlays, 32UE without) | no test-fault strings; S31 `5f64abd2…`, 32UE `024082ca…` |
| 8 h random soak (`soak8h.log`, 417 random events: 79 car, 114 mic, 77 Discord calls, 46 phone BT, 101 idle; music via rig AVRCP) | No reboots, no panics, no leak (S31 heap min flat; 32UE min 26,664 B all night). Settle: headset avg 5.0 s (max 12), A2DP 1.5 s (max 4), released 7.0 s (max 57) vs targets 20/30/90 s. 8 beeps, 6 grace cancels, 3 call moves. All 10 unrequested HFP drops and all 4 strikes were phone-BT-off. **But: the bench stalled for the last 2 h 35 min (Findings 4 and 5).** |
| Orphaned-ACL recycle (`orphan_probe.py`: phone BT off, inject `fault conn_exists` while an A2DP page is in flight) | old firmware: FAIL (no recycle); **fixed in 52867ac**: 3/3 PASS, recycle 5 s after the page |
| 3 h regression soak on 52867ac (`soak3h_fix.log`, 144 events: 30 car, 39 mic, 35 calls, 14 phone BT, 26 idle), with stall detection | **PASS.** 0 stalls, 0 reboots, heap flat (32UE min 24,800 B). One recycle at +0:26: a real collision orphan (same signature as Finding 4), recycled 5 s after the page and A2DP back 14 s after the first 0x0b. All 4 unrequested HFP drops and the 1 strike were phone-BT-off. Settle max: headset 12 s, A2DP 17 s, released 30 s |
| Release-image soak 1 (`soak6h_release.log`, release-52867ac, 7a re-paired, no mic events: car-only A2DP path) | stopped at 54 min: **32UE heap collapse** (Finding 6). Also one genuine orphan recycle on the release S31, recovered |
| 32UE A2DP heap guard (`guard_probe.py`: music streaming, `fault heap_squeeze` to ~14 KB free) | **e374509**: 3/3 PASS: guard pauses at ~10 KB free, no `malloc failed`, car link stays up, resumes on release |
| Release-image soak 2 (`soak6h_release2.log`, guard image from CI) | 63 steps / 1 h 15 min clean (heap min 33.7 KB; guard never needed); stopped to run the guard probe |
| Release-image soak 3 (`soak6h_release3.log`, release-e3f8d2a, 6 h, 311 events: 62 car, 53 Discord calls, 29 phone BT, 167 idle; no mic events) | `car_report` PASS: 0 reboots, 0 recycles, 0 strikes, no `malloc failed`, guard never paused, 32UE heap min 34,684 B. Settle: A2DP avg 3.4 s (max 6), released 4.8 s (max 52). **2 stalls (Finding 5)**, both fixed by one tap in phone Settings. The soak's stall check under-counted them; `soak2.py` now accumulates phone+car exposure and resets only on a connected profile |

New code: 5e241cc (recycle/0x0b stats, `fault conn_exists`), fa52233 (fuzz test), e1b04b7
(`tools/car_report.py`), ab99e3b (`docs/car-checklist-adaptive.md`), 698cd23 (portable-core CI
fix: `M_PI` under strict C11), b0bbf24 (slow return for a flaky mic), 51de6af (one beep per
minute), 52867ac (orphaned-ACL recycle now fires during A2DP pages).

**Findings for Brian (decisions):**
1. **Car lost mid-call** (car BT drops while the bridge stays powered): HFP is kept by the spec,
   so the call stays on LarkBridge with no speaker until it ends. Proposal: treat it like mic
   loss (move the call to the phone after the 10 s car-absent debounce).
2. **Call starts on the phone, then the car or mic comes back** (cases B, F and the earlier C):
   HFP reconnects and Android moves the live call into the car. The S31 cannot see a call
   without HFP. Probably wanted; it does break "no automatic return mid-call".
3. **32UE heap dip:** min free fell to 10.8 KB once, when the car dropped while music was
   streaming (free 55-63 KB otherwise, no leak over 20 min). Not seen again in the 8 h soak
   (min 26,664 B from boot, never lower).
4. **Orphaned ACL was never recycled (fixed, 52867ac).** At +5:23 of the soak, the phone's
   inbound connect collided with the S31's outbound A2DP page and the controller kept a
   half-open ACL (0x0b Conn Exists, "rcvd ACL for unknown handle"). e9e89c6's recycle was
   meant for exactly this but could not fire: the A2DP profile sits in CONNECTING for the
   whole 0x0b retry loop, and the old rule re-baselined the counter on every tick of it. It
   only ever worked with the injected fault on an HFP page. The orphan cleared by itself
   69 s later when the phone dropped it.
5. **Nobody pages anybody (decision needed).** After that collision, Android logged
   `autoConnect(): There was no A2DP/HFP device to auto connect to` and stopped
   auto-connecting LarkBridge when Bluetooth came on (`mIsA2dpProfileConnectedFail=true`).
   With no phone, the 32UE does not page the car (8f0fdff); with no car, the S31 does not
   page the phone. The bench sat idle for 2 h 35 min. One tap on LarkBridge in the phone's
   Bluetooth settings recovered everything in under a second.
   - In the car this is broken by a power cycle (the bridge boots with the ignition and
     the 32UE pages the car), or by a head unit that pages its last device. The rig never
     pages (it shows the 32UE as not paired), so the bench is the worst case.
   - **Seen again, for about 2 h** (release soak 3, release-e3f8d2a, from about +2:23): from
     then on the 7a no longer auto-connected LarkBridge, even across six phone Bluetooth off/on
     toggles while the car was present, so the 32UE kept the car released and nothing paged.
     Every window with phone and car both on was under the soak's 240 s stall threshold, so the
     detector only fired at +4:22 (manual tap on LarkBridge fixed it at once). It recurred at +5:35 (fired after 262 s). Bench-only in
     practice: in the car, ignition power-cycles the bridge, the 32UE pages the car, the S31 then
     pages the phone, and the phone accepts an inbound page whatever its auto-connect state. It
     would bite a car that keeps USB powered and whose head unit never pages the 32UE.
   - Options: (a) accept it, since the car's power cycle covers it; (b) 32UE pages the car
     every few minutes while released, if that does not steal the car from other phones;
     (c) S31 pages the phone at a low rate while released. (b) or (c) changes "offer only
     what's connected" only for the pairing link, never the profiles.
6. **32UE heap collapse while streaming (fixed, e374509).** Release soak, music to the rig car,
   no soak event: free heap fell from ~51 KB to 2.5 KB, then 248 B; Bluedroid logged
   `malloc failed size=4112` / `btc_media_aa_prep_sbc_2_send no buffer`. IDF's A2DP source
   allocates a full 4112-byte buffer per media packet and holds up to 27 in its queue
   (hardcoded) plus more in AVDTP/L2CAP while the car link is congested: about twice our free
   heap. The case-A3 dip to 10.8 KB was the same mechanism. The data callback now feeds
   nothing below 16 KB free (resume at 24 KB), so new buffers are freed instead of queued;
   stats report `a2dp.heap_pause`, and `car_report.py` flags any 32UE `malloc failed`.
   Audio pauses only while the heap is that low.

## Remaining work

0. **Bench → 9 Pro (again):** restored once on 2026-12-04, then the S31 NVS was erased on 2026-12-05 to re-pair the 7a for the release-image soaks. At the end, write the 9 Pro backup (sha256 2d64dcd7…) back at 0x9000, check `peer_bound`, and make the 7a forget LarkBridge.
1. **Optional with the 9 Pro:** rerun `_approve\larkbridge_test_phases_claude.py --phone-retry` (default phone = 9 Pro). The recycle now also fires on A2DP pages (52867ac).
2. ~~Real Lark TX check~~ **PASS 2026-12-04:** TX on → mic live in 1.2 s, HFP up 4.8 s after switch-on; TX off → HFP dropped 11 s later, A2DP kept (`lark_bridge-evidence/phase0/txwatch.out`).
3. **Real phone call** on the 9 Pro with the Lark TX turned off mid-call, as a final confirmation of the beep and the call move.
4. **Car test (Brian):**
   - Flash `release-e3f8d2a`, run `car_capture.py`, and walk `docs/car-checklist-adaptive.md`; afterwards run `tools/car_report.py <s31 log> <output log>` on the capture (pass both: the 32UE heap checks need the second).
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
