# Plan: LarkBridge shows itself as only what's actually connected

Status: Phases 0-1 done 2026-12-03 (except the mid-call HFP-drop check); Phase 2: 32UE release and car-first recovery verified on the Pi rig. Automatic recovery after the Pixel re-enables Bluetooth and the live-call checks remain open.

## Goal

The phone should only send audio to LarkBridge when something can use it:

| Connected to LarkBridge | Phone sees | Calls | Music |
|---|---|---|---|
| Car + live Lark mic | Headset (HFP + A2DP) | LarkBridge (Lark mic, car speakers) | Car |
| Car only | Speaker (A2DP only) | Stay on the phone | Car |
| Lark mic only | Nothing held (paired, idle) | Phone | Phone |
| Nothing | Nothing held (paired, idle) | Phone | Phone |

Bluetooth has no mic-only profile (HFP always carries the far end's voice to the
headset), so "mic only" is treated as "nothing".

## Behaviour rules

- **Mic live**: the Lark transmitter is on (its signal is not digital silence), not
  voice activity. Present after 1 s live; absent after 10 s without signal.
- **Car present**: 32UE reports A2DP to a car up (S31 `out_link` / `READY_AUDIO`).
  Absent after 10 s, so short car-link blips don't drop the phone.
- **Mic lost during a call**: keep the call on LarkBridge for 15 s. A short beep
  plays on the car speakers when the countdown starts. If the mic comes back within
  15 s, cancel. Otherwise drop HFP only: the call moves to the phone, music stays on
  the car. Do not move a live call back automatically; reconnect HFP after the call
  ends if the mic is live.
- **Mic lost, no call**: drop HFP after the 10 s absence window.
- **Never change profiles mid-call except the 15 s mic-loss rule.**
- Our own profile drops are local disconnects and must not count as intentional user
  disconnect strikes, nor lift strike suppression.

## Phases

### Phase 0: measure (bench, no product code)

1. Lark transmitter on vs off: capture UAC PCM from the S31 (test hook) with TX off,
   TX on and silent, TX on and speaking. Expect TX off = exact zeros; confirm and
   pick the detector (e.g. any non-zero sample within 250 ms windows).
2. Pixel 9 Pro reactions (rig as car):
   - S31 drops HFP mid-call: does the call move to the earpiece cleanly?
   - S31 drops HFP while A2DP stays: does Android keep A2DP and show "no phone"?
   - Does Android re-open HFP by itself after we drop it, and how often? (decides
     whether we refuse inbound HFP or let it connect then drop it)
   - Does dropping profiles change the phone's per-device toggles (connection policy)?
3. Write results into this file before Phase 1.

Exit: detector chosen; Android behaviour known for each transition.

#### Phase 0 results (2026-12-03, bench, Pixel 9 Pro + rig as car)

- **Lark detector.** TX off or out of range = exact zeros (0 non-zero samples). TX on and
  quiet = ~97% non-zero samples (67-88% with the transmitter's noise filter on, peak
  5-44); speech peaks up to ~11k. Detector: >= 10% non-zero samples in a 1 s window.
  Wide margin both ways; noise-filter mode is still "live". Stats: `sig_n`, `sig_nz`,
  `sig_peak` in S31 `status` (window resets on each read).
