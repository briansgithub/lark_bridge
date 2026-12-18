package dev.larkbridge.journal;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.bluetooth.BluetoothDevice;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.graphics.drawable.Icon;
import android.net.ConnectivityManager;
import android.net.Network;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Runs in the foreground (started from the app's screen, so it keeps microphone access) and
 * listens for the bridge's AT+XAPL=LB-ACTION-00NN. Action 0 starts a journal session, 1 ends it;
 * the others go to Tasker. All session state is on the main thread.
 */
public final class JournalService extends Service {
    static final String VENDOR_EVENT = "android.bluetooth.headset.action.VENDOR_SPECIFIC_HEADSET_EVENT";
    static final String APPLE_CATEGORY = "android.bluetooth.headset.intent.category.companyid.76";
    static final String EXTRA_CMD = "android.bluetooth.headset.extra.VENDOR_SPECIFIC_HEADSET_EVENT_CMD";
    static final String EXTRA_ARGS = "android.bluetooth.headset.extra.VENDOR_SPECIFIC_HEADSET_EVENT_ARGS";
    private static final Pattern ACTION_TEXT = Pattern.compile("LB-ACTION-(\\d{4})");
    private static final String CHANNEL = "journal";
    private static final String CHANNEL_RECORDING = "journal-recording";
    private static final String CHANNEL_NOTES = "journal-notes";
    private static final int NOTE_ID = 1;
    /** Separate ID from NOTE_ID: if the user mutes the idle "journal" channel, Android drops
     *  updates switching NOTE_ID from "journal-recording" back to "journal" and leaves the stale
     *  recording notification stuck forever. Swapping FGS IDs lets us cancel the old ID cleanly. */
    private static final int NOTE_RECORDING_ID = 4;
    private static final int NOTE_MIC_ID = 3;
    private static final long RETRY_MS = 15L * 60L * 1000L;
    /** Intent actions for stopping/toggling sessions (in-app only: this service is not exported). */
    static final String ACTION_PHONE_TOGGLE = "dev.larkbridge.journal.PHONE_TOGGLE";
    static final String ACTION_PHONE_STOP = "dev.larkbridge.journal.PHONE_STOP";
    static final String ACTION_CAR_STOP = "dev.larkbridge.journal.CAR_STOP";
    private static final long PHONE_MAX_MS = 10L * 60L * 1000L;
    private static final long PHONE_SILENCE_MS = 4500L;
    private static final long PHONE_NO_SPEECH_MS = 15000L;
    private static final long PHONE_START_DELAY_MS = 350L; /* the start cue must not be recorded */
    /** A stop this soon after a start is a double tap, not "save": ignored (the session goes on). */
    static final long PHONE_MIN_STOP_MS = 2000L;
    /** Phone clips shorter than this are deleted, never transcribed (an accidental start and stop). */
    static final double PHONE_MIN_CLIP_S = 2.0;

    static volatile JournalService instance;
    private static final CopyOnWriteArrayList<Runnable> stateListeners = new CopyOnWriteArrayList<>();

    static void addStateListener(Runnable r) {
        if (r != null) stateListeners.addIfAbsent(r);
    }

    static void removeStateListener(Runnable r) {
        if (r != null) stateListeners.remove(r);
    }

    private static void notifyUi() {
        for (Runnable r : stateListeners) r.run();
    }

    private Handler main;
    private Uploader uploader;
    private PowerManager.WakeLock wake;
    private ConnectivityManager.NetworkCallback network;
    private final Runnable retry = new Runnable() {
        @Override public void run() {
            uploader.flush();
            main.postDelayed(this, RETRY_MS);
        }
    };

    /* The session (main thread). */
    private String sessionId;
    private long sessionStart;
    private File sessionWav;
    private JournalConnection connection;
    private WavRecorder recorder;
    private String endWhy;
    private final Runnable maxLength = () -> endSession("time limit on the phone");
    private int transcribing;
    private String lastResult = "none yet";

    /* The phone-mic session (main thread): separate from the car session above. */
    private String phoneId;
    private long phoneStart;
    private File phoneWav;
    private PhoneRecorder phoneRecorder;
    private PowerManager.WakeLock phoneWake;
    private final Runnable phoneBegin = this::beginPhoneRecording;

    private final BroadcastReceiver vendor = new BroadcastReceiver() {
        @Override
        public void onReceive(Context ctx, Intent intent) {
            String cmd = intent.getStringExtra(EXTRA_CMD);
            Object[] args = intent.getSerializableExtra(EXTRA_ARGS, Object[].class);
            BluetoothDevice device = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice.class);
            String name = null;
            try {
                name = device == null ? null : device.getName();
            } catch (SecurityException ignored) {
                // no BLUETOOTH_CONNECT: name unknown
            }
            if (!"+XAPL".equals(cmd) || args == null || args.length == 0) return;
            Matcher m = ACTION_TEXT.matcher(String.valueOf(args[0]));
            if (!m.matches()) return;
            int action = Integer.parseInt(m.group(1));
            if (name != null && !name.startsWith("LarkBridge")) {
                J.log("action_ignored", "action", action, "device", name);
                return;
            }
            onAction(action, "bridge");
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        J.init(this);
        instance = this;
        main = new Handler(Looper.getMainLooper());
        channels();
        String fgs = startInForeground();
        fgsMode = fgs;
        if (!hasMicrophone()) {
            if (Settings.canDrawOverlays(this)) {
                try {
                    startActivity(new Intent(this, MicUnlockActivity.class)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
                    J.log("mic_unlock_launch");
                } catch (RuntimeException e) {
                    J.log("mic_unlock_failed", "error", e.toString());
                }
                main.postDelayed(() -> {
                    if (!hasMicrophone()) {
                        postMicAlert("LarkBridge Journal needs one tap",
                                "Restarted in background — tap Enable mic so car recordings aren't silent.");
                        updateNote();
                    }
                }, 2000L);
            } else {
                postMicAlert("LarkBridge Journal needs one tap",
                        "Restarted in background — tap Enable mic so car recordings aren't silent.");
            }
        }
        uploader = new Uploader(this, (entry, doc) -> main.post(() -> {
            lastResult = "saved " + entry.optString("ts");
            if (!doc.isEmpty()) J.prefs(this).edit().putString("doc", doc).apply();
            updateNote();
        }));
        IntentFilter f = new IntentFilter(VENDOR_EVENT);
        f.addCategory(APPLE_CATEGORY);
        registerReceiver(vendor, f, Context.RECEIVER_EXPORTED);
        JournalConnectionService.register(this);
        network = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network n) { uploader.flush(); }
        };
        getSystemService(ConnectivityManager.class).registerDefaultNetworkCallback(network);
        wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,
                "LarkBridgeJournal:session");
        phoneWake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,
                "LarkBridgeJournal:phone");
        main.postDelayed(retry, RETRY_MS);
        pruneAudio();
        J.log("service_start", "fgs", fgs, "pending", uploader.pending(),
                "configured", !J.url(this).isEmpty());
        uploader.flush();
        notifyUi();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && intent.hasExtra("sim_action")) {
            onAction(intent.getIntExtra("sim_action", -1), "adb");
        }
        if (intent != null && ACTION_PHONE_TOGGLE.equals(intent.getAction())) {
            if (phoneId != null) stopPhoneSession("second quick tap");
            else startPhoneSession();
        } else if (intent != null && ACTION_PHONE_STOP.equals(intent.getAction())) {
            if (phoneId != null) stopPhoneSession("stop button");
            else updateNote();
        } else if (intent != null && ACTION_CAR_STOP.equals(intent.getAction())) {
            if (sessionId != null) onAction(J.ACTION_JOURNAL_END, "notification");
            else updateNote();
        }
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        if (phoneRecorder != null) phoneRecorder.finish("app stopped"); /* the WAV is kept, not queued */
        if (phoneWake.isHeld()) phoneWake.release();
        endSession("app stopped");
        getSystemService(NotificationManager.class).cancel(NOTE_RECORDING_ID);
        unregisterReceiver(vendor);
        getSystemService(ConnectivityManager.class).unregisterNetworkCallback(network);
        main.removeCallbacksAndMessages(null);
        uploader.shutdown();
        instance = null;
        J.log("service_stop");
        notifyUi();
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    // ---------------------------------------------------------------- actions

    void onAction(int action, String from) {
        main.post(() -> {
            J.log("action", "action", action, "from", from);
            if (action == J.ACTION_JOURNAL || action == J.ACTION_PLAN) {
                startSession(action == J.ACTION_PLAN);
            } else if (action == J.ACTION_JOURNAL_END) {
                endSession("bridge".equals(from) ? "the car hung up" : "stopped on the phone (" + from + ")");
            } else if (action == J.ACTION_ASSIST) {
                // The bridge starts the phone's assistant itself (AT+BVRA=1): nothing to run here.
            } else if (action >= 0) {
                Intent relay = new Intent(J.RELAY_ACTION);
                relay.putExtra("action", action);
                sendBroadcast(relay);
                CommandMap.Cmd cmd = CommandMap.get(this, action);
                String task = cmd == null || cmd.task.isEmpty() ? null : cmd.task;
                if (task != null) {
                    Intent run = new Intent(J.TASKER_RUN).putExtra("task", task);
                    if (!cmd.term.isEmpty()) run.putExtra("term", cmd.term);
                    sendBroadcast(run);
                }
                J.log("relay", "action", action, "task", task, "term", cmd == null ? null : cmd.term);
            }
        });
    }

    /** A car session: plan = the Plan tag (555-0102), whose entry goes to Neon Relay. */
    private void startSession(boolean plan) {
        if (phoneId != null) stopPhoneSession("the car started a journal");
        if (sessionId != null || pending != null) {
            J.log("session_already_on", "id", sessionId != null ? sessionId : pending[0]);
            return;
        }
        recorder = null;
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            note("Journal not recorded", "Microphone permission is off. Open LarkBridge Journal.");
            J.log("session_refused", "why", "no RECORD_AUDIO");
            return;
        }
        sessionStart = System.currentTimeMillis();
        sessionPlan = plan;
        sessionId = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date(sessionStart));
        File dir = new File(getExternalFilesDir(null), "journal");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        sessionWav = new File(dir, sessionId + ".wav");
        endWhy = null;
        wake.acquire(J.MAX_SESSION_MS + 60000L);
        main.postDelayed(maxLength, J.MAX_SESSION_MS);
        J.log("session_start", "id", sessionId, "plan", plan);
        QuickJournalTile.refresh(this);
        updateNote();
        try {
            if (!JournalConnectionService.place(this)) {
                endSession("the phone refused the journal call");
            }
        } catch (RuntimeException e) {
            endSession("journal call: " + e);
        }
    }

    // ---------------------------------------------------------------- phone-mic session

    /** Quick Journal (the phone's own microphone; no call, no SCO). Never starts over a car session. */
    private void startPhoneSession() {
        if (sessionId != null || pending != null) {
            J.log("phone_session_refused", "why", "car session");
            Cues.refused(this);
            return;
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            note("Journal not recorded", "Microphone permission is off. Open LarkBridge Journal.");
            J.log("phone_session_refused", "why", "no RECORD_AUDIO");
            return;
        }
        phoneStart = System.currentTimeMillis();
        phoneId = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date(phoneStart));
        QuickJournalTile.refresh(this);
        File dir = new File(getExternalFilesDir(null), "journal");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        phoneWav = new File(dir, "phone-" + phoneId + ".wav");
        /* Re-assert the microphone foreground type now, while Quick Journal's activity is visible:
         * Android 14 only lets a visible app (or a service started from one) hold the microphone. */
        String fgs = startInForeground();
        fgsMode = fgs;
        if (!hasMicrophone()) {
            if (Settings.canDrawOverlays(this)) {
                try {
                    startActivity(new Intent(this, MicUnlockActivity.class)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
                    J.log("mic_unlock_launch");
                } catch (RuntimeException e) {
                    J.log("mic_unlock_failed", "error", e.toString());
                }
                main.postDelayed(() -> {
                    if (!hasMicrophone()) {
                        postMicAlert("LarkBridge Journal needs one tap",
                                "Restarted in background — tap Enable mic so car recordings aren't silent.");
                        updateNote();
                    }
                }, 2000L);
            } else {
                postMicAlert("LarkBridge Journal needs one tap",
                        "Restarted in background — tap Enable mic so car recordings aren't silent.");
            }
        }
        if (!fgs.startsWith("microphone")) {
            phoneId = null;
            QuickJournalTile.refresh(this);
            note("Journal not recorded", "Android refused microphone access. Open LarkBridge Journal and try again.");
            J.log("phone_session_refused", "why", "fgs " + fgs);
            updateNote();
            return;
        }
        phoneWake.acquire(PHONE_MAX_MS + 60000L);
        J.log("phone_session_start", "id", phoneId);
        updateNote();
        Cues.start(this);
        main.postDelayed(phoneBegin, PHONE_START_DELAY_MS);
    }

    private void beginPhoneRecording() {
        if (phoneId == null) return;
        phoneRecorder = new PhoneRecorder(this, phoneWav, PHONE_SILENCE_MS, PHONE_NO_SPEECH_MS, PHONE_MAX_MS,
                (r, why, error) -> main.post(() -> onPhoneEnded(r, why, error)));
        phoneRecorder.start();
        notifyUi();
    }

    private void stopPhoneSession(String why) {
        if (phoneId == null) return;
        if (isUserStop(why) && phoneStopTooSoon()) {
            J.log("phone_stop_ignored", "id", phoneId, "why", why, "ms", System.currentTimeMillis() - phoneStart);
            return;
        }
        J.log("phone_session_stop", "id", phoneId, "why", why);
        if (phoneRecorder != null) {
            phoneRecorder.finish(why); /* -> onPhoneEnded */
            return;
        }
        main.removeCallbacks(phoneBegin); /* stopped before the recorder started */
        phoneId = null;
        QuickJournalTile.refresh(this);
        if (phoneWake.isHeld()) phoneWake.release();
        Cues.stop(this);
        updateNote();
    }

    /** Stops that come from a person's tap (not the car, silence or the time limit). */
    static boolean isUserStop(String why) {
        return "stop button".equals(why) || "second quick tap".equals(why) || "notification".equals(why);
    }

    private void onPhoneEnded(PhoneRecorder r, String why, String error) {
        if (r != phoneRecorder) return;
        final String id = phoneId;
        final long start = phoneStart;
        phoneRecorder = null;
        phoneId = null;
        QuickJournalTile.refresh(this);
        if (phoneWake.isHeld()) phoneWake.release();
        Cues.stop(this);
        double seconds = r.seconds();
        if (error != null) note("Journal recording problem", error);
        if (seconds < PHONE_MIN_CLIP_S || r.rms() <= 0 || PhoneRecorder.NO_SPEECH.equals(why)) {
            J.log("phone_session_discarded", "id", id, "why", why, "seconds", seconds, "error", error);
            //noinspection ResultOfMethodCallIgnored
            r.file.delete();
            lastResult = PhoneRecorder.NO_SPEECH.equals(why) ? "phone: nothing heard" : "phone: not recorded";
            updateNote();
            return;
        }
        String ended = PhoneRecorder.SILENCE.equals(why) ? "silence on the phone"
                : PhoneRecorder.TIME_LIMIT.equals(why) ? "time limit on the phone" : why + " on the phone";
        queueEntry(id, start, ended, r.file, seconds, r.rms(), error, "phone", false);
    }

    /** From the ConnectionService (main thread). */
    void onConnection(JournalConnection c) {
        if (sessionId == null) {
            J.log("call_without_session");
            c.endLocal();
            return;
        }
        connection = c;
        recorderDone = false;
        recorderError = null;
        recorder = new WavRecorder(this, sessionWav, (r, error) -> main.post(() -> onRecorderEnded(r, error)));
        recorder.start();
        J.log("call_up", "id", sessionId);
        notifyUi();
    }

    /** The call ended without us (Telecom, a Bluetooth hang-up, or it never started). */
    void onConnectionGone(JournalConnection c, String why) {
        main.post(() -> {
            if (c != null && c != connection) return;
            connection = null;
            endSession(why);
        });
    }

    private void onRecorderEnded(WavRecorder r, String error) {
        if (r != recorder) return;
        recorderDone = true;
        recorderError = error;
        if (sessionId != null) {
            /* The recording stopped by itself: the session is over. */
            endSession(error != null ? error : "recorder stopped");
            return;
        }
        finishRecording(r, error);
    }

    private boolean recorderDone;
    private String recorderError;
    private String[] pending;
    private boolean sessionPlan;

    private void endSession(String why) {
        if (sessionId == null) return;
        J.log("session_end", "id", sessionId, "why", why);
        endWhy = why;
        main.removeCallbacks(maxLength);
        if (connection != null) {
            connection.endLocal();
            connection = null;
        }
        pending = new String[] {sessionId, String.valueOf(sessionStart), sessionPlan ? "plan" : ""};
        sessionId = null;
        WavRecorder r = recorder;
        if (r == null) {
            String noRec = (endWhy != null && endWhy.contains("microphone blocked"))
                    ? endWhy
                    : "no recording (the journal call never came up)";
            finishRecording(null, noRec);
        } else if (recorderDone) {
            finishRecording(r, recorderError);
        } else {
            r.finish(); /* onRecorderEnded -> finishRecording */
        }
        if (wake.isHeld()) wake.release();
        QuickJournalTile.refresh(this);
        updateNote();
    }

    /** Recording done: transcribe, then queue the entry. */
    private void finishRecording(WavRecorder r, String recorderError) {
        String[] p = pending;
        pending = null;
        recorder = null;
        if (p == null) return;
        final String id = p[0];
        final long start = Long.parseLong(p[1]);
        final String why = endWhy;
        final double seconds = r == null ? 0 : r.seconds();
        if (r == null || seconds < 0.5) {
            J.log("session_no_audio", "id", id, "error", recorderError);
            note("Journal not recorded", recorderError != null ? recorderError : "no audio");
            lastResult = "not recorded: " + (recorderError != null ? recorderError : "no audio");
            updateNote();
            return;
        }
        queueEntry(id, start, why, r.file, seconds, r.rms(), recorderError, null, "plan".equals(p[2]));
    }

    /** Transcribes a finished WAV and queues the entry. source: null for the car, "phone" for the phone mic.
     *  plan: from the car's Plan tag (the entry carries "tag": "plan"). */
    private void queueEntry(final String id, final long start, final String why, final File wav,
            final double seconds, final double rms, final String recorderError, final String source,
            final boolean plan) {
        transcribing++;
        updateNote();
        Transcriber.run(this, main, wav, seconds, (text, engine, error) -> {
            transcribing--;
            String body;
            /* The audio is kept only when the transcription failed (it is then the only copy of
             * the note), or with adb CONFIG --ez keep_audio true. */
            boolean keep = text == null || J.prefs(this).getBoolean("keep_audio", false);
            if (text != null && text.trim().isEmpty()) {
                /* Transcribed, but no words: nothing worth keeping, so no Doc entry or plan. */
                J.log("entry_dropped", "id", id, "why", "no words heard", "seconds", Math.round(seconds),
                        "engine", engine, "rms", Math.round(rms), "plan", plan, "source", source);
                if (!keep) J.log("audio_deleted", "file", wav.getName(), "ok", wav.delete());
                lastResult = "nothing heard " + new SimpleDateFormat("HH:mm", Locale.US).format(new Date(start));
                updateNote();
                return;
            }
            if (text != null) {
                body = text.trim();
            } else {
                body = "(not transcribed: " + error + "; audio kept as " + wav.getName() + ")";
            }
            JSONObject entry = new JSONObject();
            try {
                entry.put("id", id);
                entry.put("ts", new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US).format(new Date(start)));
                entry.put("text", body);
                entry.put("seconds", Math.round(seconds));
                entry.put("engine", engine);
                entry.put("ended", why);
                if (recorderError != null) entry.put("recorder_error", recorderError);
                if (source != null) entry.put("source", source);
                if (plan) entry.put("tag", "plan");
                entry.put("words", text != null && !text.trim().isEmpty());
            } catch (JSONException e) {
                throw new IllegalStateException(e);
            }
            J.log("entry", "id", id, "seconds", Math.round(seconds), "chars", body.length(),
                    "engine", engine, "rms", Math.round(rms), "plan", plan);
            if (!keep) {
                J.log("audio_deleted", "file", wav.getName(), "ok", wav.delete());
            }
            route(entry, start, false);
        });
    }

    /**
     * Where a finished entry goes: "Plan ..." entries (PlanTag) and entries from the car's Plan tag
     * ("tag": "plan", 555-0102) are handed to Neon Relay without a spoken "plan"; everything else, and any plan Neon Relay does not accept, goes to the Doc (a failed
     * hand-off is marked in the entry and its text, so no transcript is lost). Silent either way.
     * docDryRun (adb ROUTE hook only): log the Doc decision without queueing the upload.
     */
    void route(JSONObject entry, long capturedAtMs, boolean docDryRun) {
        final String id = entry.optString("id");
        final String text = entry.optString("text");
        final boolean planTag = "plan".equals(entry.optString("tag"));
        final String payload = PlanTag.payload(text, planTag && entry.optBoolean("words", true));
        if (payload == null || payload.isEmpty()) {
            toDoc(entry, payload != null ? "doc_bare_plan_tag" : planTag ? "doc_plan_tag_no_words" : "doc",
                    docDryRun);
            return;
        }
        PlanHandoff.send(this, main, id, text, payload, capturedAtMs, (accepted, why) -> {
            if (accepted) {
                J.log("route", "id", id, "to", "neon_relay", "key", PlanHandoff.idempotencyKey(id),
                        "chars", payload.length());
                lastResult = "plan sent to Neon Relay " + entry.optString("ts");
                updateNote();
                return;
            }
            try {
                entry.put("route", "plan_fallback");
                entry.put("plan_fallback", why);
                entry.put("text", PlanTag.fallbackText(why, text));
            } catch (JSONException e) {
                throw new IllegalStateException(e);
            }
            J.log("plan_handoff_failed", "id", id, "why", why);
            toDoc(entry, "doc_plan_fallback", docDryRun);
        });
    }

    private void toDoc(JSONObject entry, String why, boolean dryRun) {
        J.log("route", "id", entry.optString("id"), "to", "doc", "why", why, "dry_run", dryRun);
        if (dryRun) return;
        lastResult = "queued " + entry.optString("ts");
        updateNote();
        uploader.enqueue(entry);
    }

    /** adb test hook: transcribe an existing WAV and log the text (no upload). */
    void transcribeFile(File wav, int variant) {
        main.post(() -> Transcriber.run(this, main, wav, wav.length() / 32000.0, variant,
                (text, engine, error) -> J.log("transcribe_test", "file", wav.getName(), "engine", engine,
                        "text", text, "error", error)));
    }

    void flush() { uploader.flush(); }

    /** Ends and saves whichever recording is active (car session or phone-mic Quick Journal). */
    void stopRecording(String from) {
        main.post(() -> {
            if (sessionId != null) {
                onAction(J.ACTION_JOURNAL_END, from);
            } else if (phoneId != null) {
                stopPhoneSession(from);
            }
        });
    }

    RecordingKind recordingKind() {
        return RecordingKind.fromState(sessionId != null, sessionPlan, phoneId != null);
    }

    boolean isRecording() { return sessionId != null || phoneId != null; }

    boolean isPhoneRecording() { return phoneId != null; }

    /** True in the first PHONE_MIN_STOP_MS of a phone session, when a tap on stop is ignored. */
    boolean phoneStopTooSoon() {
        return phoneId != null && System.currentTimeMillis() - phoneStart < PHONE_MIN_STOP_MS;
    }

    boolean isCarSessionActive() { return sessionId != null; }

    long recordingStartMs() {
        if (sessionId != null) return sessionStart;
        if (phoneId != null) return phoneStart;
        return 0L;
    }

    long recordingSeconds() {
        long start = recordingStartMs();
        if (start <= 0L) return 0L;
        return Math.max(0L, (System.currentTimeMillis() - start) / 1000L);
    }

    boolean isRecorderRouted() { return recorder != null && recorder.routed(); }

    boolean isPhoneRecorderActive() { return phoneRecorder != null; }

    boolean isPhoneSpeechDetected() { return phoneRecorder != null && phoneRecorder.spoke(); }

    int transcribingCount() { return transcribing; }

    int pendingUploads() { return uploader == null ? 0 : uploader.pending(); }

    String lastResultText() { return lastResult; }

    String status() {
        return "session " + (sessionId != null ? sessionId + " (recording " + (recorder != null
                ? Math.round(recorder.seconds()) + " s" : "starting") + ")" : "idle")
                + "; phone " + (phoneId != null ? phoneId : "idle") + "; transcribing " + transcribing + "; waiting to upload " + uploader.pending()
                + "; fgs " + (hasMicrophone() ? "ok" : "no-mic")
                + "; last: " + lastResult + "; web app " + (J.url(this).isEmpty() ? "NOT SET" : "set");
    }

    // ---------------------------------------------------------------- notifications

    private void channels() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Journal service",
                NotificationManager.IMPORTANCE_LOW));
        NotificationChannel rec = new NotificationChannel(CHANNEL_RECORDING, "Active recording",
                NotificationManager.IMPORTANCE_DEFAULT);
        rec.setDescription("Shown while recording a journal or plan, with a Stop & save control");
        rec.setSound(null, null);
        rec.enableVibration(false);
        rec.setLockscreenVisibility(Notification.VISIBILITY_PUBLIC);
        nm.createNotificationChannel(rec);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL_NOTES, "Journal problems",
                NotificationManager.IMPORTANCE_DEFAULT));
    }

    private Notification ongoing() {
        RecordingKind kind = recordingKind();
        boolean active = kind.isRecording();
        Intent openIntent = new Intent(this, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        if (active) openIntent.putExtra(MainActivity.EXTRA_TAB, "journal");
        PendingIntent open = PendingIntent.getActivity(this, 0, openIntent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        if (active) {
            Notification.Builder b = new Notification.Builder(this, CHANNEL_RECORDING)
                    .setSmallIcon(R.drawable.ic_mic)
                    .setContentTitle(kind.notificationTitle)
                    .setContentText(kind.notificationText)
                    .setContentIntent(open)
                    .setOngoing(true)
                    .setOnlyAlertOnce(true)
                    .setVisibility(Notification.VISIBILITY_PUBLIC)
                    .setCategory(Notification.CATEGORY_SERVICE)
                    .setWhen(recordingStartMs())
                    .setShowWhen(true)
                    .setUsesChronometer(true)
                    .setColor(getColor(R.color.rec_accent))
                    .setColorized(true)
                    .setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
            String stopAction = kind == RecordingKind.QUICK_JOURNAL ? ACTION_PHONE_STOP : ACTION_CAR_STOP;
            int reqCode = kind == RecordingKind.QUICK_JOURNAL ? 1 : 2;
            PendingIntent stop = PendingIntent.getService(this, reqCode,
                    new Intent(this, JournalService.class).setAction(stopAction),
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            b.addAction(new Notification.Action.Builder(
                    Icon.createWithResource(this, R.drawable.ic_stop), "Stop & save", stop)
                    .setAuthenticationRequired(false)
                    .build());
            return b.build();
        }
        if (!hasMicrophone()) {
            Intent micIntent = new Intent(this, MainActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_NEW_TASK)
                    .putExtra(MainActivity.EXTRA_ENABLE_MIC, true);
            PendingIntent enableMic = PendingIntent.getActivity(this, 3, micIntent,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            return new Notification.Builder(this, CHANNEL)
                    .setSmallIcon(R.drawable.ic_stat_journal)
                    .setContentTitle("LarkBridge Journal · Tap Enable mic")
                    .setContentText("Restarted in background — open once before car recording")
                    .setContentIntent(enableMic)
                    .addAction(new Notification.Action.Builder(
                            Icon.createWithResource(this, R.drawable.ic_mic), "Enable mic", enableMic).build())
                    .setOngoing(true)
                    .setShowWhen(false)
                    .build();
        }
        String text = transcribing > 0 ? "Transcribing" : "Waiting for the car's Journal tag";
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_stat_journal)
                .setContentTitle("LarkBridge Journal")
                .setContentText(text + " · " + lastResult)
                .setContentIntent(open)
                .setOngoing(true)
                .setShowWhen(false)
                .build();
    }

    /** The foreground types the service holds now (startInForeground's answer). */
    private String fgsMode = "none";
    private int fgsType;
    private int fgsNoteId;

    boolean hasMicrophone() {
        return fgsMode.startsWith("microphone");
    }

    /**
     * From MainActivity while it is visible. Started after a reboot (BootReceiver) the service may
     * hold only connectedDevice: Android refuses the microphone to a service started in the
     * background, and car journals then record silence. A visible app may claim it again.
     */
    void ensureMicrophone() {
        if (hasMicrophone()) {
            clearMicAlert();
            return;
        }
        String before = fgsMode;
        fgsMode = startInForeground();
        J.log("fgs_upgrade", "from", before, "to", fgsMode);
        if (hasMicrophone()) clearMicAlert();
        updateNote();
    }

    /**
     * Called from JournalConnectionService.onCreateOutgoingConnection() before c.setActive().
     * Attempts to upgrade the foreground service to microphone|phoneCall|connectedDevice while
     * Telecom holds a binding to our ConnectionService. Returns false if Android still refuses
     * microphone access so the caller can fail the car session loudly instead of recording silence.
     */
    boolean ensureMicrophoneForCarSession() {
        if (hasMicrophone()) return true;
        String before = fgsMode;
        fgsMode = startInForeground();
        J.log("fgs_car_upgrade", "from", before, "to", fgsMode);
        if (hasMicrophone()) {
            clearMicAlert();
            updateNote();
            return true;
        }
        postMicAlert("Car recording blocked",
                "Android blocked the mic after reboot/update. Tap Enable mic once, then try again.");
        updateNote();
        return false;
    }

    private void postMicAlert(String title, String text) {
        Intent micIntent = new Intent(this, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra(MainActivity.EXTRA_ENABLE_MIC, true);
        PendingIntent enableMic = PendingIntent.getActivity(this, 4, micIntent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(this, CHANNEL_NOTES)
                .setSmallIcon(android.R.drawable.stat_notify_error)
                .setContentTitle(title)
                .setContentText(text)
                .setContentIntent(enableMic)
                .addAction(new Notification.Action.Builder(
                        Icon.createWithResource(this, R.drawable.ic_mic), "Enable mic", enableMic).build())
                .setAutoCancel(true)
                .build();
        getSystemService(NotificationManager.class).notify(NOTE_MIC_ID, n);
    }

    private void clearMicAlert() {
        getSystemService(NotificationManager.class).cancel(NOTE_MIC_ID);
    }

    private int currentNoteId() {
        return recordingKind().isRecording() ? NOTE_RECORDING_ID : NOTE_ID;
    }

    private String startInForeground() {
        int all = ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE | ServiceInfo.FOREGROUND_SERVICE_TYPE_PHONE_CALL
                | ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
        int activeId = currentNoteId();
        int staleId = activeId == NOTE_RECORDING_ID ? NOTE_ID : NOTE_RECORDING_ID;
        NotificationManager nm = getSystemService(NotificationManager.class);
        String prev = fgsMode;
        try {
            fgsMode = "microphone|phoneCall|connectedDevice";
            startForeground(activeId, ongoing(), all);
            fgsType = all;
            fgsNoteId = activeId;
            nm.cancel(staleId);
            return fgsMode;
        } catch (RuntimeException e) {
            fgsMode = prev;
            J.log("fgs_full_refused", "error", e.toString());
        }
        try {
            int cd = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
            fgsMode = "connectedDevice only (open the app to allow recording)";
            startForeground(activeId, ongoing(), cd);
            fgsType = cd;
            fgsNoteId = activeId;
            nm.cancel(staleId);
            return fgsMode;
        } catch (RuntimeException e) {
            fgsMode = "none";
            fgsType = 0;
            fgsNoteId = 0;
            J.log("fgs_refused", "error", e.toString());
            return "none";
        }
    }

    private void updateNote() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        int activeId = currentNoteId();
        int staleId = activeId == NOTE_RECORDING_ID ? NOTE_ID : NOTE_RECORDING_ID;
        Notification n = ongoing();
        if (fgsType != 0 && activeId != fgsNoteId) {
            try {
                startForeground(activeId, n, fgsType);
                fgsNoteId = activeId;
            } catch (RuntimeException e) {
                J.log("fgs_swap_failed", "from", fgsNoteId, "to", activeId, "error", e.toString());
                nm.notify(activeId, n);
            }
        } else {
            nm.notify(activeId, n);
        }
        nm.cancel(staleId);
        notifyUi();
    }

    private void note(String title, String text) {
        Notification n = new Notification.Builder(this, CHANNEL_NOTES)
                .setSmallIcon(android.R.drawable.stat_notify_error)
                .setContentTitle(title)
                .setContentText(text)
                .setAutoCancel(true)
                .build();
        getSystemService(NotificationManager.class).notify(2, n);
    }

    private void pruneAudio() {
        File dir = new File(getExternalFilesDir(null), "journal");
        dir.mkdirs(); /* made by the app, so files adb pushes there stay readable to it */
        File[] files = dir.listFiles();
        if (files == null) return;
        long cutoff = System.currentTimeMillis() - J.AUDIO_KEEP_MS;
        for (File f : files) {
            if (f.lastModified() < cutoff) {
                //noinspection ResultOfMethodCallIgnored
                f.delete();
            }
        }
    }
}
