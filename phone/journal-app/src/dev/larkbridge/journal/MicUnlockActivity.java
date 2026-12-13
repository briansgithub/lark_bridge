package dev.larkbridge.journal;

import android.app.Activity;
import android.os.Bundle;

/**
 * Transparent, no-animation helper activity launched only when the app holds SYSTEM_ALERT_WINDOW
 * and BootReceiver started JournalService without microphone FGS eligibility (types=0x10).
 * Resuming briefly puts the app in Android's while-in-use foreground state so
 * JournalService.ensureMicrophone() upgrades to microphone|phoneCall|connectedDevice (0x94),
 * then finishes immediately without keeping focus or waking the screen.
 */
public final class MicUnlockActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setShowWhenLocked(true);
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onResume() {
        super.onResume();
        JournalService s = JournalService.instance;
        if (s != null) {
            s.ensureMicrophone();
        }
        finish();
        overridePendingTransition(0, 0);
    }
}
