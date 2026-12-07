# Plan: bench-testing car call commands forwarded to the phone

Goal: prove on the bench, without the car, that a call command from the car (answer, hang up,
dial, redial, voice, keypad tones) goes through LarkBridge to the phone, and that the phone's
call state comes back to the car. Every step should be scripted, so it can run unattended and
again after each change.

```text
rig Pi (plays the car)  --HFP-->  32UE gateway  --UART link-->  S31  --HFP-->  phone
  Answer/Hangup/Dial              CARBTN in                     AT+CHUP etc.    Discord / cellular
  <-- call indicators --          <-- CALL_STATE --             <-- CIEV/CLIP --
```

## What the bench already has (verified)

- **Car side:** the rig Pi's PipeWire hands-free unit answers, hangs up and dials like a car
  (`org.ofono.VoiceCallManager` / `org.ofono.VoiceCall` on its user bus). The probe bench run
  passed 4/4 (`phase0/callprobe_bench.py`).
- **32UE:** the probe image logs every car command (`CARBTN`) and already turns call states
  into the right indicators for the car (`CARCALL`, the same API calls a real mirror needs).
- **Phone side:** the Pixel 7a reports Discord voice calls to the S31 as HFP calls: `in_call`
  was true in 841 samples of `soak8h.log`. `bench.py` already joins and leaves calls and
  checks the Discord UI.
- **S31 API:** IDF v6.1-rc1 has every call command: `esp_hf_client_answer_call`,
  `reject_call` (sends AT+CHUP, used for both hang-up and reject), `dial` (NULL = redial),
  `start/stop_voice_recognition`, `send_dtmf`. The phone's replies arrive as
  `ESP_HF_CLIENT_AT_RESPONSE_EVT`, and its state as CIND call/callsetup/held, CLIP and RING.

## What the bench cannot answer

- Whether the CR-V mutes music while it is told a call is up. That is the car probe's step 7.
  The rig does not care, so the bench tests commands and state, not which audio path the car
  plays.

## Step 1: spikes on the 7a (about 1 h; needs only an S31 test hook)

Add the S31 test fault `phone_cmd <answer|hangup|dial N|redial|voice 0|1|dtmf D>`. It sends the
command straight to the phone, skipping the 32UE. Then find out what the 7a does with each:

| Spike | Command | Question | Pass looks like |
|-------|---------|----------|-----------------|
| S1 | hangup during a Discord call | Does Android end a Discord (self-managed) call on AT+CHUP? | Discord leaves the channel, `in_call` goes false |
| S2 | answer while a Discord DM call rings (Brian calls) | Does a DM ring show up as callsetup=1, and does ATA connect it? | Discord connects |
| S3 | dial 5550100 (no SIM) | What comes back with no SIM? | A clean ERROR, or callsetup then end; nothing stuck |
| S4 | voice 1 / voice 0 | Does Assistant start over HFP, and does it open call audio? | Assistant on screen (adb), +BVRA:1 |
| S5 | redial | No last number on the 7a | ERROR |
| S6 | dtmf 5 during a Discord call | Accepted? | OK |

Any spike that fails on the 7a moves that case to "needs the 9 Pro with Brian".

### Spike results (2026-12-06, Pixel 7a, no SIM; S31 test image `call phone ...`)

| Spike | Result |
|-------|--------|
| S1 hang-up in a Discord call | Phone answers OK and reports call=0, then Discord re-registers its call within about 1 s (callsetup 2, 3, call=1). Discord stays in the channel (2/2). **The car cannot end a Discord call**; expected to work for cellular calls (9 Pro, case 15). |
| S2 Discord DM ring | Not run: needs a second person to call. |
| S3 dial 5550100 | Phone OK; callsetup 2 then 3 then 0 within 0.4 s (no SIM); telecom lists an outgoing call. Nothing stuck. |
| S4 voice 1 / voice 0 | Reaches Android. On the 7a a "Complete action using Google / Tasker" chooser opens and the phone answers ERROR after 5 s if nobody picks. With Google picked, Assistant opens, the phone opens SCO and reports +BVRA 1 then 0. A phone with one assistant app should not show the chooser. |
| S5 redial | **Phone OK: it redials its own last number**, which no bridge allowlist can check. Test images now refuse REDIAL until `call allow redial` (RAM only). |
| S6 DTMF 5 in a Discord call | Phone OK (2/2). |

