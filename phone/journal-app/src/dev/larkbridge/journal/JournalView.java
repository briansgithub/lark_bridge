package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.app.Dialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.net.Uri;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Clean, minimal Journal dashboard matching the original app's core priorities:
 * bridge/recording status, 10 s test journal, Car commands shortcut, and Google Doc sync.
 */
final class JournalView {
    interface Host {
        void requestCorePermissions();
        void openCommandsTab();
        void showToast(String msg);
    }

    private final Activity act;
    private final Ui.Palette p;
    private final Host host;
    private final LinearLayout root;

    private TextView statusBadge;
    private LinearLayout permBanner;
    private TextView permSummary;
    private LinearLayout heroCard;
    private LinearLayout heroIdleGroup;
    private Ui.RecordingPanel recordingPanel;
    private FrameLayout heroIconWrap;
    private ImageView heroIcon;
    private TextView heroTitle;
    private TextView heroSubtitle;
    private TextView metricQueued;
    private TextView metricLast;
    private TextView metricDoc;
    private LinearLayout heroActions;
    private boolean hostVisible = true;

    private TextView cmdsSub;

    private TextView urlSub;
    private TextView tokenSub;
    private LinearLayout docRow;
    private View docRowDivider;

    private long testEndAtMs;
    private boolean testStarted;
    private final Runnable stopTest = () -> {
        testEndAtMs = 0;
        testStarted = false;
        JournalService s = JournalService.instance;
        if (s != null && s.isCarSessionActive()) s.onAction(J.ACTION_JOURNAL_END, "test button");
        refresh();
    };

