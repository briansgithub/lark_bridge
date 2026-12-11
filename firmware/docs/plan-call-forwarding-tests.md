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
  logged by the 32UE app as sent (ESP_OK). Soak 4, on the firmware before 3ef8aae, had it
  too. Once the line went out corrupted: `\r\nO` then 3 stray bytes instead of `\r\nOK\r\n`
  (1 of 1,398 frames in the rig's btmon capture). The 32UE streams A2DP to the car on the
  same link the whole time; its free heap stayed above 15 KB. A suspect is RFCOMM
  `PORT_WriteData`, which appends new data to the last queued buffer. Next: a run with
  RFCOMM/BTA AG traces on, then a report to ESP-IDF. **Update 2026-12-07:** the rig's own
  HCI UART drops frames on every call cycle (see "Rig: HCI UART corruption" below), so the
  rig cannot settle this; re-check with a clean receiver before reporting to ESP-IDF.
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

### 9 Pro results (2026-12-07 night, real cellular calls, `phase0/nine_bench.py`)

Brian approved unattended calls to one number for the night (S31 `call allow only <n>`, set at
run time; the number is not in the repo or logs). Firmware: S31 test image 79eaaa7, 32UE test
image b4a20f3. 34 calls. Each call was answered after ~31 s (voicemail) and hung up a few
seconds later. Incoming calls (case 15) and Discord (17) were not run: nobody to call in.

| Case | Result |
|------|--------|
| Baseline, forwarding off (S31 dials and hangs up) x2 | Pass. Call audio both ways through the Lark (AEC on). |
| A+B car dials, car hangs up | Pass. Car CHUP -> phone OK in ~280 ms; the phone reports the call ended ~1.7 s later (network release). |
| C car cancels while alerting | Pass |
| D car dials during an active call | **Failed, fixed in b4a20f3** (below); pass after |
| E car ATA / CHUP with no call | Pass (the 9 Pro answers OK, nothing happens) |
| F dial then hang-up 0.4 s after the dial is answered; double hang-up | Pass |
| G redial: refused by default; allowed right after our own dial | Pass |
| H car voice button on/off; S31 voice on/off x3 | Pass, but see the AT stall below |
| UART link muted during a call (x2, once with a car hang-up in the outage) | Pass. The car shows idle within 1.5 s (so it cannot send into the outage), the call stays on the phone, the car shows it again when the link returns. |
| Lark mic lost during a call | Pass. 13 s grace, the call moves to the handset, returns 60 s after the mic is back (`S31_PRESENCE_REARM_MS`). |
| Car disconnects/reconnects during a call | Pass on the 2nd try (the 1st fell in a rig HCI error burst, below) |
| S31 reboot during a call (x2) | Pass, but once the AT stall below |
| 32UE reset during a call | Pass. The car shows the call again after it reconnects. |
| Soak: car dials, car hangs up, 10 cycles | Pass 10/10 (every call placed and ended by the car; no reboots, no rig misses) |
| 15b incoming call (12-07, a Google Voice Wi-Fi call from the 7a), car rejects while ringing | Pass. Car shows it ringing 0.7 s after the phone; the car's reject ends it in 1.2 s. |
| 15 incoming call, car answers, car hangs up | **Failed, fixed** (below); pass after: answered in 0.5 s, the car's hang-up ends it in 2.2 s |

**Fixed (12-07): phantom waiting call after the car answers.** When a call is answered the
9 Pro reports call=1 while callsetup is still 1, then callsetup=0. The second-call overlay
(b4a20f3) took that leftover callsetup for a second, waiting call: PipeWire created a
"waiting" call2 and kept it after the phone cleared callsetup and even after the call ended,
so the car's hang-up went to call2 and failed. The 32UE now ignores a callsetup left over from
the call that just became active until the phone clears it (`fake_call_second_setup`,
host-tested); only a callsetup that rises after that is a second call. Case D still passes.

| 16 call waiting: a call comes in during the car's active call, its caller gives up, the car hangs up | **Failed, fixed** (below); pass after: the car keeps one active call, its hang-up ends it in 2.6 s |

**Fixed (12-07): a waiting call is not shown to the car.** The overlay showed the phone's
waiting call (callsetup=1 during an active call) as "waiting" on the car. When the caller gave
up, the 32UE sent callsetup=0 and AT+CLCC listed one call, but PipeWire kept call2 "waiting"
(even after the call ended; only a PipeWire restart cleared it), and the car's hang-up went to
it. This AG offers no three-way calling, so the car could not answer or hold it anyway: the
32UE now hides a waiting call (only a second outgoing call, callsetup 2/3, is shown, for case
D). The phone still plays its own call-waiting tone in the call audio.

| 17 Discord voice call (both phones join one voice channel; 9 Pro on the car) | Pass, with a limit (below). The 9 Pro shows Discord to hands-free as a call (call=1) and opens SCO; the car shows it and gets the audio; the car's hang-up ends it in 1.3 s and the car is clear |
| 18 phone Bluetooth off for ~4 s during the car's active call, then on | Pass. The car shows idle while it is off (the call goes on on the handset); 3 s after Bluetooth is back the car shows one active call again with call audio; the car's hang-up ends it in 2.2 s |
| 19 music playing (Poweramp, test tone) when a call starts: car dials / incoming call | Pass both. Music on the car before; paused during the call (route HFP); playing on the car again within 5 s of the car's hang-up (route A2DP, level as before) |

**Limit (case 17): Discord stays in the voice channel after the car hangs up.** The car's
hang-up ends Discord's Telecom call, but Discord itself stays in voice and keeps the phone's
Bluetooth call route: the 9 Pro shows no call and closes SCO, so the car shows nothing and gets
no audio while Discord is still connected. Leave the channel on the phone. This is Discord's
behaviour; the bridge only sees what hands-free reports.

**Fixed (b4a20f3): second call.** When the car dialled during an active call, the 9 Pro held
the first call and set up a second (call=1, callsetup=3, callheld=2). The 32UE kept the car on
one active call and sent nothing, so the car's second call stayed "dialing" forever. The 32UE
now mirrors the phone's callsetup and callheld while a call is active (+CIEV, CLCC, CIND). This
AG offers no three-way calling, and PipeWire then refuses Hangup on both calls ("not supported
on this Audio Gateway"), so a car dial during a call is now refused with ERROR.

**Open: the 9 Pro sometimes never answers an AT command** (2 of ~60). Once AT+BVRA=0 right
after a call, once the first command after the S31 reconnected mid-call. Bluedroid's HF client
sends one AT command at a time, so every later command (the car's hang-ups too) waits behind
it. After 30 s the stack drops the hands-free link; the call goes on on the handset and comes
back when the link does. The first time, the stack's disconnect ran with SCO up and the
phone not answering at the link level (reason 0x22), and the S31 **panicked in the BT
controller** (`r_olm_sync_stop_link`, NULL load; closed library, IDF v6.1-rc1). Not reproduced
in 3 tries. Whether the command left the S31 is unknown: the IDF HCI log ring also records SCO
and wraps within seconds during a call. Next: the phone's btsnoop (needs adb on the 9 Pro).

**Update 2026-12-07: it is the S31's BT controller, not the phone.** The 9 Pro's btsnoop
(Developer options, full mode, pulled with `adb bugreport`) caught it twice in a no-call voice
on/off loop (`call phone voice 1` / `voice 0`):

| Phone time | What the phone's HCI log shows |
|---|---|
| t | rx AT+BVRA=1, tx OK; the phone sets up eSCO (mSBC) |
| t+1.1 s | rx AT+BVRA=0, tx OK; the phone sends HCI Disconnect for the eSCO (0x13) |
| t+1.1 … +31 s | no Disconnection Complete; **no ACL data from the S31 arrives** (its next AT+BVRA=1 never reaches the phone) |
| t+31 s | eSCO and ACL Disconnection Complete, reason 0x22 (LMP response timeout) |

The S31 logs the eSCO disconnect only at the same 30 s mark. So the phone answers every AT
command it receives; the S31's controller stops answering on the link while the phone removes
an eSCO about 1.1 s old, and the phone's LMP timeout drops the link. Last night's panic
(`r_olm_sync_stop_link`) is the same LMP-timeout path. In both captures the phone's Assistant
had just stopped and restarted voice recognition (logcat: `stopVoiceRecognition` then
`startVoiceRecognition` within 20 ms, or `+CME ERROR` before `+BVRA: 1`) as the eSCO was set up.

Rate: 3 hits in the first ~50 no-call voice cycles, then 0 in the next 152 (including an
interleaved A/B, 0/60 vs 0/60, where the S31 closes the eSCO itself before voice off: S31-side
removal worked every time, and the phone then answers AT+BVRA=0 with ERROR because the
assistant has already ended). Calls: 6 cancelled-while-ringing calls followed by voice on/off,
and 4 S31 reboots mid-call followed by the first hang-up: all clean.

Upstream: the ESP-IDF issue espressif/esp-idf#19575 (open) reports the same 30 s eSCO/ACL
stall with reason 0x22 on the newest S31 controller library. IDF v6.1 final ships the same
controller library as v6.1-rc1; v6.1.1 adds "Fixed crash in handling LMP response timeout"
(the panic), but no listed fix for the stall. Options, in order: (1) move the S31 to IDF
v6.1.1+ or release/v6.1 for the crash fix; (2) add our btsnoop to #19575 and ask for a debug
controller library; (3) if the stall shows up in real use, close the eSCO from the S31 before
forwarding a voice-off and answer the car OK itself. Test-image command for this: `call phone
sco 0|1`. Tooling: `phase0/phone_adb.py` (finds the 9 Pro's moving wireless-debug port, streams
logcat), `phase0/snoop_at.py` (AT and SCO/ACL timeline from a bugreport).

**Rig: HCI UART corruption.** The rig Pi 3's Bluetooth runs on its PL011 UART at 921600. For
much of the night its kernel logged tens to hundreds of "Frame reassembly failed",
"SCO/ACL packet for unknown connection handle" and "Received unexpected HCI Event" per second.
Phone-free loop (`phase0/fake_loop.py`: 32UE `fault call_out` -> `call_active` -> `call_end`,
forwarding off, the car must follow each step within 3 s):

- Idle, right after `modprobe -r hci_uart; modprobe hci_uart`: 0 errors. From the first call
  cycle on: hundreds per cycle in every cycle (0 of 80 cycles were error-free).
- 8 of 40 cycles lost a line (twice, in two runs), mostly the closing `+CIEV`. Bad cycles had
  ~100 errors/s, good ones ~70/s (overlapping ranges).
- Twice the rig fell into a state with ~80 errors/s while idle, and the car then missed every
  line (40 of 40 cycles) until `hci_uart` was reloaded; restarting PipeWire did not help.

A frame lost there never reaches btmon, so it looks exactly like a line the 32UE never sent.
Since the rig drops frames on every call cycle, it cannot tell whether the 32UE ever loses a
line: the "lost HFP line" issue above is unproven either way until the rig has a clean
receiver (a USB Bluetooth dongle) or it is checked in the car.

**Resolved 2026-12-07: the lost lines were the rig's radio.** With the rig's fake car moved to
the USB-BT500 (btusb, onboard controller blocked; `rig/esp/pi-image`), the same loop ran
80 of 80 cycles clean, with 0 HCI errors per cycle (`night-9pro/s9_fakeloop_dongle.log`, 32UE
`output_test_fwdcap`). The 32UE sends every line.

## CR-V run (2026-12-07, `car-test/car_walk.py`)

Pass A ran in full with fake calls (32UE b1b3f75, S31 a78a343). Pass B (real calls) was blocked:
see 1 below. Ignition off/on was also tested.

Logs: `lark_bridge-evidence/car-1207/run1/`. The `car_*_report.txt` file pairs each answer with
the commands the car sent.

1. **Pass B blocked: the S31 dropped the phone's hands-free link.** Adaptive profiles want only
   A2DP while the Lark mic is off. The log shows `adaptive: wanted a2dp, dropping HFP`, and every
   forwarded command then got `CALLFWD ... FAILED: no phone`.
   - The bench always sends `fault mic_on`, so it never saw this.
   - Call forwarding needs the phone's HFP link whenever it is on. Open: how adaptive profiles
     should treat `call_fwd`.
2. **The CR-V needs the call-audio (SCO) link held.**
   - Whenever the 32UE dropped the car's SCO, the car showed "Handset Mode: the call has been
     transferred to the phone". Its Phone button then offered "switch to Hands-Free mode?"; Yes
     reopened SCO, and the 32UE dropped it again.
   - With SCO kept (A11), the car showed a normal call and muted the music completely. It played
     crackling, because no real audio is relayed on that link yet.
   - So in this car, call audio has to use the car's SCO link, not the music link.
3. **Music around calls.** When a call rings or dials, the car sends AVRCP pause, then play after
   the SCO drop. With SCO up, music is muted.
4. **Buttons.**

   | Button | What the car sends |
   |---|---|
   | Pick-up, short | Nothing; the car opens its own phone menu |
   | Pick-up, long | `BLDN` (redial) |
   | Hang-up, no call | Nothing |
   | Talk | Nothing to the phone (no `BVRA`); Honda voice says "no voice tags". So the talk button cannot start Assistant in this car. |
   | During a call | `ATA` and `CHUP` as expected |
   | Skip up / down | AVRCP 0x4b / 0x4c; work |
   | Volume knob | Changes the car's own volume; sends nothing |

5. **Car hands-free features.**
   - Narrowband only: no codec negotiation (so CVSD, 8 kHz), and no 2-EDR/3-EDR eSCO.
   - The car probes for phonebook and SMS over AT (`+CPBS=?`, `+CSCS=?`, `+CSMS=?`, `+CMGF=?`).
     Unanswered, Contacts shows "phone not compatible". The car keeps its own call-history menu.
   - The screen shows no signal or battery icons.
6. **A ringing call never times out on the car** (A12: it rang until the fake call ended at 40 s).
7. **Ignition off/on:** the car showed LarkBridge again about 15 s after power-on, and music resumed
   by itself.

## Safety rules

- Test images dial only an allowlist: 555-01xx, plus one number Brian approves. Any other
  number gets ERROR before it reaches the phone. Emergency numbers are never used.
- Automation dials from the 9 Pro only when Brian approves it for that session, and then only
  the number he names (`call allow only`, so 555-01xx is refused too). Calls are capped in
  number and length; a call that will not end raises an alarm to Brian.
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
