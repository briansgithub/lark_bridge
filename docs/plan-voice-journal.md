# Voice Journal: implementation plan (plan only, 2026-12-10)

> **Numbering (12-11):** the journal moved to **555-0100** (start, action 00) and **555-0101** (end,
> action 01, reserved: dialing it answers ERROR). The start and end go to the phone as `AT+XAPL`
> only, with no `+IPHONEACCEV` battery level. 555-0102..0199 (including the old 0104/0105) are
> ordinary actions configured in the phone app. Older numbers below are kept for history; read
> 0104 as 0100 and 0105 as 0101.
>
> **Plan tag (12-11):** **555-0102** (action 02, "Plan") is a second recording tag. The 32UE and
> S31 run it exactly like the journal (fake call, `AT+XAPL=LB-ACTION-0002` with no battery level,
> the car's hang-up is action 01), and the app sends the transcript to Neon Relay instead of the
> Doc (a spoken leading "plan" is dropped). 555-0103..0199 are ordinary actions.

## Summary

The tag "Journal" dials 555-0100. The 32UE answers OK and shows the car a fake outgoing call that becomes
active. It opens car SCO at once, which is what the old probe never did. The S31 brings up the phone's HFP
and sends a "journal start" action (battery level 4). Tasker turns on Bluetooth voice. Android then opens
SCO to the S31 as a *virtual call*, and Tasker records. The existing uplink chain (Lark > USB > car mic,
car -> 32UE -> S31 -> phone) carries the audio unchanged.

The car's hang-up tap (CHUP) ends the fake call. The S31 then sends "journal end" (level 5), and the phone
drops SCO. Tasker stops recording, transcribes the file, and posts `YYYY-MM-DD HH:MM — <text>` to an
Apps Script web app that only appends. If there is no network, the entry is queued.

Recommended choices:
- **Audio:** phone-opened SCO (option a), not BVRA.
- **Transcription:** on-device Whisper (Termux + whisper.cpp), with a cloud fallback.
- **Doc append:** an Apps Script web app with a shared token.

The two make-or-break facts can be tested **with no new firmware**. Spikes S1–S3 use the existing 32UE
test faults `call_out` / `call_sco_open` / `call_active` and Tasker's Bluetooth Voice + Record Audio.

## Architecture

Sequence (numbers masked; T = seconds after the tag):

1. Car -> 32UE: `ATD7325550100;`
   - `bridge_call_action_number` returns 0 (`BRIDGE_ACTION_JOURNAL`). A new `bridge_call_journal_number()` is checked first.
2. 32UE -> car:
   - `OK`, then `+CIEV callsetup=2`;
   - open car SCO (`esp_hf_ag_audio_connect`, CVSD 8 kHz);
   - `+CIEV call=1`, then `+CIEV callsetup=0` (T≈1).
   - The car shows an active call with a timer and routes its mic and speaker to us.
3. 32UE -> S31 (UART): `BRIDGE_CALL_CMD_JOURNAL start <session id>`.
4. The S31 sets `journal=true`, so presence wants A2DP_HFP. The phone's HFP comes up on demand (T≈3–4).
   Then the S31 sends `AT+XAPL=LB-ACTION-0000,0` (no battery level for the journal).
5. Android raises BATTERY_LEVEL_CHANGED (expected 50%). Tasker profile **LB Journal**:
   - remember `%LBJ_START=%DATE %TIME`;
   - Bluetooth Voice **On** (AudioManager SCO / communication device);
   - Android starts a virtual call: `+CIEV` callsetup 2/3, then call=1, and opens mSBC SCO to the S31;
   - Record Audio (AMR-WB or AAC, 16 kHz) to `/sdcard/LarkJournal/<id>.m4a`.
6. The S31 sees "HFP audio connected at 16000 Hz" with `journal` set:
   - it routes the uplink (Lark if live, otherwise car mic from the 32UE) exactly as in a real call;
   - it sends `JOURNAL ready` to the 32UE;
   - it plays a **"speak now" double beep** into the car SCO downlink (T≈5–7).
7. Brian talks. Downlink: the phone sends silence; the S31 forwards it to the car.
8. Car hang-up tap -> `AT+CHUP` -> the 32UE answers OK, sends `+CIEV call=0`, closes car SCO, and sends
   `JOURNAL end` to the S31.
9. The S31 sends `LB-ACTION-0001` (no battery level) and releases HFP after 6 s.
   - Tasker sees level 60 or `SCO disconnected`, whichever comes first.
   - It runs Stop Recording, then Bluetooth Voice **Off**, which ends the virtual call.
10. Tasker transcribes the file (Termux whisper.cpp; cloud if Termux fails or there is no model). It then
    posts `{token, id, ts, text}` to the Apps Script web app. The script appends
    `YYYY-MM-DD HH:MM — text` unless `id` is already in its PropertiesService list (idempotent retries).
11. Optional: Tasker says "saved" on the media stream, which is heard only if the car is on Bluetooth audio
    (off by default). The S31 needs no confirmation.

Guards that keep other features unchanged:
- **Phone's virtual call while `journal` is set:**
  - the S31 does not forward it to the 32UE as a phone call;
  - it does not arm the music rule, the frozen-link "Play after call", or the ring-freeze restart;
  - the 32UE ignores phone call state while its journal call is up, even with call_fwd 1.
- **Actions 01–03** keep the immediate ERROR path. **Action 01** is reserved (dialing 555-0101 answers
  ERROR and does nothing).
- **Normal dials** follow the existing paths. Only 0100 changes behavior.
  - `car_button_walk.py --tags` used 555-0104 as its "plain dial" step. Move that step to 555-0109.
- **Real incoming call during a journal:** the real call wins. The 32UE ends the fake call, sends
  `JOURNAL end (preempted)`, then presents the ring. Tasker saves the partial entry with "(cut off)".

## The fake call: why it avoids "Handset Mode"

The old test path (`output_hfp_ag.c` ~795) answered OK and went DIALING -> ALERTING, then stopped. It never
went ACTIVE and never opened SCO. Honda HFLs show "Handset Mode, the call has been transferred to the phone"
when an active or alerting call has no SCO. That fits the 12-10 symptom, but it is still a hypothesis,
which spike S2 tests.

The new path:
- opens SCO right after callsetup=2, as real phones do for in-band ringback;
- goes ACTIVE within about 1 s;
- re-opens SCO once if the car closes it (counts it, logs `CARCALL sco reopen`);
- ends the call with a failure beep if the reopen fails.

It reuses `output_fake_call.c` (states, CIND/CLCC answers) with a new origin `FAKE_CALL_ORIGIN_JOURNAL`, so
CLCC lists the call as outgoing to `<num>`.

Teardown triggers:
- car CHUP;
- max session (default 10 min, then a long beep and end);
- `JOURNAL failed` from the S31;
- car SLC drop;
- a real call.

## Bridge signalling and failures

| Event | S31 does | 32UE does | Phone sees |
|---|---|---|---|
| Phone HFP not up within 20 s | `JOURNAL failed no_phone` | ends the call, low beep in SCO | nothing |
| XAPL/ACCEV send error | same, `send_failed` | same | nothing |
| Phone SCO not opened within 15 s of the start level | `JOURNAL failed no_sco`, sends end level 5 | ends the call, low beep | level 60, so Tasker cleans up |
| Stop on the phone (app ends its call; call 0 within 1.5 s of SCO closing) | `JOURNAL ended on the phone`, CALL_RESULT `ended` | ends the call at once, no beep | the app saves the entry |
| Phone HFP/SCO drops mid-session (call still up 1.5 s later) | `JOURNAL failed phone_drop` | ends the call, low beep | SCO lost: Tasker stops and saves the partial |
| Car SLC drops (car leaves) | gets `JOURNAL end car_gone`, sends level 5 | journal state cleared | level 60: Tasker saves |
| S31 restart mid-session | journal flag lost; the 32UE sees UART session reset | ends the call | SCO lost: saves |

Presence policy: a new input `journal` keeps A2DP_HFP while it is set, plus the 6 s hold after the end. It
is like `phone_action` but has no timer; the end, failure or car loss clears it.

## Audio path: options

**(a) The phone opens SCO (recommended).** Tasker's Bluetooth Voice (or `setCommunicationDevice`) makes
Android's HeadsetService start a virtual voice call and open SCO.
- **S31 must:** accept AG-opened SCO with no carrier call (it already does: `ESP_HF_CLIENT_AUDIO_STATE_EVT`
  only checks the peer); register the PCM callbacks (already done); route uplink/downlink as in a call;
  treat the virtual call's `+CIEV` as journal-internal (new guards).
- **Pros:** our recorder owns the mic; no assistant involved.
- **Con:** the phone shows an ongoing "call" UI on some builds (spike S5).

**(b) The S31 sends `AT+BVRA=1`.** The phone launches its default assistant (Gemini) and opens SCO for it.
- **S31 must:** send `esp_hf_client_start_voice_recognition()` (existing code ~769) and accept the SCO.
- **Con:** the assistant captures the mic and talks back. A concurrent Tasker recording usually gets
  silence (Android gives voice-recognition capture to the assistant), and the session ends when the
  assistant stops. Only usable if a custom app registers for `VOICE_COMMAND`, which Tasker can't.
  **Rejected** unless (a) fails.

**(d) The S31 opens SCO itself** (`esp_hf_client_connect_audio`): Android refuses HF-initiated SCO with no
call, virtual call or VR (`isScoAcceptable`). Not viable.

**Downlink extras:** the "speak now" double beep and the failure beep use the existing S31
`phone_action_tone` path into the car SCO downlink. "Saved" after hang-up can only go over A2DP (car SCO is
closed), so it stays optional.

## Phone side: recording and transcription

| Option | Recording | Transcription | Cost | Privacy | Effort |
|---|---|---|---|---|---|
| **Tasker + Termux whisper.cpp** (recommended) | Tasker Record Audio | `small.en`/`base.en` on device, via Termux:Tasker | free | audio never leaves the phone | ~0.5 day setup; 150–500 MB model |
| Tasker + cloud STT | same | HTTP Request to Whisper API / Google STT / Gemini | about a cent per minute (check current prices) | audio goes to the provider | ~2 h; API key kept in Tasker only |
| Small helper app | `AudioRecord` with SCO comm device | Android on-device `SpeechRecognizer` (API 33 file input; Pixel's on-device model) | free | on device | 1–2 days plus signing (`_approve` flow) |
| AutoVoice | n/a | short live utterances, cuts off on pauses | plugin price | Google | not fit for minutes-long dictation |
| Pixel Recorder | good | excellent, on device | free | on device | no automation/export API, manual. Rejected |

Default: whisper.cpp on the 9 Pro. On failure or timeout (more than 3× the audio length), queue for cloud
STT, if Brian allows cloud (open question). Raw audio stays in `/sdcard/LarkJournal/` for N days
(configurable). Optional Drive upload.

## Google Doc append

Apps Script bound to the journal Doc, deployed as a web app ("Execute as me", "Anyone with the link"). `doPost`:
- checks the token from Script Properties;
- checks that `id` is not already seen (keeps the last 500 ids);
- runs `body.appendParagraph(ts + " — " + text)`;
- returns `{ok:true}`.

It has no read, edit or delete endpoint. The phone never holds Google OAuth: only the web-app URL and the
token, both in Tasker variables, never logged. Using the Docs API instead would need OAuth on the phone, so
it isn't worth it.

Offline fallback:
- Tasker appends `{id, ts, text}` lines to `/sdcard/LarkJournal/queue.jsonl`.
- A profile on "network connected" plus a 15-minute timer retries the queue in order and removes each line
  on `{ok:true}`.
- If transcription itself is pending, the audio file is queued and the timestamp is taken at session start,
  not at upload.

## Feasibility spikes (riskiest first)

1. **S1: The phone records clean bridge audio over SCO with no real call** (bench, no firmware change).
   - Setup: `call_fwd 1` keeps the phone's HFP up. In Tasker: Bluetooth Voice On, Record Audio 30 s (try
     sources Mic and Voice Communication), Bluetooth Voice Off. Play a known 30 s script into the
     Lark/USB mic.
   - **Pass:** the S31 logs "HFP audio connected at 16000 Hz"; the file is non-silent and whisper gets
     ≥90% of words; no Play/Pause is sent; the 32UE does not present a call to the rig.
   - Record what `+CIEV` the virtual call produced.
2. **S2: The CR-V holds a fake active call with SCO for 5 minutes** (car, no firmware change).
   - Setup: machine1 32UE console `call_fwd 0`, `fault call_sco_keep`, `fault call_out`,
     `fault call_sco_open`, `fault call_active`; wait 5 min.
   - **Pass:** no "Handset Mode"; the call timer runs; car SCO stays up (32UE sco stats rising).
   - Also try `call_active` **without** `call_sco_open` to confirm the Handset-Mode hypothesis.
3. **S3: The car sends CHUP on a hang-up tap in that state** (same car run).
   - **Pass:** `CHUP` logged within 1 s of the tap, and the call clears on the display. Note what a hold
     does (expected: nothing; the fallback is the max-session timer).
4. **S4: 8 kHz car-mic audio is good enough to transcribe** (car, can combine with S2 once the S31 routes
   car mic to a phone SCO: S1 + S2 together, Lark off).
   - Read the same 100-word script via car mic and via Lark.
   - **Pass:** word error rate ≤15% for the car mic with the chosen engine (Lark expected ≤5%).
5. **S5: The virtual call's side effects on the phone** (bench).
   - **Pass:** music state unchanged; `LB_AutoAnswer_GV` not triggered; no lingering in-call UI after
     Bluetooth Voice Off; and Tasker gets the levels 50/60 as expected (this also settles the
     (n+1)×10 mapping).
6. **S6: Start latency** (bench). **Pass:** tag to "speak now" beep ≤8 s, measured by the injected dial
   timestamp vs the S31 beep log.

## Phases

- **P0, spikes S1–S6** (bench half a day, one ~20-minute car session). Go/no-go: S1 and S2 pass.
- **P1, firmware** (about 1.5–2 days):
  - `common/include/bridge_call.h`, `common/src/bridge_call.c`: `bridge_call_journal_number()`, commands
    `JOURNAL start|end|ready|failed` (S31->32UE replies use the existing CALLFWD result frame), reserve 05.
  - `output/main/output_fake_call.[ch]`: journal origin, outgoing with early SCO, reopen-once rule.
  - `output/main/output_hfp_ag.c`: journal session (OK, indicators, SCO, CHUP/timeout/car-loss/real-call
    teardown, ignore phone call state while journal is up), beeps on failure.
  - `s31/main/bt_gateway.c`: journal state, start/end actions, failure reports, virtual-call guards
    (music rule, frozen-link Play, call forwarding), "speak now" beep.
  - `s31/main/presence_policy.h`, `presence.c`: `journal` input.
  - `s31_config.h`: timeouts (start 20 s, SCO 15 s, max 600 s), beep tones.
  - Kconfig `CONFIG_LARKBRIDGE_JOURNAL` (default y), so a release can be built without it.
- **P2, phone** (about 1 day): Tasker project `LB_Journal` (start/end/SCO-lost profiles, record,
  transcribe, post, queue/retry); Termux + whisper.cpp model; Apps Script project (`tools/journal/Code.gs`
  in the repo, token not committed). On the 7a first, then the 9 Pro after the bond restore.
- **P3, car validation** (1–2 sessions), then the PR #7 follow-up or its own PR.

## Test plan

- **Host** (`host.sh`):
  - `test_call.c`: the journal number matches 0100 in 7/10/11-digit and `+1` forms; 0102–0199 (including 0104/0105) stay
    actions; 0101 is reserved; other numbers pass through.
  - A new `test_fake_call` case: the journal sequence order (callsetup 2 -> SCO -> call=1 -> callsetup 0),
    CHUP/timeout/preempt teardown.
  - `test_presence_policy.c`: `journal` holds HFP, releases after the hold, and does not count as idle.
- **Bench** (rig Pi as the car, `e2e_journal.py` on machine1):
  - `call car dial 9995550100`; the rig answers SCO; check OK, the indicator order, `JOURNAL ready`, the
    beep, phone SCO up; play a script; `call car hangup`; check the end level, HFP release, and an entry
    in a **test** Doc.
  - Failure cases: phone Bluetooth off (`no_phone`), Tasker profile disabled (`no_sco`), phone BT toggled
    mid-session (`phone_drop`), rig drops SLC (`car_gone`), a real incoming GV call mid-session (preempt).
  - Regression: actions 01–03 (`e2e_action.py`), normal car dial with call_fwd 1, music rule, `--tags`.
- **Car:** `car_button_walk.py --journal`. Spoken prompts: say "Journal", speak the script after the beep,
  tap hang-up; do it with Lark on, Lark off, and music playing. The report includes the timings, the
  CHUP, and the Doc entry (fetched via the web app's test Doc, text compared, no numbers logged).

## Risks

- The CR-V rejects or mishandles a fake call even with SCO (S2 fails). Fallback: a fake *incoming* call
  that the bridge auto-answers, or a session that only runs while the voice-tag call shows as alerting
  (less clean).
- Android's virtual call may not open SCO without `MODE_IN_COMMUNICATION`, or Tasker's Bluetooth Voice
  may be broken on Android 17 beta. Fallback: the helper app.
- The virtual call trips existing S31 call logic: phantom Play after the session (violates the music
  rule), or a ring-freeze restart. Covered by the guards plus S5 and the bench regression.
- No CHUP in the fake state: the session only ends at the max timer. Mitigation: a voice-tag "Journal end"
  (0105) could become a second way to stop.
- 8 kHz car-mic quality is too low: prefer the Lark, and tell Brian when the car mic is used (single beep
  vs double).
- The Tasker beta is unstable on the 7a. The 9 Pro runs the stable Tasker.
- Battery-level mapping or de-duplication quirks: levels are confirmed in S5; the rest level already
  handles repeats.

## Rollback

The journal is a test-image feature behind Kconfig. Images are kept with SHA256SUMS in `bench-1209`, and
machine1 gets only the needed `.bin` files (about 1.4 MB each).
- Rollback to the current state: `py -3 flash_images.py c002b40 7492c7a`.
- Tasker: disable the `LB_Journal` project. `LB_AutoAnswer_GV` is not touched.

## Open questions for Brian

1. Is cloud transcription acceptable as a fallback (which provider/budget), or on-device only?
2. Music during a journal: pause it for the session and resume only if it was playing, or leave it alone
   (it keeps playing unheard while the car shows the call)?
3. Which Google Doc/account holds the journal, and should raw audio be kept (phone only, or also Drive, and
   for how long)?
