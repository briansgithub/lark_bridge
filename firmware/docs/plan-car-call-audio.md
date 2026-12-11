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

## Open points

- mSBC cars: the downlink and uplink rates follow the car's codec. The CR-V is CVSD only, so mSBC
  is tested on the rig only if the dongle offers it.
- Discord and other VoIP calls follow the same path whenever the phone shows a call.
