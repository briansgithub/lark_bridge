package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.app.Dialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * Car voice-command hub for (area) 555-0100..0199:
 * - Live Google Contacts sync status & ready-contact detection (e.g. slots 13-20).
 * - Searchable card list (Configured / Ready contacts / All 00-99) + 10x10 visual Number Map.
 * - Material 3 Modal Bottom Sheet editor with interactive phone-slot picker, visual Tasker task
 *   selector, live Tasker picker integration, place quick-chips, smart auto-labeling, and Undo.
 */
final class CommandsView {
    interface Host {
        void requestContactsPermission();
        void launchTaskerPicker(TaskPickCallback cb);
        void showSnackbar(String msg, String actionLabel, Runnable action);
        void onBackPressedFromCommands();
        void onCommandsChanged();
    }

    interface TaskPickCallback {
        void onTaskPicked(String taskName);
    }

    private enum Filter { CONFIGURED, READY, ALL }

    private final Activity act;
    private final Ui.Palette p;
    private final Host host;
    private final boolean showBackButton;

    private final FrameLayout root;
    private TextView areaChipText;
    private FrameLayout viewToggleBtn;
    private ImageView viewToggleIcon;

    private LinearLayout syncCard;
    private LinearLayout searchBarWrap;
    private EditText searchInput;
    private View searchClear;
    private LinearLayout filterChipsRow;
    private LinearLayout listContainer;
    private LinearLayout fab;

    private Filter filter = Filter.CONFIGURED;
    private boolean gridMode = false;
    private String query = "";
    private boolean syncing = false;
    private ContactsSync.SyncReport syncReport;

