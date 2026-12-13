package dev.larkbridge.journal;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Live Tasker task discovery (via Tasker's ContentProvider when External Access + PERMISSION_RUN_TASKS
 * are enabled) paired with lightweight metadata for known Car Commands tasks.
 */
final class TaskCatalog {
    static final String ACTION_TASK_SELECT = "net.dinglisch.android.tasker.ACTION_TASK_SELECT";
    static final String ACTION_OPEN_PREFS = "net.dinglisch.android.tasker.ACTION_OPEN_PREFS";
    private static final Uri URI_TASKS = Uri.parse("content://net.dinglisch.android.tasker/tasks");
    private static final Uri URI_PREFS = Uri.parse("content://net.dinglisch.android.tasker/prefs");

    enum Tone { PRIMARY, TEAL, AMBER, TERTIARY, CORAL, NEUTRAL }

    static final class Preset {
        final String task;
        final String defaultLabel;
        final int iconRes;
        final Tone tone;
        final boolean supportsTerm;
        final List<String> quickTerms;

        Preset(String task, String defaultLabel, int iconRes, Tone tone, boolean supportsTerm,
                String... quickTerms) {
            this.task = task;
            this.defaultLabel = defaultLabel;
            this.iconRes = iconRes;
            this.tone = tone;
            this.supportsTerm = supportsTerm;
            this.quickTerms = Arrays.asList(quickTerms);
        }
    }

    static final class Visual {
        final int iconRes;
        final Tone tone;

        Visual(int iconRes, Tone tone) {
            this.iconRes = iconRes;
            this.tone = tone;
        }
    }

    static final class TaskerTask {
        final String name;
        final String project;

        TaskerTask(String name, String project) {
            this.name = name;
            this.project = project == null ? "" : project.trim();
        }
    }

    static final class TaskerSnapshot {
        final boolean installed;
        final boolean enabled;
        final boolean externalAccess;
        final List<TaskerTask> tasks;
        final Map<String, String> projectByTaskLower;
        final Set<String> namesLower;

        TaskerSnapshot(boolean installed, boolean enabled, boolean externalAccess,
                List<TaskerTask> tasks) {
            this.installed = installed;
            this.enabled = enabled;
            this.externalAccess = externalAccess;
            this.tasks = Collections.unmodifiableList(tasks);
            Map<String, String> proj = new HashMap<>();
            Set<String> names = new HashSet<>();
            for (TaskerTask t : tasks) {
                String k = t.name.toLowerCase(Locale.US);
                names.add(k);
                proj.put(k, t.project);
            }
            this.projectByTaskLower = Collections.unmodifiableMap(proj);
            this.namesLower = Collections.unmodifiableSet(names);
        }

        boolean hasLiveTasks() {
            return externalAccess && !tasks.isEmpty();
        }

        boolean isKnownMissing(String taskName) {
            if (!hasLiveTasks() || taskName == null || taskName.trim().isEmpty()) return false;
            return !namesLower.contains(taskName.trim().toLowerCase(Locale.US));
        }

        String projectFor(String taskName) {
            if (taskName == null || taskName.trim().isEmpty()) return "";
            String p = projectByTaskLower.get(taskName.trim().toLowerCase(Locale.US));
            return p == null ? "" : p;
        }

        /** Groups live tasks by project, pinning Car Commands / Car projects to the top. */
        Map<String, List<TaskerTask>> groupedByProject(String filter) {
            String q = filter == null ? "" : filter.trim().toLowerCase(Locale.US);
            List<TaskerTask> filtered = new ArrayList<>();
            for (TaskerTask t : tasks) {
                if ("Car Cmd Remote".equalsIgnoreCase(t.name)) continue;
                if (!q.isEmpty() && !t.name.toLowerCase(Locale.US).contains(q)
                        && !t.project.toLowerCase(Locale.US).contains(q)) {
                    continue;
                }
                filtered.add(t);
            }
            Collections.sort(filtered, (a, b) -> {
                int pa = projectRank(a.project);
                int pb = projectRank(b.project);
                if (pa != pb) return Integer.compare(pa, pb);
                int pc = a.project.compareToIgnoreCase(b.project);
                return pc != 0 ? pc : a.name.compareToIgnoreCase(b.name);
            });
            Map<String, List<TaskerTask>> out = new LinkedHashMap<>();
            for (TaskerTask t : filtered) {
                String key = t.project.isEmpty() ? "Tasks" : t.project;
                out.computeIfAbsent(key, k -> new ArrayList<>()).add(t);
            }
            return out;
        }

