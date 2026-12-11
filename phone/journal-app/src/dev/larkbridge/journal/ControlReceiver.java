package dev.larkbridge.journal;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

import java.io.File;

/**
 * adb test hooks (DUMP-protected): SIM --ei action N (as if the bridge sent it), STATUS, FLUSH,
 * CONFIG --es url U --es token T, TRANSCRIBE --es file NAME [--ei variant N] (a WAV in the app's journal folder). Output: logcat -s LBJournal.
 */
public final class ControlReceiver extends BroadcastReceiver {
    /** CONFIG [--es url https://script.google.com/.../exec] [--es token HEX]: the Apps Script
     *  web app and its shared token, for a setup run without the phone's screen. Neither value
     *  is logged. Then sends any queued entries. */
    private static void config(Context ctx, JournalService s, String url, String token) {
        boolean urlOk = url != null && url.matches("https://script\\.google\\.com/macros/s/[A-Za-z0-9_-]+/exec");
        boolean tokenOk = token != null && token.matches("[0-9a-f]{32,64}");
        android.content.SharedPreferences.Editor e = J.prefs(ctx).edit();
        if (urlOk) e.putString("url", url);
        if (tokenOk) e.putString("token", token);
        e.apply();
        J.log("config", "url_set", urlOk, "url_given", url != null, "token_set", tokenOk,
                "token_given", token != null);
        if (urlOk) s.flush();
    }

    @Override
    public void onReceive(Context ctx, Intent intent) {
        J.init(ctx);
        JournalService s = JournalService.instance;
        String a = String.valueOf(intent.getAction());
        if (a.endsWith(".SYNC_CONTACTS")) { /* needs no service (e.g. right after an install) */
            final PendingResult pr = goAsync();
            new Thread(() -> {
                J.log("contacts_sync_result", "result", ContactsSync.run(ctx));
                pr.finish();
            }, "contacts-sync").start();
            return;
        }
        if (s == null) {
            J.log("control_no_service", "cmd", a);
            return;
        }
        if (a.endsWith(".SIM")) {
            s.onAction(intent.getIntExtra("action", -1), "adb");
        } else if (a.endsWith(".STATUS")) {
            J.log("status", "status", s.status());
        } else if (a.endsWith(".FLUSH")) {
            s.flush();
        } else if (a.endsWith(".CONFIG")) {
            config(ctx, s, intent.getStringExtra("url"), intent.getStringExtra("token"));
            if (intent.hasExtra("keep_audio")) {
                boolean keep = intent.getBooleanExtra("keep_audio", false);
                J.prefs(ctx).edit().putBoolean("keep_audio", keep).apply();
                J.log("config_keep_audio", "keep", keep);
            }
            String tasks = intent.getStringExtra("tasks");
            if (tasks != null) {
                CommandMap.putSpec(ctx, tasks);
                J.log("config_tasks", "tasks", tasks);
            }
        } else if (a.endsWith(".TRANSCRIBE")) {
            String name = intent.getStringExtra("file");
            if (name == null || name.contains("/")) return;
            s.transcribeFile(new File(new File(ctx.getExternalFilesDir(null), "journal"), name),
                    intent.getIntExtra("variant", 0));
        }
    }
}
