# Plan: call audio over the car's own call link

Status: started 2026-12-07 (PR #5 branch). Decided by Brian on 2026-12-07 after the CR-V run
(`plan-call-forwarding-tests.md`, "CR-V run").

## Why

The CR-V treats a call whose call-audio link (SCO) is closed as "Handset Mode: the call has
been transferred to the phone". It mutes music only while SCO is up. So while the car shows a
forwarded call, its SCO link stays open. The far end plays on the car speakers through SCO,
and the car's mic is available on the same link.

## Target behaviour

- **Car speakers:** during a forwarded call, the far end always plays through the car's SCO link,
  whatever the mic.
- **Mic source, in order:** the Lark; any other USB mic plugged into the S31; the car's mic, from
  the same SCO link (decided 2026-12-07: the car mic is the fallback).
- **Switching mid-call:** the Lark turning on or off mid-call switches the mic source with a short
  crossfade. Nothing reconnects; the phone keeps one call on the S31's hands-free link.
- **Echo:** the car mic needs no echo canceller on our side, because the car does its own (it
  sends `AT+NREC=0`). The Lark mic keeps the S31's AEC. Its reference is the downlink now played
  through car SCO, with a shorter delay than the music link, so the AEC delay is retuned.
- **Forwarding off:** behaviour is unchanged: no car SCO, calls on the Lark or on the phone.

## Signal path

```text
phone --SCO--> S31 --I2S 48 kHz (existing)--> 32UE --resample to 8/16 kHz--> car SCO --> speakers
phone <--SCO-- S31 <--UART CALL_AUDIO frames-- 32UE <------------- car SCO <-- car mic
                 \<-- Lark mic + AEC (when live)
```

- **Downlink** reuses the I2S stream the S31 already sends during a call (route HFP). The 32UE
  downmixes it, resamples 48 kHz to the car's rate (CVSD 8 kHz on the CR-V; mSBC 16 kHz where a
  car offers it) and feeds `esp_hf_ag_audio_data_send`.
- **Uplink:** car-mic PCM arrives at the 32UE in `esp_hf_ag_register_audio_data_callback`. It is
  sent to the S31 as a new unreliable link message, `BRIDGE_MESSAGE_CALL_AUDIO` (sequence-numbered
  so losses show). The S31 puts it in a jitter ring. `s31_audio_router_fill_hfp_uplink` takes it
  when the Lark is not live, resampled to the phone's SCO rate.
- **UART bandwidth:** 8 kHz 16-bit is 16 kB/s (32 kB/s at 16 kHz), plus framing. The link runs at
  115200 baud, about 11.5 kB/s, so both boards move to 921600 baud. The harness is 15 cm or
  shorter; the link counters (protocol errors, reliable failures) are the gate.
- **Clock drift:** the car's and the phone's SCO clocks differ. The rings absorb the drift by
  slipping whole frames, and slips are counted.

## Stages (each testable alone)

1. **Rig receiver.** Switch the rig's fake car to the USB-BT500 (btusb, SCO over HCI) so it can
   record SCO and play a car-mic test signal. Also answers the lost-line question.
   Done 2026-12-07: the rig pins the USB-BT500 (`rig/esp/pi-image`, `hfp_hf` role); the car-call
   loop ran 80/80 clean, so the lost lines were the rig's onboard radio.
2. **Downlink.** In a forwarded call, the 32UE keeps the car SCO open and plays the far end on it.
   - Bench: the rig records the phone's audio from SCO (level, no gaps).
   - Car: no "Handset Mode"; the far end on the speakers.
3. **Link at 921600 baud** on both boards. Bench: link soak with zero protocol errors.
4. **Uplink from the car mic.** Bench: the rig plays a tone as the car mic, and the far end (the
   7a on a Google Voice call) receives it.
5. **Mic switching and AEC retune.**
   - Bench: Lark on/off mid-call, crossfade with no clicks, echo checked.
   - Car run.

## Stage 2 design (32UE, `output_call_audio.c`, `common/bridge_sco.c`)

- **Stack API:** the legacy AG data callbacks (`esp_hf_ag_register_data_callback` +
  `esp_hf_ag_outgoing_data_ready`) with the stack's internal codec, so mSBC cars work without our
  own mSBC encoder. The newer `esp_hf_ag_audio_data_send` needs `BT_HFP_USE_EXTERNAL_CODEC`.
- **Conversion:** the S31 repeats each phone sample 3 or 6 times on I2S, so averaging blocks of
  48000/rate frames (both channels) gives the phone's samples back exactly when the phone and car
  rates match, and a short low-pass from 16 kHz to 8 kHz.
