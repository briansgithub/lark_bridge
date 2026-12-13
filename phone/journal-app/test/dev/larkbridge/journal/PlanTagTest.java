package dev.larkbridge.journal;

/** JVM unit tests for PlanTag (no Android needed). Run: ./test.sh */
public final class PlanTagTest {
    private static int failures;
    private static int checks;

    private static void eq(String expected, String actual, String input) {
        checks++;
        boolean ok = expected == null ? actual == null : expected.equals(actual);
        if (!ok) {
            failures++;
            System.out.println("FAIL payload(\"" + input + "\") = " + q(actual) + ", expected " + q(expected));
        }
    }

    private static void is(boolean expected, boolean actual, String what) {
        checks++;
        if (expected != actual) {
            failures++;
            System.out.println("FAIL " + what + ": expected " + expected);
        }
    }

    private static String q(String s) { return s == null ? "null" : "\"" + s + "\""; }

    private static void payload(String input, String expected) {
        eq(expected, PlanTag.payload(input), input);
    }

    public static void main(String[] args) {
        // Matches: the word "plan" at the start, any case, with or without separators.
        payload("Plan refactor the Bluetooth reconnect logic", "refactor the Bluetooth reconnect logic");
        payload("plan refactor the bluetooth reconnect logic", "refactor the bluetooth reconnect logic");
        payload("Plan, fix the reconnect", "fix the reconnect");
        payload("Plan: fix the reconnect", "fix the reconnect");
        payload("PLAN. Fix the reconnect", "Fix the reconnect");
        payload("plan for the garage shelves", "the garage shelves");
        payload("Plan for: a weekend trip", "a weekend trip");
        payload("  plan   - tidy the docs", "tidy the docs");
        payload("plan\nline two", "line two");
        payload("Plan", "");
        payload("plan,", "");
        payload("plan formatting the drive", "formatting the drive"); // "for" only as a whole word
        // No match: other words that start with "plan", or "plan" later in the text.
        payload("planet nine is far away", null);
        payload("planning the trip to Asheville", null);
        payload("plans for the weekend", null);
        payload("planned maintenance", null);
        payload("plan-b is ready", null);
        payload("plan's scope is small", null);
        payload("my plan is to rest", null);
        payload("", null);
        payload(null, null);

        // The car's Plan tag (555-0102): every word is the plan; only drop bare "Plan" or punctuated "Plan, ...".
        eq("pack the tent and stove", PlanTag.payload("pack the tent and stove", true), "plan tag, untagged speech");
        eq("pack the tent", PlanTag.payload("Plan, pack the tent", true), "plan tag, spoken tag");
        eq("Plan a camping trip for this weekend.", PlanTag.payload("Plan a camping trip for this weekend.", true), "plan tag, natural verb phrase");
        eq("planet nine talk", PlanTag.payload(" planet nine talk ", true), "plan tag, planet");
        eq("", PlanTag.payload("Plan", true), "plan tag, bare word");
        eq("", PlanTag.payload("  ", true), "plan tag, blank");
        eq(null, PlanTag.payload(null, true), "plan tag, null");
        eq(null, PlanTag.payload("pack the tent", false), "no plan tag");
        // 555-0102 edge cases (2c1fcc7): natural phrasing stays whole, punctuated prefixes drop.
        eq("Plan for dinner tonight", PlanTag.payload("Plan for dinner tonight", true), "plan tag, natural 'for'");
        eq("Planning a trip to Asheville", PlanTag.payload("Planning a trip to Asheville", true), "plan tag, planning");
        eq("Plan’s budget is tight", PlanTag.payload("Plan’s budget is tight", true), "plan tag, curly possessive");
        eq("buy a tent", PlanTag.payload("Plan: buy a tent", true), "plan tag, colon");
        eq("buy a tent", PlanTag.payload("Plan - buy a tent", true), "plan tag, hyphen");
        eq("rebuild the deck", PlanTag.payload("Plan — rebuild the deck", true), "plan tag, em dash");
        eq("Pack snacks", PlanTag.payload("PLAN, Pack snacks", true), "plan tag, upper case");
        eq("pack", PlanTag.payload("   Plan,   pack   ", true), "plan tag, padding");
        eq("", PlanTag.payload("plan.", true), "plan tag, bare with period");
        eq("the trip: pack snacks", PlanTag.payload("Plan, for the trip: pack snacks", true), "plan tag, punctuated for");
        eq("step one\nstep two", PlanTag.payload("Plan,\nstep one\nstep two", true), "plan tag, multi-line");
        // Off the tag, a spoken "Plan" still routes the same way as before 2c1fcc7.
        eq("a camping trip", PlanTag.payload("Plan a camping trip", false), "off tag, natural phrase");
        eq(PlanTag.payload("Plan, fix x"), PlanTag.payload("Plan, fix x", false), "off tag = payload(String)");
        is(true, PlanTag.routesToNeonRelay("Plan, fix the reconnect"), "routes a tagged plan");
        is(false, PlanTag.routesToNeonRelay("Plan"), "bare tag goes to the Doc");
        is(false, PlanTag.routesToNeonRelay("Picked up milk and eggs"), "normal entry goes to the Doc");
        is(false, PlanTag.routesToNeonRelay("planet x"), "planet goes to the Doc");
        checks++;
        String fb = PlanTag.fallbackText("Neon Relay not installed", "Plan, fix x");
        if (!fb.equals("(Plan not sent to Neon Relay: Neon Relay not installed) Plan, fix x")) {
            failures++;
            System.out.println("FAIL fallbackText: " + fb);
        }

        System.out.println("PlanTagTest: " + (checks - failures) + "/" + checks + " passed");
        if (failures > 0) System.exit(1);
    }
}
