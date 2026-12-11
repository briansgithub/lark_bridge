package dev.larkbridge.journal;

import android.Manifest;
import android.app.Activity;
import android.app.Dialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Pixel-Recorder-inspired Journal tab: live bridge & recording state, 10 s test countdown,
 * quick jump into Car Commands, clean Google Doc sync sheet, and recent bridge activity.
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
    private FrameLayout heroIconWrap;
    private ImageView heroIcon;
    private TextView heroTitle;
    private TextView heroSubtitle;
    private TextView metricQueued;
    private TextView metricQueuedSub;
    private TextView metricLast;
    private TextView metricDoc;
    private LinearLayout heroActions;

    private TextView cmdsCountBadge;
    private LinearLayout cmdsPreviewRow;

    private TextView urlSub;
    private TextView tokenSub;
    private LinearLayout docRow;
    private View docRowDivider;
    private TextView docSub;

    private LinearLayout activityCard;
    private LinearLayout activityRows;

    private long testEndAtMs;
    private final Runnable stopTest = () -> {
        testEndAtMs = 0;
        JournalService s = JournalService.instance;
        if (s != null && s.isRecording()) s.onAction(J.ACTION_JOURNAL_END, "test button");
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
        content.setPadding(Ui.dp(act, 16), Ui.dp(act, 4), Ui.dp(act, 16), Ui.dp(act, 28));

        content.addView(buildPermissionBanner());
        content.addView(buildHeroCard());
        content.addView(Ui.spacer(act, 14));
        content.addView(buildCommandsCard());
        content.addView(Ui.spacer(act, 14));
        content.addView(buildSyncSettingsCard());
        content.addView(Ui.spacer(act, 14));
        content.addView(buildActivityCard());

        scroll.addView(content, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
    }

    View view() { return root; }

    boolean isLiveTicking() {
        JournalService s = JournalService.instance;
        return (s != null && (s.isRecording() || s.transcribingCount() > 0)) || testEndAtMs > System.currentTimeMillis();
    }

    // ---------------------------------------------------------------- top bar

    private View buildTopBar() {
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(Ui.dp(act, 18), Ui.dp(act, 10), Ui.dp(act, 12), Ui.dp(act, 10));

        // Rounded brand emblem
        FrameLayout mark = new FrameLayout(act);
        int msz = Ui.dp(act, 36);
        LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(msz, msz);
        mlp.rightMargin = Ui.dp(act, 12);
        mark.setClipToOutline(true);
        mark.setBackground(Ui.roundBg(act, Color.TRANSPARENT, 11f));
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
                Color.TRANSPARENT, "Refresh status", v -> {
                    JournalService s = JournalService.instance;
                    if (s != null) s.flush();
                    refresh();
                    host.showToast("Status refreshed");
                }));
        return bar;
    }

    // ---------------------------------------------------------------- permissions banner

    private View buildPermissionBanner() {
        permBanner = new LinearLayout(act);
        permBanner.setOrientation(LinearLayout.VERTICAL);
        permBanner.setBackground(Ui.roundStrokeBg(act, p.statusWarnContainer,
                Ui.withAlpha(p.statusWarn, 90), 1f, 20f));
        permBanner.setPadding(Ui.dp(act, 16), Ui.dp(act, 14), Ui.dp(act, 16), Ui.dp(act, 14));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = Ui.dp(act, 14);
        permBanner.setLayoutParams(lp);

        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        ImageView warn = Ui.icon(act, R.drawable.ic_warning, 20, p.statusWarn);
        ((LinearLayout.LayoutParams) warn.getLayoutParams()).rightMargin = Ui.dp(act, 10);
        row.addView(warn);
        row.addView(Ui.text(act, "Permissions needed", 15f, p.statusWarn, Ui.SANS_MEDIUM));
        permBanner.addView(row);

        permSummary = Ui.text(act, "", 13f, p.onSurface, Ui.SANS);
        permSummary.setPadding(0, Ui.dp(act, 6), 0, Ui.dp(act, 12));
        permBanner.addView(permSummary);

        LinearLayout btn = Ui.pillButton(act, "Allow permissions", 0, p.statusWarn,
                p.dark ? Color.parseColor("#1D1B16") : Color.WHITE, 0, p.ripple, 40,
                v -> host.requestCorePermissions());
        permBanner.addView(btn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        permBanner.setVisibility(View.GONE);
        return permBanner;
    }

    // ---------------------------------------------------------------- hero status card

    private View buildHeroCard() {
        heroCard = Ui.card(act, p, p.surfaceContainer, 24f);
        heroCard.setPadding(Ui.dp(act, 18), Ui.dp(act, 18), Ui.dp(act, 18), Ui.dp(act, 18));

        LinearLayout top = new LinearLayout(act);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);

        heroIconWrap = new FrameLayout(act);
        int isz = Ui.dp(act, 50);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(isz, isz);
        ilp.rightMargin = Ui.dp(act, 14);
        heroIconWrap.setBackground(Ui.roundBg(act, p.primaryContainer, 16f));
        heroIcon = new ImageView(act);
        heroIcon.setImageResource(R.drawable.ic_mic);
        heroIcon.setImageTintList(android.content.res.ColorStateList.valueOf(p.onPrimaryContainer));
        heroIconWrap.addView(heroIcon, new FrameLayout.LayoutParams(Ui.dp(act, 24), Ui.dp(act, 24), Gravity.CENTER));
        top.addView(heroIconWrap, ilp);

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        heroTitle = Ui.text(act, "Listening for car bridge", 17.5f, p.onSurface, Ui.SANS_MEDIUM);
        heroSubtitle = Ui.text(act, "Say \"Journal\" (" + CommandMap.formatShortPhone(J.ACTION_JOURNAL)
                + ") in the car, speak after the beep, then hang up.",
                13f, p.onSurfaceVariant, Ui.SANS);
        heroSubtitle.setLineSpacing(Ui.dpf(act, 2), 1f);
        heroSubtitle.setPadding(0, Ui.dp(act, 3), 0, 0);
        titles.addView(heroTitle);
        titles.addView(heroSubtitle);
        top.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroCard.addView(top);

        heroCard.addView(Ui.spacer(act, 16));
        heroCard.addView(Ui.divider(act, p));
        heroCard.addView(Ui.spacer(act, 14));

        // 3-column metrics strip
        LinearLayout metrics = new LinearLayout(act);
        metrics.setOrientation(LinearLayout.HORIZONTAL);
        metrics.setWeightSum(3f);

        LinearLayout m1 = metricCell("0", "Queued");
        metricQueued = (TextView) m1.getChildAt(0);
        metricQueuedSub = (TextView) m1.getChildAt(1);
        m1.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 12f));
        m1.setOnClickListener(v -> {
            JournalService s = JournalService.instance;
            if (s != null) {
                s.flush();
                host.showToast(s.pendingUploads() > 0 ? "Uploading queued notes…" : "Queue is empty");
            }
        });

        LinearLayout m2 = metricCell("None yet", "Last note");
        metricLast = (TextView) m2.getChildAt(0);

        LinearLayout m3 = metricCell("Not set", "Google Doc");
        metricDoc = (TextView) m3.getChildAt(0);
        m3.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 12f));
        m3.setOnClickListener(v -> openUrlSheet());

        metrics.addView(m1, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        metrics.addView(m2, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        metrics.addView(m3, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        heroCard.addView(metrics);

        heroCard.addView(Ui.spacer(act, 16));

        heroActions = new LinearLayout(act);
        heroActions.setOrientation(LinearLayout.HORIZONTAL);
        heroActions.setGravity(Gravity.CENTER_VERTICAL);
        heroCard.addView(heroActions);

        return heroCard;
    }

    private LinearLayout metricCell(String val, String label) {
        LinearLayout col = new LinearLayout(act);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(Ui.dp(act, 6), Ui.dp(act, 4), Ui.dp(act, 6), Ui.dp(act, 4));
        TextView v = Ui.text(act, val, 14.5f, p.onSurface, Ui.SANS_MEDIUM);
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        TextView l = Ui.text(act, label, 11.5f, p.onSurfaceVariant, Ui.SANS);
        l.setPadding(0, Ui.dp(act, 2), 0, 0);
        col.addView(v);
        col.addView(l);
        return col;
    }

    // ---------------------------------------------------------------- car commands bridge card

    private View buildCommandsCard() {
        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Ui.rippleStroke(act, p.surfaceContainer,
                Ui.withAlpha(p.outlineVariant, p.dark ? 75 : 95), 0.75f, p.ripple, 22f));
        card.setPadding(Ui.dp(act, 18), Ui.dp(act, 16), Ui.dp(act, 14), Ui.dp(act, 16));
        card.setClickable(true);
        card.setFocusable(true);
        card.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            host.openCommandsTab();
        });

        LinearLayout header = new LinearLayout(act);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        FrameLayout icWrap = new FrameLayout(act);
        int sz = Ui.dp(act, 40);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(sz, sz);
        ilp.rightMargin = Ui.dp(act, 12);
        icWrap.setBackground(Ui.roundBg(act, p.secondaryContainer, 13f));
        icWrap.addView(Ui.icon(act, R.drawable.ic_car, 20, p.onSecondaryContainer),
                new FrameLayout.LayoutParams(Ui.dp(act, 20), Ui.dp(act, 20), Gravity.CENTER));
        header.addView(icWrap, ilp);

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        titles.addView(Ui.text(act, "Car voice commands", 16f, p.onSurface, Ui.SANS_MEDIUM));
        TextView sub = Ui.text(act, "(" + CommandMap.areaCode(act) + ") 555-0100 – 0199", 12.5f,
                p.onSurfaceVariant, Ui.MONO);
        sub.setTag("area_sub");
        sub.setPadding(0, Ui.dp(act, 2), 0, 0);
        titles.addView(sub);
        header.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        cmdsCountBadge = Ui.pillBadge(act, "10 active", p.onPrimaryContainer, p.primaryContainer);
        header.addView(cmdsCountBadge);

        ImageView chev = Ui.icon(act, R.drawable.ic_chevron_right, 20, p.onSurfaceVariant);
        ((LinearLayout.LayoutParams) chev.getLayoutParams()).leftMargin = Ui.dp(act, 4);
        header.addView(chev);
        card.addView(header);

        HorizontalScrollView hsv = new HorizontalScrollView(act);
        hsv.setHorizontalScrollBarEnabled(false);
        hsv.setPadding(0, Ui.dp(act, 12), 0, 0);
        cmdsPreviewRow = new LinearLayout(act);
        cmdsPreviewRow.setOrientation(LinearLayout.HORIZONTAL);
        hsv.addView(cmdsPreviewRow);
        card.addView(hsv);

        return card;
    }

    // ---------------------------------------------------------------- Google Doc settings card

    private View buildSyncSettingsCard() {
        LinearLayout outer = new LinearLayout(act);
        outer.setOrientation(LinearLayout.VERTICAL);

        TextView section = Ui.text(act, "GOOGLE DOC SYNC", 11.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
        section.setLetterSpacing(0.08f);
        section.setPadding(Ui.dp(act, 8), 0, 0, Ui.dp(act, 8));
        outer.addView(section);

        LinearLayout card = Ui.card(act, p, p.surfaceLow, 22f);

        // Row 1: Apps Script URL
        LinearLayout urlRow = settingsRow(R.drawable.ic_link, "Apps Script web app", "Not configured",
                Ui.icon(act, R.drawable.ic_chevron_right, 20, p.onSurfaceVariant), v -> openUrlSheet());
        urlSub = (TextView) urlRow.findViewWithTag("sub");
        card.addView(urlRow);

        card.addView(insetDivider());

        // Row 2: Token copy
        LinearLayout copyPill = Ui.pillButton(act, "Copy", R.drawable.ic_copy,
                p.surfaceHigh, p.onSurface, 0, p.ripple, 36, v -> copyToken());
        LinearLayout tokenRow = settingsRow(R.drawable.ic_lock, "Script token", "Tap Copy for Apps Script",
                copyPill, v -> copyToken());
        tokenSub = (TextView) tokenRow.findViewWithTag("sub");
        card.addView(tokenRow);

        // Row 3: Open Google Doc (when known)
        docRowDivider = insetDivider();
        card.addView(docRowDivider);
        docRow = settingsRow(R.drawable.ic_doc, "LarkBridge Journal Doc", "Open in Google Docs",
                Ui.icon(act, R.drawable.ic_open_new, 19, p.primary), v -> openJournalDoc());
        docSub = (TextView) docRow.findViewWithTag("sub");
        card.addView(docRow);

        outer.addView(card);
        return outer;
    }

    private View insetDivider() {
        View d = Ui.divider(act, p);
        LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) d.getLayoutParams();
        lp.leftMargin = Ui.dp(act, 56);
        lp.rightMargin = Ui.dp(act, 16);
        return d;
    }

    private LinearLayout settingsRow(int iconRes, String title, String sub, View trailing,
            View.OnClickListener onClick) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(Ui.ripple(act, Color.TRANSPARENT, p.ripple, 0f));
        row.setPadding(Ui.dp(act, 16), Ui.dp(act, 14), Ui.dp(act, 14), Ui.dp(act, 14));
        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(v -> {
            Ui.clickHaptic(v);
            onClick.onClick(v);
        });

        ImageView iv = Ui.icon(act, iconRes, 21, p.onSurfaceVariant);
        ((LinearLayout.LayoutParams) iv.getLayoutParams()).rightMargin = Ui.dp(act, 16);
        row.addView(iv);

        LinearLayout textCol = new LinearLayout(act);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.addView(Ui.text(act, title, 15f, p.onSurface, Ui.SANS_MEDIUM));
        TextView subTv = Ui.text(act, sub, 12.5f, p.onSurfaceVariant, Ui.SANS);
        subTv.setTag("sub");
        subTv.setSingleLine(true);
        subTv.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        subTv.setPadding(0, Ui.dp(act, 2), 0, 0);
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

    // ---------------------------------------------------------------- recent activity card

    private View buildActivityCard() {
        activityCard = new LinearLayout(act);
        activityCard.setOrientation(LinearLayout.VERTICAL);

        TextView section = Ui.text(act, "RECENT ACTIVITY", 11.5f, p.onSurfaceVariant, Ui.SANS_MEDIUM);
        section.setLetterSpacing(0.08f);
        section.setPadding(Ui.dp(act, 8), 0, 0, Ui.dp(act, 8));
        activityCard.addView(section);

        activityRows = Ui.card(act, p, p.surfaceLow, 22f);
        activityRows.setPadding(Ui.dp(act, 16), Ui.dp(act, 10), Ui.dp(act, 16), Ui.dp(act, 10));
        activityCard.addView(activityRows);
        return activityCard;
    }

    // ---------------------------------------------------------------- URL edit sheet

    private void openUrlSheet() {
        LinearLayout body = new LinearLayout(act);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(Ui.dp(act, 22), Ui.dp(act, 16), Ui.dp(act, 22), Ui.dp(act, 12));

        Ui.InputField urlInput = Ui.outlinedInput(act, p,
                "Apps Script web app URL",
                "https://script.google.com/macros/s/…/exec",
                J.url(act),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        urlInput.edit.setSingleLine(false);
        urlInput.edit.setMaxLines(3);
        urlInput.helper.setText("Deploy apps-script/Code.gs as a Web app (Execute as Me, Access: Anyone) and paste the /exec URL here.");
        urlInput.helper.setVisibility(View.VISIBLE);
        body.addView(urlInput.container);

        body.addView(Ui.spacer(act, 16));

        LinearLayout actions = new LinearLayout(act);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.CENTER_VERTICAL);

        LinearLayout pasteBtn = Ui.outlinedButton(act, p, "Paste", R.drawable.ic_copy, v -> {
            ClipboardManager cm = act.getSystemService(ClipboardManager.class);
            if (cm != null && cm.hasPrimaryClip() && cm.getPrimaryClip() != null
                    && cm.getPrimaryClip().getItemCount() > 0) {
                CharSequence cs = cm.getPrimaryClip().getItemAt(0).coerceToText(act);
                if (cs != null) urlInput.edit.setText(cs.toString().trim());
            }
        });
        actions.addView(pasteBtn);

        View flex = new View(act);
        actions.addView(flex, new LinearLayout.LayoutParams(0, 1, 1f));

        final Dialog[] dlgRef = new Dialog[1];
        LinearLayout saveBtn = Ui.filledButton(act, p, "Save & flush", R.drawable.ic_check, v -> {
            String raw = urlInput.edit.getText().toString().trim();
            if (!raw.isEmpty() && !raw.startsWith("https://")) {
                urlInput.helper.setText("URL should start with https://");
                urlInput.helper.setTextColor(p.error);
                return;
            }
            J.prefs(act).edit().putString("url", raw).apply();
            JournalService s = JournalService.instance;
            if (s != null) s.flush();
            if (dlgRef[0] != null) dlgRef[0].dismiss();
            refresh();
            host.showToast(raw.isEmpty() ? "Web app URL cleared" : "Web app URL saved");
        });
        actions.addView(saveBtn);
        body.addView(actions);

        dlgRef[0] = Ui.showBottomSheet(act, "Google Doc sync",
                "Entries queue offline and upload automatically", body, true);
    }

    private void copyToken() {
        ClipboardManager cm = act.getSystemService(ClipboardManager.class);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("LarkBridge journal token", J.token(act)));
        }
        host.showToast("Script token copied to clipboard");
    }

    private void openJournalDoc() {
        String doc = J.prefs(act).getString("doc", "");
        if (doc.isEmpty()) return;
        try {
            act.startActivity(new Intent(Intent.ACTION_VIEW,
                    Uri.parse("https://docs.google.com/document/d/" + doc)));
        } catch (Exception e) {
            host.showToast("Couldn't open Google Docs");
        }
    }

    // ---------------------------------------------------------------- refresh state

    void refresh() {
        // Permissions check
        List<String> missing = new ArrayList<>();
        if (act.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Microphone");
        }
        if (act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Nearby Bluetooth devices");
        }
        if (act.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            missing.add("Notifications");
        }
        if (!missing.isEmpty()) {
            permBanner.setVisibility(View.VISIBLE);
            permSummary.setText("Required for car Bluetooth audio and background recording: "
                    + TextUtils.join(", ", missing) + ".");
        } else {
            permBanner.setVisibility(View.GONE);
        }

        JournalService s = JournalService.instance;
        boolean recording = s != null && s.isRecording();
        int transcribing = s != null ? s.transcribingCount() : 0;
        int pending = s != null ? s.pendingUploads() : 0;
        String url = J.url(act);
        boolean urlSet = !url.isEmpty();

        if (s == null) {
            statusBadge.setText("Stopped");
            statusBadge.setTextColor(p.statusWarn);
            statusBadge.setBackground(Ui.roundBg(act, p.statusWarnContainer, 12f));
            heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                    Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
            heroIconWrap.setBackground(Ui.roundBg(act, p.statusWarnContainer, 16f));
            heroIcon.setImageResource(R.drawable.ic_warning);
            heroIcon.setImageTintList(android.content.res.ColorStateList.valueOf(p.statusWarn));
            heroTitle.setText("Service waiting for permissions");
            heroSubtitle.setText("Allow microphone and Bluetooth access so LarkBridge can listen for car tags.");
        } else if (recording) {
            long sec = s.recordingSeconds();
            String mmss = String.format(Locale.US, "%02d:%02d", sec / 60, sec % 60);
            statusBadge.setText("Recording");
            statusBadge.setTextColor(p.onErrorContainer);
            statusBadge.setBackground(Ui.roundBg(act, p.errorContainer, 12f));
            heroCard.setBackground(Ui.roundStrokeBg(act, p.errorContainer,
                    Ui.withAlpha(p.error, 120), 1f, 24f));
            heroIconWrap.setBackground(Ui.roundBg(act, p.error, 16f));
            heroIcon.setImageResource(R.drawable.ic_mic);
            heroIcon.setImageTintList(android.content.res.ColorStateList.valueOf(p.onError));
            heroTitle.setText("Recording · " + mmss);
            heroSubtitle.setText(s.isRecorderRouted()
                    ? "Bluetooth SCO audio active. Hang up or tap Stop when finished."
                    : "Connecting Bluetooth SCO audio link to the bridge…");
        } else if (transcribing > 0) {
            statusBadge.setText("Transcribing");
            statusBadge.setTextColor(p.statusWarn);
            statusBadge.setBackground(Ui.roundBg(act, p.statusWarnContainer, 12f));
            heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                    Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
            heroIconWrap.setBackground(Ui.roundBg(act, p.tertiaryContainer, 16f));
            heroIcon.setImageResource(R.drawable.ic_mic);
            heroIcon.setImageTintList(android.content.res.ColorStateList.valueOf(p.onTertiaryContainer));
            heroTitle.setText("Transcribing note…");
            heroSubtitle.setText("Running on-device speech recognition in real time.");
        } else {
            statusBadge.setText("Ready");
            statusBadge.setTextColor(p.statusOk);
            statusBadge.setBackground(Ui.roundBg(act, p.statusOkContainer, 12f));
            heroCard.setBackground(Ui.roundStrokeBg(act, p.surfaceContainer,
                    Ui.withAlpha(p.outlineVariant, 90), 0.75f, 24f));
            heroIconWrap.setBackground(Ui.roundBg(act, p.primaryContainer, 16f));
            heroIcon.setImageResource(R.drawable.ic_mic);
            heroIcon.setImageTintList(android.content.res.ColorStateList.valueOf(p.onPrimaryContainer));
            heroTitle.setText("Listening for car bridge");
            heroSubtitle.setText("Press Voice in the car, say \"Journal\" ("
                    + CommandMap.formatShortPhone(J.ACTION_JOURNAL)
                    + "), speak after the beep, then hang up.");
        }

        // Metrics
        metricQueued.setText(pending == 0 ? "0" : pending + " waiting");
        metricQueued.setTextColor(pending > 0 ? p.statusWarn : p.onSurface);
        metricQueuedSub.setText(pending > 0 ? "Tap to upload" : "Queued");

        String last = s != null ? s.lastResultText() : "—";
        if (last.startsWith("saved ")) last = last.substring(6);
        else if ("none yet".equalsIgnoreCase(last)) last = "None yet";
        metricLast.setText(last);

        metricDoc.setText(urlSet ? "Connected" : "Not set");
        metricDoc.setTextColor(urlSet ? p.statusOk : p.statusWarn);

        // Hero action buttons
        heroActions.removeAllViews();
        if (recording) {
            long rem = Math.max(0, (testEndAtMs - System.currentTimeMillis() + 999) / 1000);
            String lbl = testEndAtMs > 0 && rem > 0 ? "Stop test (" + rem + " s)" : "Stop recording";
            heroActions.addView(Ui.pillButton(act, lbl, R.drawable.ic_stop, p.error, p.onError, 0,
                    Ui.withAlpha(p.onError, 50), 44, v -> {
                        root.removeCallbacks(stopTest);
                        testEndAtMs = 0;
                        if (s != null) s.onAction(J.ACTION_JOURNAL_END, "stop button");
                        refresh();
                    }));
        } else {
            LinearLayout testBtn = Ui.tonalButton(act, p, "10 s test journal", R.drawable.ic_play, v -> {
                JournalService svc = JournalService.instance;
                if (svc == null) {
                    host.showToast("Allow microphone & Bluetooth permissions first");
                    return;
                }
                testEndAtMs = System.currentTimeMillis() + 10_000L;
                svc.onAction(J.ACTION_JOURNAL, "test button");
                root.removeCallbacks(stopTest);
                root.postDelayed(stopTest, 10_000L);
                refresh();
            });
            heroActions.addView(testBtn);
            if (pending > 0 && urlSet) {
                LinearLayout flushBtn = Ui.filledButton(act, p, "Upload now", R.drawable.ic_sync, v -> {
                    if (s != null) s.flush();
                    host.showToast("Uploading queued entries…");
                });
                LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                flp.leftMargin = Ui.dp(act, 10);
                heroActions.addView(flushBtn, flp);
            }
        }

        // Commands preview card
        TextView areaSub = root.findViewWithTag("area_sub");
        if (areaSub != null) areaSub.setText("(" + CommandMap.areaCode(act) + ") 555-0100 – 0199");
        List<CommandMap.Cmd> cmds = CommandMap.load(act);
        int activeTasks = 0;
        for (CommandMap.Cmd c : cmds) {
            if (!CommandMap.isFixed(c.n) && !c.task.isEmpty()) activeTasks++;
        }
        cmdsCountBadge.setText(activeTasks + " tasks");
        cmdsPreviewRow.removeAllViews();
        int shown = 0;
        for (CommandMap.Cmd c : cmds) {
            if (CommandMap.isFixed(c.n) || c.task.isEmpty()) continue;
            if (shown >= 5) break;
            TaskCatalog.Visual vis = TaskCatalog.visualFor(c);
            LinearLayout pill = new LinearLayout(act);
            pill.setOrientation(LinearLayout.HORIZONTAL);
            pill.setGravity(Gravity.CENTER_VERTICAL);
            pill.setBackground(Ui.roundBg(act, p.surfaceHigh, 12f));
            pill.setPadding(Ui.dp(act, 9), Ui.dp(act, 5), Ui.dp(act, 11), Ui.dp(act, 5));
            TextView num = Ui.text(act, CommandMap.two(c.n), 11.5f, p.toneFg(vis.tone), Ui.MONO_BOLD);
            num.setBackground(Ui.roundBg(act, p.toneBg(vis.tone), 6f));
            num.setPadding(Ui.dp(act, 5), Ui.dp(act, 1), Ui.dp(act, 5), Ui.dp(act, 1));
            pill.addView(num);
            TextView lbl = Ui.text(act, c.label, 12.5f, p.onSurface, Ui.SANS_MEDIUM);
            lbl.setPadding(Ui.dp(act, 7), 0, 0, 0);
            pill.addView(lbl);
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.rightMargin = Ui.dp(act, 8);
            cmdsPreviewRow.addView(pill, plp);
            shown++;
        }
        if (activeTasks > shown) {
            TextView more = Ui.pillBadge(act, "+" + (activeTasks - shown) + " more",
                    p.onSurfaceVariant, p.surfaceHigh);
            cmdsPreviewRow.addView(more);
        }

        // Sync settings rows
        if (urlSet) {
            String shortUrl = url.replaceFirst("^https://script\\.google\\.com/macros/s/", "…/");
            if (shortUrl.length() > 34) shortUrl = shortUrl.substring(0, 14) + "…" + shortUrl.substring(shortUrl.length() - 12);
            urlSub.setText("Connected · " + shortUrl);
            urlSub.setTextColor(p.statusOk);
        } else {
            urlSub.setText("Not configured — tap to paste your /exec URL");
            urlSub.setTextColor(p.statusWarn);
        }

        String tok = J.token(act);
        String tail = tok.length() >= 4 ? tok.substring(tok.length() - 4) : tok;
        tokenSub.setText("••••••••" + tail + " · Apps Script TOKEN");

        String doc = J.prefs(act).getString("doc", "");
        if (doc.isEmpty()) {
            docRowDivider.setVisibility(View.GONE);
            docRow.setVisibility(View.GONE);
        } else {
            docRowDivider.setVisibility(View.VISIBLE);
            docRow.setVisibility(View.VISIBLE);
            String dShort = doc.length() > 16 ? doc.substring(0, 8) + "…" + doc.substring(doc.length() - 6) : doc;
            docSub.setText("ID " + dShort + " · Open in Google Docs");
        }

        refreshRecentActivity();
    }

    private void refreshRecentActivity() {
        List<String[]> items = readRecentEvents(5);
        if (items.isEmpty()) {
            activityCard.setVisibility(View.GONE);
            return;
        }
        activityCard.setVisibility(View.VISIBLE);
        activityRows.removeAllViews();
        for (int i = 0; i < items.size(); i++) {
            String[] row = items.get(i);
            LinearLayout line = new LinearLayout(act);
            line.setOrientation(LinearLayout.HORIZONTAL);
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.setPadding(0, Ui.dp(act, 8), 0, Ui.dp(act, 8));

            TextView msg = Ui.text(act, row[0], 13f, p.onSurface, Ui.SANS);
            msg.setSingleLine(true);
            msg.setEllipsize(TextUtils.TruncateAt.END);
            line.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            TextView ts = Ui.text(act, row[1], 11.5f, p.onSurfaceVariant, Ui.MONO);
            ts.setPadding(Ui.dp(act, 10), 0, 0, 0);
            line.addView(ts);

            activityRows.addView(line);
            if (i + 1 < items.size()) activityRows.addView(Ui.divider(act, p));
        }
    }

    private List<String[]> readRecentEvents(int max) {
        List<String[]> out = new ArrayList<>();
        File f = new File(act.getFilesDir(), "journal.log");
        if (!f.exists()) return out;
        List<String> tail = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                tail.add(line);
                if (tail.size() > 60) tail.remove(0);
            }
        } catch (Exception ignored) {
            return out;
        }
        SimpleDateFormat fmt = new SimpleDateFormat("HH:mm", Locale.US);
        for (int i = tail.size() - 1; i >= 0 && out.size() < max; i--) {
            try {
                JSONObject o = new JSONObject(tail.get(i));
                String ev = o.optString("event");
                String label = null;
                if ("uploaded".equals(ev)) {
                    label = "Journal entry uploaded to Google Doc";
                } else if ("entry".equals(ev)) {
                    label = "Transcribed note (" + o.optInt("seconds") + " s)";
                } else if ("relay".equals(ev)) {
                    int n = o.optInt("action", -1);
                    String task = o.optString("task", "");
                    String term = o.optString("term", "");
                    if (!task.isEmpty()) {
                        label = "Ran #" + CommandMap.two(n) + " · " + task + (term.isEmpty() ? "" : " (" + term + ")");
                    } else if (n >= 0) {
                        label = "Relayed #" + CommandMap.two(n) + " (no Tasker task)";
                    }
                } else if ("contacts_synced".equals(ev)) {
                    label = "Contacts synced (" + o.optInt("created") + " added, " + o.optInt("renamed") + " renamed)";
                } else if ("session_no_audio".equals(ev)) {
                    label = "Journal skipped (" + o.optString("error", "no audio") + ")";
                } else if ("service_start".equals(ev)) {
                    label = "Bridge listener started";
                }
                if (label != null) {
                    long ts = o.optLong("ts_ms", 0);
                    out.add(new String[] {label, ts > 0 ? fmt.format(new Date(ts)) : ""});
                }
            } catch (Exception ignored) {
                // ignore malformed line
            }
        }
        return out;
    }
}