- **Pacing:** each 10 ms I2S read is converted, queued, and `outgoing_data_ready` lets the stack
  pull whole packets. Sending starts at 30 ms queued so the stack's own SCO queue (up to about 20
  packets) never runs dry between bursts. Above 120 ms (car clock slower) the oldest audio is
  dropped back to 30 ms and counted (`sco_slip`).
- **When SCO is held:** call forwarding on and the car shown a call. If the car's SCO is not up 1 s
  into an active forwarded call, the 32UE opens it (3 tries). If the car closes SCO itself during
  the call (a "use handset" button), it is left closed. SCO with no call is closed.
- **Telemetry:** `status` `bt.car_sco` (rate, 0 = closed), `sco_tx`, `sco_tx_lvl`, `sco_q`,
  `sco_slip`, `sco_rx`, `sco_rx_lvl` (car mic, measured only until stage 4).

## Stage 2 bench results (2026-12-07, 32UE `output_test_callaudio1`)

- **Phone-free** (`phase0/sco_fake.py`: probe fake call, S31 test tone on I2S, rig records its SCO
  input): 3/3 pass. CVSD at 8 kHz, about 16 kB/s each way, level within about 1 dB of what the
  32UE sent, no gaps, no slips; silence when the tone stops; SCO closes with the call.
- **Real call** (`nine_bench.py p7_car_audio`, 9 Pro, Lark off): the car dials, the far end
  answers, the rig hears the far end on SCO (RMS up to about 4800), no slips; the car's hang-up
  ends the call and SCO closes. PASS (1 call).
- **Role finding:** when the 32UE is the peripheral (slave) of the car link, its own eSCO setup to
  the rig's Realtek dongle fails ("Invalid LMP Parameters", no SCO-only retry from the stack).
  As central (master) it opens every time; the CR-V run had the 32UE as central (`role:0`) and
  SCO opened every time. The rig now refuses role switch (`bt-pin.sh`, link policy without
  RSWITCH) to match. A car that takes the central role could still hit this: open point below.
- **Memory:** the 32UE's static DRAM was full (an 8 KB static queue overflowed it), so the 4 KB
  queue is on the heap. Heap minimum seen during calls: about 17 KB.

## Stages 3-5 design (2026-12-07)

- **Link speed:** both boards at 921600 baud (`S31_LINK_UART_BAUD`, `LARKBRIDGE_OUTPUT_UART_BAUD`).
  Both images must be flashed together: a board at the old speed sees only framing errors.
- **Car mic on the link:** `BRIDGE_MESSAGE_CALL_AUDIO` (12), output to S31, unreliable. Payload:
  the car rate in kHz, then 60 samples (7.5 ms at 8 kHz, 3.75 ms at 16 kHz). The 32UE queues the
  car mic from the SCO data callback (64 ms at 16 kHz, on the heap) and the control task sends whole frames,
  only while the S31's HELLO sets `BRIDGE_CAP_CALL_AUDIO` (1 << 13) and the link is alive.
- **S31 jitter ring** (`common/bridge_carmic.c`, host-tested): 16 kHz (8 kHz is interpolated),
  reads start at 40 ms queued, above 120 ms it slips back to 40 ms, an underrun gives silence until
  40 ms is queued again, sequence gaps count as lost. A pause of 250 ms ends the stretch.
- **Source choice** (in `s31_audio_router_fill_hfp_uplink`): the USB mic (after the AEC) while it
  transmits and its AEC output flows; otherwise the car mic while car-mic packets arrive; otherwise
  the old path (AEC output or silence). "Transmits" is the presence task's 1 s window of non-zero
  samples, so a switch takes 1-2 s. Each switch fades out and in over 10 ms each (no click).
- **Other USB mics:** the S31 now opens any USB mic with a 48 kHz 16-bit alternate (stereo, or
  mono duplicated to stereo); the Lark replaces another mic when it arrives, and a mic plugged in
  while one is in use waits and takes over when that one goes. Two mics at once need a USB hub on
  the S31's port (hub support not tried).
- **Telemetry:** S31 `stats` `mic` object: `src` (usb/car), `usb_on`, `car`, `switches`,
  `car_rx`, `car_lost`, `car_bad`, `car_slip`, `car_under`, `car_lvl`, `car_q`, `up_lvl` (what the
  phone gets). 32UE `peers` `bt`: `mic_tx`, `mic_drop`.
