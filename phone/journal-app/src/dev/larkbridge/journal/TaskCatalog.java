package dev.larkbridge.journal;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/**
 * Curated catalog of Car Commands Tasker tasks plus live Tasker discovery (native task picker and
 * optional ContentProvider listing when Tasker's "Allow External Access" preference is enabled).
 */
final class TaskCatalog {
    static final String ACTION_TASK_SELECT = "net.dinglisch.android.tasker.ACTION_TASK_SELECT";
    static final String ACTION_OPEN_PREFS = "net.dinglisch.android.tasker.ACTION_OPEN_PREFS";
    private static final Uri URI_TASKS = Uri.parse("content://net.dinglisch.android.tasker/tasks");
    private static final Uri URI_PREFS = Uri.parse("content://net.dinglisch.android.tasker/prefs");

    enum Tone { PRIMARY, TEAL, AMBER, TERTIARY, CORAL, NEUTRAL }

    static final class Preset {
        final String task;
        final String title;
        final String subtitle;
        final String defaultLabel;
        final int iconRes;
        final Tone tone;
        final boolean supportsTerm;
        final String termHint;
        final List<String> quickTerms;

        Preset(String task, String title, String subtitle, String defaultLabel, int iconRes,
                Tone tone, boolean supportsTerm, String termHint, String... quickTerms) {
            this.task = task;
            this.title = title;
            this.subtitle = subtitle;
            this.defaultLabel = defaultLabel;
            this.iconRes = iconRes;
            this.tone = tone;
            this.supportsTerm = supportsTerm;
            this.termHint = termHint;
            this.quickTerms = Arrays.asList(quickTerms);
        }
    }

    static final class Visual {
        final int iconRes;
        final Tone tone;
        final String summary;

        Visual(int iconRes, Tone tone, String summary) {
            this.iconRes = iconRes;
            this.tone = tone;
            this.summary = summary;
        }
    }

    static final class TaskerTask {
        final String name;
        final String project;

        TaskerTask(String name, String project) {
            this.name = name;
            this.project = project == null ? "" : project;
        }
    }

    static final class TaskerState {
        final boolean installed;
        final boolean enabled;
        final boolean externalAccess;

        TaskerState(boolean installed, boolean enabled, boolean externalAccess) {
            this.installed = installed;
            this.enabled = enabled;
            this.externalAccess = externalAccess;
        }
    }

    static final List<Preset> PRESETS = Collections.unmodifiableList(Arrays.asList(
            new Preset(
                    "Navigate Nearest",
                    "Navigate Nearest",
                    "Search and navigate to the nearest place",
                    "Nearest",
                    R.drawable.ic_place,
                    Tone.PRIMARY,
                    true,
                    "Place to search (e.g. costco, wawa, dunkin)",
                    "Dunkin", "Wawa", "Costco", "Starbucks", "Target", "CVS", "Sheetz", "Trader Joe's"
            ),
            new Preset(
                    "Navigate Home",
                    "Navigate Home",
                    "Start turn-by-turn directions home",
                    "Navigate Home",
                    R.drawable.ic_home,
                    Tone.PRIMARY,
                    false,
                    ""
            ),
            new Preset(
                    "Cheapest Gas",
                    "Cheapest Gas",
                    "Find and route to the lowest nearby gas price",
                    "Cheapest Gas",
                    R.drawable.ic_gas,
                    Tone.AMBER,
                    false,
                    ""
            ),
            new Preset(
                    "Hotspot On",
                    "Hotspot On",
                    "Enable the phone's Wi-Fi hotspot",
                    "Hotspot On",
                    R.drawable.ic_hotspot,
                    Tone.TEAL,
                    false,
                    ""
            ),
            new Preset(
                    "Hotspot Off",
                    "Hotspot Off",
                    "Turn the phone's Wi-Fi hotspot off",
                    "Hotspot Off",
                    R.drawable.ic_hotspot_off,
                    Tone.NEUTRAL,
                    false,
                    ""
            ),
            new Preset(
                    "Play Liked Music",
                    "Play Liked Music",
                    "Shuffle your liked songs",
                    "Play Liked Music",
                    R.drawable.ic_music,
                    Tone.TERTIARY,
                    false,
                    ""
            ),
            new Preset(
                    "",
                    "Relay Broadcast Only",
                    "No Tasker task — sends ACTION broadcast only",
                    "",
                    R.drawable.ic_radio,
                    Tone.NEUTRAL,
                    false,
                    ""
            )
    ));

    private TaskCatalog() {}

