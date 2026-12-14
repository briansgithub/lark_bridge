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
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Streamlined Car Commands hub (555-0100..0199):
 * - Calm single-row toolbar (Assigned / All 00-99 + compact Google Contacts sync pill).
 * - Expandable search and 10x10 visual 00-99 Number Map.
 * - Clean 1-screen modal editor powered by live Tasker External Access (browse/search all Tasker
 *   tasks by project, missing-task warnings, 1-tap Car Commands chips, and 00-99 slot picker).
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

    private final Activity act;
    private final Ui.Palette p;
    private final Host host;
    private final boolean showBackButton;

    private final FrameLayout root;
    private TextView areaChipText;
    private FrameLayout searchToggleBtn;
    private ImageView searchToggleIcon;
    private FrameLayout viewToggleBtn;
    private ImageView viewToggleIcon;

    private LinearLayout searchBarWrap;
    private EditText searchInput;
    private View searchClear;
    private LinearLayout toolbarRow;
    private LinearLayout listContainer;

    private boolean showAllSlots = false;
    private boolean gridMode = false;
    private boolean searchOpen = false;
    private String query = "";
    private boolean syncing = false;
    private ContactsSync.SyncReport syncReport;
    private TaskCatalog.TaskerSnapshot taskerSnapshot;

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
        body.setPadding(Ui.dp(act, 16), Ui.dp(act, 2), Ui.dp(act, 16), Ui.dp(act, 88));

        searchBarWrap = buildSearchBar();
        searchBarWrap.setVisibility(View.GONE);
        LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sblp.bottomMargin = Ui.dp(act, 10);
        body.addView(searchBarWrap, sblp);

        toolbarRow = new LinearLayout(act);
        toolbarRow.setOrientation(LinearLayout.HORIZONTAL);
        toolbarRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.bottomMargin = Ui.dp(act, 12);
        body.addView(toolbarRow, tlp);

        listContainer = new LinearLayout(act);
        listContainer.setOrientation(LinearLayout.VERTICAL);
        body.addView(listContainer);

        scroll.addView(body, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        col.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        root.addView(col, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout fab = Ui.pillButton(act, "Add", R.drawable.ic_add,
                p.primaryContainer, p.onPrimaryContainer, 0, p.ripple, 52,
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
        renderToolbar();
        renderContent();
        loadAsyncState();
    }

    void onContactsPermissionGranted() {
        syncContactsNow();
    }

    private Set<Integer> readySlots() {
        return syncReport == null ? Collections.emptySet() : syncReport.readyUnassignedSlots;
    }

    private void loadAsyncState() {
        new Thread(() -> {
            ContactsSync.SyncReport r = ContactsSync.inspect(act);
            TaskCatalog.TaskerSnapshot ts = TaskCatalog.loadSnapshot(act);
            act.runOnUiThread(() -> {
                syncReport = r;
                taskerSnapshot = ts;
                renderToolbar();
                renderContent();
            });
        }, "commands-inspect").start();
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
        titles.addView(Ui.text(act, "Commands", 21f, p.onSurface, Ui.SANS_MEDIUM));

        LinearLayout areaPill = new LinearLayout(act);
        areaPill.setOrientation(LinearLayout.HORIZONTAL);
        areaPill.setGravity(Gravity.CENTER_VERTICAL);
        areaPill.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 8f));
        areaPill.setPadding(0, Ui.dp(act, 1), Ui.dp(act, 6), Ui.dp(act, 1));
        areaChipText = Ui.text(act, "(" + CommandMap.areaCode(act) + ") 555-0100–0199",
                12.5f, p.primary, Ui.MONO);
        areaPill.addView(areaChipText);
        areaPill.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            openAreaCodeSheet();
        });
        titles.addView(areaPill, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        bar.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        searchToggleBtn = new FrameLayout(act);
        int sz = Ui.dp(act, 40);
        searchToggleBtn.setLayoutParams(new LinearLayout.LayoutParams(sz, sz));
        searchToggleBtn.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 20f));
        searchToggleBtn.setContentDescription("Search");
        searchToggleIcon = new ImageView(act);
        searchToggleIcon.setImageResource(R.drawable.ic_search);
        searchToggleIcon.setImageTintList(ColorStateList.valueOf(p.onSurfaceVariant));
        searchToggleBtn.addView(searchToggleIcon, new FrameLayout.LayoutParams(
                Ui.dp(act, 20), Ui.dp(act, 20), Gravity.CENTER));
        searchToggleBtn.setOnClickListener(v -> {
            Ui.tick(v);
            if (gridMode) {
                gridMode = false;
                updateTopToggles();
            }
            searchOpen = !searchOpen;
            if (!searchOpen) searchInput.setText("");
            updateTopToggles();
            if (searchOpen) searchInput.requestFocus();
            renderToolbar();
            renderContent();
        });
        LinearLayout.LayoutParams slp = (LinearLayout.LayoutParams) searchToggleBtn.getLayoutParams();
        slp.rightMargin = Ui.dp(act, 4);
        bar.addView(searchToggleBtn, slp);

        viewToggleBtn = new FrameLayout(act);
        viewToggleBtn.setLayoutParams(new LinearLayout.LayoutParams(sz, sz));
        viewToggleBtn.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 20f));
        viewToggleBtn.setContentDescription("00–99 Map");
        viewToggleIcon = new ImageView(act);
        viewToggleIcon.setImageResource(R.drawable.ic_grid);
        viewToggleIcon.setImageTintList(ColorStateList.valueOf(p.onSurfaceVariant));
        viewToggleBtn.addView(viewToggleIcon, new FrameLayout.LayoutParams(
                Ui.dp(act, 20), Ui.dp(act, 20), Gravity.CENTER));
        viewToggleBtn.setOnClickListener(v -> {
            Ui.tick(v);
            gridMode = !gridMode;
            if (gridMode && searchOpen) {
                searchOpen = false;
                searchInput.setText("");
            }
            updateTopToggles();
            renderToolbar();
            renderContent();
        });
        bar.addView(viewToggleBtn);
        return bar;
    }

    private void updateAreaChip() {
        if (areaChipText != null) {
            areaChipText.setText("(" + CommandMap.areaCode(act) + ") 555-0100–0199");
        }
    }

    private void updateTopToggles() {
        searchBarWrap.setVisibility(searchOpen && !gridMode ? View.VISIBLE : View.GONE);
        searchToggleBtn.setBackground(Ui.ripple(act,
                searchOpen ? p.secondaryContainer : Color.TRANSPARENT, p.ripple, 20f));
        searchToggleIcon.setImageTintList(ColorStateList.valueOf(
                searchOpen ? p.onSecondaryContainer : p.onSurfaceVariant));

        viewToggleIcon.setImageResource(gridMode ? R.drawable.ic_list : R.drawable.ic_grid);
        viewToggleBtn.setBackground(Ui.ripple(act,
                gridMode ? p.secondaryContainer : Color.TRANSPARENT, p.ripple, 20f));
        viewToggleIcon.setImageTintList(ColorStateList.valueOf(
                gridMode ? p.onSecondaryContainer : p.onSurfaceVariant));
    }

    private LinearLayout buildSearchBar() {
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(Ui.roundBg(act, p.surfaceContainer, 22f));
        bar.setMinimumHeight(Ui.dp(act, 44));
        bar.setPadding(Ui.dp(act, 14), 0, Ui.dp(act, 6), 0);

        ImageView ic = Ui.icon(act, R.drawable.ic_search, 18, p.onSurfaceVariant);
        ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 10);
        bar.addView(ic);

        searchInput = new EditText(act);
        searchInput.setBackground(null);
        searchInput.setHint("Search number, name, or task…");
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
                Color.TRANSPARENT, "Clear", v -> searchInput.setText(""));
        searchClear.setVisibility(View.GONE);
        bar.addView(searchClear);
        return bar;
    }

    // ---------------------------------------------------------------- single compact toolbar row

    private void renderToolbar() {
        toolbarRow.removeAllViews();

        if (!gridMode) {
            LinearLayout c1 = Ui.filterChip(act, p, "Assigned", !showAllSlots, 0, v -> {
                showAllSlots = false;
                renderToolbar();
                renderContent();
            });
            LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp1.rightMargin = Ui.dp(act, 8);
            toolbarRow.addView(c1, lp1);

            LinearLayout c2 = Ui.filterChip(act, p, "All 00–99", showAllSlots, 0, v -> {
                showAllSlots = true;
                renderToolbar();
                renderContent();
            });
            toolbarRow.addView(c2);
        } else {
            toolbarRow.addView(Ui.text(act, "00–99 Map", 13.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM));
        }

        toolbarRow.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));

        // Compact Contacts Sync pill
        if (syncing) {
            toolbarRow.addView(Ui.pillBadge(act, "Syncing…", p.onSecondaryContainer, p.secondaryContainer));
        } else if (syncReport != null && syncReport.hasPermission) {
            int pending = syncReport.pendingCount();
            if (pending > 0) {
                LinearLayout btn = Ui.pillButton(act, "Sync (" + pending + ")", R.drawable.ic_sync,
                        p.primary, p.onPrimary, 0, Ui.withAlpha(p.onPrimary, 50), 36,
                        v -> syncContactsNow());
                btn.setPadding(Ui.dp(act, 12), Ui.dp(act, 6), Ui.dp(act, 14), Ui.dp(act, 6));
                toolbarRow.addView(btn);
            } else {
                LinearLayout btn = Ui.pillButton(act, "Synced", R.drawable.ic_check,
                        p.statusOkContainer, p.statusOk, 0, p.ripple, 36,
                        v -> syncContactsNow());
                btn.setPadding(Ui.dp(act, 11), Ui.dp(act, 6), Ui.dp(act, 13), Ui.dp(act, 6));
                toolbarRow.addView(btn);
            }
        } else {
            LinearLayout btn = Ui.pillButton(act, "Sync contacts", R.drawable.ic_sync,
                    p.secondaryContainer, p.onSecondaryContainer, 0, p.ripple, 36,
                    v -> syncContactsNow());
            btn.setPadding(Ui.dp(act, 12), Ui.dp(act, 6), Ui.dp(act, 14), Ui.dp(act, 6));
            toolbarRow.addView(btn);
        }
    }

    private void syncContactsNow() {
        if (act.checkSelfPermission(Manifest.permission.WRITE_CONTACTS) != PackageManager.PERMISSION_GRANTED
                || act.checkSelfPermission(Manifest.permission.READ_CONTACTS) != PackageManager.PERMISSION_GRANTED) {
            host.requestContactsPermission();
            return;
        }
        if (syncing) return;
        syncing = true;
        renderToolbar();
        new Thread(() -> {
            String result = ContactsSync.run(act);
            ContactsSync.SyncReport report = ContactsSync.inspect(act);
            act.runOnUiThread(() -> {
                syncing = false;
                syncReport = report;
                renderToolbar();
                renderContent();
                host.showSnackbar(result, null, null);
                host.onCommandsChanged();
            });
        }, "contacts-sync").start();
    }

    // ---------------------------------------------------------------- list & 00-99 grid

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
            for (int n = CommandMap.FIRST; n <= CommandMap.LAST; n++) {
                CommandMap.Cmd c = map.get(n);
                String num2 = CommandMap.two(n);
                String full = CommandMap.formatShortPhone(n);
                if (c != null) {
                    if (num2.contains(q) || full.contains(q)
                            || c.label.toLowerCase(Locale.US).contains(q)
                            || c.task.toLowerCase(Locale.US).contains(q)
                            || c.term.toLowerCase(Locale.US).contains(q)) {
                        slots.add(n);
                    }
                } else if (num2.equals(q) || full.contains(q)) {
                    slots.add(n);
                }
            }
        } else if (!showAllSlots) {
            for (CommandMap.Cmd c : CommandMap.load(act)) slots.add(c.n);
        } else {
            for (int n = CommandMap.FIRST; n <= CommandMap.LAST; n++) slots.add(n);
        }

        if (slots.isEmpty()) {
            TextView empty = Ui.text(act, "No matching commands", 14.5f, p.onSurfaceVariant, Ui.SANS);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(0, Ui.dp(act, 36), 0, 0);
            listContainer.addView(empty);
            return;
        }

        for (int n : slots) {
            CommandMap.Cmd cmd = map.get(n);
            View row = cmd != null ? buildAssignedRow(cmd) : buildAvailableRow(n, ready.contains(n));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = Ui.dp(act, 8);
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
                Ui.withAlpha(p.outlineVariant, p.dark ? 75 : 100), 0.75f, p.ripple, 18f));
        card.setPadding(Ui.dp(act, 12), Ui.dp(act, 11), Ui.dp(act, 12), Ui.dp(act, 11));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            if (fixed) {
                host.showSnackbar(
                        CommandMap.formatShortPhone(cmd.n) + " is fixed in bridge firmware",
                        null, null);
            } else {
                openEditor(cmd, cmd.n);
            }
        });

        // Clean 44dp 2-digit number tile
        FrameLayout badge = new FrameLayout(act);
        int bsz = Ui.dp(act, 44);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(bsz, bsz);
        blp.rightMargin = Ui.dp(act, 14);
        badge.setBackground(Ui.roundBg(act, toneBg, 13f));
        TextView digits = Ui.text(act, CommandMap.two(cmd.n), 17f, toneFg, Ui.MONO_BOLD);
        badge.addView(digits, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        card.addView(badge, blp);

        LinearLayout mid = new LinearLayout(act);
        mid.setOrientation(LinearLayout.VERTICAL);

        // Line 1: Label + optional compact status pill
        LinearLayout titleRow = new LinearLayout(act);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView label = Ui.text(act, cmd.label, 15.5f, p.onSurface, Ui.SANS_MEDIUM);
        label.setSingleLine(true);
        label.setEllipsize(TextUtils.TruncateAt.END);
        titleRow.addView(label, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (!fixed && taskerSnapshot != null && taskerSnapshot.isKnownMissing(cmd.task)) {
            TextView warn = Ui.pillBadge(act, "Missing", p.onErrorContainer, p.errorContainer);
            LinearLayout.LayoutParams wlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            wlp.leftMargin = Ui.dp(act, 6);
            titleRow.addView(warn, wlp);
        } else if (!fixed && syncReport != null && syncReport.hasPermission && syncReport.needsSync(cmd.n)) {
            TextView unsynced = Ui.pillBadge(act, "Sync", p.statusWarn, p.statusWarnContainer);
            LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            ulp.leftMargin = Ui.dp(act, 6);
            titleRow.addView(unsynced, ulp);
        }
        mid.addView(titleRow);

        // Line 2: Category icon + task + optional term pill
        LinearLayout subRow = new LinearLayout(act);
        subRow.setOrientation(LinearLayout.HORIZONTAL);
        subRow.setGravity(Gravity.CENTER_VERTICAL);
        subRow.setPadding(0, Ui.dp(act, 3), 0, 0);

        ImageView aIcon = Ui.icon(act, vis.iconRes, 14,
                fixed || cmd.task.isEmpty() ? p.onSurfaceVariant : toneFg);
        ((LinearLayout.LayoutParams) aIcon.getLayoutParams()).rightMargin = Ui.dp(act, 6);
        subRow.addView(aIcon);

        String subText = fixed
                ? (cmd.n == J.ACTION_JOURNAL ? "Voice journal"
                        : cmd.n == J.ACTION_PLAN ? "Plan to Neon Relay"
                        : cmd.n == J.ACTION_ASSIST ? "Phone's assistant (Gemini)" : "Reserved")
                : (cmd.task.isEmpty() ? "No task" : cmd.task);
        TextView subTv = Ui.text(act, subText, 13f, p.onSurfaceVariant, Ui.SANS);
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.END);
        subRow.addView(subTv);

        if (!fixed && !cmd.term.isEmpty()) {
            TextView termPill = Ui.pillBadge(act, cmd.term, toneFg, toneBg);
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = Ui.dp(act, 7);
            subRow.addView(termPill, tlp);
        }
        mid.addView(subRow);

        card.addView(mid, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        ImageView trailing = Ui.icon(act, fixed ? R.drawable.ic_lock : R.drawable.ic_chevron_right,
                18, Ui.withAlpha(p.onSurfaceVariant, 160));
        ((LinearLayout.LayoutParams) trailing.getLayoutParams()).leftMargin = Ui.dp(act, 6);
        card.addView(trailing);
        return card;
    }

    private View buildAvailableRow(int n, boolean contactReady) {
        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setBackground(Ui.rippleStroke(act, Color.TRANSPARENT,
                contactReady ? Ui.withAlpha(p.primary, 120) : Ui.withAlpha(p.outlineVariant, 95),
                contactReady ? 1f : 0.7f, p.ripple, 16f));
        card.setPadding(Ui.dp(act, 12), Ui.dp(act, 9), Ui.dp(act, 14), Ui.dp(act, 9));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            openEditor(null, n);
        });

        FrameLayout badge = new FrameLayout(act);
        int bsz = Ui.dp(act, 38);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(bsz, bsz);
        blp.rightMargin = Ui.dp(act, 14);
        badge.setBackground(Ui.roundStrokeBg(act,
                contactReady ? Ui.withAlpha(p.primaryContainer, 100) : p.surfaceLow,
                contactReady ? p.primary : p.outlineVariant, 0.9f, 11f));
        badge.addView(Ui.text(act, CommandMap.two(n), 14.5f,
                        contactReady ? p.primary : p.onSurfaceVariant, Ui.MONO_BOLD),
                new FrameLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        card.addView(badge, blp);

        TextView numTv = Ui.text(act, CommandMap.formatShortPhone(n), 14f, p.onSurfaceVariant, Ui.MONO);
        card.addView(numTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (contactReady) {
            TextView tag = Ui.pillBadge(act, "Contact", p.primary, Ui.withAlpha(p.primaryContainer, 140));
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.rightMargin = Ui.dp(act, 8);
            card.addView(tag, tlp);
        }
        card.addView(Ui.icon(act, R.drawable.ic_add, 18, contactReady ? p.primary : p.onSurfaceVariant));
        return card;
    }

    // ---------------------------------------------------------------- 00-99 Number Map

    private void renderNumberMap() {
        Map<Integer, CommandMap.Cmd> map = CommandMap.loadMap(act);
        Set<Integer> ready = readySlots();

        LinearLayout matrix = buildSlotGrid(map, ready, -1, false, n -> {
            CommandMap.Cmd c = map.get(n);
            if (CommandMap.isFixed(n)) {
                host.showSnackbar(CommandMap.formatShortPhone(n) + " is fixed in bridge firmware", null, null);
            } else {
                openEditor(c, n);
            }
        });
        listContainer.addView(matrix);

        // Subtle minimal legend underneath
        LinearLayout legend = new LinearLayout(act);
        legend.setOrientation(LinearLayout.HORIZONTAL);
        legend.setGravity(Gravity.CENTER_HORIZONTAL);
        legend.setPadding(0, Ui.dp(act, 10), 0, 0);
        legend.addView(legendDot(p.primaryContainer, p.primary, "Task"));
        legend.addView(legendDot(p.catCoralContainer, p.catCoral, "Journal"));
        legend.addView(legendDot(Color.TRANSPARENT, p.primary, "Ready contact"));
        legend.addView(legendDot(p.surfaceLow, p.outlineVariant, "Free"));
        listContainer.addView(legend);
    }

    private View legendDot(int fill, int border, String label) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        View dot = new View(act);
        dot.setBackground(Ui.roundStrokeBg(act, fill, border, 1.2f, 4f));
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(Ui.dp(act, 9), Ui.dp(act, 9));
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
                    boolean rec = n == J.ACTION_JOURNAL || n == J.ACTION_PLAN;
                    fill = rec ? p.catCoralContainer : p.surfaceHighest;
                    fg = rec ? p.catCoral : p.onSurfaceVariant;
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
                    stroke = Ui.withAlpha(p.outlineVariant, 75);
                    strokeDp = 0.6f;
                }

                TextView cell = Ui.text(act, CommandMap.two(n), 12.5f, fg,
                        (c != null || isSel || isReady) ? Ui.MONO_BOLD : Ui.MONO);
                cell.setGravity(Gravity.CENTER);
                cell.setMinimumHeight(Ui.dp(act, 38));
                cell.setBackground(stroke != 0
                        ? Ui.rippleStroke(act, fill, stroke, strokeDp, p.ripple, 10f)
                        : Ui.ripple(act, fill, p.ripple, 10f));
                if (pickerMode && fixed) cell.setAlpha(0.42f);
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
    // CLEAN 1-SCREEN NUMBER-TO-TASK EDITOR SHEET (Live Tasker External Access)
    // =========================================================================

    private void openEditor(CommandMap.Cmd existing, int initialSlot) {
        Map<Integer, CommandMap.Cmd> currentMap = CommandMap.loadMap(act);
        Set<Integer> ready = readySlots();
        TaskCatalog.TaskerSnapshot snap = taskerSnapshot != null
                ? taskerSnapshot : TaskCatalog.loadSnapshot(act);

        List<String> quickTasks = snap.quickChipTasks();
        String defaultTask = quickTasks.contains("Navigate Nearest")
                ? "Navigate Nearest"
                : (quickTasks.isEmpty() ? "" : quickTasks.get(0));
        final int[] slot = {initialSlot >= 0 ? initialSlot : 5};
        final String[] selectedTask = {existing != null ? existing.task : defaultTask};
        final boolean[] showTermManual = {existing != null && !existing.term.isEmpty()};
        final boolean[] userEditedLabel = {existing != null && !existing.label.isEmpty()};
        final boolean[] programmaticLabel = {false};

        LinearLayout form = new LinearLayout(act);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(Ui.dp(act, 20), Ui.dp(act, 14), Ui.dp(act, 20), Ui.dp(act, 12));

        // 1. Phone number slot stepper + 00-99 Grid button + compact open-slot chips
        LinearLayout slotRow = new LinearLayout(act);
        slotRow.setOrientation(LinearLayout.HORIZONTAL);
        slotRow.setGravity(Gravity.CENTER_VERTICAL);

        FrameLayout minusBtn = Ui.iconButton(act, p, R.drawable.ic_minus, p.onSurface,
                p.surfaceHigh, "Previous", null);
        TextView slotBadge = Ui.text(act, CommandMap.two(slot[0]), 18f, p.onPrimaryContainer, Ui.MONO_BOLD);
        slotBadge.setGravity(Gravity.CENTER);
        slotBadge.setBackground(Ui.ripple(act, p.primaryContainer, p.ripple, 13f));
        FrameLayout plusBtn = Ui.iconButton(act, p, R.drawable.ic_add, p.onSurface,
                p.surfaceHigh, "Next", null);

        LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(Ui.dp(act, 60), Ui.dp(act, 42));
        sblp.leftMargin = Ui.dp(act, 8);
        sblp.rightMargin = Ui.dp(act, 8);
        slotRow.addView(minusBtn);
        slotRow.addView(slotBadge, sblp);
        slotRow.addView(plusBtn);
        slotRow.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));

        LinearLayout gridBtn = Ui.tonalButton(act, p, "00–99 Map", R.drawable.ic_grid, null);
        slotRow.addView(gridBtn);
        form.addView(slotRow);

        HorizontalScrollView quickSlotsScroll = new HorizontalScrollView(act);
        quickSlotsScroll.setHorizontalScrollBarEnabled(false);
        quickSlotsScroll.setPadding(0, Ui.dp(act, 10), 0, 0);
        LinearLayout quickSlotsRow = new LinearLayout(act);
        quickSlotsRow.setOrientation(LinearLayout.HORIZONTAL);
        quickSlotsScroll.addView(quickSlotsRow);
        form.addView(quickSlotsScroll);

        form.addView(Ui.spacer(act, 16));

        // 2. Live Tasker Task Selector Row + 1-line Quick Chips
        LinearLayout taskLabelRow = new LinearLayout(act);
        taskLabelRow.setOrientation(LinearLayout.HORIZONTAL);
        taskLabelRow.setGravity(Gravity.CENTER_VERTICAL);
        taskLabelRow.setPadding(Ui.dp(act, 4), 0, Ui.dp(act, 4), Ui.dp(act, 6));
        taskLabelRow.addView(Ui.text(act, "Tasker task", 12.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (snap.hasLiveTasks()) {
            taskLabelRow.addView(Ui.text(act, snap.tasks.size() + " live", 11.5f, p.statusOk, Ui.SANS_MEDIUM));
        }
        form.addView(taskLabelRow);

        LinearLayout taskPickerRow = new LinearLayout(act);
        taskPickerRow.setOrientation(LinearLayout.HORIZONTAL);
        taskPickerRow.setGravity(Gravity.CENTER_VERTICAL);
        taskPickerRow.setBackground(Ui.rippleStroke(act, p.surfaceContainer, p.outlineVariant, 1f, p.ripple, 14f));
        taskPickerRow.setPadding(Ui.dp(act, 12), Ui.dp(act, 11), Ui.dp(act, 12), Ui.dp(act, 11));
        taskPickerRow.setClickable(true);
        taskPickerRow.setFocusable(true);

        FrameLayout taskIconWrap = new FrameLayout(act);
        int tisz = Ui.dp(act, 34);
        LinearLayout.LayoutParams tilp = new LinearLayout.LayoutParams(tisz, tisz);
        tilp.rightMargin = Ui.dp(act, 12);
        ImageView taskIcon = new ImageView(act);
        taskIconWrap.addView(taskIcon, new FrameLayout.LayoutParams(Ui.dp(act, 18), Ui.dp(act, 18), Gravity.CENTER));
        taskPickerRow.addView(taskIconWrap, tilp);

        LinearLayout taskTextCol = new LinearLayout(act);
        taskTextCol.setOrientation(LinearLayout.VERTICAL);
        TextView taskTitleTv = Ui.text(act, "", 15.5f, p.onSurface, Ui.SANS_MEDIUM);
        taskTitleTv.setSingleLine(true);
        taskTitleTv.setEllipsize(TextUtils.TruncateAt.END);
        TextView taskMetaTv = Ui.text(act, "", 12f, p.onSurfaceVariant, Ui.SANS);
        taskMetaTv.setSingleLine(true);
        taskMetaTv.setVisibility(View.GONE);
        taskTextCol.addView(taskTitleTv);
        taskTextCol.addView(taskMetaTv);
        taskPickerRow.addView(taskTextCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        taskPickerRow.addView(Ui.icon(act, R.drawable.ic_chevron_right, 20, p.onSurfaceVariant));
        form.addView(taskPickerRow);

        // Compact 1-line quick presets strip
        HorizontalScrollView quickTaskScroll = new HorizontalScrollView(act);
        quickTaskScroll.setHorizontalScrollBarEnabled(false);
        quickTaskScroll.setPadding(0, Ui.dp(act, 8), 0, 0);
        LinearLayout quickTaskRow = new LinearLayout(act);
        quickTaskRow.setOrientation(LinearLayout.HORIZONTAL);
        quickTaskScroll.addView(quickTaskRow);
        form.addView(quickTaskScroll);

        // 3. Context-aware Search Term (%term)
        LinearLayout termWrap = new LinearLayout(act);
        termWrap.setOrientation(LinearLayout.VERTICAL);
        termWrap.setPadding(0, Ui.dp(act, 14), 0, 0);
        Ui.InputField termInput = Ui.outlinedInput(act, p,
                "Term (%term)", "e.g. costco, wawa, dunkin",
                existing != null ? existing.term : "", InputType.TYPE_CLASS_TEXT);
        termWrap.addView(termInput.container);

        HorizontalScrollView placeScroll = new HorizontalScrollView(act);
        placeScroll.setHorizontalScrollBarEnabled(false);
        placeScroll.setPadding(0, Ui.dp(act, 8), 0, 0);
        LinearLayout placeChipsRow = new LinearLayout(act);
        placeChipsRow.setOrientation(LinearLayout.HORIZONTAL);
        placeScroll.addView(placeChipsRow);
        termWrap.addView(placeScroll);
        form.addView(termWrap);

        TextView addTermLink = Ui.text(act, "+ Add search term (%term)", 12.5f, p.primary, Ui.SANS_MEDIUM);
        addTermLink.setPadding(Ui.dp(act, 4), Ui.dp(act, 10), Ui.dp(act, 8), Ui.dp(act, 2));
        addTermLink.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 8f));
        form.addView(addTermLink, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        form.addView(Ui.spacer(act, 14));

        // 4. Contact Name
        Ui.InputField labelInput = Ui.outlinedInput(act, p,
                "Name", "e.g. Nearest Costco",
                existing != null ? existing.label : "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        form.addView(labelInput.container);

        // 5. Sticky Footer
        LinearLayout footer = new LinearLayout(act);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        footer.setBackgroundColor(p.surfaceLow);
        footer.setPadding(Ui.dp(act, 14), Ui.dp(act, 10), Ui.dp(act, 18), Ui.dp(act, 6));

        final Ui.Sheet[] sheetRef = new Ui.Sheet[1];

        if (existing != null) {
            footer.addView(Ui.textButton(act, p, "Delete", p.error, R.drawable.ic_delete, v -> {
                CommandMap.Cmd removed = existing;
                CommandMap.remove(act, removed.n);
                if (sheetRef[0] != null) sheetRef[0].dismiss();
                refresh();
                host.onCommandsChanged();
                host.showSnackbar("Removed " + CommandMap.two(removed.n) + " " + removed.label, "Undo", () -> {
                    CommandMap.put(act, removed);
                    refresh();
                    host.onCommandsChanged();
                });
            }));

            LinearLayout testBtn = Ui.outlinedButton(act, p, "Test", R.drawable.ic_play, v -> {
                String tName = selectedTask[0];
                String tTerm = termWrap.getVisibility() == View.VISIBLE
                        ? termInput.edit.getText().toString().trim() : "";
                if (tName.isEmpty()) {
                    host.showSnackbar("Pick a Tasker task first", null, null);
                    return;
                }
                fireTestCommand(slot[0], tName, tTerm);
            });
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = Ui.dp(act, 4);
            footer.addView(testBtn, tlp);
        }

        footer.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));
        LinearLayout saveBtn = Ui.filledButton(act, p, "Save", R.drawable.ic_check, null);
        footer.addView(saveBtn);

        // ---- Reactive updates ----

        final Runnable[] refreshHeader = new Runnable[1];
        final Runnable[] refreshQuickSlots = new Runnable[1];
        final Runnable[] refreshTaskSection = new Runnable[1];

        Runnable autoSuggestLabel = () -> {
            if (userEditedLabel[0]) return;
            String sug = TaskCatalog.suggestLabel(selectedTask[0], termInput.edit.getText().toString().trim());
            programmaticLabel[0] = true;
            labelInput.edit.setText(sug);
            programmaticLabel[0] = false;
        };

        refreshHeader[0] = () -> {
            int n = slot[0];
            slotBadge.setText(CommandMap.two(n));
            if (sheetRef[0] == null) return;
            sheetRef[0].title.setText(CommandMap.formatPhone(act, n));
            sheetRef[0].title.setTypeface(Ui.MONO_BOLD);

            CommandMap.Cmd occ = currentMap.get(n);
            boolean conflict = occ != null && (existing == null || existing.n != n);
            if (CommandMap.isFixed(n)) {
                sheetRef[0].subtitle.setText("Fixed in firmware");
                sheetRef[0].subtitle.setTextColor(p.error);
            } else if (conflict) {
                sheetRef[0].subtitle.setText("Used by " + occ.label);
                sheetRef[0].subtitle.setTextColor(p.error);
            } else {
                String lbl = labelInput.edit.getText().toString().trim();
                String contact = CommandMap.two(n) + " " + (lbl.isEmpty() ? "…" : lbl);
                sheetRef[0].subtitle.setText("Contact: " + contact + (ready.contains(n) ? " · ready" : ""));
                sheetRef[0].subtitle.setTextColor(ready.contains(n) ? p.statusOk : p.onSurfaceVariant);
            }
            sheetRef[0].subtitle.setVisibility(View.VISIBLE);
        };

        refreshQuickSlots[0] = () -> {
            quickSlotsRow.removeAllViews();
            List<Integer> picks = new ArrayList<>();
            if (existing != null) picks.add(existing.n);
            for (int free : CommandMap.nextFreeSlots(act, ready, 7)) {
                if (!picks.contains(free)) picks.add(free);
            }
            for (int candidate : picks) {
                boolean sel = candidate == slot[0];
                boolean isReady = ready.contains(candidate);
                TextView pill = Ui.text(act, CommandMap.two(candidate), 13f,
                        sel ? p.onPrimary : (isReady ? p.primary : p.onSurfaceVariant),
                        sel || isReady ? Ui.MONO_BOLD : Ui.MONO);
                pill.setGravity(Gravity.CENTER);
                pill.setMinimumWidth(Ui.dp(act, 42));
                pill.setMinimumHeight(Ui.dp(act, 34));
                pill.setPadding(Ui.dp(act, 10), Ui.dp(act, 4), Ui.dp(act, 10), Ui.dp(act, 4));
                pill.setBackground(sel
                        ? Ui.ripple(act, p.primary, Ui.withAlpha(p.onPrimary, 50), 10f)
                        : Ui.rippleStroke(act, isReady ? Ui.withAlpha(p.primaryContainer, 75) : Color.TRANSPARENT,
                                isReady ? p.primary : p.outlineVariant, isReady ? 1.1f : 0.9f, p.ripple, 10f));
                pill.setOnClickListener(v -> {
                    Ui.tick(v);
                    slot[0] = candidate;
                    refreshHeader[0].run();
                    refreshQuickSlots[0].run();
                });
                LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                plp.rightMargin = Ui.dp(act, 6);
                quickSlotsRow.addView(pill, plp);
            }
        };

        refreshTaskSection[0] = () -> {
            String t = selectedTask[0] == null ? "" : selectedTask[0].trim();
            TaskCatalog.Visual vis = TaskCatalog.visualForTask(t);
            taskIconWrap.setBackground(Ui.roundBg(act, p.toneBg(vis.tone), 10f));
            taskIcon.setImageResource(vis.iconRes);
            taskIcon.setImageTintList(ColorStateList.valueOf(p.toneFg(vis.tone)));

            if (t.isEmpty()) {
                taskTitleTv.setText("None (relay only)");
                taskTitleTv.setTextColor(p.onSurfaceVariant);
                taskMetaTv.setVisibility(View.GONE);
            } else {
                taskTitleTv.setText(t);
                taskTitleTv.setTextColor(p.onSurface);
                if (snap.isKnownMissing(t)) {
                    taskMetaTv.setText("Not found in Tasker");
                    taskMetaTv.setTextColor(p.error);
                    taskMetaTv.setVisibility(View.VISIBLE);
                } else {
                    String proj = snap.projectFor(t);
                    if (!proj.isEmpty()) {
                        taskMetaTv.setText(proj);
                        taskMetaTv.setTextColor(p.onSurfaceVariant);
                        taskMetaTv.setVisibility(View.VISIBLE);
                    } else {
                        taskMetaTv.setVisibility(View.GONE);
                    }
                }
            }

            // 1-line quick task chips (live Car Commands tasks from Tasker when External Access is on)
            quickTaskRow.removeAllViews();
            for (String taskName : quickTasks) {
                boolean sel = taskName.equalsIgnoreCase(t);
                TaskCatalog.Preset pr = TaskCatalog.findPreset(taskName);
                LinearLayout chip = Ui.filterChip(act, p, taskName, sel, 0, v -> {
                    selectedTask[0] = taskName;
                    if (pr == null || !pr.supportsTerm) {
                        showTermManual[0] = false;
                        termInput.edit.setText("");
                    }
                    autoSuggestLabel.run();
                    refreshTaskSection[0].run();
                    refreshHeader[0].run();
                });
                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                clp.rightMargin = Ui.dp(act, 6);
                quickTaskRow.addView(chip, clp);
            }
            LinearLayout noneChip = Ui.filterChip(act, p, "None", t.isEmpty(), 0, v -> {
                selectedTask[0] = "";
                showTermManual[0] = false;
                termInput.edit.setText("");
                refreshTaskSection[0].run();
                refreshHeader[0].run();
            });
            quickTaskRow.addView(noneChip);

            // Context-aware Term field
            TaskCatalog.Preset preset = TaskCatalog.findPreset(t);
            boolean presetTerm = preset != null && preset.supportsTerm;
            boolean showTerm = !t.isEmpty() && (presetTerm || showTermManual[0]);
            termWrap.setVisibility(showTerm ? View.VISIBLE : View.GONE);
            addTermLink.setVisibility(!t.isEmpty() && !showTerm ? View.VISIBLE : View.GONE);

            if (showTerm) {
                placeChipsRow.removeAllViews();
                if (preset != null && !preset.quickTerms.isEmpty()) {
                    placeScroll.setVisibility(View.VISIBLE);
                    String curTerm = termInput.edit.getText().toString().trim();
                    for (String qt : preset.quickTerms) {
                        boolean sel = qt.equalsIgnoreCase(curTerm);
                        LinearLayout chip = Ui.filterChip(act, p, qt, sel, 0, v -> {
                            termInput.edit.setText(qt.toLowerCase(Locale.US));
                            autoSuggestLabel.run();
                            refreshTaskSection[0].run();
                            refreshHeader[0].run();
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

        // Wire controls
        minusBtn.setOnClickListener(v -> {
            Ui.tick(v);
            int next = slot[0];
            do { next = (next + 99) % 100; } while (CommandMap.isFixed(next));
            slot[0] = next;
            refreshHeader[0].run();
            refreshQuickSlots[0].run();
        });
        plusBtn.setOnClickListener(v -> {
            Ui.tick(v);
            int next = slot[0];
            do { next = (next + 1) % 100; } while (CommandMap.isFixed(next));
            slot[0] = next;
            refreshHeader[0].run();
            refreshQuickSlots[0].run();
        });
        View.OnClickListener openSlotModal = v -> openSlotPickerModal(currentMap, ready, slot[0],
                existing == null ? -1 : existing.n, picked -> {
                    slot[0] = picked;
                    refreshHeader[0].run();
                    refreshQuickSlots[0].run();
                });
        slotBadge.setOnClickListener(openSlotModal);
        gridBtn.setOnClickListener(openSlotModal);

        taskPickerRow.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            openTaskPickerSheet(snap, selectedTask[0], picked -> {
                selectedTask[0] = picked;
                TaskCatalog.Preset pr = TaskCatalog.findPreset(picked);
                if (pr == null || !pr.supportsTerm) {
                    if (termInput.edit.getText().toString().trim().isEmpty()) showTermManual[0] = false;
                }
                autoSuggestLabel.run();
                refreshTaskSection[0].run();
                refreshHeader[0].run();
            });
        });

        addTermLink.setOnClickListener(v -> {
            Ui.tick(v);
            showTermManual[0] = true;
            refreshTaskSection[0].run();
            termInput.edit.requestFocus();
        });

        labelInput.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                if (!programmaticLabel[0]) userEditedLabel[0] = !TextUtils.isEmpty(s);
                refreshHeader[0].run();
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        termInput.edit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {
                autoSuggestLabel.run();
                refreshHeader[0].run();
            }
            @Override public void afterTextChanged(Editable s) {}
        });

        saveBtn.setOnClickListener(v -> {
            int n = slot[0];
            if (n < CommandMap.FIRST || n > CommandMap.LAST || CommandMap.isFixed(n)) {
                host.showSnackbar("Choose 00–99 (not " + CommandMap.two(J.ACTION_JOURNAL) + ", "
                        + CommandMap.two(J.ACTION_JOURNAL_END) + ", " + CommandMap.two(J.ACTION_PLAN) + " or "
                        + CommandMap.two(J.ACTION_ASSIST) + ")",
                        null, null);
                return;
            }
            CommandMap.Cmd other = CommandMap.get(act, n);
            if (other != null && (existing == null || existing.n != n)) {
                host.showSnackbar(CommandMap.two(n) + " is already " + other.label, null, null);
                return;
            }
            String task = selectedTask[0] == null ? "" : selectedTask[0].trim();
            String term = termWrap.getVisibility() == View.VISIBLE ? termInput.edit.getText().toString().trim() : "";
            String name = labelInput.edit.getText().toString().trim();
            if (name.isEmpty()) {
                name = TaskCatalog.suggestLabel(task, term);
                if (name.isEmpty()) {
                    labelInput.helper.setText("Enter a name");
                    labelInput.helper.setTextColor(p.error);
                    labelInput.helper.setVisibility(View.VISIBLE);
                    labelInput.edit.requestFocus();
                    return;
                }
            }
            if (existing != null && existing.n != n) CommandMap.remove(act, existing.n);
            CommandMap.put(act, new CommandMap.Cmd(n, name, task, term));
            if (sheetRef[0] != null) sheetRef[0].dismiss();
            refresh();
            host.onCommandsChanged();
            host.showSnackbar("Saved " + CommandMap.two(n) + " " + name, "Sync", this::syncContactsNow);
        });

        if (existing == null) autoSuggestLabel.run();
        sheetRef[0] = Ui.openBottomSheet(act, CommandMap.formatPhone(act, slot[0]), " ", form, footer, true);
        refreshHeader[0].run();
        refreshQuickSlots[0].run();
        refreshTaskSection[0].run();
    }

    // ---------------------------------------------------------------- Live Tasker Task Picker Sheet

    private void openTaskPickerSheet(TaskCatalog.TaskerSnapshot snap, String currentTask,
            TaskPickCallback onPicked) {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 18), Ui.dp(act, 12), Ui.dp(act, 18), Ui.dp(act, 16));

        final Dialog[] dlgRef = new Dialog[1];

        // Instant search bar (when live tasks available)
        EditText filterEdit = null;
        if (snap.hasLiveTasks()) {
            LinearLayout search = new LinearLayout(act);
            search.setOrientation(LinearLayout.HORIZONTAL);
            search.setGravity(Gravity.CENTER_VERTICAL);
            search.setBackground(Ui.roundBg(act, p.surfaceContainer, 22f));
            search.setMinimumHeight(Ui.dp(act, 42));
            search.setPadding(Ui.dp(act, 14), 0, Ui.dp(act, 12), 0);
            ImageView ic = Ui.icon(act, R.drawable.ic_search, 18, p.onSurfaceVariant);
            ((LinearLayout.LayoutParams) ic.getLayoutParams()).rightMargin = Ui.dp(act, 10);
            search.addView(ic);
            filterEdit = new EditText(act);
            filterEdit.setBackground(null);
            filterEdit.setHint("Search " + snap.tasks.size() + " Tasker tasks…");
            filterEdit.setHintTextColor(Ui.withAlpha(p.onSurfaceVariant, 165));
            filterEdit.setTextColor(p.onSurface);
            filterEdit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
            filterEdit.setSingleLine(true);
            search.addView(filterEdit, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            body.addView(search);
            body.addView(Ui.spacer(act, 10));
        }

        LinearLayout rows = new LinearLayout(act);
        rows.setOrientation(LinearLayout.VERTICAL);
        body.addView(rows);

        final EditText finalFilter = filterEdit;
        Runnable render = () -> {
            rows.removeAllViews();
            String q = finalFilter == null ? "" : finalFilter.getText().toString().trim();

            if (q.isEmpty()) {
                rows.addView(taskOptionRow("None (relay only)", R.drawable.ic_radio, TaskCatalog.Tone.NEUTRAL,
                        currentTask == null || currentTask.isEmpty(), () -> {
                            if (dlgRef[0] != null) dlgRef[0].dismiss();
                            onPicked.onTaskPicked("");
                        }));
            }

            if (snap.hasLiveTasks()) {
                Map<String, List<TaskCatalog.TaskerTask>> grouped = snap.groupedByProject(q);
                if (grouped.isEmpty()) {
                    TextView empty = Ui.text(act, "No matching Tasker tasks", 13.5f, p.onSurfaceVariant, Ui.SANS);
                    empty.setPadding(Ui.dp(act, 6), Ui.dp(act, 14), 0, Ui.dp(act, 10));
                    rows.addView(empty);
                } else {
                    for (Map.Entry<String, List<TaskCatalog.TaskerTask>> entry : grouped.entrySet()) {
                        TextView hdr = Ui.text(act, entry.getKey().toUpperCase(Locale.US),
                                11f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
                        hdr.setLetterSpacing(0.08f);
                        hdr.setPadding(Ui.dp(act, 6), Ui.dp(act, 12), 0, Ui.dp(act, 6));
                        rows.addView(hdr);
                        for (TaskCatalog.TaskerTask t : entry.getValue()) {
                            TaskCatalog.Visual vis = TaskCatalog.visualForTask(t.name);
                            boolean sel = t.name.equalsIgnoreCase(currentTask);
                            rows.addView(taskOptionRow(t.name, vis.iconRes, vis.tone, sel, () -> {
                                if (dlgRef[0] != null) dlgRef[0].dismiss();
                                onPicked.onTaskPicked(t.name);
                            }));
                        }
                    }
                }
            } else {
                // Fallback when Tasker External Access is not enabled on this phone
                TextView hdr = Ui.text(act, "CAR COMMANDS", 11f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
                hdr.setLetterSpacing(0.08f);
                hdr.setPadding(Ui.dp(act, 6), Ui.dp(act, 10), 0, Ui.dp(act, 6));
                rows.addView(hdr);
                for (TaskCatalog.Preset pr : TaskCatalog.PRESETS) {
                    boolean sel = pr.task.equalsIgnoreCase(currentTask);
                    rows.addView(taskOptionRow(pr.task, pr.iconRes, pr.tone, sel, () -> {
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        onPicked.onTaskPicked(pr.task);
                    }));
                }

                if (snap.installed) {
                    rows.addView(Ui.spacer(act, 8));
                    rows.addView(taskOptionRow("Browse in Tasker…", R.drawable.ic_bolt, TaskCatalog.Tone.PRIMARY,
                            false, () -> {
                                if (dlgRef[0] != null) dlgRef[0].dismiss();
                                host.launchTaskerPicker(onPicked);
                            }));
                }
            }

            // Custom task name option (always available at bottom)
            rows.addView(Ui.spacer(act, 6));
            rows.addView(taskOptionRow("Enter custom task name…", R.drawable.ic_tune, TaskCatalog.Tone.NEUTRAL,
                    false, () -> {
                        if (dlgRef[0] != null) dlgRef[0].dismiss();
                        openCustomTaskSheet(currentTask, onPicked);
                    }));
        };

        if (filterEdit != null) {
            filterEdit.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) { render.run(); }
                @Override public void afterTextChanged(Editable s) {}
            });
        }
        render.run();

        String sub = snap.hasLiveTasks()
                ? null
                : (snap.installed ? "Enable Tasker External Access + tap ✓ to list all tasks" : null);
        dlgRef[0] = Ui.showBottomSheet(act, "Select Tasker task", sub, body, true);
    }

    private View taskOptionRow(String name, int iconRes, TaskCatalog.Tone tone,
            boolean selected, Runnable onClick) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(Ui.ripple(act,
                selected ? p.secondaryContainer : p.surfaceContainer, p.ripple, 14f));
        row.setPadding(Ui.dp(act, 12), Ui.dp(act, 10), Ui.dp(act, 14), Ui.dp(act, 10));

        FrameLayout icWrap = new FrameLayout(act);
        int sz = Ui.dp(act, 30);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(sz, sz);
        ilp.rightMargin = Ui.dp(act, 12);
        icWrap.setBackground(Ui.roundBg(act, p.toneBg(tone), 9f));
        icWrap.addView(Ui.icon(act, iconRes, 16, p.toneFg(tone)),
                new FrameLayout.LayoutParams(Ui.dp(act, 16), Ui.dp(act, 16), Gravity.CENTER));
        row.addView(icWrap, ilp);

        TextView tv = Ui.text(act, name, 14.5f,
                selected ? p.onSecondaryContainer : p.onSurface, Ui.SANS_MEDIUM);
        tv.setSingleLine(true);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        row.addView(tv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (selected) {
            row.addView(Ui.icon(act, R.drawable.ic_check, 18, p.primary));
        }

        row.setOnClickListener(v -> {
            Ui.tick(v);
            onClick.run();
        });
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = Ui.dp(act, 6);
        row.setLayoutParams(rlp);
        return row;
    }

    private void openCustomTaskSheet(String current, TaskPickCallback onPicked) {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 20), Ui.dp(act, 16), Ui.dp(act, 20), Ui.dp(act, 14));

        Ui.InputField input = Ui.outlinedInput(act, p, "Tasker task name", "Exact task name",
                current == null ? "" : current,
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        body.addView(input.container);
        body.addView(Ui.spacer(act, 16));

        final Dialog[] dlgRef = new Dialog[1];
        LinearLayout actions = new LinearLayout(act);
        actions.setGravity(Gravity.END);
        actions.addView(Ui.filledButton(act, p, "Use task", R.drawable.ic_check, v -> {
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            onPicked.onTaskPicked(input.edit.getText().toString().trim());
        }));
        body.addView(actions);
        dlgRef[0] = Ui.showBottomSheet(act, "Custom task", null, body, false);
    }

    // ---------------------------------------------------------------- 00-99 Slot Picker Modal

    private void openSlotPickerModal(Map<Integer, CommandMap.Cmd> map, Set<Integer> ready,
            int currentSelection, int originalSlot, IntConsumer onSelected) {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 16), Ui.dp(act, 12), Ui.dp(act, 16), Ui.dp(act, 16));

        TextView feedback = Ui.text(act, "", 12.5f, p.error, Ui.SANS_MEDIUM);
        feedback.setPadding(Ui.dp(act, 4), 0, Ui.dp(act, 4), Ui.dp(act, 8));
        feedback.setVisibility(View.GONE);
        body.addView(feedback);

        final Dialog[] dlgRef = new Dialog[1];
        body.addView(buildSlotGrid(map, ready, currentSelection, true, n -> {
            if (CommandMap.isFixed(n)) {
                feedback.setText(CommandMap.two(n) + " is fixed in firmware");
                feedback.setVisibility(View.VISIBLE);
                return;
            }
            CommandMap.Cmd occ = map.get(n);
            if (occ != null && n != originalSlot) {
                feedback.setText(CommandMap.two(n) + " is used by " + occ.label);
                feedback.setVisibility(View.VISIBLE);
                return;
            }
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            onSelected.accept(n);
        }));

        dlgRef[0] = Ui.showBottomSheet(act, "Choose number",
                "(" + CommandMap.areaCode(act) + ") 555-0100–0199", body, true);
    }

    private void fireTestCommand(int n, String task, String term) {
        Intent run = new Intent(J.TASKER_RUN).putExtra("task", task);
        if (!term.isEmpty()) run.putExtra("term", term);
        act.sendBroadcast(run);
        J.log("test_button", "action", n, "task", task, "term", term);
        host.showSnackbar("Ran " + task + (term.isEmpty() ? "" : " (" + term + ")"), null, null);
    }

    // ---------------------------------------------------------------- Area code sheet

    private void openAreaCodeSheet() {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 20), Ui.dp(act, 16), Ui.dp(act, 20), Ui.dp(act, 14));

        Ui.InputField areaInput = Ui.outlinedInput(act, p, "Area code", "732",
                CommandMap.areaCode(act), InputType.TYPE_CLASS_NUMBER);
        areaInput.edit.setFilters(new InputFilter[] {new InputFilter.LengthFilter(3)});
        body.addView(areaInput.container);
        body.addView(Ui.spacer(act, 16));

        final Dialog[] dlgRef = new Dialog[1];
        LinearLayout actions = new LinearLayout(act);
        actions.setGravity(Gravity.END);
        actions.addView(Ui.filledButton(act, p, "Save", R.drawable.ic_check, v -> {
            String a = areaInput.edit.getText().toString().trim();
            if (!a.matches("[0-9]{3}")) {
                areaInput.helper.setText("Enter 3 digits");
                areaInput.helper.setTextColor(p.error);
                areaInput.helper.setVisibility(View.VISIBLE);
                return;
            }
            CommandMap.setAreaCode(act, a);
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            refresh();
            host.onCommandsChanged();
            host.showSnackbar("Area code set to " + a, null, null);
        }));
        body.addView(actions);

        dlgRef[0] = Ui.showBottomSheet(act, "Area code", null, body, false);
    }
}