- **Bench:** `phase0/carmic_fake.py` (no phone: rig tone as the car mic, S31 car-mic counters),
  `p8_7a.py` and `nine_bench.py p8_car_mic` (real call: car mic, `fault mic_on` mid-call,
  `fault mic_off`).

## Stages 3-5 bench results (2026-12-07, S31 `s31_test_carmic4`, 32UE `output_test_carmic2`)

- **Link at 921600:** the first soak lost 13 packets in 5 min. The UART counters showed no FIFO
  overflow or framing errors, but the RX buffer peaked at 2029 of 2048 bytes: the link task was
  starved. With an 8 KB RX buffer and link task priority 12: 10 min under car-mic traffic,
  84,122 packets, 0 lost, 0 link errors (peak 2556 bytes).
- **Car mic without a phone** (`carmic_fake.py`, the rig plays a 440 Hz tone as the car mic):
  3/3 pass, 0 lost. The S31 measures level 5,400-5,900 against about 6,260 sent.
- **Real calls** (`p8_7a.py`, Google Voice calls from the Pixel 7a, forwarded to the car):
  3/3 pass. The phone's uplink follows car mic -> USB mic -> car mic. Its level equals the car
  mic's (for example 5,667 against 5,686) while the car mic is in use and is near 0 while the
  silent bench Lark is chosen. Each switch takes about 1.5 s; 0 lost; 0 link errors; the car's
  SCO closes after the call.
- **Jitter ring:** 5 underruns and 2 slips across two calls. Audible as short gaps at most;
  tune after the car run (a larger start level, or a slower slip).
- **32UE heap:** the minimum is now 11.5-12.8 KB, reached when A2DP connects (the A2DP heap
  guard pauses briefly). Watch it in the car.
- **Not tested on the bench:** echo with a live Lark and the car mic in one call (the bench
  Lark's transmitter is off). Car run pass D5 covers it.

## 32UE as the car's peripheral (2026-12-07, 32UE `output_test_role5`)

- **Failure:** with the car central, the 32UE's own eSCO setup ends with HCI status 0x1E
  ("Invalid LMP Parameters", rig btmon). Bluedroid's SCO-only retry stays eSCO because both
  ends use Secure Connections (`BTM_BothEndsSupportSecureConnections` drops HV packets), so
  the call audio never opened.
- **Fix 1, role switch** (`output_bt_role.c`): once the car's hands-free link is up, and before
  each SCO retry in a forwarded call, the 32UE asks to be central (`BTM_SwitchRole`, run in the
  Bluedroid task; ESP-IDF has no public API for it).
- **Fix 2, relaxed eSCO:** if the car refuses, the 32UE asks for eSCO with don't-care latency
  and retransmission (packet types unchanged). As peripheral that opens; retransmission is the
  value that matters (`power` fails, `don't care` opens). Back to the stack default when central.
- **Bench** (`phase0/sco_role.py`, the rig connects so it starts central): rig refusing role
  switch 3/3, rig accepting 2/2; car SCO open, car mic at the S31 5,600-5,900 and the S31 tone
  at the rig about 2,600 during a 440 Hz / 1 kHz tone. Before: 0/2.
- **Telemetry:** 32UE `peers`: `car_role`, `role_req`, `role_ok`, `role_fail`, `role_unsent`,
  `role_st`, `esco_relax`. S31 `mic`: `car_qmin`/`car_qmax` (queue range per stats line, for
  tuning the jitter ring). The car capture now polls `peers` every 30 s.
- **Bench tooling:** the rig's `bluetoothctl connect` used the Pi's blocked onboard radio; the
  bench now connects through the powered controller's D-Bus object (`callfwd_bench.RIG_CONNECT`).

## Phone link at 8 kHz on a plain SCO link (2026-12-07, S31 `s31_test_sco2`)

- **Failure:** in the car-script dry run the 7a opened its call audio to the S31 as CVSD
  (8 kHz) on a plain SCO link. The phone's audio arrived (60-byte packets), but Bluedroid's HF
  client asked the app for 0-byte uplink packets (14,000 requests in 20 s), so the phone heard
  nothing and the AEC output ring overflowed every 30 ms (396 restarts in one call). Cause: the
  HF client sizes CVSD uplink packets from the link's eSCO TX packet length, which is 0 on a
  plain SCO link (IDF v6.1.1, `bta_hf_client_sco_conn_cback`).
- **Fix** (`s31/main/hfp_sco_fix.c`): on the first 0-byte uplink request of a SCO link, the S31
  sets the uplink packet size to the size of the phone's packets (in the Bluedroid task) and
  counts it in `bt.sco_fix`. It acts only in the case that otherwise sends silence.
- **Not yet seen fixed on a call:** the next call from the 7a used mSBC (16 kHz), so the fix
  did not trigger (`sco_fix` 0). That call ran the whole path: car mic in the phone's uplink
  (`up_lvl` about 5,800 during the rig tone), no AEC overflow. A car run that gets a plain SCO
  phone link shows `sco_fix` 1 and a non-zero `sco_out_len`.
- **Telemetry:** S31 `bt`: `sco_in`/`sco_in_len` (packets from the phone, last length),
  `sco_out`/`sco_out_len` (uplink requests, last length asked for), `sco_fix`.
- **Car-mic queue on the bench** (16 kHz call): 480-960 samples (30-60 ms) steady against the
  40 ms start; one underrun when the rig's tone stream started (dip to 120). No change to the
  ring sizes until the car log's `car_qmin`/`car_qmax` show the real link.

## Music suspended for the call (2026-12-07, 32UE `output_test_callready2`, Pixel 9 Pro)

- **Failure:** when a forwarded call went active, the car (rig) suspended A2DP. The 32UE then
  reported "audio not ready" until A2DP restarted (1 s to 7.7 s). Meanwhile the S31 sent
  nothing, so the car heard no far end and the S31's AEC lost its reference and stopped. The
  Lark could not feed the call, and the uplink fell back to the car mic for about 9 s. The
  32UE also retried A2DP START every second during the call (after 3 failed media commands it
  drops the car link). If the car did not suspend, A2DP streaming next to the car SCO starved
  CPU 0 (task watchdog on the SBC encoder, HCI and controller tasks).
- **Fix** (`output/main`): the car's open call link counts as the audio path (readiness, the
  sticky audio block); no A2DP START while it is open; and the 32UE suspends A2DP itself once
  per call link. A2DP restarts about 0.1 s after the call ends.
