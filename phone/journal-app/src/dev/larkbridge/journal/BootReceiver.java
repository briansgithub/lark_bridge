package dev.larkbridge.journal;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/**
 * Starts JournalService after the phone restarts or the app is updated, so the bridge's actions
 * (car journals, voice commands) are heard without opening the app first. Without it, a reboot left
 * the service off and every car journal failed "the phone opened no audio link" (12-12).
 * Started from here, Android may refuse the microphone/phoneCall service types; JournalService then
 * runs as connectedDevice only and says so in its notification.
 */
public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context ctx, Intent intent) {
        String a = String.valueOf(intent.getAction());
        if (!Intent.ACTION_BOOT_COMPLETED.equals(a) && !Intent.ACTION_LOCKED_BOOT_COMPLETED.equals(a)
                && !Intent.ACTION_MY_PACKAGE_REPLACED.equals(a)) {
            return;
        }
        J.init(ctx);
        if (JournalService.instance != null) return;
        try {
            ctx.startForegroundService(new Intent(ctx, JournalService.class));
            J.log("boot_start", "why", a);
        } catch (RuntimeException e) {
            J.log("boot_start_refused", "why", a, "error", e.toString());
        }
    }
}
