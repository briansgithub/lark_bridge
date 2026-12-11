# CR-V checklist: adaptive profiles

One drive, about 30 minutes, parked is fine except step 9. Spec:
[`plan-adaptive-profiles.md`](plan-adaptive-profiles.md).

## Before you go

1. Flash the release images in `lark_bridge-evidence\release-<commit>\` (currently `release-e3f8d2a`; check `SHA256SUMS.txt`).
2. Laptop: `py -3 lark_bridge-evidence\car-test\car_capture.py` running for the whole drive.
3. Pixel 9 Pro: Bluetooth on, LarkBridge paired. Lark transmitter off.

## Steps

Times are from the action to what the phone shows. Note the clock time of each step.

| # | Do | Expect | Within |
|---|----|--------|--------|
| 1 | Start the car (TX off) | Phone: LarkBridge connected for **media only**; music plays on the car | 30 s |
| 2 | Place a short call | Call stays on the **phone** (car not used for calls) | – |
| 3 | Hang up. Switch the TX **on** | Phone: LarkBridge connected for **calls and media** | 20 s |
| 4 | Place a call; talk | Car speakers carry the far end; far end hears you through the Lark | – |
| 5 | In the call, switch the TX **off** | A short **beep** on the car speakers after 2–3 s; at **15 s** the call moves to the phone; music link stays | 15 s ± 3 |
| 6 | Hang up. TX on, wait 1 min | Phone: calls and media again | 60–80 s |
| 7 | In a call, TX off then **on again within 10 s** | One beep; the call **stays** on the car | – |
| 8 | Hang up. Turn the car **off**, wait 2 min, back on | Phone releases LarkBridge when the car is off; reconnects (as step 1 or 3) when it is back | 90 s / 30 s |
| 9 | Drive normally 10 min with music, TX on | No dropouts, no reconnect chimes | – |

Anything else (a call landing on the wrong device, repeated connect/disconnect chimes, LarkBridge
missing from the phone after step 8) is a failure: note the time.

## After the drive

```text
py -3 firmware\tools\car_report.py car_<ts>_s31.log car_<ts>_output.log
```

It prints every transition with its settle time and ends with `PASS` or a `PROBLEMS` list (crash
reboots, panics, unexplained stack recycles, strikes, unrequested HFP drops, slow transitions).
Ignition restarts show as `restarted (reset=poweron)` and are not problems. Attach the report and
both logs to the PR.
