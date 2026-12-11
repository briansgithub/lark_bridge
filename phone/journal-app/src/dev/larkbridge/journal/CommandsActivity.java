package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.os.Bundle;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Car voice-tag numbers (area) 555-0100..0199: what each runs, and the matching contacts.
 * Tap a row to edit it; "Add" picks a free number. 00 and 01 belong to the journal.
 */
public final class CommandsActivity extends Activity {
    private LinearLayout rows;
    private TextView status;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        J.init(this);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(40, 60, 40, 40);

        TextView intro = new TextView(this);
        intro.setText("Car voice commands\n\nEach number (area) 555-01NN is a contact \"NN Label\". When the car "
                + "dials it, the bridge tells this phone, and the Tasker task runs (through the Car Cmd "
                + "Remote profile, with the term as %term). After changes, tap Sync contacts, then let "
                + "the car download the phone book and record voice tags for new names.\n");
        col.addView(intro);

        LinearLayout areaRow = new LinearLayout(this);
        TextView areaLabel = new TextView(this);
        areaLabel.setText("Area code: ");
        areaRow.addView(areaLabel);
        EditText area = new EditText(this);
        area.setInputType(InputType.TYPE_CLASS_NUMBER);
        area.setText(J.prefs(this).getString("area", "732"));
        area.setOnFocusChangeListener((v, focus) -> {
            String a = area.getText().toString().trim();
            if (!focus && a.matches("[0-9]{3}")) J.prefs(this).edit().putString("area", a).apply();
        });
        areaRow.addView(area);
        col.addView(areaRow);

        LinearLayout buttons = new LinearLayout(this);
        Button add = new Button(this);
        add.setText("Add");
        add.setOnClickListener(v -> edit(null));
        buttons.addView(add);
        Button sync = new Button(this);
        sync.setText("Sync contacts");
        sync.setOnClickListener(v -> syncContacts());
        buttons.addView(sync);
        col.addView(buttons);

        status = new TextView(this);
        col.addView(status);
        rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        col.addView(rows);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(col);
        setContentView(scroll);
        refresh();
    }

    private void refresh() {
        rows.removeAllViews();
        for (CommandMap.Cmd c : CommandMap.load(this)) {
            TextView t = new TextView(this);
            t.setTypeface(Typeface.MONOSPACE);
            t.setTextSize(16);
            t.setPadding(0, 24, 0, 24);
            t.setText(CommandMap.two(c.n) + "  " + c.label + "\n    -> " + c.what());
            if (!CommandMap.isFixed(c.n)) t.setOnClickListener(v -> edit(c));
            rows.addView(t);
        }
    }

    private EditText field(LinearLayout form, String hint, String value, int type) {
        TextView l = new TextView(this);
        l.setText(hint);
        form.addView(l);
        EditText e = new EditText(this);
        e.setInputType(type);
        e.setText(value);
        form.addView(e);
        return e;
    }

    private int firstFree() {
        for (int n = 1; n <= CommandMap.LAST; n++) {
            if (CommandMap.get(this, n) == null) return n;
        }
        return -1;
    }

    /** cmd null = new. */
    private void edit(CommandMap.Cmd cmd) {
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(40, 20, 40, 0);
        int start = cmd != null ? cmd.n : firstFree();
        EditText num = field(form, "Number 00-99 (dials 555-01NN)", start < 0 ? "" : CommandMap.two(start),
                InputType.TYPE_CLASS_NUMBER);
        EditText label = field(form, "Name (the contact is \"NN Name\")", cmd != null ? cmd.label : "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        EditText task = field(form, "Tasker task (blank: none)", cmd != null ? cmd.task : "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        EditText term = field(form, "Term (optional, e.g. wawa for Navigate Nearest)", cmd != null ? cmd.term : "",
                InputType.TYPE_CLASS_TEXT);

        AlertDialog.Builder b = new AlertDialog.Builder(this)
                .setTitle(cmd == null ? "Add command" : "Edit " + CommandMap.two(cmd.n))
                .setView(form)
                .setPositiveButton("Save", null)
                .setNegativeButton("Cancel", null);
        if (cmd != null) {
            b.setNeutralButton("Delete", (d, w) -> {
                CommandMap.remove(this, cmd.n);
                status.setText(CommandMap.two(cmd.n) + " removed (its contact becomes \"Unassigned\" at the next sync)");
                refresh();
            });
        }
        AlertDialog d = b.create();
        d.setOnShowListener(x -> d.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            int n;
            try {
                n = Integer.parseInt(num.getText().toString().trim());
            } catch (NumberFormatException e) {
                n = -1;
            }
            String name = label.getText().toString().trim();
            if (n < CommandMap.FIRST || n > CommandMap.LAST || CommandMap.isFixed(n)) {
                Toast.makeText(this, "Pick 02-99 (00 and 01 are the journal's)", Toast.LENGTH_SHORT).show();
                return;
            }
            if (name.isEmpty()) {
                Toast.makeText(this, "Give it a name", Toast.LENGTH_SHORT).show();
                return;
            }
            CommandMap.Cmd other = CommandMap.get(this, n);
            if (other != null && (cmd == null || cmd.n != n)) {
                Toast.makeText(this, CommandMap.two(n) + " is already " + other.label, Toast.LENGTH_SHORT).show();
                return;
            }
            if (cmd != null && cmd.n != n) CommandMap.remove(this, cmd.n);
            CommandMap.put(this, new CommandMap.Cmd(n, name, task.getText().toString(), term.getText().toString()));
            status.setText("Saved " + CommandMap.two(n) + ". Tap Sync contacts to update the contact.");
            d.dismiss();
            refresh();
        }));
        if (cmd != null && !cmd.task.isEmpty()) {
            Button test = new Button(this);
            test.setText("Test now");
            test.setOnClickListener(v -> {
                JournalService s = JournalService.instance;
                if (s != null) s.onAction(cmd.n, "test button");
                Toast.makeText(this, "Ran " + cmd.task, Toast.LENGTH_SHORT).show();
            });
            form.addView(test);
        }
        d.show();
    }

    private void syncContacts() {
        if (checkSelfPermission(Manifest.permission.WRITE_CONTACTS) != PackageManager.PERMISSION_GRANTED
                || checkSelfPermission(Manifest.permission.READ_CONTACTS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.READ_CONTACTS, Manifest.permission.WRITE_CONTACTS}, 2);
            return;
        }
        status.setText("Syncing contacts...");
        new Thread(() -> {
            String r = ContactsSync.run(this);
            runOnUiThread(() -> status.setText(r));
        }, "contacts-sync").start();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code == 2 && results.length == 2 && results[0] == PackageManager.PERMISSION_GRANTED
                && results[1] == PackageManager.PERMISSION_GRANTED) {
            syncContacts();
        }
    }
}
