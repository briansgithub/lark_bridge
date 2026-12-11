package dev.larkbridge.journal;

import java.util.Locale;

/**
 * Pure-Java representation of the active recording mode and user-facing labels/formatting shared
 * by JournalService notifications, in-app views, QuickJournalActivity, and QuickJournalTile.
 */
enum RecordingKind {
    NONE("", "", "", ""),
    JOURNAL("Journal", "Recording · Journal", "Recording Journal",
            "Car mic · Tap Stop & save when done"),
    PLAN("Plan", "Recording · Plan", "Recording Plan",
            "Car mic · Sends to Neon Relay"),
    QUICK_JOURNAL("Quick Journal", "Recording · Quick Journal", "Recording Quick Journal",
            "Phone mic · Auto-stops on silence");

    final String label;
    final String bannerTitle;
    final String notificationTitle;
    final String notificationText;

    RecordingKind(String label, String bannerTitle, String notificationTitle, String notificationText) {
        this.label = label;
        this.bannerTitle = bannerTitle;
        this.notificationTitle = notificationTitle;
        this.notificationText = notificationText;
    }

    boolean isRecording() {
        return this != NONE;
    }

    boolean isCar() {
        return this == JOURNAL || this == PLAN;
    }

    static RecordingKind fromState(boolean carActive, boolean carPlan, boolean phoneActive) {
        if (carActive) return carPlan ? PLAN : JOURNAL;
        if (phoneActive) return QUICK_JOURNAL;
        return NONE;
    }

    /** Formats elapsed seconds as MM:SS (or H:MM:SS for 1 hour+). Negative values clamp to 00:00. */
    static String formatElapsed(long seconds) {
        long s = Math.max(0L, seconds);
        long h = s / 3600L;
        long m = (s % 3600L) / 60L;
        long rem = s % 60L;
        if (h > 0) {
            return String.format(Locale.US, "%d:%02d:%02d", h, m, rem);
        }
        return String.format(Locale.US, "%02d:%02d", m, rem);
    }

    /** Subtitle for the Quick Settings tile. */
    static String tileSubtitle(boolean phoneRecording, boolean carRecording, long elapsedSeconds) {
        if (phoneRecording) return formatElapsed(elapsedSeconds) + " · Tap to stop";
        if (carRecording) return "Car recording";
        return "Tap to record";
    }
}
