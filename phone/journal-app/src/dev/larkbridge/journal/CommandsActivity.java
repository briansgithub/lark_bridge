package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.FrameLayout;

/**
 * Standalone entry point for the Car Voice Commands screen (compatible with direct intents / adb
 * launches of .CommandsActivity). Hosts the exact same Material 3 CommandsView as MainActivity.
 */
public final class CommandsActivity extends Activity {
    private static final int REQ_CONTACTS_PERMS = 2;
    private static final int REQ_TASKER_PICK = 101;

    private CommandsView commandsView;
    private FrameLayout snackHost;
    private CommandsView.TaskPickCallback pendingTaskPick;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        J.init(this);
        Ui.setupEdgeToEdge(this);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Ui.palette(this).surface);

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
            @Override public void onBackPressedFromCommands() { finish(); }
            @Override public void onCommandsChanged() {}
        }, true);

        root.addView(commandsView.view(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        snackHost = new FrameLayout(this);
        root.addView(snackHost, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        root.setOnApplyWindowInsetsListener((v, insets) -> {
            int top = insets.getInsets(WindowInsets.Type.statusBars()).top;
            int bottom = insets.getInsets(WindowInsets.Type.navigationBars()).bottom;
            commandsView.view().setPadding(0, top, 0, bottom);
            snackHost.setPadding(0, 0, 0, bottom);
            return insets;
        });

        setContentView(root);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (commandsView != null) commandsView.refresh();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code == REQ_CONTACTS_PERMS) {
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
}
