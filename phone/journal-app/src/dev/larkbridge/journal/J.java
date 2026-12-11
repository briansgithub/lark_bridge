package dev.larkbridge.journal;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.security.SecureRandom;

/** Shared constants, settings and the JSON-lines log (logcat tag LBJournal, and files/journal.log). */
final class J {
    static final String TAG = "LBJournal";
    static final int ACTION_JOURNAL = 4;
    static final int ACTION_JOURNAL_END = 5;
    /** Actions other than the journal's go to Tasker as this broadcast, extra "action" (int). */
    static final String RELAY_ACTION = "dev.larkbridge.journal.ACTION";
    /** Mapped actions also run a Tasker task through Brian's "Car Cmd Remote" profile
     *  (Intent Received brian.carcmd.RUN -> Perform Task %task). */
    static final String TASKER_RUN = "brian.carcmd.RUN";
    /** Car voice tags 555-01NN -> Tasker task, optionally ":term" (sent as extra "term"; the
     *  "Navigate Nearest" task searches for it). Override with adb CONFIG --es tasks "6=Hotspot On;
     *  10=Navigate Nearest:dunkin". */
    static final String DEFAULT_TASKS = "6=Hotspot On;7=Hotspot Off;8=Cheapest Gas;9=Navigate Home;"
            + "10=Navigate Nearest:dunkin;11=Navigate Nearest:wawa;12=Play Liked Music";
    static final long MAX_SESSION_MS = 20L * 60L * 1000L; /* the bridge ends at 10 min */
    static final long LOG_MAX_BYTES = 512L * 1024L;
    static final long AUDIO_KEEP_MS = 30L * 24L * 60L * 60L * 1000L;

    private static File logFile;

    private J() {}

    static void init(Context ctx) {
        logFile = new File(ctx.getFilesDir(), "journal.log");
    }

    static SharedPreferences prefs(Context ctx) {
        return ctx.getSharedPreferences("journal", Context.MODE_PRIVATE);
    }

    /** The shared secret the Apps Script checks; generated once, shown in the app to copy. */
    static String token(Context ctx) {
        SharedPreferences p = prefs(ctx);
        String t = p.getString("token", "");
        if (t.isEmpty()) {
            byte[] b = new byte[18];
            new SecureRandom().nextBytes(b);
            StringBuilder s = new StringBuilder();
            for (byte x : b) s.append(String.format("%02x", x & 0xff));
            t = s.toString();
            p.edit().putString("token", t).apply();
        }
        return t;
    }

    /** The Tasker task for an action, or null. */
    static String task(Context ctx, int action) {
        for (String pair : prefs(ctx).getString("tasks", DEFAULT_TASKS).split(";")) {
            int eq = pair.indexOf('=');
            if (eq > 0 && pair.substring(0, eq).trim().equals(String.valueOf(action))) {
                String name = pair.substring(eq + 1).trim();
                return name.isEmpty() ? null : name;
            }
        }
        return null;
    }

    static String url(Context ctx) {
        return prefs(ctx).getString("url", "");
    }

    static synchronized void log(String event, Object... kv) {
        JSONObject o = new JSONObject();
        try {
            o.put("event", event);
            o.put("ts_ms", System.currentTimeMillis());
            for (int i = 0; i + 1 < kv.length; i += 2) {
                o.put(String.valueOf(kv[i]), kv[i + 1] == null ? JSONObject.NULL : kv[i + 1]);
            }
        } catch (JSONException e) {
            Log.w(TAG, "{\"event\":\"log_error\"}");
            return;
        }
        String line = o.toString();
        Log.i(TAG, line);
        if (logFile == null) return;
        try {
            if (logFile.length() > LOG_MAX_BYTES) {
                File old = new File(logFile.getPath() + ".1");
                //noinspection ResultOfMethodCallIgnored
                old.delete();
                //noinspection ResultOfMethodCallIgnored
                logFile.renameTo(old);
            }
            try (FileWriter w = new FileWriter(logFile, true)) {
                w.write(line);
                w.write('\n');
            }
        } catch (IOException ignored) {
            // logcat has it
        }
    }
}