## Step 2: firmware slices, each testable on its own

1. **Link messages** (`bridge_protocol.h`), behind a new capability bit
   `BRIDGE_CAP_CALL_CONTROL`, so mixed firmware versions refuse instead of misbehaving:
   - `CALL_COMMAND`, 32UE to S31: id, kind (answer, hangup, dial, redial, voice on/off, dtmf),
     number of at most 32 digits.
   - `CALL_RESULT`, S31 to 32UE: id, ok / error / no phone.
   - `CALL_STATE`, S31 to 32UE: call, callsetup, held, caller number.

   Numbers cross the UART but are logged masked, as in the probe.
2. **S31:** executes `CALL_COMMAND`, reports the phone's AT reply as `CALL_RESULT`, and sends
   `CALL_STATE` on every CIND, CLIP or RING change and again after a link reconnect.
3. **32UE:** car commands become `CALL_COMMAND`. `CALL_STATE` drives the car indicators, the
   same path the fake call uses now.
   - ATD and BLDN answer the car only after `CALL_RESULT`, or ERROR after 3 s.
   - ATA and CHUP are already OK'd by the stack.
   - Audio stays on the music link until the car probe decides otherwise.
4. **Switch:** `call_fwd [0|1]` in NVS, off by default until the car test passes, like
   `hfp_ag`.
5. **Test hooks:**
   - 32UE `fault car <ata|chup|dial N|bldn|bvra 0|1|vts D>`: injects a car command for what
     the rig cannot send (PipeWire has no BLDN, BVRA or VTS).
   - S31 `fault phone_cmd ...` (step 1) and `fault callstate ...`: shows the car a call
     with no phone.
6. **Logging, one line per hop with the command id:**
   1. `CARBTN` (car to 32UE)
   2. `CALLFWD tx id=` (32UE)
   3. `CALLFWD rx id=` and `PHONECMD AT+CHUP -> OK` (S31)
   4. `CALLSTATE call=0` (S31)
   5. `CARCALL mirror` (32UE)

   A bench script can then time each hop.

Host tests (CI) for each slice:
- Message encode/decode, plus fuzz cases in the style of the existing link tests.
- The command map.
- The phone-to-car indicator map (reusing `fake_call_indicators`).
- The ATD wait-and-timeout logic.
- No phone or no link always gives ERROR and never a queued action.

## Step 3: single-hop bench checks

- **S31 to phone:** `fault phone_cmd` during Discord calls. Read the phone side from
  `adb shell dumpsys telecom` and the Discord UI.
- **32UE to car:** S31 `fault callstate` makes the rig see, answer and end calls, with no
  phone involved.
- **UART:** `CALL_COMMAND` / `CALL_RESULT` counters in stats, and the round trip under 100 ms.

## Step 4: end-to-end bench script (`phase0/callfwd_bench.py`, unattended)

Each case checks four views together:
- the rig's call list;
- the 32UE log;
- the S31 log;
- the phone (adb telecom + Discord UI).

It also times the car command against the phone state change.

