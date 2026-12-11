package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;

/** Setup and status. Opening it (re)starts the service with microphone access. */
public final class MainActivity extends Activity {
    private TextView status;
    private EditText url;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        J.init(this);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(40, 60, 40, 40);

        TextView intro = new TextView(this);
        intro.setText("LarkBridge Journal\n\nIn the car: press Voice, say \"Journal\" (the tag for 555-0100), "
                + "wait for the beep, speak, then hang up with the wheel button. The entry is "
                + "transcribed on this phone and appended to your Google Doc.\n");
        col.addView(intro);

        status = new TextView(this);
        col.addView(status);

        TextView u = new TextView(this);
        u.setText("\nApps Script web app URL (…/exec):");
        col.addView(u);
        url = new EditText(this);
        url.setInputType(InputType.TYPE_TEXT_VARIATION_URI);
        url.setText(J.url(this));
        col.addView(url);

        Button save = new Button(this);
        save.setText("Save URL");
        save.setOnClickListener(v -> {
            J.prefs(this).edit().putString("url", url.getText().toString().trim()).apply();
            Toast.makeText(this, "Saved", Toast.LENGTH_SHORT).show();
            JournalService s = JournalService.instance;
            if (s != null) s.flush();
            refresh();
        });
        col.addView(save);

        Button copy = new Button(this);
        copy.setText("Copy token (for the script's TOKEN property)");
        copy.setOnClickListener(v -> {
            getSystemService(ClipboardManager.class).setPrimaryClip(
                    ClipData.newPlainText("LarkBridge journal token", J.token(this)));
            Toast.makeText(this, "Token copied", Toast.LENGTH_SHORT).show();
        });
        col.addView(copy);

        Button test = new Button(this);
        test.setText("Test: 10 s journal now (bridge must be connected)");
        test.setOnClickListener(v -> {
            JournalService s = JournalService.instance;
            if (s == null) return;
            s.onAction(J.ACTION_JOURNAL, "test button");
            status.postDelayed(() -> s.onAction(J.ACTION_JOURNAL_END, "test button"), 10000);
        });
        col.addView(test);

        Button commands = new Button(this);
        commands.setText("Car voice commands (555-0100..0199)");
        commands.setOnClickListener(v -> startActivity(new Intent(this, CommandsActivity.class)));
        col.addView(commands);

        Button refresh = new Button(this);
        refresh.setText("Refresh status");
        refresh.setOnClickListener(v -> refresh());
        col.addView(refresh);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(col);
        setContentView(scroll);
        askPermissions();
    }

    @Override
    protected void onResume() {
        super.onResume();
        startServiceIfAllowed();
        refresh();
    }

    private void askPermissions() {
        List<String> missing = new ArrayList<>();
        for (String p : new String[] {Manifest.permission.RECORD_AUDIO, Manifest.permission.BLUETOOTH_CONNECT,
                Manifest.permission.POST_NOTIFICATIONS}) {
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) missing.add(p);
        }
        if (!missing.isEmpty()) requestPermissions(missing.toArray(new String[0]), 1);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        startServiceIfAllowed();
        refresh();
    }

    private void startServiceIfAllowed() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED
                || checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            return;
        }
        if (JournalService.instance == null) {
            startForegroundService(new Intent(this, JournalService.class));
        }
    }

    private void refresh() {
        JournalService s = JournalService.instance;
        String doc = J.prefs(this).getString("doc", "");
        status.setText("Status: " + (s == null ? "service not running (allow the microphone and "
                + "Bluetooth permissions)" : s.status())
                + (doc.isEmpty() ? "" : "\nDoc id: " + doc));
        status.setVisibility(View.VISIBLE);
    }
}
