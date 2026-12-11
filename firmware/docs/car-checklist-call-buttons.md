# CR-V checklist: call-button probe

Parked, about 20 minutes. Goal: learn what the CR-V sends for each call button and screen,
and what it does when it is told about a call, before call commands are built. Nothing in
this probe reaches the phone: the 32UE plays a phone with one **fake** call. Real calls
still work as today (car speakers through the music link).

## Before you go

1. Flash the S31 release image (`release-e3f8d2a`) and the 32UE **probe** image from
   `lark_bridge-evidence\probe-<commit>\` (check `SHA256SUMS.txt`). The probe image reports
   `"image":"test"`.
2. Laptop: `py -3 lark_bridge-evidence\car-test\car_capture.py` running the whole time.
3. Pixel 9 Pro: Bluetooth on, LarkBridge connected. If it is not, type `hold` (below) so the
   32UE keeps the car anyway.

## How to log

Type into the car_capture window and press Enter:

- **Before every button press**, type what you are about to press (for example
  `steering pick-up, short`). Any text that is not a command word becomes a note.
- Command words drive the fake call: `in` (incoming call rings), `out` (phone-side
  outgoing call), `active` (call connects), `end` (call ends), `keep` / `drop` (let the
  car's call-audio link stay up / drop it; drop is the default), `sco` (open call audio
  now), `hold` / `unhold` (keep the car with no phone / stop).

Also note by hand anything the car **shows or plays**: phone screen, caller name or number
(the fake number is 555-0100), ringtone, whether music keeps playing or mutes.

## Steps

| # | Fake call | Do | Watch for |
|---|-----------|----|-----------|
| 1 | none, music playing | Steering **pick-up** short, then long | Phone menu? Voice? Redial? |
| 2 | none | Steering **hang-up** short, then long | Anything at all |
| 3 | none | **Talk** button short, then long | Honda voice or phone voice assistant |
| 4 | none | Screen: phone menu → **redial**; **keypad** dial 5550123; **contacts**; **recent calls** | What each shows; whether the dial reaches "dialing" |
| 5 | none | Skip up/down, source, volume on the wheel | Media keys (logged as `avrcp`) |
| 6 | type `in` | Watch 10 s, then steering **pick-up** | Ring screen, caller, ringtone, music mutes? Call screen after answer? |
| 7 | active (from 6) | Watch 10 s with music playing on the phone, then **hang-up** | Does the car mute the music while it thinks a call is up? |
| 8 | type `in` | Steering **hang-up** (reject) | Ring stops? |
| 9 | none | Keypad dial 5550123 on the screen; wait; type `active`; then **hang-up** | Dialing / call screens |
| 10 | type `out`, then `active` | Watch 10 s, type `end` | Call started on the phone side: what the car shows |
| 11 | type `keep`, `in`, pick-up, then `sco` | Listen 10 s; then hang-up; type `drop` | With call audio up: music muted? silence? any noise? |
| 12 | type `in` | Leave it ringing 40 s, then type `end` | Does the car give up, re-query, or time out |

Notes are most useful when they say what you saw and heard, for example
`6: ring screen shows 5550100, no ringtone, music kept playing`.

## After

```text
py -3 firmware\tools\car_buttons.py car_<ts>_output.log
```

It prints one group per note with the commands the car sent (`hfp ATA`, `hfp CHUP`,
`hfp ATD ...`, `hfp BLDN`, `hfp BVRA`, `avrcp key=...`) and the fake call's state changes,
then a count per command. Dialled numbers are logged as length and last two digits only.
Attach both logs and the printout to the PR. Flash the 32UE release image again afterwards.

## Questions this answers

- Which command each steering-wheel button and screen action sends, in each call state.
- Whether the CR-V mutes the music link while it thinks a call is up (step 7), and with call
  audio open (step 11). If it mutes, car-side answer and hang-up need call audio moved onto
  the car's call link.
- Whether the talk button sends voice recognition (`hfp BVRA`) to the phone.
- Whether the car offers contacts or recent calls without a phonebook (it should show none).

## Optional second pass: real call forwarding (`call_fwd 1`)

Only after the probe pass above, with Brian driving the 9 Pro. Flash the S31 and 32UE
**call-forwarding test** images (PR #5, `firmware/docs/plan-call-forwarding-tests.md`), then
type on the 32UE console `call_fwd 1`. The car's buttons now reach the phone, and the car
shows the phone's real call. Call audio still stays on the phone in this build.

1. `fwd hangup`: in a real call (a cellular call, not Discord: Discord ignores hang-up from a
   car), press hang-up on the wheel. Expect the call to end on the phone.
2. `fwd answer`: have someone call; press answer on the wheel. Expect the phone to pick up.
3. `fwd dial`: dial only a number Brian approves (S31 console `call allow <number>` first; test
   images refuse every other number). Expect the phone to place the call and the car to show it.
4. `fwd talk`: press the talk button. Expect Assistant on the phone and the car's voice screen.

Each note should say what the phone did, for example `fwd hangup: phone ended the call in 1 s`.
Type `call_fwd 0` afterwards; the release image keeps forwarding off.
