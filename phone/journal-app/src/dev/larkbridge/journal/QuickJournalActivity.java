package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.Toast;

/**
 * "Quick Journal" launcher entry, for Quick Tap (Settings > System > Gestures > Quick Tap > Open app),
 * "open Quick Journal" voice commands, and the Quick Settings tile.
 *
 * When idle, it starts a phone-mic journal session and stays open as a focused recording overlay
 * with a pulsing red indicator, live elapsed timer, and a large "Stop & save" button. The overlay
 * closes automatically when recording stops (Stop & save button, silence auto-stop, no-speech drop,
 * Quick Settings tile tap, notification Stop & save, or a second Quick Tap).
 */
public final class QuickJournalActivity extends Activity {
    private static final long START_TIMEOUT_MS = 2500L;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private Ui.RecordingPanel panel;
    private boolean sawRecording;
    private boolean resumed;
    private boolean stopping;

    private final Runnable stateListener = () -> runOnUiThread(this::refresh);
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!resumed || isFinishing()) return;
            refresh();
            if (!isFinishing()) handler.postDelayed(this, 1000L);
        }
    };
    private final Runnable startGuard = () -> {
        if (!sawRecording && !isFinishing()) {
            JournalService s = JournalService.instance;
            if (s == null || !s.isPhoneRecording()) {
                finish();
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        J.init(this);

        JournalService s = JournalService.instance;
        if (s != null && s.isPhoneRecording()) {
            /* Re-invoked while already recording (e.g. second Quick Tap after hiding the overlay):
             * stop and save immediately without flashing UI. */
            startForegroundService(new Intent(this, JournalService.class)
                    .setAction(JournalService.ACTION_PHONE_TOGGLE));
            finish();
            return;
        }
        if (!permissionsGranted()) {
            J.log("quick_journal_permissions");
            toast("Quick Journal needs microphone, notification and Bluetooth permission");
            startActivity(new Intent(this, MainActivity.class));
            finish();
            return;
        }
        String why = CarGuard.reason(this);
        if (why != null) {
            J.log("quick_journal_refused", "why", why);
            Cues.refused(this);
            toast("Quick Journal is off: " + why);
            finish();
            return;
        }

        startForegroundService(new Intent(this, JournalService.class)
                .setAction(JournalService.ACTION_PHONE_TOGGLE));

        buildOverlay();
        JournalService.addStateListener(stateListener);
        handler.postDelayed(startGuard, START_TIMEOUT_MS);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        /* Second Quick Tap while the overlay is visible stops and saves. */
        stopAndFinish();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (panel != null) {
            refresh();
            if (!isFinishing()) {
                panel.setPulsing(true);
                handler.removeCallbacks(tick);
                handler.postDelayed(tick, 1000L);
            }
        }
    }

    @Override
    protected void onPause() {
        resumed = false;
        handler.removeCallbacks(tick);
        if (panel != null) panel.setPulsing(false);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        JournalService.removeStateListener(stateListener);
        handler.removeCallbacksAndMessages(null);
        if (panel != null) panel.setPulsing(false);
        super.onDestroy();
    }

    @SuppressWarnings("deprecation")
    private void buildOverlay() {
        Ui.Palette p = Ui.palette(this);
        Window w = getWindow();
        if (w != null) {
            w.setDecorFitsSystemWindows(false);
        }

        FrameLayout backdrop = new FrameLayout(this);
        backdrop.setBackgroundColor(getColor(R.color.scrim));

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Ui.roundStrokeBg(this, p.recContainer, p.recAccent, 2f, 28f));
        card.setElevation(Ui.dpf(this, 12));
        card.setPadding(Ui.dp(this, 20), Ui.dp(this, 18), Ui.dp(this, 20), Ui.dp(this, 20));
        card.setClickable(true);

        View hideBtn = Ui.iconButton(this, p, R.drawable.ic_close, p.recOnContainer,
                Color.TRANSPARENT, "Hide overlay", v -> finish());

        panel = new Ui.RecordingPanel(this, p, hideBtn, v -> stopAndFinish());
        panel.update(RecordingKind.QUICK_JOURNAL, 0L, "Starting phone mic…", "Stop & save");
        card.addView(panel.root, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        int screenW = getResources().getDisplayMetrics().widthPixels;
        int side = Ui.dp(this, 16);
        int cardW = Math.min(screenW - side * 2, Ui.dp(this, 520));
        FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(
                cardW, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        clp.leftMargin = side;
        clp.rightMargin = side;
        clp.bottomMargin = Ui.dp(this, 24);
        backdrop.addView(card, clp);

        backdrop.setOnApplyWindowInsetsListener((v, insets) -> {
            int top = insets.getInsets(WindowInsets.Type.statusBars()).top;
            int bottom = insets.getInsets(WindowInsets.Type.navigationBars()).bottom;
            backdrop.setPadding(0, top, 0, bottom);
            return insets;
        });

        setContentView(backdrop);
    }

    private void refresh() {
        if (panel == null || isFinishing()) return;
        JournalService s = JournalService.instance;
        boolean rec = s != null && s.isPhoneRecording();
        if (rec) {
            sawRecording = true;
            handler.removeCallbacks(startGuard);
            panel.update(RecordingKind.QUICK_JOURNAL, s.recordingSeconds(),
                    Ui.recordingSubtitle(s, RecordingKind.QUICK_JOURNAL), "Stop & save");
            panel.setPulsing(resumed);
        } else if (sawRecording) {
            finish();
        }
    }

    private void stopAndFinish() {
        if (stopping) return;
        stopping = true;
        JournalService s = JournalService.instance;
        if (s != null && s.isPhoneRecording()) {
            boolean tooSoon = s.phoneStopTooSoon();
            s.stopRecording("stop button");
            if (tooSoon) { /* a double tap: the service keeps recording, so keep the overlay */
                stopping = false;
                toast("Recording just started: speak, then tap Stop & save");
                return;
            }
        } else {
            startService(new Intent(this, JournalService.class).setAction(JournalService.ACTION_PHONE_STOP));
        }
        finish();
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