        /** Quick-pick task chips: live Car Commands tasks first, else top live tasks, else presets. */
        List<String> quickChipTasks() {
            List<String> out = new ArrayList<>();
            if (hasLiveTasks()) {
                // Prioritize Car Commands / Car / Lark / Voice projects (real tasks on this phone)
                for (Map.Entry<String, List<TaskerTask>> e : groupedByProject("").entrySet()) {
                    if (projectRank(e.getKey()) < 10) {
                        for (TaskerTask t : e.getValue()) {
                            if (!out.contains(t.name)) out.add(t.name);
                        }
                    }
                }
                if (out.isEmpty()) {
                    for (TaskerTask t : tasks) {
                        if ("Car Cmd Remote".equalsIgnoreCase(t.name)) continue;
                        if (!out.contains(t.name)) out.add(t.name);
                        if (out.size() >= 6) break;
                    }
                }
            } else {
                for (Preset p : PRESETS) out.add(p.task);
            }
            return out;
        }

        private static int projectRank(String proj) {
            String l = proj == null ? "" : proj.toLowerCase(Locale.US);
            if (l.contains("car command")) return 0;
            if (l.contains("car")) return 1;
            if (l.contains("lark")) return 2;
            if (l.contains("voice")) return 3;
            return 10;
        }
    }

    static final List<Preset> PRESETS = Collections.unmodifiableList(Arrays.asList(
            new Preset("Navigate Nearest", "Nearest", R.drawable.ic_place, Tone.PRIMARY, true,
                    "Dunkin", "Wawa", "Costco", "Starbucks", "Target", "CVS"),
            new Preset("Navigate Home", "Navigate Home", R.drawable.ic_home, Tone.PRIMARY, false),
            new Preset("Cheapest Gas", "Cheapest Gas", R.drawable.ic_gas, Tone.AMBER, false),
            new Preset("Hotspot On", "Hotspot On", R.drawable.ic_hotspot, Tone.TEAL, false),
            new Preset("Hotspot Off", "Hotspot Off", R.drawable.ic_hotspot_off, Tone.NEUTRAL, false),
            new Preset("Play Liked Music", "Play Liked Music", R.drawable.ic_music, Tone.TERTIARY, false)
    ));

    private TaskCatalog() {}

    static Preset findPreset(String task) {
        String t = task == null ? "" : task.trim();
        for (Preset p : PRESETS) {
            if (p.task.equalsIgnoreCase(t)) return p;
        }
        return null;
    }

    static Visual visualForTask(String task) {
        if (task == null || task.trim().isEmpty()) {
            return new Visual(R.drawable.ic_radio, Tone.NEUTRAL);
        }
        Preset p = findPreset(task);
        if (p != null) return new Visual(p.iconRes, p.tone);
        return new Visual(R.drawable.ic_bolt, Tone.PRIMARY);
    }

    static Visual visualFor(CommandMap.Cmd cmd) {
        if (cmd == null) return new Visual(R.drawable.ic_dialpad, Tone.NEUTRAL);
        if (cmd.n == J.ACTION_JOURNAL) return new Visual(R.drawable.ic_mic, Tone.CORAL);
        if (cmd.n == J.ACTION_PLAN) return new Visual(R.drawable.ic_list, Tone.CORAL);
        if (cmd.n == J.ACTION_ASSIST) return new Visual(R.drawable.ic_mic, Tone.PRIMARY);
        if (cmd.n == J.ACTION_JOURNAL_END) return new Visual(R.drawable.ic_lock, Tone.NEUTRAL);
        return visualForTask(cmd.task);
    }

    static String suggestLabel(String task, String term) {
        String t = task == null ? "" : task.trim();
        String q = term == null ? "" : term.trim();
        if ("Navigate Nearest".equalsIgnoreCase(t)) {
            return q.isEmpty() ? "Nearest Place" : "Nearest " + titleCase(q);
        }
        Preset p = findPreset(t);
        if (p != null && !p.defaultLabel.isEmpty()) return p.defaultLabel;
        return t;
    }

    static String titleCase(String s) {
        if (s == null || s.isEmpty()) return "";
        String[] parts = s.trim().split("\\s+");
        StringBuilder out = new StringBuilder();
        for (String w : parts) {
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

    /** Reads Tasker preferences and live task list in one background-safe pass. */
    static TaskerSnapshot loadSnapshot(Context ctx) {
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

        List<TaskerTask> tasks = new ArrayList<>();
        if (extAccess) {
            try (Cursor c = ctx.getContentResolver().query(URI_TASKS, null, null, null, null)) {
                if (c != null) {
                    int iName = c.getColumnIndex("name");
                    int iProj = c.getColumnIndex("project_name");
                    while (c.moveToNext()) {
                        String name = iName >= 0 ? c.getString(iName) : null;
                        String proj = iProj >= 0 ? c.getString(iProj) : "";
                        if (name != null && !name.trim().isEmpty()) {
                            tasks.add(new TaskerTask(name.trim(), proj));
                        }
                    }
                }
            } catch (Exception ignored) {
                // Permission not granted or provider unavailable
            }
        }
        return new TaskerSnapshot(installed, enabled, extAccess, tasks);
    }
}
