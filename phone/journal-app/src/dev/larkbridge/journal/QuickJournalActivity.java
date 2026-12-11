package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.widget.Toast;

/**
 * "Quick Journal" launcher entry, for Quick Tap (Settings > System > Gestures > Quick Tap > Open app)
 * and "open Quick Journal" voice commands. It has no UI: it asks JournalService to start a phone-mic
 * journal session (or, if one is recording, to stop and save it) and finishes. The service is
 * started here because only a visible app may start a microphone foreground service on Android 14.
 */
public final class QuickJournalActivity extends Activity {
    private boolean handled;

    @Override
    protected void onResume() {
        super.onResume();
        if (handled) return;
        handled = true;
        J.init(this);
        handle();
        finish();
    }

    private void handle() {
        JournalService s = JournalService.instance;
        if (s == null || !s.isPhoneRecording()) {
            if (!permissionsGranted()) {
                J.log("quick_journal_permissions");
                toast("Quick Journal needs microphone, notification and Bluetooth permission");
                startActivity(new Intent(this, MainActivity.class));
                return;
            }
            String why = CarGuard.reason(this);
            if (why != null) {
                J.log("quick_journal_refused", "why", why);
                Cues.refused(this);
                toast("Quick Journal is off: " + why);
                return;
            }
        }
        startForegroundService(new Intent(this, JournalService.class)
                .setAction(JournalService.ACTION_PHONE_TOGGLE));
    }

    /** The same three permissions MainActivity asks for, which the service's foreground start needs. */
    private boolean permissionsGranted() {
        for (String perm : new String[] {Manifest.permission.RECORD_AUDIO,
                Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.POST_NOTIFICATIONS}) {
            if (checkSelfPermission(perm) != PackageManager.PERMISSION_GRANTED) return false;
        }
        return true;
    }

    private void toast(String text) {
        Toast.makeText(getApplicationContext(), text, Toast.LENGTH_LONG).show();
    }
}
