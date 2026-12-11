package dev.larkbridge.journal;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

import java.io.File;

/**
 * adb test hooks (DUMP-protected): SIM --ei action N (as if the bridge sent it), STATUS, FLUSH,
 * TRANSCRIBE --es file NAME [--ei variant N] (a WAV in the app's journal folder). Output: logcat -s LBJournal.
 */
public final class ControlReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context ctx, Intent intent) {
        J.init(ctx);
        JournalService s = JournalService.instance;
        String a = String.valueOf(intent.getAction());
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
        } else if (a.endsWith(".TRANSCRIBE")) {
            String name = intent.getStringExtra("file");
            if (name == null || name.contains("/")) return;
            s.transcribeFile(new File(new File(ctx.getExternalFilesDir(null), "journal"), name),
                    intent.getIntExtra("variant", 0));
        }
    }
}
