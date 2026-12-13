package dev.larkbridge.journal;

import android.content.Context;

import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * What each car voice-tag number (555-01NN, NN 00-99) does: a label (the contact's name) and an
 * optional Tasker task plus search term, run through the "Car Cmd Remote" profile
 * (broadcast brian.carcmd.RUN, extras task and term). 00 (journal) and 01 (its end) are handled by
 * the bridge firmware and cannot be changed here. Stored as JSON in the app's settings.
 */
final class CommandMap {
    static final int FIRST = 0;
    static final int LAST = 99;
    static final String CONTACT_ORG = "LarkBridge car command";

    static final class Cmd {
        final int n;
        final String label;
        final String task; /* "" = nothing runs (the relay broadcast is still sent) */
        final String term;

        Cmd(int n, String label, String task, String term) {
            this.n = n;
            this.label = label == null ? "" : label.trim();
            this.task = task == null ? "" : task.trim();
            this.term = term == null ? "" : term.trim();
        }

        String what() {
            if (isFixed(n)) {
                return n == J.ACTION_JOURNAL ? "voice journal (built in)"
                        : n == J.ACTION_PLAN ? "plan to Neon Relay (built in)"
                        : n == J.ACTION_ASSIST ? "phone's assistant, Gemini (built in)" : "ends a journal (reserved)";
            }
            if (task.isEmpty()) return "no task";
            return task + (term.isEmpty() ? "" : " (" + term + ")");
        }
    }

    private CommandMap() {}

    static boolean isFixed(int n) {
        return n == J.ACTION_JOURNAL || n == J.ACTION_JOURNAL_END || n == J.ACTION_PLAN || n == J.ACTION_ASSIST;
    }

    static String two(int n) {
        return String.format(java.util.Locale.US, "%02d", n);
    }

    static String areaCode(Context ctx) {
        String a = J.prefs(ctx).getString("area", "732");
        return a != null && a.matches("[0-9]{3}") ? a : "732";
    }

    static void setAreaCode(Context ctx, String area) {
        if (area != null && area.matches("[0-9]{3}")) {
            J.prefs(ctx).edit().putString("area", area).apply();
        }
    }

    static String formatPhone(Context ctx, int n) {
        return "(" + areaCode(ctx) + ") 555-01" + two(n);
    }

    static String formatShortPhone(int n) {
        return "555-01" + two(n);
    }

    static Map<Integer, Cmd> loadMap(Context ctx) {
        Map<Integer, Cmd> map = new HashMap<>();
        for (Cmd c : load(ctx)) map.put(c.n, c);
        return map;
    }

    /** Picks the smartest next free slot: existing unassigned contacts first, then 01..99, then 00. */
    static int firstFree(Context ctx, Set<Integer> preferred) {
        Map<Integer, Cmd> used = loadMap(ctx);
        if (preferred != null && !preferred.isEmpty()) {
            for (int n : new TreeSet<>(preferred)) {
                if (n >= FIRST && n <= LAST && !isFixed(n) && !used.containsKey(n)) return n;
            }
        }
        for (int n = FIRST; n <= LAST; n++) {
            if (!isFixed(n) && !used.containsKey(n)) return n;
        }
        return -1;
    }

    static List<Integer> nextFreeSlots(Context ctx, Set<Integer> preferred, int limit) {
        Map<Integer, Cmd> used = loadMap(ctx);
        List<Integer> out = new ArrayList<>();
        if (preferred != null && !preferred.isEmpty()) {
            for (int n : new TreeSet<>(preferred)) {
                if (n >= FIRST && n <= LAST && !isFixed(n) && !used.containsKey(n)) {
                    out.add(n);
                    if (out.size() >= limit) return out;
                }
            }
        }
        for (int n = FIRST; n <= LAST && out.size() < limit; n++) {
            if (!isFixed(n) && !used.containsKey(n) && !out.contains(n)) out.add(n);
        }
        return out;
    }

    private static List<Cmd> defaults() {
        List<Cmd> l = new ArrayList<>();
        l.add(new Cmd(3, "Status Report", "", ""));
        l.add(new Cmd(4, "Lantern", "", ""));
        l.add(new Cmd(5, "Quiet Mode", "", ""));
        l.add(new Cmd(6, "Hotspot On", "Hotspot On", ""));
        l.add(new Cmd(7, "Hotspot Off", "Hotspot Off", ""));
        l.add(new Cmd(8, "Cheapest Gas", "Cheapest Gas", ""));
        l.add(new Cmd(9, "Navigate Home", "Navigate Home", ""));
        l.add(new Cmd(10, "Nearest Dunkin", "Navigate Nearest", "dunkin"));
        l.add(new Cmd(11, "Nearest Wawa", "Navigate Nearest", "wawa"));
        l.add(new Cmd(12, "Play Liked Music", "Play Liked Music", ""));
        return l;
    }

    /* Layout of the saved map. 1: the journal was 04/05. 2: the journal is 00/01. 3: 02 is the
     * built-in Plan tag. 4: 13 is the built-in Gemini tag. */
    private static final int LAYOUT = 4;

    /**
     * Layout 1 -> 2: entries saved at 00/01 (now the journal's) move to 04/05 (the journal's old
     * numbers: 01 -> 04, 00 -> 05) when free. One that cannot move is logged and kept in the
     * "commands_dropped" setting, never lost silently. The old JSON stays in "commands_v1".
     * Layout 2 -> 3: an entry at 02 (now the Plan tag; Quiet Mode by default) moves to 05.
     * Layout 3 -> 4: an entry at 13 (now the Gemini tag) moves to the first free number after it;
     * one already labelled "Gemini" (set up by hand for the tag) is simply replaced by the built-in.
     */
    private static void migrate(Context ctx, String raw, int layout) {
        JSONObject dropped = new JSONObject();
        try {
            JSONObject o = new JSONObject(raw);
            int[][] moves = layout < 2 ? new int[][] {{1, 4}, {0, 5}, {2, 5}}
                    : layout < 3 ? new int[][] {{2, 5}} : new int[0][];
            for (int[] m : moves) {
                String from = String.valueOf(m[0]);
                String to = String.valueOf(m[1]);
                if (!o.has(from)) continue;
                JSONObject c = o.getJSONObject(from);
                o.remove(from);
                if (o.has(to)) {
                    dropped.put(from, c);
                    J.log("commands_migrate_dropped", "from", two(m[0]), "label", c.optString("label"),
                            "why", two(m[1]) + " is taken");
                } else {
                    o.put(to, c);
                    J.log("commands_migrate_moved", "from", two(m[0]), "to", two(m[1]), "label",
                            c.optString("label"));
                }
            }
            String assist = String.valueOf(J.ACTION_ASSIST);
            if (o.has(assist)) {
                JSONObject c = o.getJSONObject(assist);
                if ("gemini".equalsIgnoreCase(c.optString("label").trim()) && c.optString("task").trim().isEmpty()) {
                    o.remove(assist);
                    J.log("commands_migrate_builtin", "slot", two(J.ACTION_ASSIST), "label", c.optString("label"));
                } else {
                    int to = -1;
                    for (int n = J.ACTION_ASSIST + 1; n <= LAST && to < 0; n++) {
                        if (!o.has(String.valueOf(n))) to = n;
                    }
                    if (to < 0) {
                        for (int n = 3; n < J.ACTION_ASSIST && to < 0; n++) {
                            if (!o.has(String.valueOf(n))) to = n;
                        }
                    }
                    o.remove(assist);
                    if (to < 0) {
                        dropped.put(assist, c);
                        J.log("commands_migrate_dropped", "from", two(J.ACTION_ASSIST), "label",
                                c.optString("label"), "why", "no free number");
                    } else {
                        o.put(String.valueOf(to), c);
                        J.log("commands_migrate_moved", "from", two(J.ACTION_ASSIST), "to", two(to), "label",
                                c.optString("label"));
                    }
                }
            }
            android.content.SharedPreferences.Editor ed = J.prefs(ctx).edit()
                    .putString("commands_v" + layout, raw).putString("commands", o.toString());
            if (dropped.length() > 0) ed.putString("commands_dropped", dropped.toString());
            ed.putInt("commands_layout", LAYOUT).commit();
        } catch (JSONException e) {
            J.log("commands_migrate_bad", "error", e.toString());
        }
    }

    /** All configured numbers plus the two fixed ones, sorted. */
    static synchronized List<Cmd> load(Context ctx) {
        int layout = J.prefs(ctx).getInt("commands_layout", 1);
        if (layout < LAYOUT) {
            String old = J.prefs(ctx).getString("commands", null);
            if (old == null) {
                J.prefs(ctx).edit().putInt("commands_layout", LAYOUT).commit();
            } else {
                migrate(ctx, old, layout);
            }
        }
        String raw = J.prefs(ctx).getString("commands", null);
        List<Cmd> l = new ArrayList<>();
        if (raw == null) {
            l.addAll(defaults());
        } else {
            try {
                JSONObject o = new JSONObject(raw);
                for (Iterator<String> it = o.keys(); it.hasNext(); ) {
                    String k = it.next();
                    JSONObject c = o.getJSONObject(k);
                    l.add(new Cmd(Integer.parseInt(k), c.optString("label"), c.optString("task"),
                            c.optString("term")));
                }
            } catch (JSONException | NumberFormatException e) {
                J.log("commands_bad", "error", e.toString());
                l.addAll(defaults());
            }
        }
        l.removeIf(c -> isFixed(c.n));
        l.add(new Cmd(J.ACTION_JOURNAL, "Journal", "", ""));
        l.add(new Cmd(J.ACTION_JOURNAL_END, "Journal End (reserved)", "", ""));
        l.add(new Cmd(J.ACTION_PLAN, "Plan", "", ""));
        l.add(new Cmd(J.ACTION_ASSIST, "Gemini", "", ""));
        l.sort((a, b) -> Integer.compare(a.n, b.n));
        return l;
    }

    static synchronized void save(Context ctx, List<Cmd> list) {
        JSONObject o = new JSONObject();
        try {
            for (Cmd c : list) {
                if (isFixed(c.n)) continue;
                JSONObject j = new JSONObject();
                j.put("label", c.label);
                j.put("task", c.task);
                j.put("term", c.term);
                o.put(String.valueOf(c.n), j);
            }
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
        J.prefs(ctx).edit().putString("commands", o.toString()).apply();
        J.log("commands_saved", "count", o.length());
    }

    static Cmd get(Context ctx, int n) {
        for (Cmd c : load(ctx)) if (c.n == n) return c;
        return null;
    }

    /** Adds or replaces one number. */
    static void put(Context ctx, Cmd cmd) {
        List<Cmd> l = load(ctx);
        l.removeIf(c -> c.n == cmd.n);
        l.add(cmd);
        save(ctx, l);
    }

    static void remove(Context ctx, int n) {
        List<Cmd> l = load(ctx);
        l.removeIf(c -> c.n == n);
        save(ctx, l);
    }

    /** adb CONFIG --es tasks "6=Hotspot On;10=Navigate Nearest:dunkin" (labels = task names). */
    static void putSpec(Context ctx, String spec) {
        for (String pair : spec.split(";")) {
            int eq = pair.indexOf('=');
            if (eq <= 0) continue;
            try {
                int n = Integer.parseInt(pair.substring(0, eq).trim());
                if (n < FIRST || n > LAST || isFixed(n)) continue;
                String v = pair.substring(eq + 1).trim();
                int colon = v.indexOf(':');
                String task = colon < 0 ? v : v.substring(0, colon);
                String term = colon < 0 ? "" : v.substring(colon + 1);
                put(ctx, new Cmd(n, task, task, term));
            } catch (NumberFormatException ignored) {
                // skip
            }
        }
    }
}