    static Preset findPreset(String task) {
        String t = task == null ? "" : task.trim();
        for (Preset p : PRESETS) {
            if (p.task.equalsIgnoreCase(t)) return p;
        }
        return null;
    }

    static Visual visualFor(CommandMap.Cmd cmd) {
        if (cmd == null) {
            return new Visual(R.drawable.ic_dialpad, Tone.NEUTRAL, "Available slot");
        }
        if (cmd.n == J.ACTION_JOURNAL) {
            return new Visual(R.drawable.ic_mic, Tone.CORAL, "Voice journal · built-in firmware");
        }
        if (cmd.n == J.ACTION_JOURNAL_END) {
            return new Visual(R.drawable.ic_lock, Tone.NEUTRAL, "Ends voice journal · reserved");
        }
        Preset p = findPreset(cmd.task);
        if (p != null) {
            if (cmd.task.isEmpty()) {
                return new Visual(R.drawable.ic_radio, Tone.NEUTRAL, "Relay broadcast only");
            }
            String desc = cmd.term.isEmpty() ? cmd.task : cmd.task + " · " + cmd.term;
            return new Visual(p.iconRes, p.tone, desc);
        }
        String desc = cmd.term.isEmpty() ? cmd.task : cmd.task + " · " + cmd.term;
        return new Visual(R.drawable.ic_bolt, Tone.PRIMARY, desc);
    }

    static String suggestLabel(String task, String term) {
        String t = task == null ? "" : task.trim();
        String q = term == null ? "" : term.trim();
        if ("Navigate Nearest".equalsIgnoreCase(t)) {
            if (q.isEmpty()) return "Nearest Place";
            return "Nearest " + titleCase(q);
        }
        Preset p = findPreset(t);
        if (p != null && !p.defaultLabel.isEmpty()) return p.defaultLabel;
        return t;
    }

    static String titleCase(String s) {
        if (s == null || s.isEmpty()) return "";
        String[] parts = s.trim().split("\\s+");
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < parts.length; i++) {
            String w = parts[i];
            if (w.isEmpty()) continue;
            if (out.length() > 0) out.append(' ');
            if (w.equals(w.toUpperCase(Locale.US)) && w.length() <= 4) {
                out.append(w);
            } else {
                out.append(Character.toUpperCase(w.charAt(0)));
                if (w.length() > 1) out.append(w.substring(1));
            }
        }
        return out.toString();
    }

    static Intent pickTaskIntent() {
        return new Intent(ACTION_TASK_SELECT);
    }

    static Intent openTaskerPrefsIntent() {
        return new Intent(ACTION_OPEN_PREFS);
    }

    static boolean canLaunchTaskPicker(Context ctx) {
        PackageManager pm = ctx.getPackageManager();
        return pickTaskIntent().resolveActivity(pm) != null;
    }

    static TaskerState inspectTasker(Context ctx) {
        boolean installed = canLaunchTaskPicker(ctx);
        boolean enabled = false;
        boolean extAccess = false;
        try (Cursor c = ctx.getContentResolver().query(URI_PREFS, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                installed = true;
                int iEn = c.getColumnIndex("enabled");
                int iExt = c.getColumnIndex("ext_access");
                if (iEn >= 0) enabled = "true".equalsIgnoreCase(c.getString(iEn));
                if (iExt >= 0) extAccess = "true".equalsIgnoreCase(c.getString(iExt));
            }
        } catch (Exception ignored) {
            // Tasker not installed or query denied
        }
        return new TaskerState(installed, enabled, extAccess);
    }

    /** Returns live tasks from Tasker when External Access is enabled; empty list otherwise. */
    static List<TaskerTask> queryTasks(Context ctx) {
        List<TaskerTask> out = new ArrayList<>();
        try (Cursor c = ctx.getContentResolver().query(URI_TASKS, null, null, null, null)) {
            if (c == null) return out;
            int iName = c.getColumnIndex("name");
            int iProj = c.getColumnIndex("project_name");
            while (c.moveToNext()) {
                String name = iName >= 0 ? c.getString(iName) : null;
                String proj = iProj >= 0 ? c.getString(iProj) : "";
                if (name != null && !name.trim().isEmpty()) {
                    out.add(new TaskerTask(name.trim(), proj));
                }
            }
        } catch (Exception ignored) {
            // External access off or permission not granted
        }
        Collections.sort(out, (a, b) -> {
            int p = a.project.compareToIgnoreCase(b.project);
            return p != 0 ? p : a.name.compareToIgnoreCase(b.name);
        });
        return out;
    }
}
