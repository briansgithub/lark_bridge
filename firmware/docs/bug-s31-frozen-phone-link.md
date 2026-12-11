# Bug: the S31's Bluetooth controller freezes the phone link around call audio

| | |
| --- | --- |
| Component | ESP32-S31 BR/EDR controller (closed `esp32s31-bt-lib`), not our code |
| Upstream | [espressif/esp-idf#19575](https://github.com/espressif/esp-idf/issues/19575) (Espressif ref IDFGH-18874) |
| Upstream state | Open, labels `Type: Bug`, `Status: Opened`, last activity 2026-12-08 (checked 2026-12-09) |
| Our status | Not preventable from the host. Worked around: the S31 detects the freeze and restarts itself (`4100958`; music resume `f4c2d31`; `0x22` drops `42cb951`; A2DP that won't reopen `33338e6`; pending music resume kept `98a3da0`). An active hotspot client on the phone makes it about 10x more likely (bench) |
| First seen | Home bench 2026-12-06/07; car (Honda CR-V) 2026-12-08/09 |
| Evidence | `lark_bridge-evidence/car-1208/` (car logs and reports), `firmware/docs/plan-car-call-audio.md` |

## Summary

When the phone opens or closes the call-audio (eSCO) link to the S31, the S31's controller
sometimes deadlocks its link-manager (LMP) state machine. Every time we caught the full
controller dump, the S31's own AFH report (`LMP_channel_classification`) was in flight at the
same moment as the phone's eSCO procedure, and neither finished. From then on the controller
refuses every new procedure (`OLM_CONN: pend list full`), nothing passes on the phone link (no
AT commands, no A2DP music, no AVRCP), and 30 s later the controller drops the link with HCI
reason `0x22` (LMP Response Timeout). The phone then reconnects by itself.

The host stack (Bluedroid) gets no error during those 30 s. Commands it sends are queued and
never answered.

## What the driver notices

- **Freeze at hang-up (most common):** the music doesn't come back after the call. With no
  workaround, it's silent for 30 s until the link drops and reconnects. Then Android leaves
  the music paused, so it stays off until the driver presses Play: 30-45 s or more in total.
- **Freeze at a ring:** the phone rings but the S31 can't answer or reject it (button presses
  are lost). The call audio never reaches the car, and after 30 s the link drops mid-call.
- **Freeze just after connecting (rare):** the link comes up but carries nothing, then drops
  30 s later.

## Setup where it occurs

| Item | Value |
| --- | --- |
| Chip | ESP32-S31 (LarkBridge S31 board) |
| ESP-IDF | v6.1.1 (`051e4c4e`), `esp32s31-bt-lib` submodule `461f4cb` |
| Controller config | `CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY=y`, `CONFIG_BT_CTRL_BR_EDR_MAX_SYNC_CONN=1` |
| Host config | Bluedroid; HFP hands-free client with `CONFIG_BT_HFP_AUDIO_DATA_PATH_HCI=y`, `CONFIG_BT_HFP_WBS_ENABLE=y`; A2DP sink; AVRCP controller |
| Phone | Google Pixel 9 Pro (Android), S31 is the phone's only car-kit link |
| Car side | The 32UE board relays call audio and music to a Honda CR-V. It's a separate chip, so it can't cause the S31's freeze |
| Phone Wi-Fi | The 9 Pro ran a dual-band hotspot during the car runs (2.4 GHz channel 1 plus 5 GHz 5240 MHz; machine1, the test laptop, was a client). On the bench, an active hotspot client raised the freeze rate more than tenfold (see [When it occurs](#when-it-occurs)) |

## When it occurs

It occurs only while the phone is setting up or removing the call-audio link. It has never
occurred during steady music playback or in the middle of a call.

| Moment | Phone's LMP procedure (as the S31 logs it) | Car runs |
| --- | --- | --- |
| Incoming call rings | `eSCO_link_req` (peer proc `0x802F`, RX `7F-0C`) | 2 (2026-12-08 18:54, 19:14) |
| Call ends (hang-up) | `remove_eSCO_link_req` (peer proc `0x8032`, RX `7F-0D`) | 9 (2026-12-08 19:36, plus 8 on 2026-12-09) |
| Link just connected | Not dumped: dropped by our own reset | 1 (2026-12-09 02:40, right after a crash-reboot) |

**Frequency (scripted car batches on 2026-12-09: the 9 Pro calls a Google Voice number, and a
Pixel 7a at home answers it):**

| Batch | S31 image | Calls | Freezes at call end |
| --- | --- | --- | --- |
| 01:19 | baseline (no recovery) | 4 | 0 |
| 01:53 | same | 4 | 2 |
| 02:13 | `c997cb9` (AFH assessment off) | 10 | 1 |
| 02:40 | `5b78c5d` (recycle recovery) | 10 | 3 |
| 02:57 | `4100958` (restart recovery) | 10 | 2 |
| **Total** | | **38** | **8 (about 1 call in 5)** |

The rate varies a lot from batch to batch, so treat "1 in 5 to 1 in 10" as the working
figure with a hotspot client on the phone, as in all these car batches. Without one, the bench
saw about 1 in 50.

**Car, hotspot A/B (2026-12-10, `42cb951`, same script, 10 calls each):**

| Batch | 9 Pro hotspot | Freezes at call end |
| --- | --- | --- |
| 01:01 | on, machine1 a client (light traffic: status polls over ssh) | 1 |
| 01:08 | on, machine1 a client sending 50 UDP packets/s to the phone | 1 |
| 01:16 | off (machine1 left the hotspot 01:15:50 to 01:24:41) | 0 |

All three freezes in these runs, and the one in the 00:57 wheel test, recovered by restart, with no
crash. 2/20 with a client against 0/10 without is too few calls to separate in the car, but it
points the same way as the bench, and well below the 8/38 of 2026-12-09.

**Home bench: an active hotspot client is the main trigger (2026-12-09).** The same script
(`car_auto.py`, 10 calls a batch), with the rig Pi as the car and the 9 Pro on the desk beside
the S31 on home Wi-Fi, ran 14 batches with the phone's dual-band hotspot (2.4 GHz channel 1-11,
5 GHz 5805 MHz) in three states. For "client", machine1 (a laptop) joined the hotspot and sent
50 UDP packets a second (1,200 bytes) to the phone plus a ping a second, local traffic only.
S31 `4100958` for batches 1-6, `f4c2d31` after.

| Hotspot | Batches | Calls | Freezes | Rate |
| --- | --- | --- | --- | --- |
| Off | 5 | 50 | 1 | 2 % |
| On, no client | 5 | 50 | 1 | 2 % |
| On, client active | 4 | 35 | 9 | 26 % |

- Client against no client: 9/35 against 2/100, Fisher's exact p < 0.0001. Idle hotspot
  against off: no difference (1/50 each).
- The client rate matches the car (8/38, 21 %), where machine1 was always a client.
- All 11 bench freezes were at call end (`remove_eSCO_link_req`), like the car. One more, in
  a client batch, came right after a planned restart (the reconnect case below) and ran to
  `0x22`.
- Batch 8 (one freeze) counts as "on, no client": the phone turns an idle hotspot off by
  itself after about 10 minutes, but it was still on at that freeze. Batch 10 counts only its
  first 5 calls: after that the rig had lost its pairing with the 32UE, a bench fault.
- So the hotspot's radio alone barely matters; Wi-Fi traffic on it does. The phone's Wi-Fi and
  Bluetooth share the 2.4 GHz radio, and the freeze happens while the S31's own AFH report
  (channel classification) is in flight. Busy Wi-Fi is what that report reacts to.
- **Mitigation for drivers:** avoid using the phone's hotspot (a passenger's laptop, a car
  dongle) during calls through LarkBridge. The Pixel offers no 5 GHz-only hotspot, so that
  variant can't be tested on this phone.

## Controller signature

The controller prints its LMP state only when the 30 s timer fires, so we have the full dump
for 6 freezes (every freeze that ran to `0x22`). The 5 freezes our recovery cut short have no
dump. In all 6 dumps, the S31's own local procedure `0x000F` with `TX:7F-11` was running
beside the phone's eSCO procedure.

**Freeze at hang-up** (car, 2026-12-09 01:54, `car_20261209-015336_s31.log`):

```text
E (2394550) OLM_CONN: pend list full on link:1, refuse proc_type:0x800d
E (2394550) OLM_CONN: r_olm_conn_enqueue_proc type:0x800d, lid:1, ret:0x101
E (2396270) OLM_CONN: pend list full on link:1, refuse proc_type:0x800d     <- every ~1.7 s
E (2398020) OLM_CONN: pend list full on link:1, refuse proc_type:0x800d
W (2399220) OLM_CONN: run_list
W (2399220) OLM_PROC: PEER_LMP_RSP_TO type:0x8032, TX:7F-01, RX:7F-0D       <- phone: remove eSCO
W (2399220) OLM_PROC: PEER_LMP_RSP_TO type:0x000F, TX:7F-11, RX:00-00       <- S31: channel classification
W (2399230) OLM_PROC: PEER_LMP_RSP_TO type:0x8011, TX:03-00, RX:2E-00
W (2399230) OLM_CONN: int_pend_list
W (2399240) OLM_PROC: PEER_LMP_RSP_TO type:0x000F, TX:00-00, RX:00-00
W (2399240) OLM_CONN: acp_pend_list
W (2399250) OLM_PROC: PEER_LMP_RSP_TO type:0x800D, TX:00-00, RX:3C-00       (x3)
E (2399270) OLM_CONN: pend list full on link:1, refuse proc_type:0x8009
W (2399420) OLM_PROC: LMP_RSP_TO type:0x8032, TX:7F-01, RX:7F-0D
W (2399420) BT_HCI: hcif disc complete: hdl 0x812, rsn 0x22 dev_find 1      <- SCO handle
W (2399420) BT_HCI: hcif disc complete: hdl 0x802, rsn 0x22 dev_find 1      <- ACL handle
```

**Freeze at a ring** (car, 2026-12-08 evening, `car_20261208-185422_s31.log`):

```text
W (781139) OLM_CONN: run_list
W (781139) OLM_PROC: PEER_LMP_RSP_TO type:0x802F, TX:2D-00, RX:7F-0C        <- phone: eSCO_link_req
W (781139) OLM_PROC: PEER_LMP_RSP_TO type:0x000F, TX:7F-11, RX:00-00        <- S31: channel classification
W (781139) OLM_CONN: int_pend_list
W (781149) OLM_PROC: PEER_LMP_RSP_TO type:0x000F, TX:00-00, RX:00-00
W (781149) OLM_CONN: acp_pend_list
W (781159) OLM_PROC: LMP_RSP_TO type:0x802F, TX:2D-00, RX:7F-0C
W (781239) BT_HCI: hcif disc complete: hdl 0x802, rsn 0x22 dev_find 1
```

**Freeze right after connecting** (car, 2026-12-09 02:40, 7.3 s after a reboot): the pending
list was already full, `proc_type` `0x8012`, `0x8003` and `0x8014` were refused, and the link
dropped with `0x22` 30 s later. The dump's three list headers printed with no entries.

**Decoding** (LMP opcodes from the Bluetooth Core spec; `7F-xx` is an escape-4 extended
opcode; the proc-type numbering is Espressif-internal, and we read the high bit `0x8000` as
"started by the peer"):

| Field | Meaning |
| --- | --- |
| `TX:7F-11` | `LMP_channel_classification`, the S31's AFH report to the phone |
| `RX:7F-0C` | `LMP_eSCO_link_req` from the phone |
| `RX:7F-0D` | `LMP_remove_eSCO_link_req` from the phone |
| `TX:7F-01` | `LMP_accepted_ext` (the S31 accepted the removal, but the procedure never closed) |
| `TX:2D-00` | `LMP_max_slot` from the S31 |
| `RX:2E-00` | `LMP_max_slot_req` from the phone |
| `RX:3C-00` | `LMP_set_AFH` from the phone (the phone is the central), refused repeatedly while frozen |
| `ret:0x101` | Enqueue refused because the pending list is full |

Our reading of this, unconfirmed by Espressif: the controller lets its local channel
classification run while the peer's eSCO procedure is open. One of the two waits on the other,
both stall, and the small fixed pending list then fills with the phone's follow-up requests
(`LMP_set_AFH` every ~1.7 s).

## Relation to espressif/esp-idf#19575

The issue reports an S31 HFP hands-free that stalls eSCO setup for 30 s and drops with `0x22`.
It was reported with an iPhone, and the stall happens mostly while the iPhone's 2.4 GHz
Personal Hotspot is on (4-6 of 6 calls stalled with the hotspot on, 0 of 18 with it off).
Its log U1 shows the same pair we see: `PEER_LMP_RSP_TO` types `0x802F` and `0x000F`.

| | #19575 | LarkBridge |
| --- | --- | --- |
| Phone | iPhone | Pixel 9 Pro (Android) |
| When | eSCO setup after `AT+BCS=2` | eSCO setup at a ring **and** eSCO removal after the call (removal is our most common case) |
| Phone hotspot | 2.4 GHz Personal Hotspot on (strong correlation) | Dual-band hotspot with a client in every car run. Home bench: 9 of 35 calls froze with an active client, 1 of 50 with it on and idle, 1 of 50 with it off |
| Signature | `PEER_LMP_RSP_TO 0x802F` + `0x000F`, `0x22` after 30 s | Same, plus `0x8032` + `0x000F` at removal |
| Their workaround | `esp_restart` 1.5 s after `AT+BCS=2` OK with no audio | `esp_restart` after a failed liveness probe (below) |

Espressif's last reply (2026-12-08) asked for a rerun with less logging on the stock
`examples/bluetooth/bluedroid/classic_bt/hfp_hf` example. It read one failure as "SCO listen
not ready after reconnect" (HCI `0x0D` reject). That reply doesn't address the
`0x802F`/`0x000F` pair. No fix or root cause has been posted yet.

The hotspot correlation in #19575 fits our setup: the phone's 2.4 GHz AP shares the radio with
Bluetooth, and AFH channel classification is exactly the mechanism that reacts to it. Our bench
A/B narrows it down: the hotspot's radio alone made no difference (1/50 on and idle, 1/50 off),
but a client sending traffic over it raised the rate to 9/35 (see
[When it occurs](#when-it-occurs)). Whether the iPhone in #19575 had a client on its hotspot
isn't stated.

## What we tried

1. **Stop the S31 from sending channel classification** (`c997cb9`, reverted in `47c3e3e`).
   At init the S31 sent `HCI_Write_AFH_Channel_Assessment_Mode(0)` and confirmed it by
   read-back. The controller accepted the setting but kept sending `LMP_channel_classification`
   (the next freeze's dump still showed `TX:7F-11`), and the next 10 calls froze once. The S31
   has no vendor HCI command for AFH reporting and no Kconfig for the LMP pending-list size.
   **Conclusion:** the freeze can't be prevented from the host.
2. **Recover by recycling Bluedroid in place** (`ca27dc8`, `5b78c5d`). It worked on a simulated
   freeze but crashed on all 3 real freezes in the 02:40 batch. The frozen controller never
   completed the disconnects. 5.5 s later BTA's disable timer sent an HCI command into the
   already-freed command queue:
   `assert failed: fixed_pkt_queue_enqueue fixed_pkt_queue.c:99 (queue != NULL)`.
   That's a second, host-side weakness: Bluedroid can't be disabled cleanly while the
   controller isn't answering.
3. **Recover by restarting the chip** (`4100958`, current). See below.

## How our design handles it

The firmware can't prevent the freeze, so it detects it within seconds and restarts the S31.
The restart is much faster than waiting out the controller's 30 s timer and Android's
reconnect. The code is `firmware/s31/main/bt_gateway.c` (`frozen_link_check`,
`frozen_link_restart`, `frozen_restart_restore`, `resume_after_reset_tick`), with timings in
`firmware/s31/main/s31_config.h`.

1. **Suspect.** Either of these marks the link as suspect:
   - Call audio is still open `S31_FROZEN_SCO_AFTER_CALL_MS` (2 s since `bbf45e6`; was 3 s) after the phone reported
     the call ended. A healthy phone closes it within 0.5 s.
   - A call command (answer, reject, hang up) got no reply from the phone.
2. **Probe.** The S31 sends `AT+CLCC` (`esp_hf_client_query_current_calls`). A live phone
   answers in about 0.1 s. Its OK arrives as `ESP_HF_CLIENT_AT_RESPONSE_EVT`.
3. **Restart.** With no answer in `S31_FROZEN_PROBE_MS` (2 s since `bbf45e6`; was 3 s), the S31 writes a small record
   to `.noinit` RAM (`s_frozen_persist`: magic, restart count, "music was playing" flag,
   checksum). It logs `PHONELINK frozen ...` / `PHONELINK restarting the S31 ...` and calls
   `esp_restart()`. A chip reset is the only way to clear the controller's state, and it
   avoids the Bluedroid-disable crash above.
4. **Reconnect.** The normal reconnect worker brings HFP, A2DP and AVRCP back. The phone
   holds the stale link for about 5 s (`S31_BT_RECONNECT_BOOT_HOLD_MS`). When the restart
   has music to resume, A2DP is paged first (`bbf45e6`): bench, 20 simulated freezes, music
   back 16.4 s median after the fault (was 19.9 s with HFP first, `f4c2d31`, 30 tries). In 2
   of the 20 no page went out until 14 s instead of 7 s (about 10 s later music); `81014af`
   logs the reconnect gate to find out why.
5. **Resume music.** Android pauses media when the BT link goes away. If the record says
   music was playing, the S31 waits for A2DP, AVRCP and the first play status, then settles
   `S31_FROZEN_RESUME_SETTLE_MS` (1.5 s). If the phone still isn't playing, it presses Play
   over AVRCP. This happens only within `S31_FROZEN_RESUME_WINDOW_MS` (60 s) of boot and
   never during a call. Since `f4c2d31`, music that a call paused counts too: if the music was
   playing when the call began, a restart during the call presses Play once the call is over
   (after 4 s: Android ignores Play right after a call), and the S31 presses again, up to 4
   times 3 s apart, until the phone reports playing. "Playing when the call began" means the
   phone reported it playing within `S31_FROZEN_MUSIC_LOOKBACK_MS` (1.5 s since `11d2672`; was
   5 s) of the call's start. Android pauses first: over 305 calls the gap was 70 ms median, 560
   ms at most. Music the driver paused 3.2-3.4 s before a call now stays paused (bench, 3/3).
6. **A drop with `0x22` restarts too** (`9d6dc08`, `42cb951`). A freeze the probe can't see
   (right after a reconnect, or at a ring before any command) still ends with the controller
   dropping the link with `0x22` after 30 s. Bluedroid's state can outlive that drop: on the
   bench (2026-12-09 14:12) its hands-free audio state stayed "shutting", the phone's next two
   calls never opened call audio on the S31, and AT timeouts followed. So the S31 now
   restarts on any `0x22` drop instead of reconnecting, with the same music resume. It takes
   the play status as the link drops, because AVRCP clears it just after. Since `15c5649` it
   also takes whether a call is on at the drop: the drop takes hands-free down, which clears
   the call flags before the restart decides. On the bench (2026-12-10 03:22) a real `0x22`
   came while an outgoing call rang; the restart planned no Play, the call went on, and the
   music stayed off after it. When the call began now comes from the hands-free callbacks
   too, so "music before the call" no longer depends on the worker's tick. Test fault:
   `lmp_drop` (it clears the call flags as a real drop does). Since `6adadc0` no A2DP page
   goes out while a call is on: on the bench (05:32) a restart during a call paged A2DP
   before the call audio had opened, the open stalled, the call audio never came, and the
   link dropped with `0x22` 30 s later. In the 8 tries that worked, the call audio had opened
   first. With the hold, 8 of 8 tries (`bench_call_drop.py`, ringing and in conversation)
   kept the call with its audio, and the music was back 3.4 s after the hang-up.
7. **A2DP that won't reopen restarts too** (`33338e6`). In the car (2026-12-10 00:59) a
   restart was followed by another drop (call audio `0x22`, then the link `0x08`). Hands-free
   came back, but every A2DP open got as far as the media config and then failed
   (`BTA_AV_OPEN_EVT::FAILED status: 3`), 18 times in a row until the next restart. So after
   `S31_A2DP_OPEN_FAIL_RESTART` (3) such failures in a row, with hands-free up and no call, the
   S31 restarts, with the same music resume. At most `S31_A2DP_OPEN_FAIL_RESTARTS_MAX` (2) in
   a row (the count rides in `.noinit` and clears when A2DP connects), so a phone that refuses
   A2DP can't make it loop. Test fault: `a2dp_open_fail`.
8. **Observe.** `bt.frozen_rst` in the S31 status and telemetry counts these restarts since
   power-on (it survives the restart). The test harness (`car_auto.py`) counts a reboot
   within 15 s of `PHONELINK restarting the S31` as planned, not a crash.
9. **Test hooks** (test images only): `fault frozen_check` probes a live phone (it answers
   and nothing restarts); `fault frozen_link` ignores the answer once to force the full path;
   `fault lmp_drop` acts as if the link had just dropped with `0x22`; `fault a2dp_open_fail`
   acts as if 3 A2DP opens had failed (A2DP counts as down for the check until the restart).

**Measured** (car, `4100958`):

| Case | Restart | HFP back | A2DP back | Play pressed | Music back after hang-up |
| --- | --- | --- | --- | --- | --- |
| Simulated (`fault frozen_link`) | 3.6 s | 12.6 s | 16.1 s | 18.7 s | about 25 s |
| Real freeze, call 2 (02:58) | about 6 s | | | about 21 s | 25.8 s |
| Real freeze, call 10 (03:03) | about 6 s | | | | 27.1 s |
| No freeze (normal call end) | - | - | - | - | 6.4-8.1 s |

Before the workaround, music stayed off for 30-45 s and needed a manual Play. With it, music
comes back by itself in about 25 s. Neither real freeze crashed.

## Known gaps

- **Freeze at a ring:** the S31 can't answer or reject until the probe fails. The command
  times out after 5 s, the probe takes 3 s, so the restart comes about 8 s later (2.5 s and
  2 s since `bbf45e6`: about 4.5 s; phone AT replies measured 49/49 within 0.49 s). A hang-up
  from the wheel in that window is lost, and the phone rings on. Bench, simulated with the
  test fault `frozen_calls` (2026-12-09, 6 tries): restart 9.4-9.7 s after the wheel
  hang-up, hands-free back 7.7-11.2 s later, the car shows the call again and a second
  hang-up stops it in 1.5 s. So the phone rings about 20 s too long. The restart also left
  the music paused after the call. Since `f4c2d31` the S31 presses Play once the call is
  over (see the plan). Car, wheel test (2026-12-10, `42cb951`, test fault `frozen_calls`, two
  tries): the S31 restarted 13.4 s after the ring both times, and the car showed the call again.
  In one, the second wheel hang-up ended the call 0.6 s after the press. In the other, the
  Google Voice call timed out first, and the reconnect then dropped again (call audio `0x22`,
  link `0x08`) and A2DP never reopened until the next restart: fixed by step 7 (`33338e6`).
  No music was playing, and the S31 correctly pressed no Play. Again with `f9aa60f` (01:36,
  music playing): restarts 14.3 and 14.4 s after the ring, call back 9.5 and 10.5 s later.
  In one, the second hang-up ended the call 0.6 s after the press and the music came back 3 s
  later. In the other, the call timed out first, then the link froze again (`0x22`). The
  `0x22` restart came, but it dropped the pending "Play after the call"; the phone resumed the
  music by itself on reconnect. A pending resume now carries over a restart (`98a3da0`): bench
  2/2 with Play pressed after the second restart (see the plan).
- **Freeze right after connecting:** no call is involved, so nothing triggers the probe. The
  link drops after 30 s and reconnects on its own. Seen once in the car, right after a
  crash-reboot. Seen once on the bench (2026-12-09 13:14, `f4c2d31`), 7 s after a planned
  restart: `pend list full on link:1, refuse proc_type:0x8012` and `0x8003` (peer
  procedures). HFP and A2DP still came up, then the link dropped with `0x22` at 37 s and
  the phone was back 8-11 s later. A Play pressed in that window did nothing. The only sign
  the host could catch earlier is the controller's own `pend list full` log line. That line
  alone doesn't mean the link will drop: in 30 back-to-back restarts on the bench it
  appeared after 6 reconnects (proc `0x8012`, about 7 s after boot), and all 6 links lived.
  It happened again in a hotspot-client batch (14:11), and that time the stale Bluedroid
  state after the `0x22` drop broke the next calls' audio. Since `9d6dc08` a `0x22` drop
  restarts the S31 (step 6). Bench, `fault lmp_drop` with music playing (`9d6dc08`): 5/5
  restarted 0.4-0.6 s after the fault, phone back 11.6 s; Play was pressed only 1/5 because
  the "playing" sample was stale. `42cb951` samples it as the link drops: bench (`98a3da0`)
  5/5 Play pressed, music back median 15.4 s after the fault.
- **Still about 15 s of silence** after a freeze at hang-up on the bench (was about 25 s
  before `bbf45e6`: 2 s + 2 s thresholds, A2DP first). A shorter boot hold after a planned
  restart could cut a little more. Not done yet.
- **Not prevented:** the controller still freezes at the same rate, so a fix has to come from
  Espressif. Keeping the phone's hotspot unused during calls cuts it about tenfold on the bench.

## Follow-up: watch the upstream issue

Check [espressif/esp-idf#19575](https://github.com/espressif/esp-idf/issues/19575) for updates
before each release build, and whenever the S31's IDF or `esp32s31-bt-lib` is bumped:

```sh
gh issue view 19575 -R espressif/esp-idf --json state,updatedAt,labels,comments \
  -q '{state, updatedAt, labels: [.labels[].name], comments: (.comments | length)}'
```

Last checked 2026-12-09: `OPEN`, 5 comments, last update 2026-12-08T01:28Z.

**If it's fixed or closed:**

1. Find the fixing commit or `esp32s31-bt-lib` version, and check the fix covers the
   **removal** case (`0x8032` + `0x000F`) as well as setup (`0x802F` + `0x000F`). #19575 only
   describes setup.
2. Bump the S31 to that IDF or bt-lib and rerun the car batch
   (`run_car_auto_many.cmd`, at least 30 calls).
3. If `frozen_rst` stays 0 and no `0x22` drops appear, keep the recovery as a safety net but
   consider loosening its thresholds. Remove it only after a long clean soak.
4. Update this file and the "Frozen phone link" section of `plan-car-call-audio.md`.

**If it's closed without a fix** (for example "cannot reproduce" on the stock example): add
our evidence there. Our case happens with an Android phone (not only an iPhone), and covers
eSCO removal at hang-up. Hold that until the project-end post we've planned to Espressif.

**Useful data to add upstream, or to test locally:**

- The bench hotspot A/B above (9/35 with an active client, 1/50 idle, 1/50 off): it narrows
  #19575's hotspot correlation to Wi-Fi traffic on the hotspot.
- Freeze rate in the car with the 9 Pro's hotspot off: 0/10 on 2026-12-10 (2/20 with a
  client). More calls needed to confirm the bench result there.
- A btsnoop or air trace of one freeze, showing the order of `LMP_channel_classification`
  and `LMP_remove_eSCO_link_req` on air.
- A run with the stock `hfp_hf` example and default logging, as Espressif asked.
