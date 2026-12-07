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
- **Mic source:** the Lark mic when it is live; otherwise the car's mic, from the same SCO link.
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

## Open points

- **32UE as peripheral:** if a car takes the central role, the 32UE's SCO setup may fail as it
  does with the rig's dongle. Candidates: request the central role on the car link, or ask the
  stack for SCO-only (HV3) when eSCO fails. Reproduce on the rig with `hcitool sr <32UE> slave`
  (needs RSWITCH back on: `hciconfig hci1 lp rswitch,hold,sniff`).
- **Rig car mic:** PipeWire's SCO output on the rig records its default source, which loops the
  received far end back (`sco_rx_lvl` follows the downlink). Stage 4 must feed a known signal.

- mSBC cars: the downlink and uplink rates follow the car's codec. The CR-V is CVSD only, so mSBC
  is tested on the rig only if the dongle offers it.
- Discord and other VoIP calls follow the same path whenever the phone shows a call.