| # | Case | Phone | Pass |
|---|------|-------|------|
| 1 | Active Discord call, car hangs up | 7a | Phone leaves within 1.5 s; rig call list empty |
| 2 | Call starts on the phone (join) | 7a | Rig shows an active call within 2 s |
| 3 | Call ends on the phone (leave) | 7a | Rig call ends within 2 s |
| 4 | Car dials 5550100 (no SIM) | 7a | Car gets ERROR within 3 s; nothing stuck on either side |
| 5 | Car redial | 7a | ERROR, cleanly |
| 6 | Car voice button on, then off | 7a | Assistant opens and closes |
| 7 | Keypad tone in a call | 7a | Phone answers OK |
| 8 | Any command with the phone's HFP down | none | ERROR within 1 s; no action later when the phone returns |
| 9 | UART link drop mid-call | 7a | Car told the call ended; no phantom call after the link returns |
| 10 | Double hang-up; answer then hang-up fast | 7a | One action each; all four views agree |
| 11 | Lark mic lost mid-call (call moves to the phone) | 7a | Car told the call ended when the audio leaves the car |
| 12 | S31 reboot mid-call | 7a | 32UE clears the mirror; the phone's call is unaffected |
| 13 | Car reconnects mid-call | 7a | Car sees the active call straight away (CIND) |
| 14 | 2 h soak: `soak2.py` adds car hang-up and phone join/leave events | 7a | No desync; no reboots; heap unchanged |

### Bench results (2026-12-06, 7a, firmware 6f5b483 + 68f69c8, `phase0/callfwd_bench.py`)

| # | Result | Measured |
|---|--------|----------|
| 1 | PASS (chain) | Car CHUP reaches the phone (OK); Discord stays in the call (spike S1), and car and phone agree that it continues. |
| 2 | PASS | S31 sees call=1, then 0.06 s later the car is shown the active call. |
| 3 | PASS | S31 sees call=0, then 0.06 s later the car's call ends. |
| 4 | PASS | Car ATD 5550100 answered OK in 1.2 s; the call shows dialing, alerting, then ends; nothing stuck. |
| 5 | PASS | Redial refused (ERROR) in 0.3 s until `call allow redial`; then OK in 0.6 s and clean. |
| 6 | PASS after fix | Car +BVRA 1 and 0 reach the car. Fixed in 68f69c8: the phone confirms AT+BVRA=1 with OK only. |
| 7 | PASS | Car VTS 5 in a call: phone OK. |
| 8 | PASS | No phone HFP: car ATD gets ERROR in 0.3 s; ATA/CHUP never reach the phone, even after it returns. |
| 9 | PASS | UART mute 3 s: the car's call ends (link timeout), and the real call is back after the link returns. |
| 10 | PASS | CHUP, CHUP, ATA, CHUP in a row: 4 sent, 4 received, 4 ACKs; all views agree. |
| 11 | PASS | Lark mic lost: the S31 drops the phone's HFP and the car's call ends. |
| 12 | PASS | S31 reboot: the car's call ends at the link timeout; the phone stays in the call, and the car shows it again about 14 s later, once the phone's HFP is back. |
| 13 | PASS | Car reconnects mid-call: AT+CIND? answered call=1, and the rig shows the call as active. |

| 14 | PASS (bridge) | Soak 5, 2 h on 3ef8aae: 181 cycles of join, car hang-up or phone leave, car dial. Bridge desync 0, call end desync 0, join failures 0. Rig: 2 dials left "alerting" and 7 PipeWire restarts, each matching one HFP line the 32UE stack never sent (see the open issue below), and 1 rig controller reload. No reboots, recycles or strikes; S31 heap unchanged; 32UE heap minimum 24 KB to 15 KB (earlier runs reached 2.5 KB). |
| 16 (7a) | PASS | Car dials the approved number (set with `call allow`, RAM only): phone OK, car answered in 1.1 s; no SIM, so the phone's call went dialing, alerting, ended within 0.34 s and the car showed each; nothing left on the phone or rig; allowlist cleared afterwards. A real call needs the 9 Pro. |

No reboots, stack recycles or strikes in any case.

Three more fixes came from the soak runs (cases 2, 3, 9, 12 and 13 re-run and passed on each):

- **a673d5e:** a call that goes straight to active (no callsetup) never appeared on the rig,
  because PipeWire creates a call only after a callsetup change and its AT+CLCC. The 32UE now
  shows "dialing" first when the car goes from idle to an outgoing active or alerting call.
- **c4831a9:** indicators sent within 2 ms of each other (`+CIEV` bursts) made the rig's
  PipeWire drop its call handling until restarted (btmon). The 32UE now spaces call indicators
  at least 100 ms apart.

