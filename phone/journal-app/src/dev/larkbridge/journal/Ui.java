package dev.larkbridge.journal;

import android.animation.AnimatorSet;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * Pure-Android Material 3 / Material You component kit. Uses native Android dynamic color tokens
 * (API 33+ tonal palettes, API 34+ Material 3 semantic tokens) with zero external dependencies.
 */
final class Ui {
    static final Typeface SANS = Typeface.create("sans-serif", Typeface.NORMAL);
    static final Typeface SANS_MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    static final Typeface MONO = Typeface.create("monospace", Typeface.NORMAL);
    static final Typeface MONO_BOLD = Typeface.create("monospace", Typeface.BOLD);

    static final class Palette {
        final boolean dark;
        final int surface;
        final int surfaceLow;
        final int surfaceContainer;
        final int surfaceHigh;
        final int surfaceHighest;
        final int onSurface;
        final int onSurfaceVariant;
        final int primary;
        final int onPrimary;
        final int primaryContainer;
        final int onPrimaryContainer;
        final int secondaryContainer;
        final int onSecondaryContainer;
        final int tertiary;
        final int tertiaryContainer;
        final int onTertiaryContainer;
        final int outline;
        final int outlineVariant;
        final int error;
        final int onError;
        final int errorContainer;
        final int onErrorContainer;
        final int recAccent;
        final int recOnAccent;
        final int recContainer;
        final int recOnContainer;
        final int statusOk;
        final int statusOkContainer;
        final int statusWarn;
        final int statusWarnContainer;
        final int catTeal;
        final int catTealContainer;
        final int catAmber;
        final int catAmberContainer;
        final int catPurple;
        final int catPurpleContainer;
        final int catCoral;
        final int catCoralContainer;
        final int ripple;

        Palette(Context ctx) {
            dark = (ctx.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
                    == Configuration.UI_MODE_NIGHT_YES;
            surface = ctx.getColor(R.color.md_surface);
            surfaceLow = ctx.getColor(R.color.md_surface_container_low);
            surfaceContainer = ctx.getColor(R.color.md_surface_container);
            surfaceHigh = ctx.getColor(R.color.md_surface_container_high);
            surfaceHighest = ctx.getColor(R.color.md_surface_container_highest);
            onSurface = ctx.getColor(R.color.md_on_surface);
            onSurfaceVariant = ctx.getColor(R.color.md_on_surface_variant);
            primary = ctx.getColor(R.color.md_primary);
            onPrimary = ctx.getColor(R.color.md_on_primary);
            primaryContainer = ctx.getColor(R.color.md_primary_container);
            onPrimaryContainer = ctx.getColor(R.color.md_on_primary_container);
            secondaryContainer = ctx.getColor(R.color.md_secondary_container);
            onSecondaryContainer = ctx.getColor(R.color.md_on_secondary_container);
            tertiary = ctx.getColor(R.color.md_tertiary);
            tertiaryContainer = ctx.getColor(R.color.md_tertiary_container);
            onTertiaryContainer = ctx.getColor(R.color.md_on_tertiary_container);
            outline = ctx.getColor(R.color.md_outline);
            outlineVariant = ctx.getColor(R.color.md_outline_variant);
            error = ctx.getColor(R.color.md_error);
            onError = ctx.getColor(R.color.md_on_error);
            errorContainer = ctx.getColor(R.color.md_error_container);
            onErrorContainer = ctx.getColor(R.color.md_on_error_container);
            recAccent = ctx.getColor(R.color.rec_accent);
            recOnAccent = ctx.getColor(R.color.rec_on_accent);
            recContainer = ctx.getColor(R.color.rec_container);
            recOnContainer = ctx.getColor(R.color.rec_on_container);
            statusOk = ctx.getColor(R.color.status_ok);
            statusOkContainer = ctx.getColor(R.color.status_ok_container);
            statusWarn = ctx.getColor(R.color.status_warn);
            statusWarnContainer = ctx.getColor(R.color.status_warn_container);
            catTeal = ctx.getColor(R.color.cat_teal);
            catTealContainer = ctx.getColor(R.color.cat_teal_container);
            catAmber = ctx.getColor(R.color.cat_amber);
            catAmberContainer = ctx.getColor(R.color.cat_amber_container);
            catPurple = ctx.getColor(R.color.cat_purple);
            catPurpleContainer = ctx.getColor(R.color.cat_purple_container);
            catCoral = ctx.getColor(R.color.cat_coral);
            catCoralContainer = ctx.getColor(R.color.cat_coral_container);
            ripple = withAlpha(onSurface, dark ? 34 : 26);
        }

        int toneFg(TaskCatalog.Tone t) {
            switch (t) {
                case PRIMARY: return onPrimaryContainer;
                case TEAL: return catTeal;
                case AMBER: return catAmber;
                case TERTIARY: return catPurple;
                case CORAL: return catCoral;
                default: return onSurfaceVariant;
            }
        }

        int toneBg(TaskCatalog.Tone t) {
            switch (t) {
                case PRIMARY: return primaryContainer;
                case TEAL: return catTealContainer;
                case AMBER: return catAmberContainer;
                case TERTIARY: return catPurpleContainer;
                case CORAL: return catCoralContainer;
                default: return surfaceHigh;
            }
        }
    }

