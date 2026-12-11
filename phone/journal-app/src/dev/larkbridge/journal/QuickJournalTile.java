package dev.larkbridge.journal;

import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.service.quicksettings.Tile;
import android.service.quicksettings.TileService;

/**
 * Quick Settings tile "Quick Journal": a deterministic trigger for a phone-mic journal entry away
 * from the car (Quick Tap's back-tap is unreliable). A tap opens QuickJournalActivity, which starts
 * a session or, if one is recording, stops and saves it; the activity is used because only a
 * visible app may start a microphone foreground service. The tile shows "Recording" while a
 * phone session is on (JournalService calls refresh()).
 */
public final class QuickJournalTile extends TileService {
    @Override
    public void onStartListening() {
        Tile t = getQsTile();
        if (t == null) return;
        JournalService s = JournalService.instance;
        boolean rec = s != null && s.isPhoneRecording();
        t.setState(rec ? Tile.STATE_ACTIVE : Tile.STATE_INACTIVE);
        if (Build.VERSION.SDK_INT >= 29) t.setSubtitle(rec ? "Recording - tap to save" : "Tap to record");
        t.updateTile();
    }

    @Override
    public void onClick() {
        J.init(this);
        JournalService s = JournalService.instance;
        if (s != null && s.isPhoneRecording()) {
            /* Stop and save right here: no activity, so no unlock (the 9 Pro waited for one and the
             * stop never happened when the phone had locked during the entry). */
            J.log("quick_journal_tile", "do", "stop", "locked", isLocked());
            startService(new Intent(this, JournalService.class).setAction(JournalService.ACTION_PHONE_STOP));
            return;
        }
        J.log("quick_journal_tile", "do", "start", "locked", isLocked());
        /* Starting needs the activity (a microphone foreground service needs a visible app), and
         * Android asks for an unlock first when the phone is locked. */
        if (isLocked()) {
            unlockAndRun(this::launch);
        } else {
            launch();
        }
    }

    private void launch() {
        Intent i = new Intent(this, QuickJournalActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (Build.VERSION.SDK_INT >= 34) {
            startActivityAndCollapse(PendingIntent.getActivity(this, 0, i,
                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
        } else {
            startActivityAndCollapse(i);
        }
    }

    /** Asks the system to re-read the tile's state (recording started or stopped). */
    static void refresh(Context ctx) {
        TileService.requestListeningState(ctx, new ComponentName(ctx, QuickJournalTile.class));
    }
}
