package org.cellnative.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Themes and the handful of building blocks every CellNative screen is made of. */
final class Ui {
    static final class Theme {
        final String name;
        final int bg, surface, surface2, fg, dim, accent, onAccent, ok, warn, bad;

        Theme(String name, int bg, int surface, int surface2, int fg, int dim, int accent, int onAccent) {
            this.name = name; this.bg = bg; this.surface = surface; this.surface2 = surface2;
            this.fg = fg; this.dim = dim; this.accent = accent; this.onAccent = onAccent;
            ok = Color.rgb(95, 211, 141); warn = Color.rgb(242, 193, 78); bad = Color.rgb(255, 107, 107);
        }
    }

    static final Theme[] THEMES = {
        new Theme("Classic", c(0x14161D), c(0x1C1F29), c(0x262A37), c(0xE6E9F0), c(0x9AA1B2), c(0x4C9DFF), c(0x0B1220)),
        new Theme("OLED black", c(0x000000), c(0x0E0E10), c(0x1A1A1E), c(0xF2F2F2), c(0x8E8E96), c(0x4C9DFF), c(0x000000)),
        new Theme("Midnight", c(0x0B1026), c(0x141B3A), c(0x1E2750), c(0xE8ECFF), c(0x98A2CC), c(0x7AA2FF), c(0x0B1026)),
        new Theme("Crimson", c(0x170D10), c(0x24141A), c(0x331C24), c(0xF5E9EC), c(0xB89CA4), c(0xFF5A6E), c(0x1A0508)),
        new Theme("Forest", c(0x0D1611), c(0x15231B), c(0x1F3327), c(0xE7F2EB), c(0x9CB5A6), c(0x5FD38D), c(0x06130B)),
        new Theme("Amethyst", c(0x130F1C), c(0x1E182C), c(0x2A223D), c(0xEEE9F7), c(0xA79DBE), c(0xB48CFF), c(0x140A26)),
        new Theme("Light", c(0xF3F4F7), c(0xFFFFFF), c(0xE8EAF0), c(0x15171C), c(0x5F6675), c(0x2F6FEB), c(0xFFFFFF)),
    };

    private static int c(int rgb) { return 0xFF000000 | rgb; }

    static SharedPreferences prefs(Context ctx) {
        return ctx.getSharedPreferences("cellnative", Context.MODE_PRIVATE);
    }

    static Theme theme(Context ctx) {
        String n = prefs(ctx).getString("theme", "Classic");
        for (Theme t : THEMES) if (t.name.equals(n)) return t;
        return THEMES[0];
    }

    static void applyWindow(Activity a) {
        Theme t = theme(a);
        Window w = a.getWindow();
        w.setStatusBarColor(t.bg);
        w.setNavigationBarColor(t.bg);
        // getDecorView() makes the window's view if it is not there yet (getInsetsController() alone
        // crashes when called before setContentView).
        android.view.WindowInsetsController ic = w.getDecorView().getWindowInsetsController();
        if (ic != null) {
            boolean light = t.name.equals("Light");
            int bits = android.view.WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                     | android.view.WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            ic.setSystemBarsAppearance(light ? bits : 0, bits);
        }
    }