    CommandsView(Activity act, Host host, boolean showBackButton) {
        this.act = act;
        this.p = Ui.palette(act);
        this.host = host;
        this.showBackButton = showBackButton;

        root = new FrameLayout(act);
        root.setBackgroundColor(p.surface);

        LinearLayout col = new LinearLayout(act);
        col.setOrientation(LinearLayout.VERTICAL);

        col.addView(buildTopBar());

        ScrollView scroll = new ScrollView(act);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 16), Ui.dp(act, 4), Ui.dp(act, 16), Ui.dp(act, 92));

        syncCard = new LinearLayout(act);
        syncCard.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        slp.bottomMargin = Ui.dp(act, 12);
        body.addView(syncCard, slp);

        searchBarWrap = buildSearchBar();
        body.addView(searchBarWrap);

        HorizontalScrollView chipScroll = new HorizontalScrollView(act);
        chipScroll.setHorizontalScrollBarEnabled(false);
        chipScroll.setPadding(0, Ui.dp(act, 10), 0, Ui.dp(act, 10));
        filterChipsRow = new LinearLayout(act);
        filterChipsRow.setOrientation(LinearLayout.HORIZONTAL);
        chipScroll.addView(filterChipsRow);
        body.addView(chipScroll);

        listContainer = new LinearLayout(act);
        listContainer.setOrientation(LinearLayout.VERTICAL);
        body.addView(listContainer);

        scroll.addView(body, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        col.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        root.addView(col, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Extended Material 3 FAB
        fab = Ui.pillButton(act, "Assign number", R.drawable.ic_add,
                p.primaryContainer, p.onPrimaryContainer, 0, p.ripple, 54,
                v -> openEditor(null, CommandMap.firstFree(act, readySlots())));
        fab.setBackground(Ui.ripple(act, p.primaryContainer, p.ripple, 16f));
        fab.setElevation(Ui.dpf(act, 6));
        fab.setPadding(Ui.dp(act, 18), Ui.dp(act, 14), Ui.dp(act, 22), Ui.dp(act, 14));
        FrameLayout.LayoutParams fabLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.END);
        fabLp.rightMargin = Ui.dp(act, 16);
        fabLp.bottomMargin = Ui.dp(act, 16);
        root.addView(fab, fabLp);
    }

    View view() { return root; }

    void refresh() {
        updateAreaChip();
        renderSyncCard();
        renderFilterChips();
        renderContent();
        inspectContactsAsync();
    }

    void onContactsPermissionGranted() {
        syncContactsNow();
    }

    private Set<Integer> readySlots() {
        return syncReport == null ? Collections.emptySet() : syncReport.readyUnassignedSlots;
    }

    // ---------------------------------------------------------------- top bar & search

    private View buildTopBar() {
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(Ui.dp(act, showBackButton ? 8 : 18), Ui.dp(act, 10), Ui.dp(act, 10), Ui.dp(act, 8));

        if (showBackButton) {
            bar.addView(Ui.iconButton(act, p, R.drawable.ic_back, p.onSurface,
                    Color.TRANSPARENT, "Back", v -> host.onBackPressedFromCommands()));
        }

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        if (showBackButton) titles.setPadding(Ui.dp(act, 4), 0, 0, 0);
        titles.addView(Ui.text(act, "Car Commands", 21f, p.onSurface, Ui.SANS_MEDIUM));

        // Tappable area-code pill
        LinearLayout areaPill = new LinearLayout(act);
        areaPill.setOrientation(LinearLayout.HORIZONTAL);
        areaPill.setGravity(Gravity.CENTER_VERTICAL);
        areaPill.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 8f));
        areaPill.setPadding(0, Ui.dp(act, 2), Ui.dp(act, 6), Ui.dp(act, 2));
        areaChipText = Ui.text(act, "(" + CommandMap.areaCode(act) + ") 555-0100 – 0199",
                12.5f, p.primary, Ui.MONO);
        areaPill.addView(areaChipText);
        ImageView tune = Ui.icon(act, R.drawable.ic_tune, 14, p.primary);
        ((LinearLayout.LayoutParams) tune.getLayoutParams()).leftMargin = Ui.dp(act, 6);
        areaPill.addView(tune);
        areaPill.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            openAreaCodeSheet();
        });
        titles.addView(areaPill, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        bar.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        // Grid / List toggle button
        viewToggleBtn = new FrameLayout(act);
        int sz = Ui.dp(act, 42);
        viewToggleBtn.setLayoutParams(new LinearLayout.LayoutParams(sz, sz));
        viewToggleBtn.setBackground(Ui.ripple(act, p.surfaceContainer, p.ripple, 21f));
        viewToggleBtn.setContentDescription("Toggle 00-99 map view");
        viewToggleIcon = new ImageView(act);
        viewToggleIcon.setImageResource(R.drawable.ic_grid);
        viewToggleIcon.setImageTintList(ColorStateList.valueOf(p.onSurface));
        viewToggleBtn.addView(viewToggleIcon, new FrameLayout.LayoutParams(
                Ui.dp(act, 20), Ui.dp(act, 20), Gravity.CENTER));
        viewToggleBtn.setOnClickListener(v -> {
            Ui.tick(v);
            gridMode = !gridMode;
            updateViewToggle();
            renderContent();
        });
        LinearLayout.LayoutParams tlp = (LinearLayout.LayoutParams) viewToggleBtn.getLayoutParams();
        tlp.rightMargin = Ui.dp(act, 4);
        bar.addView(viewToggleBtn, tlp);

        bar.addView(Ui.iconButton(act, p, R.drawable.ic_help, p.onSurfaceVariant,
                Color.TRANSPARENT, "How car voice commands work", v -> openHelpSheet()));
        return bar;
    }

    private void updateAreaChip() {
        if (areaChipText != null) {
            areaChipText.setText("(" + CommandMap.areaCode(act) + ") 555-0100 – 0199");
        }
    }

    private void updateViewToggle() {
        viewToggleIcon.setImageResource(gridMode ? R.drawable.ic_list : R.drawable.ic_grid);
        viewToggleIcon.setImageTintList(ColorStateList.valueOf(
                gridMode ? p.onSecondaryContainer : p.onSurface));
        viewToggleBtn.setBackground(Ui.ripple(act,
                gridMode ? p.secondaryContainer : p.surfaceContainer, p.ripple, 21f));
        searchBarWrap.setVisibility(gridMode ? View.GONE : View.VISIBLE);
        ((View) filterChipsRow.getParent()).setVisibility(gridMode ? View.GONE : View.VISIBLE);
    }

    private LinearLayout buildSearchBar() {
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(Ui.roundBg(act, p.surfaceContainer, 24f));
        bar.setMinimumHeight(Ui.dp(act, 46));
        bar.setPadding(Ui.dp(act, 14), 0, Ui.dp(act, 8), 0);

        ImageView ic = Ui.icon(act, R.drawable.ic_search, 19, p.onSurfaceVariant);
        ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 10);
        bar.addView(ic);

        searchInput = new EditText(act);
        searchInput.setBackground(null);
        searchInput.setHint("Search 00–99, label, or Tasker task…");
        searchInput.setHintTextColor(Ui.withAlpha(p.onSurfaceVariant, 165));
        searchInput.setTextColor(p.onSurface);
        searchInput.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        searchInput.setTypeface(Ui.SANS);
        searchInput.setSingleLine(true);
        searchInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        searchInput.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                query = s == null ? "" : s.toString().trim();
                searchClear.setVisibility(query.isEmpty() ? View.GONE : View.VISIBLE);
                renderContent();
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        bar.addView(searchInput, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        searchClear = Ui.iconButton(act, p, R.drawable.ic_close, p.onSurfaceVariant,
                Color.TRANSPARENT, "Clear search", v -> searchInput.setText(""));
        searchClear.setVisibility(View.GONE);
        bar.addView(searchClear);
        return bar;
    }

    // ---------------------------------------------------------------- sync status banner

    private void inspectContactsAsync() {
        new Thread(() -> {
            ContactsSync.SyncReport r = ContactsSync.inspect(act);
            act.runOnUiThread(() -> {
                syncReport = r;
                renderSyncCard();
                renderFilterChips();
                renderContent();
            });
        }, "contacts-inspect").start();
    }

    private void syncContactsNow() {
        if (act.checkSelfPermission(Manifest.permission.WRITE_CONTACTS) != PackageManager.PERMISSION_GRANTED
                || act.checkSelfPermission(Manifest.permission.READ_CONTACTS) != PackageManager.PERMISSION_GRANTED) {
            host.requestContactsPermission();
            return;
        }
        if (syncing) return;
        syncing = true;
        renderSyncCard();
        new Thread(() -> {
            String result = ContactsSync.run(act);
            ContactsSync.SyncReport report = ContactsSync.inspect(act);
            act.runOnUiThread(() -> {
                syncing = false;
                syncReport = report;
                renderSyncCard();
                renderFilterChips();
                renderContent();
                host.showSnackbar(result, null, null);
                host.onCommandsChanged();
            });
        }, "contacts-sync").start();
    }

    private void renderSyncCard() {
        syncCard.removeAllViews();
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(Ui.dp(act, 14), Ui.dp(act, 11), Ui.dp(act, 12), Ui.dp(act, 11));

        if (syncing) {
            row.setBackground(Ui.roundBg(act, p.secondaryContainer, 18f));
            ImageView ic = Ui.icon(act, R.drawable.ic_sync, 19, p.onSecondaryContainer);
            ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 10);
            row.addView(ic);
            row.addView(Ui.text(act, "Syncing Google Contacts…", 13.5f, p.onSecondaryContainer, Ui.SANS_MEDIUM));
            syncCard.addView(row);
            return;
        }

        if (syncReport == null || !syncReport.hasPermission) {
            row.setBackground(Ui.roundStrokeBg(act, p.surfaceLow,
                    Ui.withAlpha(p.outlineVariant, 110), 0.75f, 18f));
            ImageView ic = Ui.icon(act, R.drawable.ic_sync, 19, p.primary);
            ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 12);
            row.addView(ic);
            LinearLayout textCol = new LinearLayout(act);
            textCol.setOrientation(LinearLayout.VERTICAL);
            textCol.addView(Ui.text(act, "Google Contacts sync", 14f, p.onSurface, Ui.SANS_MEDIUM));
            textCol.addView(Ui.text(act, "Keep \"NN Label\" contacts updated for your car", 12f,
                    p.onSurfaceVariant, Ui.SANS));
            row.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(Ui.pillButton(act, "Sync", R.drawable.ic_sync,
                    p.primaryContainer, p.onPrimaryContainer, 0, p.ripple, 36, v -> syncContactsNow()));
            syncCard.addView(row);
            return;
        }

        int pending = syncReport.pendingCount();
        if (pending > 0) {
            row.setBackground(Ui.roundStrokeBg(act, p.primaryContainer,
                    Ui.withAlpha(p.primary, 90), 1f, 18f));
            ImageView ic = Ui.icon(act, R.drawable.ic_sync, 20, p.onPrimaryContainer);
            ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 12);
            row.addView(ic);

            LinearLayout textCol = new LinearLayout(act);
            textCol.setOrientation(LinearLayout.VERTICAL);
            String title = pending == 1 ? "1 contact change ready" : pending + " contact changes ready";
            textCol.addView(Ui.text(act, title, 14f, p.onPrimaryContainer, Ui.SANS_MEDIUM));
            StringBuilder detail = new StringBuilder();
            if (!syncReport.toCreate.isEmpty()) {
                int c = syncReport.toCreate.size();
                detail.append(c).append(c == 1 ? " new contact" : " new");
            }
            if (!syncReport.toRename.isEmpty()) {
                if (detail.length() > 0) detail.append(" · ");
                int r = syncReport.toRename.size();
                detail.append(r).append(r == 1 ? " rename" : " renames");
            }
            textCol.addView(Ui.text(act, detail.toString(), 12.5f,
                    Ui.withAlpha(p.onPrimaryContainer, 215), Ui.SANS));
            LinearLayout.LayoutParams tclp = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            tclp.rightMargin = Ui.dp(act, 10);
            row.addView(textCol, tclp);

            LinearLayout btn = Ui.pillButton(act, "Sync now", 0, p.primary, p.onPrimary, 0,
                    Ui.withAlpha(p.onPrimary, 50), 38, v -> syncContactsNow());
            row.addView(btn);
            syncCard.addView(row);
        } else {
            row.setBackground(Ui.roundBg(act, p.statusOkContainer, 16f));
            ImageView ic = Ui.icon(act, R.drawable.ic_check, 18, p.statusOk);
            ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 10);
            row.addView(ic);
            String sub = syncReport.totalExisting + " car contacts in sync"
                    + (syncReport.readyUnassignedSlots.isEmpty() ? ""
                    : " · " + syncReport.readyUnassignedSlots.size() + " ready to claim");
            TextView tv = Ui.text(act, sub, 13f, p.statusOk, Ui.SANS_MEDIUM);
            tv.setSingleLine(true);
            tv.setEllipsize(TextUtils.TruncateAt.END);
            row.addView(tv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(Ui.iconButton(act, p, R.drawable.ic_sync, p.statusOk,
                    Color.TRANSPARENT, "Sync contacts", v -> syncContactsNow()));
            syncCard.addView(row);
        }
    }

    // ---------------------------------------------------------------- filter chips

    private void renderFilterChips() {
        filterChipsRow.removeAllViews();
        int configuredCount = CommandMap.load(act).size();
        int readyCount = readySlots().size();

        addChip("Configured · " + configuredCount, filter == Filter.CONFIGURED, 0, () -> {
            filter = Filter.CONFIGURED;
            renderFilterChips();
            renderContent();
        });
        if (readyCount > 0) {
            addChip("Ready contacts · " + readyCount, filter == Filter.READY, 0, () -> {
                filter = Filter.READY;
                renderFilterChips();
                renderContent();
            });
        } else if (filter == Filter.READY) {
            filter = Filter.CONFIGURED;
        }
        addChip("All 00–99", filter == Filter.ALL, 0, () -> {
            filter = Filter.ALL;
            renderFilterChips();
            renderContent();
        });
    }

    private void addChip(String label, boolean selected, int iconRes, Runnable onClick) {
        LinearLayout chip = Ui.filterChip(act, p, label, selected, iconRes, v -> onClick.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = Ui.dp(act, 8);
        filterChipsRow.addView(chip, lp);
    }

    // ---------------------------------------------------------------- main content (List or 00-99 Map)

    private void renderContent() {
        listContainer.removeAllViews();
        if (gridMode) {
            renderNumberMap();
        } else {
            renderCardList();
        }
    }

    private void renderCardList() {
        Map<Integer, CommandMap.Cmd> map = CommandMap.loadMap(act);
        Set<Integer> ready = readySlots();
        String q = query.toLowerCase(Locale.US);

        List<Integer> slots = new ArrayList<>();
        if (!q.isEmpty()) {
            // Search across all 00..99 so searching "15" or "555-0115" finds open slots too!
            for (int n = CommandMap.FIRST; n <= CommandMap.LAST; n++) {
                CommandMap.Cmd c = map.get(n);
                String num2 = CommandMap.two(n);
                String full = CommandMap.formatShortPhone(n);
                if (c != null) {
                    if (num2.contains(q) || full.contains(q)
                            || c.label.toLowerCase(Locale.US).contains(q)
                            || c.task.toLowerCase(Locale.US).contains(q)
                            || c.term.toLowerCase(Locale.US).contains(q)
                            || c.what().toLowerCase(Locale.US).contains(q)) {
                        slots.add(n);
                    }
                } else if (num2.equals(q) || full.contains(q)
                        || ("unassigned".contains(q) && ready.contains(n))) {
                    slots.add(n);
                }
            }
        } else if (filter == Filter.CONFIGURED) {
            for (CommandMap.Cmd c : CommandMap.load(act)) slots.add(c.n);
        } else if (filter == Filter.READY) {
            slots.addAll(new TreeSet<>(ready));
        } else {
            for (int n = CommandMap.FIRST; n <= CommandMap.LAST; n++) slots.add(n);
        }

        if (slots.isEmpty()) {
            LinearLayout empty = new LinearLayout(act);
            empty.setOrientation(LinearLayout.VERTICAL);
            empty.setGravity(Gravity.CENTER_HORIZONTAL);
            empty.setPadding(Ui.dp(act, 24), Ui.dp(act, 42), Ui.dp(act, 24), Ui.dp(act, 24));
            empty.addView(Ui.icon(act, R.drawable.ic_search, 36, Ui.withAlpha(p.onSurfaceVariant, 140)));
            TextView t = Ui.text(act, "No matching phone numbers", 16f, p.onSurface, Ui.SANS_MEDIUM);
            t.setPadding(0, Ui.dp(act, 12), 0, Ui.dp(act, 4));
            empty.addView(t);
            empty.addView(Ui.text(act, "Try a two-digit number (00–99), label, or Tasker task.",
                    13f, p.onSurfaceVariant, Ui.SANS));
            listContainer.addView(empty);
            return;
        }

        for (int n : slots) {
            CommandMap.Cmd cmd = map.get(n);
            View row = cmd != null ? buildAssignedRow(cmd) : buildAvailableRow(n, ready.contains(n));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = Ui.dp(act, 9);
            listContainer.addView(row, lp);
        }
    }

    private View buildAssignedRow(CommandMap.Cmd cmd) {
        boolean fixed = CommandMap.isFixed(cmd.n);
        TaskCatalog.Visual vis = TaskCatalog.visualFor(cmd);
        int toneFg = p.toneFg(vis.tone);
        int toneBg = p.toneBg(vis.tone);

        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setBackground(Ui.rippleStroke(act, fixed ? p.surfaceContainer : p.surfaceLow,
                Ui.withAlpha(p.outlineVariant, p.dark ? 80 : 105), 0.75f, p.ripple, 20f));
        card.setPadding(Ui.dp(act, 14), Ui.dp(act, 13), Ui.dp(act, 12), Ui.dp(act, 13));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            if (fixed) {
                host.showSnackbar(
                        cmd.n == J.ACTION_JOURNAL
                                ? CommandMap.formatShortPhone(J.ACTION_JOURNAL)
                                        + " starts the built-in voice journal (fixed in bridge firmware)"
                                : CommandMap.formatShortPhone(J.ACTION_JOURNAL_END)
                                        + " ends a voice journal session (reserved in bridge firmware)",
                        null, null);
            } else {
                openEditor(cmd, cmd.n);
            }
        });

        // Distinctive 2-digit number badge
        LinearLayout badge = new LinearLayout(act);
        badge.setOrientation(LinearLayout.VERTICAL);
        badge.setGravity(Gravity.CENTER);
        int bsz = Ui.dp(act, 52);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(bsz, bsz);
        blp.rightMargin = Ui.dp(act, 14);
        badge.setBackground(Ui.roundBg(act, toneBg, 16f));
        TextView prefix = Ui.text(act, "01", 9.5f, Ui.withAlpha(toneFg, 175), Ui.MONO);
        prefix.setIncludeFontPadding(false);
        prefix.setGravity(Gravity.CENTER);
        TextView digits = Ui.text(act, CommandMap.two(cmd.n), 18.5f, toneFg, Ui.MONO_BOLD);
        digits.setIncludeFontPadding(false);
        digits.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams wrapCenter = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badge.addView(prefix, wrapCenter);
        badge.addView(digits, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(badge, blp);

        // Middle details
        LinearLayout mid = new LinearLayout(act);
        mid.setOrientation(LinearLayout.VERTICAL);

        LinearLayout titleRow = new LinearLayout(act);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView label = Ui.text(act, cmd.label, 16f, p.onSurface, Ui.SANS_MEDIUM);
        label.setSingleLine(true);
        label.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(label, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (fixed) {
            TextView lockPill = Ui.pillBadge(act, "Built-in", p.onSurfaceVariant, p.surfaceHigh);
            LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            llp.leftMargin = Ui.dp(act, 6);
            titleRow.addView(lockPill, llp);
        } else if (syncReport != null && syncReport.hasPermission && syncReport.needsSync(cmd.n)) {
            TextView unsynced = Ui.pillBadge(act, "Sync", p.statusWarn, p.statusWarnContainer);
            LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            ulp.leftMargin = Ui.dp(act, 6);
            titleRow.addView(unsynced, ulp);
        }
        mid.addView(titleRow);

        // Action + optional term line
        LinearLayout actionRow = new LinearLayout(act);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setGravity(Gravity.CENTER_VERTICAL);
        actionRow.setPadding(0, Ui.dp(act, 4), 0, Ui.dp(act, 3));

        ImageView aIcon = Ui.icon(act, vis.iconRes, 15, fixed || cmd.task.isEmpty() ? p.onSurfaceVariant : toneFg);
        ((LinearLayout.LayoutParams) aIcon.getLayoutParams()).rightMargin = Ui.dp(act, 6);
        actionRow.addView(aIcon);

        String taskText = fixed ? cmd.what() : (cmd.task.isEmpty() ? "Relay broadcast only" : cmd.task);
        TextView taskTv = Ui.text(act, taskText, 13.5f,
                fixed || cmd.task.isEmpty() ? p.onSurfaceVariant : p.onSurface, Ui.SANS);
        taskTv.setSingleLine(true);
        taskTv.setEllipsize(TextUtils.TruncateAt.END);
        actionRow.addView(taskTv, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        if (!fixed && !cmd.term.isEmpty()) {
            TextView termPill = Ui.pillBadge(act, cmd.term, toneFg, toneBg);
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = Ui.dp(act, 7);
            actionRow.addView(termPill, tlp);
        }
        mid.addView(actionRow);

        // Formatted phone number line
        TextView phone = Ui.text(act, CommandMap.formatPhone(act, cmd.n), 11.5f,
                Ui.withAlpha(p.onSurfaceVariant, 200), Ui.MONO);
        mid.addView(phone);

        card.addView(mid, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        ImageView trailing = Ui.icon(act, fixed ? R.drawable.ic_lock : R.drawable.ic_chevron_right,
                19, Ui.withAlpha(p.onSurfaceVariant, 170));
        ((LinearLayout.LayoutParams) trailing.getLayoutParams()).leftMargin = Ui.dp(act, 6);
        card.addView(trailing);

        return card;
    }

    private View buildAvailableRow(int n, boolean contactReady) {
        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setBackground(Ui.rippleStroke(act, Color.TRANSPARENT,
                contactReady ? Ui.withAlpha(p.primary, 130) : Ui.withAlpha(p.outlineVariant, 120),
                contactReady ? 1.1f : 0.75f, p.ripple, 18f));
        card.setPadding(Ui.dp(act, 14), Ui.dp(act, 11), Ui.dp(act, 14), Ui.dp(act, 11));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            openEditor(null, n);
        });

        FrameLayout badge = new FrameLayout(act);
        int bsz = Ui.dp(act, 44);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(bsz, bsz);
        blp.rightMargin = Ui.dp(act, 14);
        badge.setBackground(Ui.roundStrokeBg(act,
                contactReady ? Ui.withAlpha(p.primaryContainer, 120) : p.surfaceLow,
                contactReady ? p.primary : p.outlineVariant, 1f, 14f));
        TextView num = Ui.text(act, CommandMap.two(n), 15.5f,
                contactReady ? p.primary : p.onSurfaceVariant, Ui.MONO_BOLD);
        badge.addView(num, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        card.addView(badge, blp);

        LinearLayout mid = new LinearLayout(act);
        mid.setOrientation(LinearLayout.VERTICAL);
        LinearLayout top = new LinearLayout(act);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(Ui.text(act, CommandMap.formatPhone(act, n), 14.5f, p.onSurface, Ui.MONO));
        if (contactReady) {
            TextView readyPill = Ui.pillBadge(act, "Contact ready", p.statusOk, p.statusOkContainer);
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rlp.leftMargin = Ui.dp(act, 8);
            top.addView(readyPill, rlp);
        }
        mid.addView(top);
        mid.addView(Ui.text(act,
                contactReady ? "Unassigned contact in Google Contacts · tap to map" : "Available slot · tap to map",
                12f, p.onSurfaceVariant, Ui.SANS));
        card.addView(mid, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        card.addView(Ui.icon(act, R.drawable.ic_add, 20, contactReady ? p.primary : p.onSurfaceVariant));
        return card;
    }

    // ---------------------------------------------------------------- 00-99 Visual Number Map

    private void renderNumberMap() {
        Map<Integer, CommandMap.Cmd> map = CommandMap.loadMap(act);
        Set<Integer> ready = readySlots();

        int tasks = 0, relay = 0;
        for (CommandMap.Cmd c : map.values()) {
            if (CommandMap.isFixed(c.n)) continue;
            if (c.task.isEmpty()) relay++;
            else tasks++;
        }

        // Summary + Legend card
        LinearLayout legendCard = Ui.card(act, p, p.surfaceLow, 18f);
        legendCard.setPadding(Ui.dp(act, 14), Ui.dp(act, 12), Ui.dp(act, 14), Ui.dp(act, 12));
        LinearLayout.LayoutParams lclp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lclp.bottomMargin = Ui.dp(act, 12);

        TextView head = Ui.text(act,
                "All 100 phone numbers (555-0100 – 0199) · Tap any slot",
                13.5f, p.onSurface, Ui.SANS_MEDIUM);
        legendCard.addView(head);

        LinearLayout dots = new LinearLayout(act);
        dots.setOrientation(LinearLayout.HORIZONTAL);
        dots.setPadding(0, Ui.dp(act, 8), 0, 0);
        dots.addView(legendItem(p.primaryContainer, p.primary, tasks + " tasks"));
        dots.addView(legendItem(p.catCoralContainer, p.catCoral, "2 built-in"));
        if (relay > 0) dots.addView(legendItem(p.surfaceHigh, p.onSurfaceVariant, relay + " relay"));
        if (!ready.isEmpty()) dots.addView(legendItem(Color.TRANSPARENT, p.primary, ready.size() + " ready"));
        legendCard.addView(dots);
        listContainer.addView(legendCard, lclp);

        // 10x10 tactile slot matrix
        LinearLayout matrix = buildSlotGrid(map, ready, -1, false, n -> {
            CommandMap.Cmd c = map.get(n);
            if (CommandMap.isFixed(n)) {
                host.showSnackbar(
                        n == J.ACTION_JOURNAL
                                ? CommandMap.two(J.ACTION_JOURNAL) + " · Built-in Voice Journal (firmware)"
                                : CommandMap.two(J.ACTION_JOURNAL_END) + " · Reserved Journal End (firmware)",
                        null, null);
            } else {
                openEditor(c, n);
            }
        });
        listContainer.addView(matrix);
    }

    private View legendItem(int fill, int border, String label) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        View dot = new View(act);
        dot.setBackground(Ui.roundStrokeBg(act, fill, border, 1.4f, 4f));
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(Ui.dp(act, 10), Ui.dp(act, 10));
        dlp.rightMargin = Ui.dp(act, 5);
        row.addView(dot, dlp);
        row.addView(Ui.text(act, label, 11.5f, p.onSurfaceVariant, Ui.SANS));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.rightMargin = Ui.dp(act, 14);
        row.setLayoutParams(rlp);
        return row;
    }

    interface IntConsumer { void accept(int value); }

    /** Reusable 10x10 visual grid of 00..99 used in both the main Map view and the Slot Picker modal. */
    private LinearLayout buildSlotGrid(Map<Integer, CommandMap.Cmd> map, Set<Integer> ready,
            int selectedSlot, boolean pickerMode, IntConsumer onPick) {
        LinearLayout grid = new LinearLayout(act);
        grid.setOrientation(LinearLayout.VERTICAL);

        int gap = Ui.dp(act, 4);
        for (int rowIdx = 0; rowIdx < 10; rowIdx++) {
            LinearLayout row = new LinearLayout(act);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setWeightSum(10f);
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rlp.bottomMargin = gap;

            for (int colIdx = 0; colIdx < 10; colIdx++) {
                final int n = rowIdx * 10 + colIdx;
                CommandMap.Cmd c = map.get(n);
                boolean fixed = CommandMap.isFixed(n);
                boolean isSel = n == selectedSlot;
                boolean isReady = ready.contains(n);

                int fill;
                int fg;
                int stroke = 0;
                float strokeDp = 1f;

                if (isSel) {
                    fill = p.primary;
                    fg = p.onPrimary;
                } else if (fixed) {
                    fill = n == J.ACTION_JOURNAL ? p.catCoralContainer : p.surfaceHighest;
                    fg = n == J.ACTION_JOURNAL ? p.catCoral : p.onSurfaceVariant;
                } else if (c != null) {
                    TaskCatalog.Visual vis = TaskCatalog.visualFor(c);
                    fill = c.task.isEmpty() ? p.surfaceHigh : p.toneBg(vis.tone);
                    fg = c.task.isEmpty() ? p.onSurfaceVariant : p.toneFg(vis.tone);
                } else if (isReady) {
                    fill = Ui.withAlpha(p.primaryContainer, 70);
                    fg = p.primary;
                    stroke = Ui.withAlpha(p.primary, 175);
                    strokeDp = 1.2f;
                } else {
                    fill = p.surfaceLow;
                    fg = Ui.withAlpha(p.onSurfaceVariant, 175);
                    stroke = Ui.withAlpha(p.outlineVariant, 80);
                    strokeDp = 0.6f;
                }

                TextView cell = Ui.text(act, CommandMap.two(n), 12.5f, fg,
                        (c != null || isSel || isReady) ? Ui.MONO_BOLD : Ui.MONO);
                cell.setGravity(Gravity.CENTER);
                cell.setMinimumHeight(Ui.dp(act, 38));
                cell.setBackground(stroke != 0
                        ? Ui.rippleStroke(act, fill, stroke, strokeDp, p.ripple, 10f)
                        : Ui.ripple(act, fill, p.ripple, 10f));
                if (pickerMode && fixed) cell.setAlpha(0.45f);
                cell.setOnClickListener(v -> {
                    Ui.tick(v);
                    onPick.accept(n);
                });

                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, Ui.dp(act, 38), 1f);
                if (colIdx < 9) clp.rightMargin = gap;
                row.addView(cell, clp);
            }
            grid.addView(row, rlp);
        }
        return grid;
    }

    // =========================================================================
    // NUMBER-TO-TASK EDITOR MODAL BOTTOM SHEET (Special Focus)
    // =========================================================================

    private void openEditor(CommandMap.Cmd existing, int initialSlot) {
        Map<Integer, CommandMap.Cmd> currentMap = CommandMap.loadMap(act);
        Set<Integer> ready = readySlots();

        final int[] slot = {initialSlot >= 0 ? initialSlot : 13};
        final String[] chosenTask = {existing != null ? existing.task : "Navigate Nearest"};
        final boolean[] customMode = {
                existing != null && !existing.task.isEmpty() && TaskCatalog.findPreset(existing.task) == null
        };
        final boolean[] userEditedLabel = {existing != null && !existing.label.isEmpty()};
        final boolean[] programmaticLabel = {false};

        LinearLayout form = new LinearLayout(act);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(Ui.dp(act, 20), Ui.dp(act, 14), Ui.dp(act, 20), Ui.dp(act, 16));

        // 1. Live Phone & Contact Preview Banner
        LinearLayout previewCard = new LinearLayout(act);
        previewCard.setOrientation(LinearLayout.VERTICAL);
        previewCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                Ui.withAlpha(p.outlineVariant, 95), 0.75f, 20f));
        previewCard.setPadding(Ui.dp(act, 16), Ui.dp(act, 14), Ui.dp(act, 16), Ui.dp(act, 14));

        LinearLayout previewTop = new LinearLayout(act);
        previewTop.setOrientation(LinearLayout.HORIZONTAL);
        previewTop.setGravity(Gravity.CENTER_VERTICAL);

        TextView phoneHero = Ui.text(act, CommandMap.formatPhone(act, slot[0]), 21f, p.primary, Ui.MONO_BOLD);
        previewTop.addView(phoneHero, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView slotStatusPill = Ui.pillBadge(act, "Available", p.statusOk, p.statusOkContainer);
        previewTop.addView(slotStatusPill);
        previewCard.addView(previewTop);

        TextView contactPreview = Ui.text(act, "", 13f, p.onSurfaceVariant, Ui.SANS);
        contactPreview.setPadding(0, Ui.dp(act, 4), 0, 0);
        previewCard.addView(contactPreview);
        form.addView(previewCard);
        form.addView(Ui.spacer(act, 16));

        // 2. Phone Number Slot Selector (Stepper + 00-99 Grid Picker + Quick-Pick Free Slots)
        TextView s1Title = Ui.text(act, "PHONE NUMBER SLOT (00–99)", 11.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
        s1Title.setLetterSpacing(0.08f);
        s1Title.setPadding(Ui.dp(act, 4), 0, 0, Ui.dp(act, 8));
        form.addView(s1Title);

        LinearLayout slotControls = new LinearLayout(act);
        slotControls.setOrientation(LinearLayout.HORIZONTAL);
        slotControls.setGravity(Gravity.CENTER_VERTICAL);

        FrameLayout minusBtn = Ui.iconButton(act, p, R.drawable.ic_minus, p.onSurface,
                p.surfaceHigh, "Previous number", null);
        TextView slotBadge = Ui.text(act, CommandMap.two(slot[0]), 18f, p.onPrimaryContainer, Ui.MONO_BOLD);
        slotBadge.setGravity(Gravity.CENTER);
        slotBadge.setBackground(Ui.ripple(act, p.primaryContainer, p.ripple, 14f));
        slotBadge.setMinimumWidth(Ui.dp(act, 62));
        slotBadge.setMinimumHeight(Ui.dp(act, 42));
        FrameLayout plusBtn = Ui.iconButton(act, p, R.drawable.ic_add, p.onSurface,
                p.surfaceHigh, "Next number", null);

        LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(
                Ui.dp(act, 66), Ui.dp(act, 42));
        sblp.leftMargin = Ui.dp(act, 8);
        sblp.rightMargin = Ui.dp(act, 8);
        slotControls.addView(minusBtn);
        slotControls.addView(slotBadge, sblp);
        slotControls.addView(plusBtn);

        View slotFlex = new View(act);
        slotControls.addView(slotFlex, new LinearLayout.LayoutParams(0, 1, 1f));

        LinearLayout browseAllBtn = Ui.tonalButton(act, p, "00–99 Map", R.drawable.ic_grid, null);
        slotControls.addView(browseAllBtn);
        form.addView(slotControls);

        // Quick-pick horizontal strip of recommended open slots
        HorizontalScrollView quickSlotsScroll = new HorizontalScrollView(act);
        quickSlotsScroll.setHorizontalScrollBarEnabled(false);
        quickSlotsScroll.setPadding(0, Ui.dp(act, 10), 0, 0);
        LinearLayout quickSlotsRow = new LinearLayout(act);
        quickSlotsRow.setOrientation(LinearLayout.HORIZONTAL);
        quickSlotsScroll.addView(quickSlotsRow);
        form.addView(quickSlotsScroll);

        form.addView(Ui.spacer(act, 18));

        // 3. Visual Tasker Action Selector
        LinearLayout s2Header = new LinearLayout(act);
        s2Header.setOrientation(LinearLayout.HORIZONTAL);
        s2Header.setGravity(Gravity.CENTER_VERTICAL);
        TextView s2Title = Ui.text(act, "TASKER ACTION", 11.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
        s2Title.setLetterSpacing(0.08f);
        s2Title.setPadding(Ui.dp(act, 4), 0, 0, 0);
        s2Header.addView(s2Title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TaskCatalog.TaskerState tState = TaskCatalog.inspectTasker(act);
        LinearLayout taskerBtn = Ui.pillButton(act, "Pick from Tasker", R.drawable.ic_bolt,
                p.surfaceHigh, p.primary, 0, p.ripple, 34, null);
        taskerBtn.setPadding(Ui.dp(act, 12), Ui.dp(act, 6), Ui.dp(act, 14), Ui.dp(act, 6));
        if (!tState.installed) taskerBtn.setVisibility(View.GONE);
        s2Header.addView(taskerBtn);
        form.addView(s2Header);
        form.addView(Ui.spacer(act, 10));

        LinearLayout presetGrid = new LinearLayout(act);
        presetGrid.setOrientation(LinearLayout.VERTICAL);
        form.addView(presetGrid);

        // 4. Context-aware parameter fields (Custom task name + Search Term + Place Quick Chips)
        LinearLayout customTaskWrap = new LinearLayout(act);
        customTaskWrap.setOrientation(LinearLayout.VERTICAL);
        customTaskWrap.setPadding(0, Ui.dp(act, 12), 0, 0);
        Ui.InputField customTaskInput = Ui.outlinedInput(act, p,
                "Tasker task name", "Exact Tasker task name",
                existing != null ? existing.task : "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        customTaskWrap.addView(customTaskInput.container);
        form.addView(customTaskWrap);

        LinearLayout termWrap = new LinearLayout(act);
        termWrap.setOrientation(LinearLayout.VERTICAL);
        termWrap.setPadding(0, Ui.dp(act, 12), 0, 0);
        Ui.InputField termInput = Ui.outlinedInput(act, p,
                "Search term (%term)", "e.g. costco, wawa, dunkin",
                existing != null ? existing.term : "",
                InputType.TYPE_CLASS_TEXT);
        termWrap.addView(termInput.container);

        HorizontalScrollView placeScroll = new HorizontalScrollView(act);
        placeScroll.setHorizontalScrollBarEnabled(false);
        placeScroll.setPadding(0, Ui.dp(act, 8), 0, 0);
        LinearLayout placeChipsRow = new LinearLayout(act);
        placeChipsRow.setOrientation(LinearLayout.HORIZONTAL);
        placeScroll.addView(placeChipsRow);
        termWrap.addView(placeScroll);
        form.addView(termWrap);

        form.addView(Ui.spacer(act, 14));

        // 5. Contact Label Field
        Ui.InputField labelInput = Ui.outlinedInput(act, p,
                "Contact & voice-tag name", "e.g. Nearest Costco",
                existing != null ? existing.label : "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        form.addView(labelInput.container);
        form.addView(Ui.spacer(act, 8));

        // 6. Sticky Action Footer (pinned cleanly at the bottom of the sheet)
        LinearLayout footer = new LinearLayout(act);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        footer.setBackgroundColor(p.surfaceLow);
        footer.setPadding(Ui.dp(act, 16), Ui.dp(act, 12), Ui.dp(act, 18), Ui.dp(act, 6));

        final Dialog[] dlgRef = new Dialog[1];

        if (existing != null) {
            LinearLayout delBtn = Ui.textButton(act, p, "Remove", p.error, R.drawable.ic_delete, v -> {
                CommandMap.Cmd removed = existing;
                CommandMap.remove(act, removed.n);
                if (dlgRef[0] != null) dlgRef[0].dismiss();
                refresh();
                host.onCommandsChanged();
                host.showSnackbar("Removed " + CommandMap.two(removed.n) + " " + removed.label, "Undo", () -> {
                    CommandMap.put(act, removed);
                    refresh();
                    host.onCommandsChanged();
                });
            });
            footer.addView(delBtn);

            LinearLayout testBtn = Ui.outlinedButton(act, p, "Test", R.drawable.ic_play, v -> {
                String tName = customMode[0] ? customTaskInput.edit.getText().toString().trim() : chosenTask[0];
                String tTerm = termWrap.getVisibility() == View.VISIBLE
                        ? termInput.edit.getText().toString().trim() : "";
                if (tName.isEmpty()) {
                    host.showSnackbar("Select a Tasker task first to test", null, null);
                    return;
                }
                fireTestCommand(slot[0], tName, tTerm);
            });
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = Ui.dp(act, 6);
            footer.addView(testBtn, tlp);
        }

        View footFlex = new View(act);
        footer.addView(footFlex, new LinearLayout.LayoutParams(0, 1, 1f));

        LinearLayout saveBtn = Ui.filledButton(act, p, "Save", R.drawable.ic_check, null);
        footer.addView(saveBtn);

        // ---- Reactive state update helpers ----

        final Runnable[] refreshPreview = new Runnable[1];
        final Runnable[] refreshQuickSlots = new Runnable[1];
        final Runnable[] refreshPresetGrid = new Runnable[1];
        final Runnable[] refreshDynamicFields = new Runnable[1];

        Runnable autoSuggestLabel = () -> {
            if (userEditedLabel[0]) return;
            String task = customMode[0] ? customTaskInput.edit.getText().toString().trim() : chosenTask[0];
            String term = termInput.edit.getText().toString().trim();
            String sug = TaskCatalog.suggestLabel(task, term);
            programmaticLabel[0] = true;
            labelInput.edit.setText(sug);
            programmaticLabel[0] = false;
        };

        refreshPreview[0] = () -> {
            int n = slot[0];
            phoneHero.setText(CommandMap.formatPhone(act, n));
            slotBadge.setText(CommandMap.two(n));

            String lbl = labelInput.edit.getText().toString().trim();
            String displayLbl = lbl.isEmpty() ? "(enter a name)" : CommandMap.two(n) + " " + lbl;
            contactPreview.setText("Google Contact: \"" + displayLbl + "\"");

            CommandMap.Cmd occupant = currentMap.get(n);
            boolean conflict = occupant != null && (existing == null || existing.n != n);
            if (CommandMap.isFixed(n)) {
                slotStatusPill.setText("Locked");
                slotStatusPill.setTextColor(p.onErrorContainer);
                slotStatusPill.setBackground(Ui.roundBg(act, p.errorContainer, 12f));
            } else if (conflict) {
                slotStatusPill.setText("Used: " + occupant.label);
                slotStatusPill.setTextColor(p.onErrorContainer);
                slotStatusPill.setBackground(Ui.roundBg(act, p.errorContainer, 12f));
            } else if (existing != null && existing.n == n) {
                slotStatusPill.setText("Current slot");
                slotStatusPill.setTextColor(p.onSecondaryContainer);
                slotStatusPill.setBackground(Ui.roundBg(act, p.secondaryContainer, 12f));
            } else if (ready.contains(n)) {
                slotStatusPill.setText("Contact ready");
                slotStatusPill.setTextColor(p.statusOk);
                slotStatusPill.setBackground(Ui.roundBg(act, p.statusOkContainer, 12f));
            } else {
                slotStatusPill.setText("Open slot");
                slotStatusPill.setTextColor(p.onPrimaryContainer);
                slotStatusPill.setBackground(Ui.roundBg(act, p.primaryContainer, 12f));
            }
        };

        refreshQuickSlots[0] = () -> {
            quickSlotsRow.removeAllViews();
            List<Integer> picks = new ArrayList<>();
            if (existing != null) picks.add(existing.n);
            for (int free : CommandMap.nextFreeSlots(act, ready, 9)) {
                if (!picks.contains(free)) picks.add(free);
            }
            for (int candidate : picks) {
                boolean sel = candidate == slot[0];
                boolean isReady = ready.contains(candidate);
                String text = CommandMap.two(candidate) + (isReady ? " · ready" : "");
                LinearLayout chip = Ui.filterChip(act, p, text, sel, 0, v -> {
                    slot[0] = candidate;
                    refreshPreview[0].run();
                    refreshQuickSlots[0].run();
                });
                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                clp.rightMargin = Ui.dp(act, 6);
                quickSlotsRow.addView(chip, clp);
            }
        };

        refreshDynamicFields[0] = () -> {
            TaskCatalog.Preset preset = customMode[0] ? null : TaskCatalog.findPreset(chosenTask[0]);
            boolean showCustom = customMode[0];
            boolean showTerm = showCustom || (preset != null && preset.supportsTerm);

            customTaskWrap.setVisibility(showCustom ? View.VISIBLE : View.GONE);
            termWrap.setVisibility(showTerm ? View.VISIBLE : View.GONE);

            if (showTerm) {
                termInput.edit.setHint(preset != null && !preset.termHint.isEmpty()
                        ? preset.termHint : "Optional %term passed to Tasker");
                placeChipsRow.removeAllViews();
                if (preset != null && !preset.quickTerms.isEmpty()) {
                    placeScroll.setVisibility(View.VISIBLE);
                    String curTerm = termInput.edit.getText().toString().trim();
                    for (String qt : preset.quickTerms) {
                        boolean sel = qt.equalsIgnoreCase(curTerm);
                        LinearLayout chip = Ui.filterChip(act, p, qt, sel, 0, v -> {
                            termInput.edit.setText(qt.toLowerCase(Locale.US));
                            autoSuggestLabel.run();
                            refreshDynamicFields[0].run();
                            refreshPreview[0].run();
                        });
                        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                        clp.rightMargin = Ui.dp(act, 6);
                        placeChipsRow.addView(chip, clp);
                    }
                } else {
                    placeScroll.setVisibility(View.GONE);
                }
            }
        };

        refreshPresetGrid[0] = () -> {
            presetGrid.removeAllViews();
            // Build 2-column grid of all presets + Custom Task tile
            List<View> tiles = new ArrayList<>();
            for (TaskCatalog.Preset pr : TaskCatalog.PRESETS) {
                boolean sel = !customMode[0] && pr.task.equalsIgnoreCase(chosenTask[0]);
                tiles.add(buildTaskTile(pr.title, pr.subtitle, pr.iconRes, pr.tone, sel, () -> {
                    customMode[0] = false;
                    chosenTask[0] = pr.task;
                    if (!pr.supportsTerm) termInput.edit.setText("");
                    autoSuggestLabel.run();
                    refreshPresetGrid[0].run();
                    refreshDynamicFields[0].run();
                    refreshPreview[0].run();
                }));
            }
            String customSub = customMode[0] && !customTaskInput.edit.getText().toString().trim().isEmpty()
                    ? customTaskInput.edit.getText().toString().trim()
                    : "Any other Tasker task";
            tiles.add(buildTaskTile("Custom Task", customSub, R.drawable.ic_bolt, TaskCatalog.Tone.PRIMARY,
                    customMode[0], () -> {
                        customMode[0] = true;
                        refreshPresetGrid[0].run();
                        refreshDynamicFields[0].run();
                        customTaskInput.edit.requestFocus();
                    }));

            int gap = Ui.dp(act, 8);
            for (int i = 0; i < tiles.size(); i += 2) {
                LinearLayout row = new LinearLayout(act);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setWeightSum(2f);
                LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                leftLp.rightMargin = gap / 2;
                row.addView(tiles.get(i), leftLp);
                if (i + 1 < tiles.size()) {
                    LinearLayout.LayoutParams rightLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
                    rightLp.leftMargin = gap / 2;
                    row.addView(tiles.get(i + 1), rightLp);
                } else {
                    row.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));
                }
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rlp.bottomMargin = gap;
                presetGrid.addView(row, rlp);
            }
        };

        // Wire slot steppers & 00-99 grid modal
        minusBtn.setOnClickListener(v -> {
            Ui.tick(v);
            int next = slot[0];
            do { next = (next + 99) % 100; } while (CommandMap.isFixed(next));
            slot[0] = next;
            refreshPreview[0].run();
            refreshQuickSlots[0].run();
        });
        plusBtn.setOnClickListener(v -> {
            Ui.tick(v);
            int next = slot[0];
            do { next = (next + 1) % 100; } while (CommandMap.isFixed(next));
            slot[0] = next;
            refreshPreview[0].run();
            refreshQuickSlots[0].run();
        });
        View.OnClickListener openSlotPicker = v -> openSlotPickerModal(currentMap, ready, slot[0],
                existing == null ? -1 : existing.n, picked -> {
                    slot[0] = picked;
                    refreshPreview[0].run();
                    refreshQuickSlots[0].run();
                });
        slotBadge.setOnClickListener(openSlotPicker);
        browseAllBtn.setOnClickListener(openSlotPicker);

        // Wire live Tasker task picker button
        taskerBtn.setOnClickListener(v -> openTaskerPickerFlow(pickedTask -> {
            TaskCatalog.Preset matched = TaskCatalog.findPreset(pickedTask);
            if (matched != null) {
                customMode[0] = false;
                chosenTask[0] = matched.task;
            } else {
                customMode[0] = true;
                chosenTask[0] = pickedTask;
                customTaskInput.edit.setText(pickedTask);
            }
            autoSuggestLabel.run();
            refreshPresetGrid[0].run();
            refreshDynamicFields[0].run();
            refreshPreview[0].run();
        }));

        // Wire text watchers
        labelInput.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                if (!programmaticLabel[0]) userEditedLabel[0] = !TextUtils.isEmpty(s);
                refreshPreview[0].run();
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        customTaskInput.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                if (customMode[0]) {
                    chosenTask[0] = s == null ? "" : s.toString().trim();
                    autoSuggestLabel.run();
                }
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        termInput.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                autoSuggestLabel.run();
                refreshPreview[0].run();
            }
            @Override public void afterTextChanged(Editable s) {}
        });

        // Wire Save
        saveBtn.setOnClickListener(v -> {
            int n = slot[0];
            if (n < CommandMap.FIRST || n > CommandMap.LAST || CommandMap.isFixed(n)) {
                host.showSnackbar("Choose a slot from 00–99 (" + CommandMap.two(J.ACTION_JOURNAL)
                        + " and " + CommandMap.two(J.ACTION_JOURNAL_END) + " are built-in)", null, null);
                return;
            }
            CommandMap.Cmd other = CommandMap.get(act, n);
            if (other != null && (existing == null || existing.n != n)) {
                host.showSnackbar("Slot " + CommandMap.two(n) + " is already " + other.label, null, null);
                return;
            }
            String task = customMode[0] ? customTaskInput.edit.getText().toString().trim() : chosenTask[0];
            String term = termWrap.getVisibility() == View.VISIBLE ? termInput.edit.getText().toString().trim() : "";
            String name = labelInput.edit.getText().toString().trim();
            if (name.isEmpty()) {
                name = TaskCatalog.suggestLabel(task, term);
                if (name.isEmpty()) {
                    labelInput.helper.setText("Give this contact a short name (e.g. Costco)");
                    labelInput.helper.setTextColor(p.error);
                    labelInput.helper.setVisibility(View.VISIBLE);
                    labelInput.edit.requestFocus();
                    return;
                }
            }
            if (existing != null && existing.n != n) CommandMap.remove(act, existing.n);
            CommandMap.put(act, new CommandMap.Cmd(n, name, task, term));
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            refresh();
            host.onCommandsChanged();
            host.showSnackbar("Saved " + CommandMap.two(n) + " " + name, "Sync contacts", this::syncContactsNow);
        });

        // Initial render
        if (existing == null) autoSuggestLabel.run();
        refreshPreview[0].run();
        refreshQuickSlots[0].run();
        refreshPresetGrid[0].run();
        refreshDynamicFields[0].run();

        dlgRef[0] = Ui.showBottomSheet(act,
                existing == null ? "Assign car number" : "Edit slot " + CommandMap.two(existing.n),
                "Map a 555-01NN contact to a Tasker action", form, footer, true);
    }

    private View buildTaskTile(String title, String sub, int iconRes, TaskCatalog.Tone tone,
            boolean selected, Runnable onClick) {
        int toneFg = p.toneFg(tone);
        int toneBg = p.toneBg(tone);

        LinearLayout tile = new LinearLayout(act);
        tile.setOrientation(LinearLayout.VERTICAL);
        tile.setPadding(Ui.dp(act, 12), Ui.dp(act, 11), Ui.dp(act, 12), Ui.dp(act, 11));
        tile.setBackground(selected
                ? Ui.rippleStroke(act, Ui.withAlpha(p.primaryContainer, p.dark ? 150 : 120),
                        p.primary, 1.8f, p.ripple, 16f)
                : Ui.rippleStroke(act, p.surfaceContainer,
                        Ui.withAlpha(p.outlineVariant, 95), 0.75f, p.ripple, 16f));
        tile.setClickable(true);
        tile.setFocusable(true);
        tile.setOnClickListener(v -> {
            Ui.tick(v);
            onClick.run();
        });

        LinearLayout top = new LinearLayout(act);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);

        FrameLayout icWrap = new FrameLayout(act);
        int sz = Ui.dp(act, 30);
        icWrap.setBackground(Ui.roundBg(act, selected ? p.primary : toneBg, 9f));
        icWrap.addView(Ui.icon(act, iconRes, 17, selected ? p.onPrimary : toneFg),
                new FrameLayout.LayoutParams(Ui.dp(act, 17), Ui.dp(act, 17), Gravity.CENTER));
        top.addView(icWrap, new LinearLayout.LayoutParams(sz, sz));

        top.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));
        if (selected) {
            top.addView(Ui.icon(act, R.drawable.ic_check, 17, p.primary));
        }
        tile.addView(top);

        TextView t = Ui.text(act, title, 13.5f, selected ? p.onPrimaryContainer : p.onSurface, Ui.SANS_MEDIUM);
        t.setSingleLine(true);
        t.setEllipsize(TextUtils.TruncateAt.END);
        t.setPadding(0, Ui.dp(act, 8), 0, Ui.dp(act, 2));
        tile.addView(t);

        TextView s = Ui.text(act, sub, 11.5f,
                selected ? Ui.withAlpha(p.onPrimaryContainer, 210) : p.onSurfaceVariant, Ui.SANS);
        s.setMaxLines(2);
        s.setEllipsize(TextUtils.TruncateAt.END);
        tile.addView(s);
        return tile;
    }

    // ---------------------------------------------------------------- 00-99 Slot Picker Modal

    private void openSlotPickerModal(Map<Integer, CommandMap.Cmd> map, Set<Integer> ready,
            int currentSelection, int originalSlot, IntConsumer onSelected) {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 16), Ui.dp(act, 12), Ui.dp(act, 16), Ui.dp(act, 16));

        TextView hint = Ui.text(act, "Outlined numbers already have an \"Unassigned\" contact ready on your phone.",
                12.5f, p.onSurfaceVariant, Ui.SANS);
        hint.setPadding(Ui.dp(act, 4), 0, Ui.dp(act, 4), Ui.dp(act, 10));
        body.addView(hint);

        TextView feedback = Ui.text(act, "", 12.5f, p.error, Ui.SANS_MEDIUM);
        feedback.setPadding(Ui.dp(act, 4), 0, Ui.dp(act, 4), Ui.dp(act, 8));
        feedback.setVisibility(View.GONE);
        body.addView(feedback);

        final Dialog[] dlgRef = new Dialog[1];
        body.addView(buildSlotGrid(map, ready, currentSelection, true, n -> {
            if (CommandMap.isFixed(n)) {
                feedback.setText("Slot " + CommandMap.two(n) + " is fixed in bridge firmware.");
                feedback.setVisibility(View.VISIBLE);
                return;
            }
            CommandMap.Cmd occ = map.get(n);
            if (occ != null && n != originalSlot) {
                feedback.setText("Slot " + CommandMap.two(n) + " is currently \"" + occ.label + "\". Pick an open slot.");
                feedback.setVisibility(View.VISIBLE);
                return;
            }
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            onSelected.accept(n);
        }));

        dlgRef[0] = Ui.showBottomSheet(act, "Choose phone slot",
                "(" + CommandMap.areaCode(act) + ") 555-0100 – 0199", body, true);
    }

    // ---------------------------------------------------------------- Live Tasker Picker Flow

    private void openTaskerPickerFlow(TaskPickCallback onPicked) {
        List<TaskCatalog.TaskerTask> liveTasks = TaskCatalog.queryTasks(act);
        if (!liveTasks.isEmpty()) {
            openTaskerBrowserSheet(liveTasks, onPicked);
            return;
        }
        // Try launching Tasker's native ACTION_TASK_SELECT activity; if Tasker external access is off
        // it may still work or return cancelled — also offer a crisp fallback sheet if needed.
        if (TaskCatalog.canLaunchTaskPicker(act)) {
            host.launchTaskerPicker(onPicked);
            return;
        }
        host.showSnackbar("Tasker isn't installed on this phone", null, null);
    }

    private void openTaskerBrowserSheet(List<TaskCatalog.TaskerTask> allTasks, TaskPickCallback onPicked) {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 18), Ui.dp(act, 12), Ui.dp(act, 18), Ui.dp(act, 16));

        Ui.InputField filterBox = Ui.outlinedInput(act, p, "Filter Tasker tasks", "Type to filter…",
                "", InputType.TYPE_CLASS_TEXT);
        body.addView(filterBox.container);
        body.addView(Ui.spacer(act, 10));

        LinearLayout rows = new LinearLayout(act);
        rows.setOrientation(LinearLayout.VERTICAL);
        body.addView(rows);

        final Dialog[] dlgRef = new Dialog[1];

        Runnable render = () -> {
            rows.removeAllViews();
            String q = filterBox.edit.getText().toString().trim().toLowerCase(Locale.US);
            Map<String, List<TaskCatalog.TaskerTask>> byProj = new LinkedHashMap<>();
            for (TaskCatalog.TaskerTask t : allTasks) {
                if (!q.isEmpty() && !t.name.toLowerCase(Locale.US).contains(q)
                        && !t.project.toLowerCase(Locale.US).contains(q)) {
                    continue;
                }
                String proj = t.project.isEmpty() ? "Tasks" : t.project;
                byProj.computeIfAbsent(proj, k -> new ArrayList<>()).add(t);
            }
            for (Map.Entry<String, List<TaskCatalog.TaskerTask>> entry : byProj.entrySet()) {
                TextView header = Ui.text(act, entry.getKey().toUpperCase(Locale.US), 11f,
                        p.onSurfaceVariant, Ui.SANS_MEDIUM);
                header.setLetterSpacing(0.08f);
                header.setPadding(Ui.dp(act, 6), Ui.dp(act, 10), 0, Ui.dp(act, 6));
                rows.addView(header);
                for (TaskCatalog.TaskerTask t : entry.getValue()) {
                    LinearLayout item = new LinearLayout(act);
                    item.setOrientation(LinearLayout.HORIZONTAL);
                    item.setGravity(Gravity.CENTER_VERTICAL);
                    item.setBackground(Ui.ripple(act, p.surfaceContainer, p.ripple, 14f));
                    item.setPadding(Ui.dp(act, 14), Ui.dp(act, 12), Ui.dp(act, 14), Ui.dp(act, 12));
                    ImageView ic = Ui.icon(act, R.drawable.ic_bolt, 18, p.primary);
                    ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 12);
                    item.addView(ic);
                    item.addView(Ui.text(act, t.name, 14.5f, p.onSurface, Ui.SANS_MEDIUM));
                    item.setOnClickListener(v -> {
                        Ui.clickHaptic(v);
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        onPicked.onTaskPicked(t.name);
                    });
                    LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    ilp.bottomMargin = Ui.dp(act, 6);
                    rows.addView(item, ilp);
                }
            }
        };

        filterBox.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) { render.run(); }
            @Override public void afterTextChanged(Editable s) {}
        });
        render.run();

        dlgRef[0] = Ui.showBottomSheet(act, "Tasker tasks",
                allTasks.size() + " tasks found on this phone", body, true);
    }

    private void fireTestCommand(int n, String task, String term) {
        JournalService s = JournalService.instance;
        CommandMap.Cmd existing = CommandMap.get(act, n);
        // Send directly with the editor's current values so you can even test edits before saving!
        Intent run = new Intent(J.TASKER_RUN).putExtra("task", task);
        if (!term.isEmpty()) run.putExtra("term", term);
        act.sendBroadcast(run);
        if (s != null && existing != null && task.equals(existing.task) && term.equals(existing.term)) {
            J.log("test_button", "action", n, "task", task, "term", term);
        }
        host.showSnackbar("Sent \"" + task + (term.isEmpty() ? "" : " (" + term + ")") + "\" to Tasker",
                null, null);
    }

    // ---------------------------------------------------------------- Area code & Help sheets

    private void openAreaCodeSheet() {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 22), Ui.dp(act, 16), Ui.dp(act, 22), Ui.dp(act, 14));

        Ui.InputField areaInput = Ui.outlinedInput(act, p,
                "3-digit area code", "732", CommandMap.areaCode(act), InputType.TYPE_CLASS_NUMBER);
        areaInput.edit.setFilters(new InputFilter[] {new InputFilter.LengthFilter(3)});
        areaInput.helper.setText("Used when creating new (area) 555-01NN contacts.");
        areaInput.helper.setVisibility(View.VISIBLE);
        body.addView(areaInput.container);
        body.addView(Ui.spacer(act, 16));

        final Dialog[] dlgRef = new Dialog[1];
        LinearLayout actions = new LinearLayout(act);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.END);
        actions.addView(Ui.filledButton(act, p, "Save area code", R.drawable.ic_check, v -> {
            String a = areaInput.edit.getText().toString().trim();
            if (!a.matches("[0-9]{3}")) {
                areaInput.helper.setText("Enter exactly 3 digits");
                areaInput.helper.setTextColor(p.error);
                return;
            }
            CommandMap.setAreaCode(act, a);
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            refresh();
            host.onCommandsChanged();
            host.showSnackbar("Area code updated to " + a, null, null);
        }));
        body.addView(actions);

        dlgRef[0] = Ui.showBottomSheet(act, "Area code",
                "Prefix for 555-0100 – 555-0199 contacts", body, false);
    }

    private void openHelpSheet() {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 22), Ui.dp(act, 14), Ui.dp(act, 22), Ui.dp(act, 18));

        body.addView(helpStep("1", "Assign a number (00–99)",
                "Each number dials (" + CommandMap.areaCode(act) + ") 555-01NN. Pick a Tasker action and optional search term (like \"costco\" for Navigate Nearest)."));
        body.addView(Ui.spacer(act, 12));
        body.addView(helpStep("2", "Tap Sync contacts",
                "Creates or renames \"NN Label\" contacts in your Google account. Removed slots turn back into \"NN Unassigned\" and are never deleted."));
        body.addView(Ui.spacer(act, 12));
        body.addView(helpStep("3", "Update the CR-V phone book",
                "In your car, refresh the Bluetooth phone book and record a voice tag for any new name. "
                        + CommandMap.two(J.ACTION_JOURNAL) + " (Journal) and "
                        + CommandMap.two(J.ACTION_JOURNAL_END)
                        + " (Journal End) are built into the bridge firmware."));

        TaskCatalog.TaskerState st = TaskCatalog.inspectTasker(act);
        if (st.installed && !st.externalAccess) {
            body.addView(Ui.spacer(act, 16));
            LinearLayout tip = new LinearLayout(act);
            tip.setOrientation(LinearLayout.VERTICAL);
            tip.setBackground(Ui.roundBg(act, p.surfaceContainer, 16f));
            tip.setPadding(Ui.dp(act, 14), Ui.dp(act, 12), Ui.dp(act, 14), Ui.dp(act, 12));
            tip.addView(Ui.text(act, "Tip: Browse all Tasker tasks in-app", 13.5f, p.onSurface, Ui.SANS_MEDIUM));
            TextView sub = Ui.text(act, "Enable \"Allow External Access\" in Tasker → Preferences → Misc to browse and search all your Tasker projects directly here.",
                    12.5f, p.onSurfaceVariant, Ui.SANS);
            sub.setPadding(0, Ui.dp(act, 4), 0, Ui.dp(act, 10));
            tip.addView(sub);
            tip.addView(Ui.tonalButton(act, p, "Open Tasker settings", R.drawable.ic_open_new, v -> {
                try {
                    act.startActivity(TaskCatalog.openTaskerPrefsIntent());
                } catch (Exception e) {
                    host.showSnackbar("Couldn't open Tasker settings", null, null);
                }
            }));
            body.addView(tip);
        }

        Ui.showBottomSheet(act, "How car voice commands work",
                "From CR-V voice tag to Tasker in ~3 seconds", body, true);
    }

    private View helpStep(String num, String title, String desc) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.TOP);

        TextView badge = Ui.text(act, num, 13f, p.onPrimaryContainer, Ui.MONO_BOLD);
        badge.setGravity(Gravity.CENTER);
        badge.setBackground(Ui.roundBg(act, p.primaryContainer, 14f));
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(Ui.dp(act, 28), Ui.dp(act, 28));
        blp.rightMargin = Ui.dp(act, 12);
        blp.topMargin = Ui.dp(act, 2);
        row.addView(badge, blp);

        LinearLayout col = new LinearLayout(act);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(Ui.text(act, title, 14.5f, p.onSurface, Ui.SANS_MEDIUM));
        TextView d = Ui.text(act, desc, 13f, p.onSurfaceVariant, Ui.SANS);
        d.setLineSpacing(Ui.dpf(act, 2), 1f);
        d.setPadding(0, Ui.dp(act, 3), 0, 0);
        col.addView(d);
        row.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return row;
    }
}
