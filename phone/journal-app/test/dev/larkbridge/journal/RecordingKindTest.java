package dev.larkbridge.journal;

/** JVM unit tests for RecordingKind (no Android needed). Run: ./test.sh */
public final class RecordingKindTest {
    private static int failures;
    private static int checks;

    private static void eq(Object expected, Object actual, String what) {
        checks++;
        boolean ok = expected == null ? actual == null : expected.equals(actual);
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what + ": got " + actual + ", expected " + expected);
        }
    }

    public static void main(String[] args) {
        eq(RecordingKind.NONE, RecordingKind.fromState(false, false, false), "idle");
        eq(RecordingKind.NONE, RecordingKind.fromState(false, true, false), "idle with stale plan flag");
        eq(RecordingKind.JOURNAL, RecordingKind.fromState(true, false, false), "car journal");
        eq(RecordingKind.PLAN, RecordingKind.fromState(true, true, false), "car plan");
        eq(RecordingKind.QUICK_JOURNAL, RecordingKind.fromState(false, false, true), "phone quick journal");
        eq(RecordingKind.JOURNAL, RecordingKind.fromState(true, false, true), "car beats phone");
        eq(RecordingKind.PLAN, RecordingKind.fromState(true, true, true), "car plan beats phone");

        eq(false, RecordingKind.NONE.isRecording(), "NONE.isRecording");
        eq(true, RecordingKind.JOURNAL.isRecording(), "JOURNAL.isRecording");
        eq(true, RecordingKind.PLAN.isRecording(), "PLAN.isRecording");
        eq(true, RecordingKind.QUICK_JOURNAL.isRecording(), "QUICK_JOURNAL.isRecording");

        eq(true, RecordingKind.JOURNAL.isCar(), "JOURNAL.isCar");
        eq(true, RecordingKind.PLAN.isCar(), "PLAN.isCar");
        eq(false, RecordingKind.QUICK_JOURNAL.isCar(), "QUICK_JOURNAL.isCar");
        eq(false, RecordingKind.NONE.isCar(), "NONE.isCar");

        eq("Journal", RecordingKind.JOURNAL.label, "journal label");
        eq("Plan", RecordingKind.PLAN.label, "plan label");
        eq("Quick Journal", RecordingKind.QUICK_JOURNAL.label, "quick journal label");

        eq("Recording Journal", RecordingKind.JOURNAL.notificationTitle, "journal note title");
        eq("Recording Plan", RecordingKind.PLAN.notificationTitle, "plan note title");
        eq("Recording Quick Journal", RecordingKind.QUICK_JOURNAL.notificationTitle, "quick journal note title");

        eq("00:00", RecordingKind.formatElapsed(-5), "negative clamps to 00:00");
        eq("00:00", RecordingKind.formatElapsed(0), "0s");
        eq("00:09", RecordingKind.formatElapsed(9), "9s");
        eq("01:05", RecordingKind.formatElapsed(65), "65s");
        eq("19:59", RecordingKind.formatElapsed(1199), "1199s");
        eq("1:00:00", RecordingKind.formatElapsed(3600), "3600s");
        eq("1:02:03", RecordingKind.formatElapsed(3723), "3723s");

        eq("Tap to record", RecordingKind.tileSubtitle(false, false, 0), "tile idle");
        eq("Car recording", RecordingKind.tileSubtitle(false, true, 12), "tile car");
        eq("00:12 · Tap to stop", RecordingKind.tileSubtitle(true, false, 12), "tile phone recording");

        System.out.println("RecordingKindTest: " + (checks - failures) + "/" + checks + " passed");
        if (failures > 0) System.exit(1);
    }
}
