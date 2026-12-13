# LarkBridge Journal (phone companion)

Voice journal for the car: press the CR-V's Voice button, say the tag for (732) 555-0100 ("Journal"),
wait for the beep, speak, then hang up with the wheel button. The entry is transcribed on the
phone and appended to a Google Doc as `YYYY-MM-DD HH:MM — <text>`.

How it works (see `docs/plan-voice-journal.md` and the firmware's `JOURNAL` logs):

1. The 32UE answers the car's dial, shows the car a call (dialing, alerting, active) and keeps the
   car's SCO open, so the car mic streams to the bridge.
2. The S31 brings up the phone's HFP and sends `AT+XAPL=LB-ACTION-0000` (no battery level for
   the journal's start or end). Android delivers it to this
   app as a vendor-specific headset event.
3. The app places a self-managed Telecom call. Android opens SCO to the bridge, and the app records
   the uplink (Lark mic if on, else the car mic) to `files/journal/<id>.wav` (16 kHz WAV). The S31
   beeps "speak now" when the link is up and hides the app's call from the car.
4. The car's hang-up ends the session. The S31 closes the audio link (the phone answers no AT
   while it is open) and sends `LB-ACTION-0001`. The app ends its call, transcribes the WAV with
   Android's speech recognizer (fed in real time: faster feeds fail or garble), queues the entry
   and posts it to the Apps Script web app when online.

Other actions (voice tags 555-01NN) are relayed as the broadcast `dev.larkbridge.journal.ACTION`
(int extra `action`). Numbers 00-99 are configured in the app (main screen, "Car voice commands"):
each has a name (the contact "NN Name"), an optional Tasker task and an optional term, run through
the "Car Cmd Remote" profile (`brian.carcmd.RUN`, string extras `task` and `term`). "Sync contacts"
creates or renames the (area) 555-01NN contacts in the phone's Google account; it never deletes
(a removed number's contact becomes "NN Unassigned"). 00 (journal), 01 (its end), 02 (Plan: recorded
like the journal, sent to Neon Relay instead of the Doc) and 13 (Gemini: the bridge starts the phone's
assistant) are fixed by the bridge firmware; the other numbers 03-99 are free. Defaults: 03 Status Report, 04 Lantern (no task: the old Tasker battery-level profiles),
05 Quiet Mode, 06 Hotspot On, 07 Hotspot Off, 08 Cheapest Gas, 09 Navigate Home,
10 Navigate Nearest (dunkin), 11 Navigate Nearest (wawa), 12 Play Liked Music. A map saved before the journal moved from 04/05 to 00/01 is migrated
once: 01 moves to 04 (00 to 05) if free, else it is logged (`commands_migrate_dropped`) and kept
in the `commands_dropped` setting. A map saved before 02 became the Plan tag moves its 02 to 05 the same way. A map saved before 13 became the Gemini tag moves its 13 to the
first free number after it (an entry already named "Gemini" with no task is replaced by the built-in).

## "Plan" entries go to Neon Relay

An entry whose transcript starts with the word "plan" ("Plan x", "Plan, x", "Plan: x", "plan for x";
not "planet", "planning" or "plans") is not added to the Doc: the tag is stripped and the rest is
handed to Neon Relay (`com.neonrelay`) as an explicit ordered broadcast to its `PlanCaptureReceiver`
(action `com.neonrelay.action.CAPTURE_PLAN`, extras `payload`, `trigger`=plan, `raw`, `captured_at`,
`source`=journal, `idempotency_key`=`journal-<entry id>`). If Neon Relay is not installed, the
permission is missing or it does not accept the entry within 10 s, the entry goes to the Doc
marked "(Plan not sent to Neon Relay: why)" with the whole transcript. No sound either way.
Install Neon Relay first (it defines `com.neonrelay.permission.SUBMIT_PLAN`), then this app.
Tests for the tag rules: `./test.sh` (JVM only). This applies to Quick Journal (phone mic) entries too.

## Quick Journal (phone mic, away from the car)

A second launcher entry, **Quick Journal**, records a journal entry with the phone's own microphone
(no call, no Bluetooth). The entry is transcribed, queued and uploaded exactly like a car entry; its
queue record just carries an extra `"source": "phone"` field, and the Apps Script ignores it.