- **Bench, 9 Pro real calls** (`phase0/nine_car.py`, voicemail answers): car dials and phone
  dials pass with the 32UE central and peripheral. Mute at call start 0.2 s (was 7.7 s), far
  end on the car at once, mic order Lark -> car mic -> Lark, music back after the call, no
  task-watchdog warnings in the last runs. Car-mic queue 600-1,240 samples steady.
- **Seen once in six calls:** the 9 Pro's link to the S31 dropped (ACL reason 0x22, LMP response
  timeout) while a dial was in flight 2 s after its hands-free link came up. The S31
  reconnected by itself and the next call worked.

### Music held back while the car's call link is open (2026-12-09, 32UE `d6e7c51`)

- **Failure (car, 2026-12-09 03:03, 32UE `3088d1f`):** a task watchdog at the start of call 9.
  CPU 0's idle task starved while BTU_TASK ran. The car acknowledged the 32UE's A2DP suspend
  5.5 s late, and until then the 32UE kept encoding SBC music beside the car's call audio.
- **Bench repro** (`car_auto.py --fault output:late_suspend --fault output:sco_music_keep`: the
  32UE holds its own suspend back 5 s and keeps feeding music, as before the fix): a task
  watchdog in 9 of 10 calls, each within 60 ms of the late suspend. Backtrace: the SBC encoder
  (`sbc_enc_bit_alloc_ste` <- `btc_media_aa_prep_sbc_2_send`, BTC task).
- **Fix** (`output_bluetooth.c`): while the car's call link is open (`output_call_audio_rate()`
  is non-zero), the A2DP data callback returns no data. Bluedroid then skips SBC encoding for
  that tick. It logs two underflow warnings per tick, so `BT_APPL` drops to ERROR until the
  music feed resumes. Counter: `a2dp.sco_skip` (buffers held back) in the 32UE status.
