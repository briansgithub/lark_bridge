package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Primary Material 3 host activity with bottom navigation between the Voice Journal dashboard and
 * the Car Voice Commands (555-0100..0199) configurator. Opening it (re)starts the foreground
 * service with microphone access.
 */
public final class MainActivity extends Activity {
    static final String EXTRA_TAB = "tab";
    private static final int REQ_CORE_PERMS = 1;
    private static final int REQ_CONTACTS_PERMS = 2;
    private static final int REQ_TASKER_PICK = 101;

    private Ui.Palette p;
    private FrameLayout contentHost;
    private FrameLayout snackHost;
    private LinearLayout navBar;
    private LinearLayout navJournal;
    private LinearLayout navCommands;

    private JournalView journalView;
    private CommandsView commandsView;
    private int activeTab = 0; // 0 = Journal, 1 = Commands
    private CommandsView.TaskPickCallback pendingTaskPick;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable liveTick = new Runnable() {
        @Override public void run() {
            if (activeTab == 0 && journalView != null) {
                journalView.refresh();
                if (journalView.isLiveTicking()) handler.postDelayed(this, 1000);
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        J.init(this);
        Ui.setupEdgeToEdge(this);
        p = Ui.palette(this);

        if ("commands".equalsIgnoreCase(getIntent().getStringExtra(EXTRA_TAB))) {
            activeTab = 1;
        }

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(p.surface);

        // Main content + snackbar overlay above bottom nav bar
        FrameLayout middle = new FrameLayout(this);
        contentHost = new FrameLayout(this);
        middle.addView(contentHost, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        snackHost = new FrameLayout(this);
        middle.addView(snackHost, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        root.addView(middle, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // Bottom Navigation Bar (Material 3)
        root.addView(Ui.divider(this, p));
        navBar = buildBottomNav();
        root.addView(navBar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        journalView = new JournalView(this, new JournalView.Host() {
            @Override public void requestCorePermissions() { askCorePermissions(); }
            @Override public void openCommandsTab() { selectTab(1); }
            @Override public void showToast(String msg) { Ui.showSnackbar(snackHost, msg, null, null); }
        });

        commandsView = new CommandsView(this, new CommandsView.Host() {
            @Override public void requestContactsPermission() {
                requestPermissions(new String[] {
                        Manifest.permission.READ_CONTACTS, Manifest.permission.WRITE_CONTACTS
                }, REQ_CONTACTS_PERMS);
            }
            @Override public void launchTaskerPicker(CommandsView.TaskPickCallback cb) {
                pendingTaskPick = cb;
                try {
                    startActivityForResult(TaskCatalog.pickTaskIntent(), REQ_TASKER_PICK);
                } catch (Exception e) {
                    pendingTaskPick = null;
                    Ui.showSnackbar(snackHost, "Couldn't open Tasker picker", null, null);
                }
            }
            @Override public void showSnackbar(String msg, String actionLabel, Runnable action) {
                Ui.showSnackbar(snackHost, msg, actionLabel, action);
            }
            @Override public void onBackPressedFromCommands() { selectTab(0); }
            @Override public void onCommandsChanged() {
                if (journalView != null) journalView.refresh();
            }
        }, false);

        contentHost.addView(journalView.view(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        contentHost.addView(commandsView.view(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        root.setOnApplyWindowInsetsListener((v, insets) -> {
            int top = insets.getInsets(WindowInsets.Type.statusBars()).top;
            int bottom = insets.getInsets(WindowInsets.Type.navigationBars()).bottom;
            contentHost.setPadding(0, top, 0, 0);
            navBar.setPadding(Ui.dp(this, 16), Ui.dp(this, 8), Ui.dp(this, 16), bottom + Ui.dp(this, 8));
            return insets;
        });

        setContentView(root);
        selectTab(activeTab);
        askCorePermissions();
    }

    private LinearLayout buildBottomNav() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setBackgroundColor(p.surfaceContainer);
        bar.setWeightSum(2f);
        bar.setPadding(Ui.dp(this, 16), Ui.dp(this, 8), Ui.dp(this, 16), Ui.dp(this, 8));

        navJournal = buildNavItem(R.drawable.ic_mic, "Journal", v -> selectTab(0));
        navCommands = buildNavItem(R.drawable.ic_dialpad, "Commands", v -> selectTab(1));

        bar.addView(navJournal, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        bar.addView(navCommands, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    private LinearLayout buildNavItem(int iconRes, String label, View.OnClickListener onClick) {
        LinearLayout item = new LinearLayout(this);
        item.setOrientation(LinearLayout.VERTICAL);
        item.setGravity(Gravity.CENTER_HORIZONTAL);
        item.setPadding(Ui.dp(this, 4), Ui.dp(this, 4), Ui.dp(this, 4), Ui.dp(this, 4));
        item.setClickable(true);
        item.setFocusable(true);
        item.setOnClickListener(v -> {
            Ui.tick(v);
            onClick.onClick(v);
        });

        FrameLayout pill = new FrameLayout(this);
        pill.setTag("pill");
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(Ui.dp(this, 64), Ui.dp(this, 32));
        ImageView iv = new ImageView(this);
        iv.setTag("icon");
        iv.setImageResource(iconRes);
        pill.addView(iv, new FrameLayout.LayoutParams(Ui.dp(this, 22), Ui.dp(this, 22), Gravity.CENTER));
        item.addView(pill, plp);

        TextView tv = Ui.text(this, label, 12f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
        tv.setTag("label");
        tv.setGravity(Gravity.CENTER_HORIZONTAL);
        tv.setPadding(0, Ui.dp(this, 4), 0, 0);
        item.addView(tv, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return item;
    }

    private void updateNavItem(LinearLayout item, boolean active) {
        FrameLayout pill = item.findViewWithTag("pill");
        ImageView iv = item.findViewWithTag("icon");
        TextView tv = item.findViewWithTag("label");
        pill.setBackground(active
                ? Ui.roundBg(this, p.secondaryContainer, 16f)
                : Ui.ripple(this, Color.TRANSPARENT, p.ripple, 16f));
        iv.setImageTintList(ColorStateList.valueOf(active ? p.onSecondaryContainer : p.onSurfaceVariant));
        tv.setTextColor(active ? p.onSurface : p.onSurfaceVariant);
        tv.setTypeface(active ? Ui.SANS_MEDIUM : Ui.SANS);
    }

    private void selectTab(int tab) {
        activeTab = tab;
        journalView.view().setVisibility(tab == 0 ? View.VISIBLE : View.GONE);
        commandsView.view().setVisibility(tab == 1 ? View.VISIBLE : View.GONE);
        updateNavItem(navJournal, tab == 0);
        updateNavItem(navCommands, tab == 1);
        if (tab == 0) {
            journalView.refresh();
            scheduleTickIfNeeded();
        } else {
            handler.removeCallbacks(liveTick);
            commandsView.refresh();
        }
    }

    private void scheduleTickIfNeeded() {
        handler.removeCallbacks(liveTick);
        if (activeTab == 0 && journalView != null && journalView.isLiveTicking()) {
            handler.postDelayed(liveTick, 1000);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        JournalService.onStateChanged = () -> runOnUiThread(() -> {
            if (activeTab == 0 && journalView != null) {
                journalView.refresh();
                scheduleTickIfNeeded();
            }
        });
        startServiceIfAllowed();
        if (activeTab == 0) {
            journalView.refresh();
            scheduleTickIfNeeded();
        } else {
            commandsView.refresh();
        }
    }

    @Override
    protected void onPause() {
        JournalService.onStateChanged = null;
        handler.removeCallbacks(liveTick);
        super.onPause();
    }

    private void askCorePermissions() {
        List<String> missing = new ArrayList<>();
        for (String perm : new String[] {
                Manifest.permission.RECORD_AUDIO,
                Manifest.permission.BLUETOOTH_CONNECT,
                Manifest.permission.POST_NOTIFICATIONS}) {
            if (checkSelfPermission(perm) != PackageManager.PERMISSION_GRANTED) missing.add(perm);
        }
        if (!missing.isEmpty()) requestPermissions(missing.toArray(new String[0]), REQ_CORE_PERMS);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code == REQ_CORE_PERMS) {
            startServiceIfAllowed();
            if (journalView != null) journalView.refresh();
        } else if (code == REQ_CONTACTS_PERMS) {
            if (results.length == 2 && results[0] == PackageManager.PERMISSION_GRANTED
                    && results[1] == PackageManager.PERMISSION_GRANTED) {
                if (commandsView != null) commandsView.onContactsPermissionGranted();
            } else {
                Ui.showSnackbar(snackHost, "Contacts permission is needed to sync car numbers", null, null);
            }
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_TASKER_PICK) {
            CommandsView.TaskPickCallback cb = pendingTaskPick;
            pendingTaskPick = null;
            if (resultCode == RESULT_OK && data != null && cb != null) {
                String picked = data.getDataString();
                if (picked != null && !picked.trim().isEmpty()) {
                    cb.onTaskPicked(picked.trim());
                }
            }
        }
    }

    private void startServiceIfAllowed() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED
                || checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            return;
        }
        JournalService s = JournalService.instance;
        if (s == null) {
            startForegroundService(new Intent(this, JournalService.class));
        } else {
            s.ensureMicrophone(); /* after a boot start it may lack the microphone */
        }
    }
}
