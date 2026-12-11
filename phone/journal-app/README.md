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
(a removed number's contact becomes "NN Unassigned"). 00 (journal) and 01 (its end) are fixed by
the bridge firmware; 02-99 are free. Defaults: 02 Quiet Mode, 03 Status Report, 04 Lantern (no task:
the old Tasker battery-level profiles), 06 Hotspot On, 07 Hotspot Off, 08 Cheapest Gas, 09 Navigate Home,
10 Navigate Nearest (dunkin), 11 Navigate Nearest (wawa), 12 Play Liked Music. A map saved before the journal moved from 04/05 to 00/01 is migrated
once: 01 moves to 04 (00 to 05) if free, else it is logged (`commands_migrate_dropped`) and kept
in the `commands_dropped` setting.

## "Plan" entries go to Neon Relay

An entry whose transcript starts with the word "plan" ("Plan x", "Plan, x", "Plan: x", "plan for x";
not "planet", "planning" or "plans") is not added to the Doc: the tag is stripped and the rest is
handed to Neon Relay (`com.neonrelay`) as an explicit ordered broadcast to its `PlanCaptureReceiver`
(action `com.neonrelay.action.CAPTURE_PLAN`, extras `payload`, `trigger`=plan, `raw`, `captured_at`,
`source`=journal, `idempotency_key`=`journal-<entry id>`). If Neon Relay is not installed, the
permission is missing or it does not accept the entry within 10 s, the entry goes to the Doc
marked "(Plan not sent to Neon Relay: why)" with the whole transcript. No sound either way.
Install Neon Relay first (it defines `com.neonrelay.permission.SUBMIT_PLAN`), then this app.
Tests for the tag rules: `./test.sh` (JVM only).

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