    static int dp(Context ctx, float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, ctx.getResources().getDisplayMetrics());
    }

    static TextView text(Context ctx, String s, float sp, int color) {
        TextView t = new TextView(ctx);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    static TextView bold(Context ctx, String s, float sp, int color) {
        TextView t = text(ctx, s, sp, color);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        return t;
    }

    static GradientDrawable rounded(int color, float radiusPx) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(radiusPx);
        return g;
    }

    /** A rounded pill button: accent (filled) or quiet (surface). */
    static TextView pill(Context ctx, String label, boolean accent, View.OnClickListener l) {
        Theme t = theme(ctx);
        TextView b = bold(ctx, label, 14, accent ? t.onAccent : t.fg);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(ctx, 18), dp(ctx, 10), dp(ctx, 18), dp(ctx, 10));
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { android.R.attr.state_pressed }, rounded(accent ? blend(t.accent, t.fg, 0.2f) : t.surface2, dp(ctx, 22)));
        s.addState(new int[] {}, rounded(accent ? t.accent : t.surface2, dp(ctx, 22)));
        b.setBackground(s);
        b.setClickable(true);
        b.setOnClickListener(v -> { haptic(ctx); l.onClick(v); });
        return b;
    }

    /** A filter/tab chip. */
    static TextView chip(Context ctx, String label, boolean selected, View.OnClickListener l) {
        Theme t = theme(ctx);
        TextView c = bold(ctx, label, 13, selected ? t.onAccent : t.fg);
        c.setPadding(dp(ctx, 14), dp(ctx, 7), dp(ctx, 14), dp(ctx, 7));
        c.setBackground(rounded(selected ? t.accent : t.surface2, dp(ctx, 16)));
        c.setOnClickListener(v -> { haptic(ctx); l.onClick(v); });
        return c;
    }

    static int blend(int a, int b, float f) {
        return Color.rgb((int) (Color.red(a) * (1 - f) + Color.red(b) * f),
                         (int) (Color.green(a) * (1 - f) + Color.green(b) * f),
                         (int) (Color.blue(a) * (1 - f) + Color.blue(b) * f));
    }

    static LinearLayout vbox(Context ctx) {
        LinearLayout l = new LinearLayout(ctx);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    static LinearLayout hbox(Context ctx) {
        LinearLayout l = new LinearLayout(ctx);
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    static LinearLayout.LayoutParams wrap() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    static LinearLayout.LayoutParams fill() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    static LinearLayout.LayoutParams weight(float w) {
        return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, w);
    }

    static LinearLayout.LayoutParams margins(LinearLayout.LayoutParams lp, Context ctx, int l, int t, int r, int b) {
        lp.setMargins(dp(ctx, l), dp(ctx, t), dp(ctx, r), dp(ctx, b));
        return lp;
    }

    static TextView section(Context ctx, String title) {
        Theme t = theme(ctx);
        TextView s = bold(ctx, title.toUpperCase(), 12, t.accent);
        s.setLetterSpacing(0.08f);
        s.setPadding(dp(ctx, 4), dp(ctx, 22), 0, dp(ctx, 8));
        return s;
    }

    /** A settings row: title, explanation, current value on the right. */
    static LinearLayout row(Context ctx, String title, String explain, String value, View.OnClickListener l) {
        Theme t = theme(ctx);
        LinearLayout r = hbox(ctx);
        r.setPadding(dp(ctx, 16), dp(ctx, 14), dp(ctx, 16), dp(ctx, 14));
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { android.R.attr.state_pressed }, rounded(t.surface2, dp(ctx, 14)));
        s.addState(new int[] {}, rounded(t.surface, dp(ctx, 14)));
        r.setBackground(s);
        LinearLayout texts = vbox(ctx);
        texts.addView(bold(ctx, title, 15, t.fg));
        if (explain != null && !explain.isEmpty()) {
            TextView e = text(ctx, explain, 12.5f, t.dim);
            e.setPadding(0, dp(ctx, 2), dp(ctx, 8), 0);
            texts.addView(e);
        }
        r.addView(texts, weight(1));
        if (value != null) {
            TextView v = bold(ctx, value, 14, t.accent);
            v.setGravity(Gravity.END);
            r.addView(v, wrap());
        }
        if (l != null) r.setOnClickListener(v -> { haptic(ctx); l.onClick(v); });
        r.setLayoutParams(margins(fill(), ctx, 0, 0, 0, 8));
        return r;
    }

    interface Chosen { void on(int index); }

    static void choose(Context ctx, String title, String[] options, int selected, Chosen c) {
        new AlertDialog.Builder(ctx).setTitle(title)
                .setSingleChoiceItems(options, selected, (d, which) -> { d.dismiss(); c.on(which); })
                .setNegativeButton("Cancel", null).show();
    }

    static void haptic(Context ctx) {
        if (!prefs(ctx).getBoolean("haptics", true)) return;
        try {
            Vibrator v = (Vibrator) ctx.getSystemService(Context.VIBRATOR_SERVICE);
            if (v != null && v.hasVibrator()) v.vibrate(VibrationEffect.createPredefined(VibrationEffect.EFFECT_TICK));
        } catch (Exception ignored) {
        }
    }

    static String human(long bytes) {
        if (bytes >= 1L << 30) return String.format(java.util.Locale.US, "%.1f GB", bytes / 1e9);
        if (bytes >= 1L << 20) return String.format(java.util.Locale.US, "%.0f MB", bytes / 1e6);
        return String.format(java.util.Locale.US, "%.0f KB", bytes / 1e3);
    }

    static String playTime(long seconds) {
        if (seconds < 60) return seconds == 0 ? "Not played yet" : "Under a minute";
        long h = seconds / 3600, m = (seconds % 3600) / 60;
        return h > 0 ? h + " h " + m + " min" : m + " min";
    }
}