- **HFP dropped by the S31, no call** (test hook `fault hfp_hold`): A2DP stays connected
  and music keeps playing; Android shows the device as media-only. The phone made
  **no** attempt to reopen HFP in ~4 min. A2DP/HFP connection policy stayed at 100
  (the user's toggles are not changed). On release the S31 reopens HFP and the phone
  accepts at once. → Phase 3 can simply not open HFP; refusal of inbound HFP is a
  fallback only.
- **Mid-call HFP drop**: not measured yet (needs a live call); do before Phase 4.
- **Found and fixed: S31 controller crash on HFP reconnect.** `tlsf_free ... block
  already marked as free` in the BT controller (`r_olc_acl_datapath_lmp_tx_prog`)
  during sniff/unsniff churn right after the SLC comes up. e3b6f1d's link-policy
  default was not enough: BTA PM asks for sniff via `BTM_SetPowerMode` (no policy
  check), and BTA AV re-enables sniff in the per-link policy so the phone could start
  sniff. Fix: `bt_extra/lb_no_sniff.c` wraps both calls (`-Wl,--wrap`). Soak: 3
  reboots + 10 HFP drop/reopen cycles → 0 sniff commands, 0 mode changes, 0 crashes
  (`policy_masked` 6).

### Phase 1: presence model (S31, no behaviour change)

- `s31/main/presence_policy.h`: pure state machine like `reconnect_timer.h`.
  Inputs: `car_present`, `mic_signal`, `call_active`, `now_ms`. Output: wanted
  profiles `NONE | A2DP | A2DP_HFP`, plus `grace_active` and timers.
- Lark detector in the UAC path feeding `mic_signal`.
- Host tests for every rule above (debounce, 15 s grace, cancel, no mid-call return).
- Telemetry: `car_present`, `mic_live`, `wanted_profiles`, `grace_ms` in S31 stats.

Exit: host tests pass; bench logs show the model tracking reality with no actions taken.

Done 2026-12-03: `presence_policy.h` + `presence.c` (1 s observer task), host test
`test_presence_policy.c`. Car = 32UE `BRIDGE_READY_PEER` (car connected, playing or
not). Status shows `presence{car,mic,mic_sig,in_call,rearm,wanted,grace_ms,changes}`.
Bench: rig blocked -> `car absent`, wanted `none` 10 s later; unblocked -> back to
`a2dp_hfp` once the 32UE reconnected. Design notes from building it:
- During a call only HFP is frozen; A2DP alone may follow the car.
- Once HFP is dropped mid-call the S31 can no longer see the call (call state lives
  on HFP), so "no return mid-call" is enforced by waiting for 60 s of live mic
  (`S31_PRESENCE_REARM_MS`) instead. Same blind spot in "car only": a mic turned on
  during a phone call would bring HFP up mid-call. Check in the mid-call Pixel test
  whether Android moves an active call to a newly connected headset.
- The mic-loss beep fires after 2 s of silence (ignores one RF hiccup); the call
  still moves 15 s after the signal was lost.

### Phase 2: "nothing connected" releases the phone and the car

- S31: wanted = NONE → disconnect A2DP and HFP, stop paging, stay connectable but
  not discoverable. When wanted becomes non-NONE, page the phone (existing reconnect
  logic, gated by the strike suppression as today).
- 32UE: if the S31 reports no phone for 30 s, release the car and stop paging it;
  page the car again when the phone returns. Keep the boot listen window.
- Make sure local drops don't count as strikes.
- Deadlock guard: the S31 keeps an inbound phone connection for 60 s with no car,
  giving the 32UE time to page the car. A fresh 32UE boot or an inbound car
  connection can also restart the chain.
- If the 32UE deliberately released the car after losing the phone, it signals
  that reason to the S31. The S31 retries the bonded phone for A2DP for up to 60 s
  using the existing reconnect pacing and manual-disconnect suppression. A normal
  car outage does not start this window. After expiry, the phone or car must
  initiate. This retry was added in f2da45d and still needs bench verification.

Exit (bench): unplug the car side (rig) → phone released within ~10 s and plays on
its own speaker; reconnect within ~10 s of the rig returning. Same for the 32UE
releasing the rig when the phone goes away.

Bench result (2026-12-03, Pixel 9 Pro and fake-car rig): the S31 released the phone about
10 s after the rig was blocked and reconnected about 7 s after it returned. The reverse
direction was implemented in 8f0fdff and tested with both boards flashed from that commit.
Evidence for these idle tests: sibling evidence directory, phase0/adaptive_run{1,2}.log.
The logs identify the test build as a0b872e-dirty-test-exp; the handoff associates it with 9c7b185.

**2026-12-04, both boards on 8f0fdff, Pixel 9 Pro and Pi rig.** With Pixel Bluetooth off,
the 32UE received the clear phone flag and released A2DP and HFP in about 33 s. Both
profiles remained down until Bluetooth was re-enabled. The UART link remained healthy
and the S31 recorded zero intentional-disconnect strikes. Both links were still down
38 s after re-enable. Selecting LarkBridge on the Pixel restored the links for the
next bench run. Evidence: `phone-release-20261204-010329` in the sibling evidence folder.

The first car-first run entered wanted=none after blocking the rig, while the recent
manual Pixel connection was still within the 60 s inbound-phone hold. Start the
timed car-first test only after the phone has been connected for at least 60 s.
Evidence: `rig-reconnect-20261204-010712`. In the rerun, after allowing the hold to expire, the S31
released the Pixel 14.0 s after the rig was blocked. Both A2DP links recovered 19.2 s
after the rig was unblocked. The 32UE tried its saved Honda peer before reconnecting
to the rig. The S31 saw a local disconnect (0x16) and added no disconnect strikes.
Evidence: `rig-reconnect-20261204-010959`.

### Phase 3: "car only" = music only

- wanted = A2DP → connect A2DP only; if HFP is up and no call, drop it.
- Inbound HFP from the phone: handled per Phase 0 (refuse, or accept then drop).

Exit: with the Lark TX off, music plays in the car and calls ring and stay on the phone.

Bench result (same setup): forcing mic_off with no call active dropped HFP after about
10 s while A2DP stayed connected. Forcing mic_on restored HFP in about 2.5 s. The
handoff reports no crashes in these runs. On 8f0fdff, the first run exceeded the
10 s HFP recovery window. In a longer run after the car-first test, HFP opened in
22.8 s on initial mic activation, dropped in 12.1 s with A2DP still connected, and
returned in 5.2 s on mic recovery. Evidence: `hfp-recovery-20261204-011151`.
Incoming-call routing still needs a call test.

### Phase 4: "car + live mic" = headset, with the 15 s rule

- wanted = A2DP_HFP → connect HFP once the mic has been live for 1 s.
- Mic loss with a call: 15 s grace + car beep, cancel on return, then drop HFP.
- After the call ends: reconnect HFP if the mic is live.

Exit (bench + car): TX on → calls use the Lark mic; TX off mid-call → beep, call moves to
the phone after 15 s, music unaffected; TX back on → HFP returns after the call.

### Phase 5: polish and car qualification

- Car checklist run of every transition on the CR-V with `car_capture.py`.
- Optional: a short distinct tone when HFP returns; phone-side name unchanged.
- Update HANDOFF.md and the qualification matrix.

## Out of scope (later)

Relaying calls through the 32UE AG to the car's own mic would let "car only" become a
full headset; revisit after Phase 5.