- **Bench with the fix** (`--fault output:late_suspend` only, `c0182c7`): 0 watchdogs in 10
  calls; `sco_skip` 0 -> 1,525; music held back and fed again 9 times each; 115/117 checks
  (the two misses are the rig's silent car mic, a bench artefact).
- **Test faults** (test images): `late_suspend`/`late_suspend_off` (hold the 32UE's own suspend
  5 s after the call link opens), `sco_music_keep`/`sco_music_drop` (the old behaviour).

## Frozen phone link (S31 controller, car runs 2026-12-08/09)

Full bug report and upstream tracking (espressif/esp-idf#19575): [bug-s31-frozen-phone-link.md](bug-s31-frozen-phone-link.md).

- **Failure:** about 1 call or ring in 10, the S31's controller stops answering LMP while the
  phone sets up call audio (eSCO_link_req at a ring) or removes it (remove_eSCO_link_req after
  the call). Its pending list fills (`OLM_CONN: pend list full`), nothing passes on the link
  (no AT command, no A2DP) for 30 s, then the link drops with 0x22 and the phone reconnects.
  After a call the music stays off for 30-45 s.
- **Signature:** in all six freezes logged, the S31's own AFH report
  (LMP_channel_classification, TX 7F-11, local procedure 0x000F) was in flight beside the
  phone's eSCO procedure, and neither finished. This is inside the closed controller library.
- **Tried, did not help:** turning the controller's AFH channel assessment off
  (HCI_Write_AFH_Channel_Assessment_Mode, confirmed by read-back; c997cb9, reverted). The next
  10 calls still froze once with the same report in flight. The S31 offers no vendor command
  for AFH reporting.
- **Recovery** (`bt_gateway.c` `frozen_link_check`): call audio still open 3 s after a call
  ended (a phone closes it within 0.5 s), or a call command the phone never answered, makes the
  S31 send AT+CLCC. A phone that answers is fine; no answer in 3 s restarts the S31
  (`esp_restart`). Android pauses the music when the link goes away, so if it was playing the
  S31 presses Play once A2DP and AVRCP are back (the flag survives the restart in `.noinit`
  RAM). Status: `bt.frozen_rst` (restarts since power-on). Test faults: `frozen_check` (probe a
  live phone: answered in about 0.1 s) and `frozen_link` (ignore the answer once).
- **Why a restart:** the first version recycled Bluedroid in place (HCI_Reset on re-enable).
  A simulated freeze recovered, but in the car run of 02:40 the three real freezes all crashed:
  the frozen controller never completed the disconnects, and 5.5 s later BTA's disable timer
  sent an HCI command into the freed command queue (assert in `fixed_pkt_queue_enqueue`).
- **Car, simulated freeze** (4100958, `fault frozen_link` while music played): restart at
  3.6 s, HFP back at 12.6 s, A2DP at 16.1 s, Play pressed at 18.7 s and the phone playing at
  once. From the hang-up that is about 25 s of silence, against 30-45 s, and the music comes
  back by itself.
- **Bench, 30 simulated freezes in a row** (2026-12-09, `f4c2d31`, `bench_frozen_loop.py`,
  `fault frozen_link` with music playing, timed from the fault): restart 3.2-3.8 s (median
  3.4), hands-free back 11.9 s, A2DP 14.4 s, Play pressed 15.9 s, music flowing 19.9 s
  (max 20.9 s). 29 of 29 recovered; in the 30th the phone had paused the music just before
  the fault, so the S31 correctly pressed nothing. In 6 of 30 reconnects the controller
  logged `pend list full` (peer proc `0x8012`) about 7 s after boot, but none of those links
  dropped. Once on the ring bench, one did (0x22 at 37 s; see the bug report).
- **Freeze at a ring, bench** (2026-12-09, `bench_ring_freeze.py`: the 7a calls the 9 Pro, the
  rig hangs up as the wheel, and the test fault `frozen_calls` swallows the S31's call commands
  and ignores the probe's answer until the restart): the S31 restarts 9.4-9.7 s after the
  wheel hang-up (6/6), hands-free is back 7.7-11.2 s later, the car shows the still-ringing
  call again within 0.6 s, and a second wheel hang-up stops it in 1.5 s. The first hang-up is
  still lost: the phone rings about 20 s longer than it should. Control (no fault): the
  hang-up stops the ring in 1.5 s and the music comes back by itself 3.7 s later.
- **Music after a restart during a call** (`c0182c7`, `f4c2d31`): Android pauses the music
  for a call and resumes it afterwards, but the restart makes the phone see the S31 go away,
  so the music stayed paused. The S31 now notes whether the music played when a call began
  (or up to 5 s before). A restart during that call presses Play once the call is over; one
  up to 15 s after it ended presses Play once the phone is back. A Play 1.8 s after the call
  was ignored (3/3; a Play from the car 26 s later worked), so after a call the S31 waits 4 s
  and presses until the phone reports playing (up to 4 presses, 3 s apart). Bench (`f4c2d31`,
  ring freeze with YouTube Music playing): 3/3 freezes had the music playing again 1.8-2.4 s
  after the call ended, one Play press each; the control call, 2.4 s by itself. 39/39 checks.
  With `c0182c7` (one press about 1.8 s after the call) the music stayed off in 3/3.
- **Hotspot A/B, bench** (2026-12-09, 14 batches of 10 calls, `car_auto.py` with
  `hotspot_ab.sh`): an active hotspot client (machine1 sending local UDP to the phone) froze
  9 of 35 calls; the hotspot on and idle 1 of 50; off 1 of 50 (Fisher p < 0.0001 for client
  against none). The car always had machine1 on the hotspot (8 of 38). Every bench freeze
  recovered (restart, one Play press, music back 24-32 s after hang-up). Advice for drivers:
  don't use the phone's hotspot during calls through LarkBridge.
- **Restart after a `0x22` drop** (`9d6dc08`, `42cb951`): in one client batch a reconnect
  froze and dropped with `0x22`, and Bluedroid's hands-free audio state stayed "shutting"; the
  next calls had no call audio on the S31, then AT timeouts. A `0x22` drop now restarts the
  S31 like a detected freeze (test fault `lmp_drop`: 5/5 restarts, phone back 11.6 s). The Play
  after it needs the play status sampled as the link drops (`42cb951`, not yet bench-tested).
- **Car, 2026-12-10** (`42cb951`, then `f9aa60f`):
  - Hotspot A/B, 10 calls each: 1 freeze with machine1 a light client, 1 with it sending
    50 UDP packets/s, 0 with the hotspot off. 348 of 351 checks passed; all three freezes
    recovered by restart (music back about 27 s after hang-up).
  - Wheel, ring freeze (test fault `frozen_calls`, 4 tries): the S31 restarts 13.4-14.4 s
    after the ring, the call is back 9.5-10.5 s later, and a second wheel hang-up ends it in
    0.6 s (2/2 where the call was still ringing; in the other two, Google Voice gave up first).
    Music came back after the call when it had been playing, and stayed off when it hadn't.
  - **A2DP that won't reopen** (`33338e6`): once, after a restart, the link dropped again and
    every A2DP open failed after the media config (18 in a row) until the next restart. Now 3
    such failures in a row, with hands-free up and no call, restart the S31 (at most 2 in a row
    until A2DP connects). Car, test fault `a2dp_open_fail` (`f9aa60f`): 2/2 restarts, phone
    back 13 s, music playing again (Play pressed). Bench, cap (`98a3da0`, the fault re-sent as soon
    as hands-free was back, before A2DP): restarts 1/2 and 2/2, then "not again" and no restart;
    music playing again after one Play press.
  - **Pending music resume kept** (`98a3da0`): a ring freeze armed "Play after the call", the
    call ended and the link froze again before Play; the `0x22` restart that followed chose
    "not playing". A resume still armed now carries into the next restart. Bench (`98a3da0`,
    ring freeze, then `fault lmp_drop` 0-0.1 s after the call ended): 2/2 the second restart kept
    "Play once the phone is back", Play pressed, music back 15.1 and 34.3 s after the call. A third
    try had no music before the ring: no Play planned, as it should be.
- **Bench, 2026-12-10 night** (`98a3da0`): `fault lmp_drop` with music playing, 5/5 restarts
  with Play pressed (was 1/5 before `42cb951`), music back median 15.4 s (14.6-24.1). Regression,
  10 calls with the phone's hotspot off: 116/119 checks, 3 freezes (2 at call end, 1 as a call
  was dialed right after a restart: caught by the `0x22` restart), all recovered. 3/10 is high
  against the earlier 1/50 with the hotspot off; Brian was using the 9 Pro on Wi-Fi meanwhile,
  so the phone's own Wi-Fi traffic may matter too (one batch: a lead, not a finding).
- **Not fixed:** a freeze during a ring still loses the first hang-up from the wheel (see
  above).

## Open points

- **Car without role switch and without the relaxed eSCO:** not seen yet. A car that refuses
  the role switch AND rejects the don't-care eSCO request would still get no call audio. The
  32UE logs `CARROLE` lines and `peers` shows `car_role`, so a car run shows which case it is.
- **Rig car mic:** PipeWire's SCO output loops the received far end back, so the bench feeds a
  WAV tone (`rig_sco.play_tone`) as the car mic.

- mSBC cars: the downlink and uplink rates follow the car's codec. The CR-V is CVSD only, so mSBC
  is tested on the rig only if the dongle offers it.
- Discord and other VoIP calls follow the same path whenever the phone shows a call.
