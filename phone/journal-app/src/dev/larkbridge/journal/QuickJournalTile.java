package dev.larkbridge.journal;

import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.service.quicksettings.Tile;
import android.service.quicksettings.TileService;

/**
 * Quick Settings tile "Quick Journal": a deterministic trigger for a phone-mic journal entry away
 * from the car (Quick Tap's back-tap is unreliable). A tap opens QuickJournalActivity, which starts
 * a session; tapping while recording stops and saves directly without needing an unlock. While the
 * Quick Settings shade is open during a recording, the tile's subtitle ticks with elapsed time.
 */
public final class QuickJournalTile extends TileService {
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean listening;
    private final Runnable stateListener = () -> main.post(() -> {
        if (!listening) return;
        render();
        scheduleTickIfNeeded();
    });
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!listening) return;
            render();
            JournalService s = JournalService.instance;
            if (s != null && s.isPhoneRecording()) {
                main.postDelayed(this, 1000L);
            }
        }
    };

    @Override
    public void onStartListening() {
        listening = true;
        JournalService.addStateListener(stateListener);
        render();
        scheduleTickIfNeeded();
    }

    @Override
    public void onStopListening() {
        listening = false;
        JournalService.removeStateListener(stateListener);
        main.removeCallbacks(tick);
    }

    private void render() {
        Tile t = getQsTile();
        if (t == null) return;
        JournalService s = JournalService.instance;
        boolean phoneRec = s != null && s.isPhoneRecording();
        boolean carRec = s != null && s.isCarSessionActive();
        t.setState(phoneRec ? Tile.STATE_ACTIVE : Tile.STATE_INACTIVE);
        if (Build.VERSION.SDK_INT >= 29) {
            t.setSubtitle(RecordingKind.tileSubtitle(phoneRec, carRec, phoneRec ? s.recordingSeconds() : 0L));
        }
        t.updateTile();
    }

    private void scheduleTickIfNeeded() {
        main.removeCallbacks(tick);
        JournalService s = JournalService.instance;
        if (listening && s != null && s.isPhoneRecording()) {
            main.postDelayed(tick, 1000L);
        }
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

    @SuppressWarnings("deprecation")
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
