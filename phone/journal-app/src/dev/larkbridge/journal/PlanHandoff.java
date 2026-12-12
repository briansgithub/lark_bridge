package dev.larkbridge.journal;

import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Handler;

/**
 * Hands a "Plan ..." journal entry to Neon Relay (com.neonrelay) as an explicit ordered broadcast
 * to its PlanCaptureReceiver (guarded by com.neonrelay.permission.SUBMIT_PLAN). Neon Relay answers
 * with a result code; anything but "accepted" (not installed, no permission, nobody received it,
 * rejected, no answer in time) is reported so the caller can put the entry in the Doc instead.
 * Silent: no sound or speech (end-of-entry stays quiet).
 */
final class PlanHandoff {
    static final String PACKAGE = "com.neonrelay";
    static final String RECEIVER = "com.neonrelay.capture.PlanCaptureReceiver";
    static final String ACTION = "com.neonrelay.action.CAPTURE_PLAN";
    static final String PERMISSION = "com.neonrelay.permission.SUBMIT_PLAN";
    static final String SOURCE = "journal";
    static final String TRIGGER = "plan";
    /** Neon Relay's answers (PlanCaptureReceiver); 0 = our initial code = nobody received it. */
    static final int RESULT_NOT_DELIVERED = 0;
    static final int RESULT_ACCEPTED = 1;
    static final int RESULT_REJECTED = 2;
    static final int RESULT_FAILED = 3;
    static final long ANSWER_TIMEOUT_MS = 10_000L;

    interface Done {
        /** Called once on the main thread. */
        void done(boolean accepted, String why);
    }

    private PlanHandoff() {}

    /** Stable per journal entry, so a retry of the same entry dedupes in Neon Relay. */
    static String idempotencyKey(String entryId) {
        return "journal-" + entryId;
    }

    static void send(Context ctx, Handler main, String entryId, String raw, String payload,
            long capturedAtMs, Done done) {
        try {
            ctx.getPackageManager().getPackageInfo(PACKAGE, 0);
        } catch (PackageManager.NameNotFoundException e) {
            main.post(() -> done.done(false, "Neon Relay not installed"));
            return;
        }
        if (ctx.checkSelfPermission(PERMISSION) != PackageManager.PERMISSION_GRANTED) {
            main.post(() -> done.done(false, "no SUBMIT_PLAN permission (reinstall the journal app after Neon Relay)"));
            return;
        }
        Intent intent = new Intent(ACTION)
                .setComponent(new ComponentName(PACKAGE, RECEIVER))
                .addFlags(Intent.FLAG_INCLUDE_STOPPED_PACKAGES)
                .putExtra("payload", payload)
                .putExtra("trigger", TRIGGER)
                .putExtra("raw", raw)
                .putExtra("captured_at", capturedAtMs)
                .putExtra("source", SOURCE)
                .putExtra("idempotency_key", idempotencyKey(entryId));
        final boolean[] finished = {false};
        final Runnable timeout = () -> {
            if (finished[0]) return;
            finished[0] = true;
            done.done(false, "no answer from Neon Relay in " + (ANSWER_TIMEOUT_MS / 1000) + " s");
        };
        BroadcastReceiver answer = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent i) {
                main.removeCallbacks(timeout);
                if (finished[0]) return;
                finished[0] = true;
                int code = getResultCode();
                if (code == RESULT_ACCEPTED) {
                    done.done(true, "accepted");
                } else if (code == RESULT_NOT_DELIVERED) {
                    done.done(false, "Neon Relay did not receive it");
                } else {
                    String data = getResultData();
                    done.done(false, "Neon Relay " + (code == RESULT_REJECTED ? "rejected it" : "failed (" + code + ")")
                            + (data != null ? ": " + data : ""));
                }
            }
        };
        main.postDelayed(timeout, ANSWER_TIMEOUT_MS);
        try {
            ctx.sendOrderedBroadcast(intent, null, answer, main, RESULT_NOT_DELIVERED, null, null);
        } catch (RuntimeException e) {
            main.removeCallbacks(timeout);
            finished[0] = true;
            main.post(() -> done.done(false, "broadcast failed: " + e.getClass().getSimpleName()));
        }
    }
}