    JournalView(Activity act, Host host) {
        this.act = act;
        this.p = Ui.palette(act);
        this.host = host;

        root = new LinearLayout(act);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(p.surface);

        root.addView(buildTopBar());

        ScrollView scroll = new ScrollView(act);
        scroll.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
        LinearLayout content = new LinearLayout(act);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(Ui.dp(act, 16), Ui.dp(act, 6), Ui.dp(act, 16), Ui.dp(act, 24));

        content.addView(buildPermissionBanner());
        content.addView(buildHeroCard());
        content.addView(Ui.spacer(act, 14));
        content.addView(buildCommandsRow());
        content.addView(Ui.spacer(act, 14));
        content.addView(buildSyncCard());

        scroll.addView(content, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
    }

    View view() { return root; }

    void setHostVisible(boolean visible) {
        hostVisible = visible;
        if (!visible && recordingPanel != null) {
            recordingPanel.setPulsing(false);
        }
    }

    boolean isLiveTicking() {
        JournalService s = JournalService.instance;
        return (s != null && (s.isRecording() || s.transcribingCount() > 0))
                || testEndAtMs > System.currentTimeMillis();
    }

    // ---------------------------------------------------------------- top bar

    private View buildTopBar() {
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(Ui.dp(act, 18), Ui.dp(act, 10), Ui.dp(act, 10), Ui.dp(act, 10));

        FrameLayout mark = new FrameLayout(act);
        int msz = Ui.dp(act, 34);
        LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(msz, msz);
        mlp.rightMargin = Ui.dp(act, 12);
        mark.setClipToOutline(true);
        mark.setBackground(Ui.roundBg(act, Color.TRANSPARENT, 10f));
        ImageView iv = new ImageView(act);
        iv.setImageDrawable(Ui.appMarkDrawable(act));
        iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
        mark.addView(iv, new FrameLayout.LayoutParams(msz, msz));
        bar.addView(mark, mlp);

        TextView title = Ui.text(act, "LarkBridge Journal", 20f, p.onSurface, Ui.SANS_MEDIUM);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        statusBadge = Ui.pillBadge(act, "Ready", p.statusOk, p.statusOkContainer);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        blp.rightMargin = Ui.dp(act, 4);
        bar.addView(statusBadge, blp);

        bar.addView(Ui.iconButton(act, p, R.drawable.ic_refresh, p.onSurfaceVariant,
                Color.TRANSPARENT, "Refresh", v -> {
                    JournalService s = JournalService.instance;
                    if (s != null) s.flush();
                    refresh();
                    host.showToast("Refreshed");
                }));
        return bar;
    }

    // ---------------------------------------------------------------- permissions banner

    private View buildPermissionBanner() {
        permBanner = new LinearLayout(act);
        permBanner.setOrientation(LinearLayout.HORIZONTAL);
        permBanner.setGravity(Gravity.CENTER_VERTICAL);
        permBanner.setBackground(Ui.roundStrokeBg(act, p.statusWarnContainer,
                Ui.withAlpha(p.statusWarn, 90), 1f, 18f));
        permBanner.setPadding(Ui.dp(act, 14), Ui.dp(act, 12), Ui.dp(act, 12), Ui.dp(act, 12));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = Ui.dp(act, 14);
        permBanner.setLayoutParams(lp);

        ImageView warn = Ui.icon(act, R.drawable.ic_warning, 20, p.statusWarn);
        ((LinearLayout.LayoutParams) warn.getLayoutParams()).rightMargin = Ui.dp(act, 12);
        permBanner.addView(warn);

        LinearLayout textCol = new LinearLayout(act);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.addView(Ui.text(act, "Permissions needed", 14f, p.statusWarn, Ui.SANS_MEDIUM));
        permSummary = Ui.text(act, "", 12.5f, p.onSurface, Ui.SANS);
        textCol.addView(permSummary);
        LinearLayout.LayoutParams tclp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        tclp.rightMargin = Ui.dp(act, 10);
        permBanner.addView(textCol, tclp);

        permBanner.addView(Ui.pillButton(act, "Allow", 0, p.statusWarn,
                p.dark ? Color.parseColor("#1D1B16") : Color.WHITE, 0, p.ripple, 38,
                v -> host.requestCorePermissions()));
        permBanner.setVisibility(View.GONE);
        return permBanner;
    }

    // ---------------------------------------------------------------- hero status card

    private View buildHeroCard() {
        heroCard = Ui.card(act, p, p.surfaceContainer, 24f);
        heroCard.setPadding(Ui.dp(act, 18), Ui.dp(act, 18), Ui.dp(act, 18), Ui.dp(act, 18));

        recordingPanel = new Ui.RecordingPanel(act, p, null, v -> {
            root.removeCallbacks(stopTest);
            testEndAtMs = 0;
            testStarted = false;
            JournalService s = JournalService.instance;
            if (s != null) s.stopRecording("stop button");
            refresh();
        });
        recordingPanel.root.setVisibility(View.GONE);
        heroCard.addView(recordingPanel.root);

        heroIdleGroup = new LinearLayout(act);
        heroIdleGroup.setOrientation(LinearLayout.VERTICAL);

        LinearLayout top = new LinearLayout(act);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);

        heroIconWrap = new FrameLayout(act);
        int isz = Ui.dp(act, 48);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(isz, isz);
        ilp.rightMargin = Ui.dp(act, 14);
        heroIconWrap.setBackground(Ui.roundBg(act, p.primaryContainer, 15f));
        heroIcon = new ImageView(act);
        heroIcon.setImageResource(R.drawable.ic_mic);
        heroIcon.setImageTintList(ColorStateList.valueOf(p.onPrimaryContainer));
        heroIconWrap.addView(heroIcon, new FrameLayout.LayoutParams(Ui.dp(act, 23), Ui.dp(act, 23), Gravity.CENTER));
        top.addView(heroIconWrap, ilp);

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        heroTitle = Ui.text(act, "Voice journal", 17.5f, p.onSurface, Ui.SANS_MEDIUM);
        heroSubtitle = Ui.text(act, CommandMap.formatShortPhone(J.ACTION_JOURNAL) + " · Listening",
                13f, p.onSurfaceVariant, Ui.SANS);
        heroSubtitle.setPadding(0, Ui.dp(act, 2), 0, 0);
        titles.addView(heroTitle);
        titles.addView(heroSubtitle);
        top.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroIdleGroup.addView(top);

        heroIdleGroup.addView(Ui.spacer(act, 16));
        heroIdleGroup.addView(Ui.divider(act, p));
        heroIdleGroup.addView(Ui.spacer(act, 12));

        LinearLayout metrics = new LinearLayout(act);
        metrics.setOrientation(LinearLayout.HORIZONTAL);
        metrics.setWeightSum(3f);

        LinearLayout m1 = metricCell("0", "Queued");
        metricQueued = (TextView) m1.getChildAt(0);
        m1.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 12f));
        m1.setOnClickListener(v -> {
            JournalService s = JournalService.instance;
            if (s != null) {
                s.flush();
                host.showToast(s.pendingUploads() > 0 ? "Uploading…" : "Queue empty");
            }
        });

        LinearLayout m2 = metricCell("None", "Last");
        metricLast = (TextView) m2.getChildAt(0);

        LinearLayout m3 = metricCell("Not set", "Doc");
        metricDoc = (TextView) m3.getChildAt(0);
        m3.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 12f));
        m3.setOnClickListener(v -> openUrlSheet());

        metrics.addView(m1, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        metrics.addView(m2, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        metrics.addView(m3, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroIdleGroup.addView(metrics);

        heroIdleGroup.addView(Ui.spacer(act, 14));

        heroActions = new LinearLayout(act);
        heroActions.setOrientation(LinearLayout.HORIZONTAL);
        heroActions.setGravity(Gravity.CENTER_VERTICAL);
        heroIdleGroup.addView(heroActions);

        heroCard.addView(heroIdleGroup);
        return heroCard;
    }

    private LinearLayout metricCell(String val, String label) {
        LinearLayout col = new LinearLayout(act);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(Ui.dp(act, 4), Ui.dp(act, 4), Ui.dp(act, 4), Ui.dp(act, 4));
        TextView v = Ui.text(act, val, 14.5f, p.onSurface, Ui.SANS_MEDIUM);
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        TextView l = Ui.text(act, label, 11.5f, p.onSurfaceVariant, Ui.SANS);
        l.setPadding(0, Ui.dp(act, 2), 0, 0);
        col.addView(v);
        col.addView(l);
        return col;
    }

    // ---------------------------------------------------------------- car commands shortcut

    private View buildCommandsRow() {
        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setBackground(Ui.rippleStroke(act, p.surfaceLow,
                Ui.withAlpha(p.outlineVariant, p.dark ? 75 : 95), 0.75f, p.ripple, 20f));
        card.setPadding(Ui.dp(act, 16), Ui.dp(act, 15), Ui.dp(act, 14), Ui.dp(act, 15));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            host.openCommandsTab();
        });

        FrameLayout icWrap = new FrameLayout(act);
        int sz = Ui.dp(act, 40);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(sz, sz);
        ilp.rightMargin = Ui.dp(act, 14);
        icWrap.setBackground(Ui.roundBg(act, p.secondaryContainer, 13f));
        icWrap.addView(Ui.icon(act, R.drawable.ic_car, 20, p.onSecondaryContainer),
                new FrameLayout.LayoutParams(Ui.dp(act, 20), Ui.dp(act, 20), Gravity.CENTER));
        card.addView(icWrap, ilp);

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        titles.addView(Ui.text(act, "Car commands", 15.5f, p.onSurface, Ui.SANS_MEDIUM));
        cmdsSub = Ui.text(act, "", 12.5f, p.onSurfaceVariant, Ui.SANS);
        cmdsSub.setPadding(0, Ui.dp(act, 2), 0, 0);
        titles.addView(cmdsSub);
        card.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        card.addView(Ui.icon(act, R.drawable.ic_chevron_right, 20, p.onSurfaceVariant));
        return card;
    }

    // ---------------------------------------------------------------- Google Doc sync card

    private View buildSyncCard() {
        LinearLayout card = Ui.card(act, p, p.surfaceLow, 20f);

        LinearLayout urlRow = settingsRow(R.drawable.ic_link, "Web app URL", "Not set",
                Ui.icon(act, R.drawable.ic_chevron_right, 20, p.onSurfaceVariant), v -> openUrlSheet());
        urlSub = (TextView) urlRow.findViewWithTag("sub");
        card.addView(urlRow);

        card.addView(insetDivider());

        LinearLayout copyPill = Ui.pillButton(act, "Copy", R.drawable.ic_copy,
                p.surfaceHigh, p.onSurface, 0, p.ripple, 34, v -> copyToken());
        LinearLayout tokenRow = settingsRow(R.drawable.ic_lock, "Token", "", copyPill, v -> copyToken());
        tokenSub = (TextView) tokenRow.findViewWithTag("sub");
        card.addView(tokenRow);

        docRowDivider = insetDivider();
        card.addView(docRowDivider);
        docRow = settingsRow(R.drawable.ic_doc, "Google Doc", "Open",
                Ui.icon(act, R.drawable.ic_open_new, 18, p.primary), v -> openJournalDoc());
        card.addView(docRow);

        return card;
    }

    private View insetDivider() {
        View d = Ui.divider(act, p);
        LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) d.getLayoutParams();
        lp.leftMargin = Ui.dp(act, 54);
        lp.rightMargin = Ui.dp(act, 16);
        return d;
    }

    private LinearLayout settingsRow(int iconRes, String title, String sub, View trailing,
            View.OnClickListener onClick) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 0f));
        row.setPadding(Ui.dp(act, 16), Ui.dp(act, 13), Ui.dp(act, 14), Ui.dp(act, 13));
        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            onClick.onClick(v);
        });

        ImageView iv = Ui.icon(act, iconRes, 20, p.onSurfaceVariant);
        ((LinearLayout.LayoutParams) iv.getLayoutParams()).rightMargin = Ui.dp(act, 16);
        row.addView(iv);

        LinearLayout textCol = new LinearLayout(act);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.addView(Ui.text(act, title, 15f, p.onSurface, Ui.SANS_MEDIUM));
        TextView subTv = Ui.text(act, sub, 12.5f, p.onSurfaceVariant, Ui.SANS);
        subTv.setTag("sub");
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        subTv.setPadding(0, Ui.dp(act, 1), 0, 0);
        textCol.addView(subTv);
        row.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (trailing != null) {
            LinearLayout.LayoutParams tlp = trailing.getLayoutParams() instanceof LinearLayout.LayoutParams
                    ? (LinearLayout.LayoutParams) trailing.getLayoutParams()
                    : new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = Ui.dp(act, 8);
            row.addView(trailing, tlp);
        }
        return row;
    }

    // ---------------------------------------------------------------- URL edit sheet

    private void openUrlSheet() {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 20), Ui.dp(act, 16), Ui.dp(act, 20), Ui.dp(act, 12));

        Ui.InputField urlInput = Ui.outlinedInput(act, p,
                "Apps Script URL", "https://script.google.com/macros/s/…/exec",
                J.url(act), InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        urlInput.edit.setSingleLine(false);
        urlInput.edit.setMaxLines(3);
        body.addView(urlInput.container);
        body.addView(Ui.spacer(act, 16));

        LinearLayout actions = new LinearLayout(act);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        actions.addView(Ui.outlinedButton(act, p, "Paste", R.drawable.ic_copy, v -> {
            ClipboardManager cm = act.getSystemService(ClipboardManager.class);
            if (cm != null && cm.hasPrimaryClip() && cm.getPrimaryClip() != null
                    && cm.getPrimaryClip().getItemCount() > 0) {
                CharSequence cs = cm.getPrimaryClip().getItemAt(0).coerceToText(act);
                if (cs != null) urlInput.edit.setText(cs.toString().trim());
            }
        }));
        actions.addView(new View(act), new LinearLayout.LayoutParams(0, 1, 1f));

        final Dialog[] dlgRef = new Dialog[1];
        actions.addView(Ui.filledButton(act, p, "Save", R.drawable.ic_check, v -> {
            String raw = urlInput.edit.getText().toString().trim();
            if (!raw.isEmpty() && !raw.startsWith("https://")) {
                urlInput.helper.setText("Must start with https://");
                urlInput.helper.setTextColor(p.error);
                urlInput.helper.setVisibility(View.VISIBLE);
                return;
            }
            J.prefs(act).edit().putString("url", raw).apply();
            JournalService s = JournalService.instance;
            if (s != null) s.flush();
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            refresh();
            host.showToast(raw.isEmpty() ? "URL cleared" : "Saved");
        }));
        body.addView(actions);

        dlgRef[0] = Ui.showBottomSheet(act, "Web app URL", null, body, true);
    }

    private void copyToken() {
        ClipboardManager cm = act.getSystemService(ClipboardManager.class);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("LarkBridge journal token", J.token(act)));
        }
        host.showToast("Token copied");
    }

    private void openJournalDoc() {
        String doc = J.prefs(act).getString("doc", "");
        if (doc.isEmpty()) return;
        try {
            act.startActivity(new Intent(Intent.ACTION_VIEW,
                    Uri.parse("https://docs.google.com/document/d/" + doc)));
        } catch (Exception e) {
            host.showToast("Couldn't open Docs");
        }
    }

    private void openOverlaySettings() {
        try {
            act.startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                    Uri.parse("package:" + act.getPackageName())));
        } catch (Exception e) {
            host.showToast("Couldn't open Display over other apps");
        }
    }

    // ---------------------------------------------------------------- refresh

    void refresh() {
        List<String> missing = new ArrayList<>();
        if (act.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Mic");
        }
        if (act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Bluetooth");
        }
        if (act.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Notifications");
        }
        if (!missing.isEmpty()) {
            permBanner.setVisibility(View.VISIBLE);
            permSummary.setText(TextUtils.join(" · ", missing));
        } else {
            permBanner.setVisibility(View.GONE);
        }

        JournalService s = JournalService.instance;
        RecordingKind kind = s != null ? s.recordingKind() : RecordingKind.NONE;
        boolean recording = kind.isRecording();
        int transcribing = s != null ? s.transcribingCount() : 0;
        int pending = s != null ? s.pendingUploads() : 0;
        String url = J.url(act);
        boolean urlSet = !url.isEmpty();

        if (recording && testEndAtMs > 0) {
            testStarted = true;
        } else if (!recording && (testStarted || (testEndAtMs > 0 && testEndAtMs <= System.currentTimeMillis()))) {
            root.removeCallbacks(stopTest);
            testEndAtMs = 0;
            testStarted = false;
        }

        if (recording) {
            long sec = s.recordingSeconds();
            String mmss = RecordingKind.formatElapsed(sec);
            statusBadge.setText("REC " + mmss);
            statusBadge.setTextColor(p.recOnAccent);
            statusBadge.setBackground(Ui.roundBg(act, p.recAccent, 12f));
            heroCard.setBackground(Ui.roundStrokeBg(act, p.recContainer, p.recAccent, 2f, 24f));
            heroIdleGroup.setVisibility(View.GONE);
            recordingPanel.root.setVisibility(View.VISIBLE);
            long rem = Math.max(0L, (testEndAtMs - System.currentTimeMillis() + 999L) / 1000L);
            String stopLabel = kind.isCar() && testEndAtMs > 0 && rem > 0
                    ? "Stop & save (" + rem + "s)" : "Stop & save";
            recordingPanel.update(kind, sec, Ui.recordingSubtitle(s, kind), stopLabel);
            recordingPanel.setPulsing(hostVisible);
        } else {
            recordingPanel.setPulsing(false);
            recordingPanel.root.setVisibility(View.GONE);
            heroIdleGroup.setVisibility(View.VISIBLE);
            if (s == null) {
                statusBadge.setText("Stopped");
                statusBadge.setTextColor(p.statusWarn);
                statusBadge.setBackground(Ui.roundBg(act, p.statusWarnContainer, 12f));
                heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                        Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
                heroIconWrap.setBackground(Ui.roundBg(act, p.statusWarnContainer, 15f));
                heroIcon.setImageResource(R.drawable.ic_warning);
                heroIcon.setImageTintList(ColorStateList.valueOf(p.statusWarn));
                heroTitle.setText("Service stopped");
                heroSubtitle.setText("Allow permissions to listen for bridge");
            } else if (!s.hasMicrophone()) {
                statusBadge.setText("Mic locked");
                statusBadge.setTextColor(p.statusWarn);
                statusBadge.setBackground(Ui.roundBg(act, p.statusWarnContainer, 12f));
                heroCard.setBackground(Ui.roundStrokeBg(act, p.statusWarnContainer,
                        Ui.withAlpha(p.statusWarn, 90), 1f, 24f));
                heroIconWrap.setBackground(Ui.roundBg(act, p.statusWarnContainer, 15f));
                heroIcon.setImageResource(R.drawable.ic_warning);
                heroIcon.setImageTintList(ColorStateList.valueOf(p.statusWarn));
                heroTitle.setText("Enable mic for car");
                heroSubtitle.setText("Restarted in background — tap Enable mic");
            } else if (transcribing > 0) {
                statusBadge.setText("Transcribing");
                statusBadge.setTextColor(p.statusWarn);
                statusBadge.setBackground(Ui.roundBg(act, p.statusWarnContainer, 12f));
                heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                        Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
                heroIconWrap.setBackground(Ui.roundBg(act, p.tertiaryContainer, 15f));
                heroIcon.setImageResource(R.drawable.ic_mic);
                heroIcon.setImageTintList(ColorStateList.valueOf(p.onTertiaryContainer));
                heroTitle.setText("Transcribing…");
                heroSubtitle.setText("On-device speech recognition");
            } else {
                statusBadge.setText("Ready");
                statusBadge.setTextColor(p.statusOk);
                statusBadge.setBackground(Ui.roundBg(act, p.statusOkContainer, 12f));
                heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                        Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
                heroIconWrap.setBackground(Ui.roundBg(act, p.primaryContainer, 15f));
                heroIcon.setImageResource(R.drawable.ic_mic);
                heroIcon.setImageTintList(ColorStateList.valueOf(p.onPrimaryContainer));
                heroTitle.setText("Listening");
                heroSubtitle.setText("Car tag " + CommandMap.formatShortPhone(J.ACTION_JOURNAL));
            }

            metricQueued.setText(pending == 0 ? "0" : String.valueOf(pending));
            metricQueued.setTextColor(pending > 0 ? p.statusWarn : p.onSurface);

            String last = s != null ? s.lastResultText() : "—";
            if (last.startsWith("saved ")) last = last.substring(6);
            else if ("none yet".equalsIgnoreCase(last)) last = "None";
            metricLast.setText(last);

            metricDoc.setText(urlSet ? "Connected" : "Not set");
            metricDoc.setTextColor(urlSet ? p.statusOk : p.statusWarn);

            heroActions.removeAllViews();
            if (s != null && !s.hasMicrophone()) {
                heroActions.addView(Ui.filledButton(act, p, "Enable mic", R.drawable.ic_mic, v -> {
                    s.ensureMicrophone();
                    refresh();
                    host.showToast(s.hasMicrophone() ? "Microphone ready" : "Could not claim microphone");
                }));
                if (!Settings.canDrawOverlays(act)) {
                    LinearLayout overlayBtn = Ui.outlinedButton(act, p, "Auto after reboot", 0, v -> openOverlaySettings());
                    LinearLayout.LayoutParams olp = new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    olp.leftMargin = Ui.dp(act, 10);
                    heroActions.addView(overlayBtn, olp);
                }
            } else {
                heroActions.addView(Ui.tonalButton(act, p, "Test 10 s journal", R.drawable.ic_play, v -> {
                    JournalService svc = JournalService.instance;
                    if (svc == null) {
                        host.showToast("Allow permissions first");
                        return;
                    }
                    testEndAtMs = System.currentTimeMillis() + 10_000L;
                    testStarted = false;
                    svc.onAction(J.ACTION_JOURNAL, "test button");
                    root.removeCallbacks(stopTest);
                    root.postDelayed(stopTest, 10_000L);
                    refresh();
                }));
                if (!Settings.canDrawOverlays(act)) {
                    LinearLayout overlayBtn = Ui.outlinedButton(act, p, "Auto after reboot", 0, v -> openOverlaySettings());
                    LinearLayout.LayoutParams olp = new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    olp.leftMargin = Ui.dp(act, 10);
                    heroActions.addView(overlayBtn, olp);
                }
            }
            if (pending > 0 && urlSet) {
                LinearLayout flushBtn = Ui.filledButton(act, p, "Upload", R.drawable.ic_sync, v -> {
                    if (s != null) s.flush();
                    host.showToast("Uploading…");
                });
                LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                flp.leftMargin = Ui.dp(act, 10);
                heroActions.addView(flushBtn, flp);
            }
        }

        List<CommandMap.Cmd> cmds = CommandMap.load(act);
        int activeTasks = 0;
        for (CommandMap.Cmd c : cmds) {
            if (!CommandMap.isFixed(c.n) && !c.task.isEmpty()) activeTasks++;
        }
        cmdsSub.setText(activeTasks + " tasks · (" + CommandMap.areaCode(act) + ") 555-0100–0199");

        urlSub.setText(urlSet ? "Connected" : "Not set");
        urlSub.setTextColor(urlSet ? p.statusOk : p.statusWarn);

        String tok = J.token(act);
        String tail = tok.length() >= 4 ? tok.substring(tok.length() - 4) : tok;
        tokenSub.setText("••••••" + tail);

        String doc = J.prefs(act).getString("doc", "");
        boolean hasDoc = !doc.isEmpty();
        docRowDivider.setVisibility(hasDoc ? View.VISIBLE : View.GONE);
        docRow.setVisibility(hasDoc ? View.VISIBLE : View.GONE);
    }
}
