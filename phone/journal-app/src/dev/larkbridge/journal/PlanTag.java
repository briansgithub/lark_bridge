package dev.larkbridge.journal;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The "Plan" voice tag (neon-relay docs/plan-voice-plan-organizer.md; same word-boundary rules as
 * VoiceDispatcher's "plan" route): a transcript that starts with the word "plan" ("Plan x",
 * "Plan, x", "Plan: x", "plan for x") goes to Neon Relay without the tag; "planet x", "planning x",
 * "plans x" and "plan-b" do not match. Pure Java so it is unit-tested on the JVM (test/).
 */
final class PlanTag {
    private static final Pattern TAG = Pattern.compile(
            "^\\s*plan(?![\\p{L}\\p{N}'\u2019-])\\s*(?:[,:;.!?\\-\u2013\u2014]+\\s*)?(?:for(?![\\p{L}\\p{N}'\u2019-])\\s*(?:[,:;.]+\\s*)?)?(.*)$",
            Pattern.CASE_INSENSITIVE | Pattern.UNICODE_CASE | Pattern.DOTALL);

    private PlanTag() {}

    /** The text after the tag (trimmed; "" for a bare "Plan"), or null when it is not a plan. */
    static String payload(String transcript) {
        if (transcript == null) return null;
        Matcher m = TAG.matcher(transcript);
        return m.matches() ? m.group(1).trim() : null;
    }

    /** True when the entry should go to Neon Relay: tagged and something left to plan. */
    static boolean routesToNeonRelay(String transcript) {
        String p = payload(transcript);
        return p != null && !p.isEmpty();
    }

    /** The Doc text for a plan that could not be handed off: marked, with the full transcript. */
    static String fallbackText(String why, String transcript) {
        return "(Plan not sent to Neon Relay: " + why + ") " + transcript;
    }
}