    private Ui() {}

    static Palette palette(Context ctx) {
        return new Palette(ctx);
    }

    static int dp(Context ctx, float dp) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, dp, ctx.getResources().getDisplayMetrics()));
    }

    static float dpf(Context ctx, float dp) {
        return TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, dp, ctx.getResources().getDisplayMetrics());
    }

    static int withAlpha(int color, int alpha) {
        return Color.argb(alpha, Color.red(color), Color.green(color), Color.blue(color));
    }

    static void tick(View v) {
        if (v != null) v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
    }

    static void clickHaptic(View v) {
        if (v != null) v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
    }

    /** Edge-to-edge transparent system bars with adaptive dark/light icon contrast. */
    @SuppressWarnings("deprecation")
    static void setupEdgeToEdge(Activity act) {
        Window w = act.getWindow();
        w.setDecorFitsSystemWindows(false);
        Palette p = palette(act);
        View decor = w.getDecorView();
        decor.setBackgroundColor(p.surface);
        WindowInsetsController c = w.getInsetsController();
        if (c != null) {
            int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            c.setSystemBarsAppearance(p.dark ? 0 : mask, mask);
        }
    }

    // ---------------------------------------------------------------- drawables

    static GradientDrawable roundBg(Context ctx, int fill, float radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(dpf(ctx, radiusDp));
        return g;
    }

    static GradientDrawable roundStrokeBg(Context ctx, int fill, int stroke, float strokeDp, float radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setStroke(Math.max(1, dp(ctx, strokeDp)), stroke);
        g.setCornerRadius(dpf(ctx, radiusDp));
        return g;
    }

    static GradientDrawable topRoundBg(Context ctx, int fill, float radiusDp) {
        float r = dpf(ctx, radiusDp);
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadii(new float[] {r, r, r, r, 0, 0, 0, 0});
        return g;
    }

    static Drawable ripple(Context ctx, int fill, int rippleColor, float radiusDp) {
        GradientDrawable content = roundBg(ctx, fill, radiusDp);
        GradientDrawable mask = roundBg(ctx, Color.WHITE, radiusDp);
        return new RippleDrawable(ColorStateList.valueOf(rippleColor), content, mask);
    }

    static Drawable rippleStroke(Context ctx, int fill, int stroke, float strokeDp, int rippleColor, float radiusDp) {
        GradientDrawable content = roundStrokeBg(ctx, fill, stroke, strokeDp, radiusDp);
        GradientDrawable mask = roundBg(ctx, Color.WHITE, radiusDp);
        return new RippleDrawable(ColorStateList.valueOf(rippleColor), content, mask);
    }

    static Drawable appMarkDrawable(Context ctx) {
        Drawable bg = ctx.getDrawable(R.drawable.ic_launcher_background);
        Drawable fg = ctx.getDrawable(R.drawable.ic_launcher_foreground);
        if (bg == null || fg == null) return ctx.getDrawable(R.mipmap.ic_launcher);
        return new LayerDrawable(new Drawable[] {bg, fg});
    }

    // ---------------------------------------------------------------- typography & icons

    static TextView text(Context ctx, String str, float sp, int color, Typeface tf) {
        TextView tv = new TextView(ctx);
        tv.setText(str);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        tv.setTextColor(color);
        tv.setTypeface(tf);
        return tv;
    }

    static ImageView icon(Context ctx, int resId, int sizeDp, int tint) {
        ImageView iv = new ImageView(ctx);
        iv.setImageResource(resId);
        iv.setImageTintList(ColorStateList.valueOf(tint));
        int px = dp(ctx, sizeDp);
        iv.setLayoutParams(new LinearLayout.LayoutParams(px, px));
        iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        return iv;
    }

    static View divider(Context ctx, Palette p) {
        View v = new View(ctx);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(ctx, 1)));
        v.setLayoutParams(lp);
        v.setBackgroundColor(withAlpha(p.outlineVariant, p.dark ? 110 : 140));
        return v;
    }

    static View spacer(Context ctx, float heightDp) {
        View v = new View(ctx);
        v.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(ctx, heightDp)));
        return v;
    }

    // ---------------------------------------------------------------- buttons & chips

    static LinearLayout pillButton(Context ctx, String label, int iconRes, int bg, int fg, int stroke,
            int rippleColor, int heightDp, View.OnClickListener onClick) {
        LinearLayout btn = new LinearLayout(ctx);
        btn.setOrientation(LinearLayout.HORIZONTAL);
        btn.setGravity(Gravity.CENTER);
        btn.setMinimumHeight(dp(ctx, heightDp));
        btn.setPadding(dp(ctx, iconRes != 0 ? 16 : 20), dp(ctx, 10), dp(ctx, 20), dp(ctx, 10));
        btn.setBackground(stroke != 0
                ? rippleStroke(ctx, bg, stroke, 1f, rippleColor, 24f)
                : ripple(ctx, bg, rippleColor, 24f));
        btn.setClickable(true);
        btn.setFocusable(true);
        if (iconRes != 0) {
            ImageView iv = icon(ctx, iconRes, 18, fg);
            LinearLayout.LayoutParams ilp = (LinearLayout.LayoutParams) iv.getLayoutParams();
            ilp.rightMargin = dp(ctx, 8);
            btn.addView(iv);
        }
        TextView tv = text(ctx, label, 14f, fg, SANS_MEDIUM);
        tv.setSingleLine(true);
        tv.setEllipsize(TextUtils.TruncateAt.END);
        btn.addView(tv);
        if (onClick != null) {
            btn.setOnClickListener(v -> {
                clickHaptic(v);
                onClick.onClick(v);
            });
        }
        return btn;
    }

    static LinearLayout filledButton(Context ctx, Palette p, String label, int iconRes, View.OnClickListener onClick) {
        return pillButton(ctx, label, iconRes, p.primary, p.onPrimary, 0,
                withAlpha(p.onPrimary, 50), 46, onClick);
    }

    static LinearLayout tonalButton(Context ctx, Palette p, String label, int iconRes, View.OnClickListener onClick) {
        return pillButton(ctx, label, iconRes, p.secondaryContainer, p.onSecondaryContainer, 0,
                p.ripple, 44, onClick);
    }

    static LinearLayout outlinedButton(Context ctx, Palette p, String label, int iconRes, View.OnClickListener onClick) {
        return pillButton(ctx, label, iconRes, Color.TRANSPARENT, p.onSurface, p.outlineVariant,
                p.ripple, 44, onClick);
    }

    static LinearLayout textButton(Context ctx, Palette p, String label, int fg, int iconRes, View.OnClickListener onClick) {
        return pillButton(ctx, label, iconRes, Color.TRANSPARENT, fg, 0, p.ripple, 40, onClick);
    }

    static FrameLayout iconButton(Context ctx, Palette p, int iconRes, int tint, int bg,
            String desc, View.OnClickListener onClick) {
        FrameLayout f = new FrameLayout(ctx);
        int sz = dp(ctx, 42);
        f.setLayoutParams(new LinearLayout.LayoutParams(sz, sz));
        f.setBackground(ripple(ctx, bg, p.ripple, 21f));
        f.setContentDescription(desc);
        f.setClickable(true);
        f.setFocusable(true);
        ImageView iv = new ImageView(ctx);
        iv.setImageResource(iconRes);
        iv.setImageTintList(ColorStateList.valueOf(tint));
        int ic = dp(ctx, 20);
        FrameLayout.LayoutParams flp = new FrameLayout.LayoutParams(ic, ic, Gravity.CENTER);
        f.addView(iv, flp);
        if (onClick != null) {
            f.setOnClickListener(v -> {
                clickHaptic(v);
                onClick.onClick(v);
            });
        }
        return f;
    }

    static LinearLayout filterChip(Context ctx, Palette p, String label, boolean selected,
            int iconRes, View.OnClickListener onClick) {
        LinearLayout chip = new LinearLayout(ctx);
        chip.setOrientation(LinearLayout.HORIZONTAL);
        chip.setGravity(Gravity.CENTER_VERTICAL);
        chip.setMinimumHeight(dp(ctx, 36));
        int bg = selected ? p.secondaryContainer : Color.TRANSPARENT;
        int fg = selected ? p.onSecondaryContainer : p.onSurfaceVariant;
        int stroke = selected ? 0 : p.outlineVariant;
        chip.setBackground(stroke != 0
                ? rippleStroke(ctx, bg, stroke, 1f, p.ripple, 10f)
                : ripple(ctx, bg, p.ripple, 10f));
        chip.setPadding(dp(ctx, (selected || iconRes != 0) ? 10 : 14), dp(ctx, 6), dp(ctx, 14), dp(ctx, 6));
        chip.setClickable(true);
        chip.setFocusable(true);
        int ic = iconRes != 0 ? iconRes : (selected ? R.drawable.ic_check : 0);
        if (ic != 0) {
            ImageView iv = icon(ctx, ic, 16, fg);
            LinearLayout.LayoutParams ilp = (LinearLayout.LayoutParams) iv.getLayoutParams();
            ilp.rightMargin = dp(ctx, 6);
            chip.addView(iv);
        }
        TextView tv = text(ctx, label, 13.5f, fg, SANS_MEDIUM);
        tv.setSingleLine(true);
        chip.addView(tv);
        if (onClick != null) {
            chip.setOnClickListener(v -> {
                tick(v);
                onClick.onClick(v);
            });
        }
        return chip;
    }

    static TextView pillBadge(Context ctx, String label, int fg, int bg) {
        TextView tv = text(ctx, label, 11.5f, fg, SANS_MEDIUM);
        tv.setBackground(roundBg(ctx, bg, 12f));
        tv.setPadding(dp(ctx, 9), dp(ctx, 3), dp(ctx, 9), dp(ctx, 3));
        tv.setSingleLine(true);
        return tv;
    }

    static LinearLayout card(Context ctx, Palette p, int bg, float radiusDp) {
        LinearLayout c = new LinearLayout(ctx);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setBackground(roundStrokeBg(ctx, bg, withAlpha(p.outlineVariant, p.dark ? 75 : 95), 0.75f, radiusDp));
        return c;
    }

    // ---------------------------------------------------------------- Material 3 outlined input

    static final class InputField {
        final LinearLayout container;
        final EditText edit;
        final TextView helper;

        InputField(LinearLayout container, EditText edit, TextView helper) {
            this.container = container;
            this.edit = edit;
            this.helper = helper;
        }
    }

    static InputField outlinedInput(Context ctx, Palette p, String label, String hint,
            String value, int inputType) {
        LinearLayout wrap = new LinearLayout(ctx);
        wrap.setOrientation(LinearLayout.VERTICAL);

        TextView lbl = text(ctx, label, 12.5f, p.onSurfaceVariant, SANS_MEDIUM);
        lbl.setPadding(dp(ctx, 4), 0, 0, dp(ctx, 6));
        wrap.addView(lbl);

        EditText et = new EditText(ctx);
        et.setInputType(inputType);
        et.setHint(hint);
        et.setHintTextColor(withAlpha(p.onSurfaceVariant, 150));
        et.setTextColor(p.onSurface);
        et.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15.5f);
        et.setTypeface(SANS);
        et.setText(value == null ? "" : value);
        et.setPadding(dp(ctx, 14), dp(ctx, 12), dp(ctx, 14), dp(ctx, 12));
        et.setMinimumHeight(dp(ctx, 48));
        et.setBackground(roundStrokeBg(ctx, p.surfaceContainer, p.outlineVariant, 1f, 14f));
        et.setOnFocusChangeListener((v, hasFocus) -> {
            lbl.setTextColor(hasFocus ? p.primary : p.onSurfaceVariant);
            et.setBackground(roundStrokeBg(ctx,
                    hasFocus ? p.surfaceHigh : p.surfaceContainer,
                    hasFocus ? p.primary : p.outlineVariant,
                    hasFocus ? 1.8f : 1f, 14f));
        });
        wrap.addView(et, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView helper = text(ctx, "", 12f, p.onSurfaceVariant, SANS);
        helper.setPadding(dp(ctx, 4), dp(ctx, 4), dp(ctx, 4), 0);
        helper.setVisibility(View.GONE);
        wrap.addView(helper);

        return new InputField(wrap, et, helper);
    }

    // ---------------------------------------------------------------- Material 3 Modal Bottom Sheet

    static final class Sheet {
        final Dialog dialog;
        final TextView title;
        final TextView subtitle;

        Sheet(Dialog dialog, TextView title, TextView subtitle) {
            this.dialog = dialog;
            this.title = title;
            this.subtitle = subtitle;
        }

        void dismiss() { dialog.dismiss(); }
    }

    @SuppressWarnings("deprecation")
    static Dialog showBottomSheet(Activity act, String title, String subtitle, View content,
            boolean scrollable) {
        return openBottomSheet(act, title, subtitle, content, null, scrollable).dialog;
    }

    @SuppressWarnings("deprecation")
    static Dialog showBottomSheet(Activity act, String title, String subtitle, View content,
            View stickyFooter, boolean scrollable) {
        return openBottomSheet(act, title, subtitle, content, stickyFooter, scrollable).dialog;
    }

    @SuppressWarnings("deprecation")
    static Sheet openBottomSheet(Activity act, String title, String subtitle, View content,
            View stickyFooter, boolean scrollable) {
        Palette p = palette(act);
        Dialog dialog = new Dialog(act, R.style.Theme_LarkBridge_BottomSheet);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);

        FrameLayout backdrop = new FrameLayout(act);
        backdrop.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        backdrop.setOnClickListener(v -> dialog.dismiss());

        LinearLayout sheet = new LinearLayout(act);
        sheet.setOrientation(LinearLayout.VERTICAL);
        sheet.setBackground(topRoundBg(act, p.surfaceLow, 28f));
        sheet.setClickable(true);
        sheet.setElevation(dpf(act, 12));

        // Drag handle
        View handle = new View(act);
        handle.setBackground(roundBg(act, withAlpha(p.onSurfaceVariant, 100), 2f));
        LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(dp(act, 36), dp(act, 4));
        hlp.gravity = Gravity.CENTER_HORIZONTAL;
        hlp.topMargin = dp(act, 12);
        hlp.bottomMargin = dp(act, 8);
        sheet.addView(handle, hlp);

        // Header
        LinearLayout header = new LinearLayout(act);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(act, 22), dp(act, 4), dp(act, 14), dp(act, 12));

        LinearLayout titles = new LinearLayout(act);
        titles.setOrientation(LinearLayout.VERTICAL);
        TextView titleTv = text(act, title, 20f, p.onSurface, SANS_MEDIUM);
        titles.addView(titleTv);
        TextView subTv = text(act, subtitle == null ? "" : subtitle, 13f, p.onSurfaceVariant, SANS);
        subTv.setPadding(0, dp(act, 2), 0, 0);
        subTv.setVisibility(subtitle != null && !subtitle.isEmpty() ? View.VISIBLE : View.GONE);
        titles.addView(subTv);
        header.addView(titles, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        header.addView(iconButton(act, p, R.drawable.ic_close, p.onSurfaceVariant,
                Color.TRANSPARENT, "Close", v -> dialog.dismiss()));
        sheet.addView(header);
        sheet.addView(divider(act, p));

        if (scrollable) {
            ScrollView sv = new ScrollView(act);
            sv.setOverScrollMode(View.OVER_SCROLL_IF_CONTENT_SCROLLS);
            sv.setVerticalScrollBarEnabled(false);
            sv.setFillViewport(true);
            sv.addView(content, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
            sheet.addView(sv, slp);
        } else {
            sheet.addView(content, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }

        if (stickyFooter != null) {
            sheet.addView(divider(act, p));
            sheet.addView(stickyFooter, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }

        int screenW = act.getResources().getDisplayMetrics().widthPixels;
        int screenH = act.getResources().getDisplayMetrics().heightPixels;
        int maxW = Math.min(screenW, dp(act, 560));
        int maxH = Math.round(screenH * 0.90f);

        FrameLayout.LayoutParams sheetLp = new FrameLayout.LayoutParams(
                maxW, scrollable ? ViewGroup.LayoutParams.WRAP_CONTENT : ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        backdrop.addView(sheet, sheetLp);

        // Respect nav bar & IME keyboard smoothly
        backdrop.setOnApplyWindowInsetsListener((v, insets) -> {
            int bottom = Math.max(
                    insets.getInsets(WindowInsets.Type.navigationBars()).bottom,
                    insets.getInsets(WindowInsets.Type.ime()).bottom);
            int top = insets.getInsets(WindowInsets.Type.statusBars()).top + dp(act, 28);
            sheet.setPadding(0, 0, 0, bottom + dp(act, 10));
            backdrop.setPadding(0, top, 0, 0);
            return insets;
        });

        dialog.setContentView(backdrop);
        Window w = dialog.getWindow();
        if (w != null) {
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
            w.setDecorFitsSystemWindows(false);
            w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            WindowInsetsController ic = w.getInsetsController();
            if (ic != null) {
                int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                        | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
                ic.setSystemBarsAppearance(p.dark ? 0 : mask, mask);
            }
        }

        sheet.setTranslationY(dpf(act, 140));
        sheet.setAlpha(0f);
        dialog.show();
        sheet.post(() -> {
            if (sheet.getHeight() > maxH) {
                ViewGroup.LayoutParams lp = sheet.getLayoutParams();
                lp.height = maxH;
                sheet.setLayoutParams(lp);
            }
            sheet.animate()
                    .translationY(0f)
                    .alpha(1f)
                    .setDuration(220)
                    .setInterpolator(new DecelerateInterpolator(1.8f))
                    .start();
        });
        return new Sheet(dialog, titleTv, subTv);
    }

    // ---------------------------------------------------------------- Material 3 Floating Snackbar

    private static final Handler SNACK_HANDLER = new Handler(Looper.getMainLooper());
    private static Runnable snackDismiss;

    static void showSnackbar(FrameLayout host, String message, String actionLabel, Runnable action) {
        if (host == null) return;
        Context ctx = host.getContext();
        Palette p = palette(ctx);
        SNACK_HANDLER.removeCallbacksAndMessages(null);
        for (int i = host.getChildCount() - 1; i >= 0; i--) {
            View child = host.getChildAt(i);
            if ("snackbar".equals(child.getTag())) host.removeViewAt(i);
        }

        int invBg = p.dark ? Color.parseColor("#E6E1E5") : Color.parseColor("#313033");
        int invFg = p.dark ? Color.parseColor("#1C1B1F") : Color.parseColor("#F4EFF4");
        int invAct = p.dark ? Color.parseColor("#005AC1") : Color.parseColor("#A8C7FA");

        LinearLayout bar = new LinearLayout(ctx);
        bar.setTag("snackbar");
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(roundBg(ctx, invBg, 14f));
        bar.setElevation(dpf(ctx, 8));
        bar.setPadding(dp(ctx, 16), dp(ctx, 12), dp(ctx, actionLabel != null ? 10 : 16), dp(ctx, 12));

        TextView msg = text(ctx, message, 13.5f, invFg, SANS);
        msg.setMaxLines(2);
        msg.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(msg, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        if (actionLabel != null && action != null) {
            TextView actBtn = text(ctx, actionLabel, 13.5f, invAct, SANS_MEDIUM);
            actBtn.setPadding(dp(ctx, 12), dp(ctx, 6), dp(ctx, 8), dp(ctx, 6));
            actBtn.setBackground(ripple(ctx, Color.TRANSPARENT, withAlpha(invAct, 45), 10f));
            actBtn.setOnClickListener(v -> {
                clickHaptic(v);
                SNACK_HANDLER.removeCallbacks(snackDismiss);
                host.removeView(bar);
                action.run();
            });
            bar.addView(actBtn);
        }

        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        lp.leftMargin = dp(ctx, 16);
        lp.rightMargin = dp(ctx, 16);
        lp.bottomMargin = dp(ctx, 14);
        host.addView(bar, lp);

        bar.setAlpha(0f);
        bar.setTranslationY(dpf(ctx, 18));
        bar.animate().alpha(1f).translationY(0f).setDuration(180).start();

        snackDismiss = () -> bar.animate().alpha(0f).translationY(dpf(ctx, 12)).setDuration(160)
                .withEndAction(() -> host.removeView(bar)).start();
        SNACK_HANDLER.postDelayed(snackDismiss, action != null ? 5500 : 3400);
    }

    // ---------------------------------------------------------------- Live recording indicator & panel

    /** Pulsing red recording dot with a soft breathing halo. Auto-stops when detached. */
    static final class PulseDot {
        final FrameLayout view;
        private final View halo;
        private AnimatorSet anim;
        private boolean running;

        PulseDot(Context ctx, int sizeDp, int color) {
            int outer = dp(ctx, sizeDp);
            int inner = Math.max(dp(ctx, 8), Math.round(outer * 0.52f));
            view = new FrameLayout(ctx);
            view.setLayoutParams(new LinearLayout.LayoutParams(outer, outer));

            halo = new View(ctx);
            halo.setBackground(roundBg(ctx, withAlpha(color, 110), sizeDp));
            view.addView(halo, new FrameLayout.LayoutParams(outer, outer, Gravity.CENTER));

            View core = new View(ctx);
            core.setBackground(roundBg(ctx, color, sizeDp));
            view.addView(core, new FrameLayout.LayoutParams(inner, inner, Gravity.CENTER));

            view.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                @Override public void onViewAttachedToWindow(View v) {}
                @Override public void onViewDetachedFromWindow(View v) { stop(); }
            });
        }

        void start() {
            if (running) return;
            running = true;
            ObjectAnimator sx = ObjectAnimator.ofFloat(halo, View.SCALE_X, 0.65f, 1.15f);
            ObjectAnimator sy = ObjectAnimator.ofFloat(halo, View.SCALE_Y, 0.65f, 1.15f);
            ObjectAnimator a = ObjectAnimator.ofFloat(halo, View.ALPHA, 0.95f, 0.15f);
            for (ObjectAnimator oa : new ObjectAnimator[] {sx, sy, a}) {
                oa.setRepeatCount(ValueAnimator.INFINITE);
                oa.setRepeatMode(ValueAnimator.REVERSE);
                oa.setDuration(750);
            }
            anim = new AnimatorSet();
            anim.playTogether(sx, sy, a);
            anim.start();
        }

        void stop() {
            running = false;
            if (anim != null) {
                anim.cancel();
                anim = null;
            }
            halo.setScaleX(1f);
            halo.setScaleY(1f);
            halo.setAlpha(0.45f);
        }
    }

    /** Large, unmistakable recording panel shared by JournalView and QuickJournalActivity. */
    static final class RecordingPanel {
        final LinearLayout root;
        private final PulseDot dot;
        private final TextView tagBadge;
        private final TextView kindTitle;
        private final TextView timerView;
        private final TextView subtitleView;
        private final TextView stopText;

        RecordingPanel(Context ctx, Palette p, View trailingHeaderView, View.OnClickListener onStop) {
            root = new LinearLayout(ctx);
            root.setOrientation(LinearLayout.VERTICAL);

            LinearLayout header = new LinearLayout(ctx);
            header.setOrientation(LinearLayout.HORIZONTAL);
            header.setGravity(Gravity.CENTER_VERTICAL);

            dot = new PulseDot(ctx, 20, p.recAccent);
            ((LinearLayout.LayoutParams) dot.view.getLayoutParams()).rightMargin = dp(ctx, 8);
            header.addView(dot.view);

            TextView recPill = pillBadge(ctx, "RECORDING", p.recOnAccent, p.recAccent);
            recPill.setLetterSpacing(0.08f);
            header.addView(recPill);

            tagBadge = pillBadge(ctx, "Neon Relay", p.recOnContainer, withAlpha(p.recAccent, 38));
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            tlp.leftMargin = dp(ctx, 8);
            tagBadge.setVisibility(View.GONE);
            header.addView(tagBadge, tlp);

            header.addView(new View(ctx), new LinearLayout.LayoutParams(0, 1, 1f));
            if (trailingHeaderView != null) header.addView(trailingHeaderView);
            root.addView(header);

            kindTitle = text(ctx, "Journal", 22f, p.recOnContainer, SANS_MEDIUM);
            kindTitle.setPadding(0, dp(ctx, 12), 0, 0);
            root.addView(kindTitle);

            timerView = text(ctx, "00:00", 44f, p.recOnContainer, MONO_BOLD);
            timerView.setFontFeatureSettings("tnum");
            timerView.setPadding(0, dp(ctx, 4), 0, 0);
            root.addView(timerView);

            subtitleView = text(ctx, "", 13.5f, withAlpha(p.recOnContainer, 215), SANS);
            subtitleView.setPadding(0, dp(ctx, 2), 0, dp(ctx, 18));
            root.addView(subtitleView);

            LinearLayout stopBtn = new LinearLayout(ctx);
            stopBtn.setOrientation(LinearLayout.HORIZONTAL);
            stopBtn.setGravity(Gravity.CENTER);
            stopBtn.setMinimumHeight(dp(ctx, 58));
            stopBtn.setPadding(dp(ctx, 20), dp(ctx, 14), dp(ctx, 20), dp(ctx, 14));
            stopBtn.setBackground(ripple(ctx, p.recAccent, withAlpha(p.recOnAccent, 65), 29f));
            stopBtn.setClickable(true);
            stopBtn.setFocusable(true);
            stopBtn.setElevation(dpf(ctx, 2));

            ImageView stopIcon = icon(ctx, R.drawable.ic_stop, 22, p.recOnAccent);
            ((LinearLayout.LayoutParams) stopIcon.getLayoutParams()).rightMargin = dp(ctx, 10);
            stopBtn.addView(stopIcon);

            stopText = text(ctx, "Stop & save", 16.5f, p.recOnAccent, SANS_MEDIUM);
            stopText.setSingleLine(true);
            stopBtn.addView(stopText);

            if (onStop != null) {
                stopBtn.setOnClickListener(v -> {
                    clickHaptic(v);
                    onStop.onClick(v);
                });
            }
            root.addView(stopBtn, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }

        void update(RecordingKind kind, long elapsedSeconds, String subtitle, String stopLabel) {
            kindTitle.setText(kind.label);
            tagBadge.setVisibility(kind == RecordingKind.PLAN ? View.VISIBLE : View.GONE);
            timerView.setText(RecordingKind.formatElapsed(elapsedSeconds));
            subtitleView.setText(subtitle);
            stopText.setText(stopLabel);
        }

        void setPulsing(boolean pulsing) {
            if (pulsing) dot.start();
            else dot.stop();
        }
    }

    static String recordingSubtitle(JournalService s, RecordingKind kind) {
        if (kind == RecordingKind.QUICK_JOURNAL) {
            if (s == null || !s.isPhoneRecorderActive()) return "Starting phone mic…";
            if (s.isPhoneSpeechDetected()) return "Phone mic · Hearing speech · Auto-stops on silence";
            return "Phone mic · Speak now · Auto-stops on silence";
        }
        if (kind == RecordingKind.PLAN) {
            return (s != null && s.isRecorderRouted())
                    ? "Car Bluetooth mic active · Sends to Neon Relay"
                    : "Connecting car Bluetooth mic…";
        }
        return (s != null && s.isRecorderRouted())
                ? "Car Bluetooth mic active"
                : "Connecting car Bluetooth mic…";
    }
}
