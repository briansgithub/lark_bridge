package dev.larkbridge.journal;

import android.content.Context;
import android.media.AudioManager;
import android.media.ToneGenerator;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.VibratorManager;

/** Short haptic and beep cues for the phone-mic journal. Silent phones still get the haptic. */
final class Cues {
    private Cues() {}

    static void start(Context ctx) { cue(ctx, VibrationEffect.EFFECT_CLICK, ToneGenerator.TONE_PROP_BEEP, 150); }

    static void stop(Context ctx) { cue(ctx, VibrationEffect.EFFECT_DOUBLE_CLICK, ToneGenerator.TONE_PROP_BEEP2, 300); }

    static void refused(Context ctx) { cue(ctx, VibrationEffect.EFFECT_HEAVY_CLICK, -1, 0); }

    private static void cue(Context ctx, int effect, int tone, int toneMs) {
        try {
            ctx.getSystemService(VibratorManager.class).getDefaultVibrator().vibrate(
                    VibrationEffect.createPredefined(effect),
                    VibrationAttributes.createForUsage(VibrationAttributes.USAGE_NOTIFICATION));
        } catch (RuntimeException e) {
            J.log("cue_haptic_failed", "error", e.toString());
        }
        if (tone < 0) return;
        try {
            final ToneGenerator g = new ToneGenerator(AudioManager.STREAM_NOTIFICATION, 70);
            g.startTone(tone, toneMs);
            new Handler(Looper.getMainLooper()).postDelayed(g::release, toneMs + 200L);
        } catch (RuntimeException e) {
            J.log("cue_tone_failed", "error", e.toString());
        }
    }
}