Quick Settings tile (most reliable): swipe down twice, tap the pencil (Edit), drag **Quick Journal**
into the active tiles. One tap starts a phone-mic entry, a second tap stops and saves it; the tile
reads "Recording" while it records. From the lock screen, starting asks for an unlock (Android
requires it before an app opens the mic); stopping does not. Quick Journal always records with the
phone's own mic, not the Lark.

Quick Tap setup (Pixel): Settings > System > Gestures > Quick Tap > turn on "Use Quick Tap", choose
**Open app**, tap the gear, pick **Quick Journal** (not "LarkBridge Journal"). Then double-tap the back
of the phone. A short click and beep means it is recording. Voice assistants can also "open Quick Journal".

Open the main app once first so it holds the microphone, notification and Bluetooth permissions. If one
is missing, Quick Journal toasts and opens the main app to ask.

Stopping (any of these saves the entry):

- Silence: about 4.5 s of quiet after you have started speaking. (If nothing is heard for 15 s, the
  session is dropped and nothing is saved.)
- The **Stop** button in the "Recording a journal entry (phone mic)" notification.
- Double-tap again (launching Quick Journal while a phone session is recording stops and saves it).
- Length cap of 10 minutes.

A double click and a double beep confirm the stop. The beep follows the notification volume; with the
phone on silent only the haptic plays.

Quick Journal does nothing (a toast and a heavy haptic) while the car is in use: a car journal is
recording, or the Bluetooth bridge (a device named `LarkBridge...`) is connected to the phone.

To try it without Quick Tap: `adb shell am start -n dev.larkbridge.journal/.QuickJournalActivity`
(run it again to stop). Logs: `adb logcat -s LBJournal` (`phone_session_*`, `quick_journal_*`).

## Build and install

    ./build.sh                       # WSL; build/larkbridge-journal-debug.apk
    adb install -r -g build/larkbridge-journal-debug.apk

Open the app once: it asks for the microphone, Bluetooth and notification permissions and starts
its foreground service (the service must be started from the app to get microphone access).

## Google Doc setup

1. script.google.com: New project, paste `apps-script/Code.gs`.
2. Project Settings, Script Properties: `TOKEN` = the token from the app's **Copy** button.
   Optional Script Properties:
   - `ORDER`: `newest` (default, newest entries at top) or `oldest` (chronological)
   - `TIME_FORMAT`: `12h` (default) or `24h`
   - `GEMINI_API_KEY`: Google AI Studio key for optional cleanup, short titles, and extracted `☐` action items (gracefully falls back to raw transcript on error)
   - `GEMINI_MODEL`: default `gemini-2.5-flash`; `KEEP_RAW=true` tucks the raw transcript underneath
3. Deploy, New deployment (or Manage deployments → Edit → New version), Web app: execute as Me, access Anyone. Copy the `/exec` URL.
4. Paste the URL in the app and tap Save. Queued entries are sent at once.

Entries are grouped under `Heading 1` months and `Heading 2` days (populating Google Docs' outline), with bold colored timestamps, duration tags, spoken `"new paragraph"` breaks, `"todo / reminder / note to self"` highlighting, and italic red callouts for failed transcriptions. To convert older plain `YYYY-MM-DD HH:MM — text` lines once, run `reformatLegacyEntries()` from the Apps Script editor.

The first entry creates the Doc "LarkBridge Journal" in your Drive. Retries never duplicate a line.
Keep the token and URL private (they allow appending to the Doc).

## adb test hooks (DUMP permission)

    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.SIM --ei action 4
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.STATUS
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.FLUSH
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.CONFIG --es url URL --es token HEX
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.CONFIG --es tasks "13=Navigate Nearest:costco"
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.SYNC_CONTACTS
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.TRANSCRIBE --es file X.wav
    am broadcast -n dev.larkbridge.journal/.ControlReceiver -a dev.larkbridge.journal.ROUTE --es text "Plan, fix x" [--ez doc_dry_run true]

Recordings are deleted once transcribed (kept only when transcription fails); `CONFIG --ez keep_audio true` keeps them (pruned after 30 days).

Logs: `adb logcat -s LBJournal` (JSON lines; also `files/journal.log`).