- **3ef8aae:** in soak 4 (c4831a9), 5 of 24 car dials left the car showing "alerting"
  (`dial_bad`). The 32UE logged every change as sent, but btmon on the rig showed the final
  `+CIEV: 2,0` either never sent or sent 20 s late together with a delayed AT+CLCC reply. The
  cause is in the IDF AG stack: its call API opens SCO for every outgoing call, the 32UE drops
  that SCO (no call audio yet), and an end of setup during the SCO teardown is held until the
  SCO closes (`post_sco`), which at times never happens. The 32UE now sends an unanswered
  outgoing call's setup as bare `+CIEV` callsetup reports (`esp_hf_ag_ciev_report`), so no SCO
  opens; the call API takes over once the call is answered. That cut the stuck dials to 2 of
  12. In those two, btmon showed `+CIEV: 2,0` and then a `+CLCC` answer that still listed the
  call as alerting: the CLCC answer (Bluetooth task) and the indicator (link task) were queued
  to the stack from two tasks, so the CLCC answer, built just before the change, went out after
  it. A lock now orders each car call change against the CLCC and CIND answers.

Open issue, 32UE Bluetooth stack (IDF v6.0.2 Bluedroid), not the forwarding logic:

- About once in 20 call cycles, one HFP line from the 32UE to the car never goes on air. In
  soak 5: 7 of 1,569 AT+CLCC got no answer and 2 `+CIEV: 2,0` never arrived in 181 cycles, each
  logged by the 32UE app as sent (ESP_OK). Soak 4, on the firmware before 3ef8aae, had it too. Once the line went out corrupted: `\r\nO` then 3
  stray bytes instead of `\r\nOK\r\n` (1 of 1,398 frames in the rig's btmon capture). The
  32UE streams A2DP to the car on the same link the whole time; its free heap never fell below
  24 KB. A suspect is RFCOMM `PORT_WriteData`, which appends new data to the last queued
  buffer. Next: a run with RFCOMM/BTA AG traces on, then a report to ESP-IDF.
- On the rig, PipeWire then waits forever (no AT timeout) and ignores later calls until
  restarted; the soak counts that as `rig_stale`. A car with an AT timeout should recover on
  its own; to be checked in the car.

Rig quirks seen in the soaks (car side, not the bridge):

- After a lost `+CIEV: 2,0`, PipeWire keeps its phantom call even when AT+CLCC returns an
  empty list, and then ignores the next call. The soak restarts PipeWire (`rig_stale`).
- The rig Pi 3's controller can wedge (HCI command timeout 0x0406). The soak reloads
  `hci_uart` and restarts PipeWire, and counts it as `rig_hci_reload`.

With Brian and the 9 Pro (has a SIM):

| # | Case | Pass |
|---|------|------|
| 15 | Incoming real call, car answers / car rejects | Call connects / declines |
| 16 | Car dials a number Brian approves (e.g. his voicemail) | Real call placed; car shows it |
| 17 | Discord DM ring, car answers (if S2 passed) | Connects |

**Overall pass:** every case finishes with phone, rig and both board logs in agreement within
2 s, nothing stuck, no reboots, and no change to the heap guard.

## Safety rules

- Test images dial only an allowlist: 555-01xx, plus one number Brian approves. Any other
  number gets ERROR before it reaches the phone. Emergency numbers are never used.
- Automation never dials from the 9 Pro unless Brian is there.
- Logs show the number's length and last two digits only.
- Release images ship with `call_fwd` off until the car test passes.

## Order

1. Spikes S1–S6. Their results decide which cases run on the 7a.
2. Slices 1, 2 and 5 (S31 side), with host tests and the single-hop S31 check.
3. Slices 3, 4 and 5 (32UE side), with the single-hop car check.
4. `callfwd_bench.py` cases 1–13, then the soak (case 14). None of this needs Brian.
5. With Brian: cases 15–17.
6. Car drive. The car probe results (step 7: music muted while a call is up?) decide the audio
   path first.
