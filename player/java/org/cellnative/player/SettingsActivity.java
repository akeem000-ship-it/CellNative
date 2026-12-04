package org.cellnative.player;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.os.StatFs;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.util.List;

/** Settings: appearance, library folder, game defaults, play, checks, about. */
public class SettingsActivity extends Activity {
    private LinearLayout body;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        build();
    }

    private void build() {
        Ui.applyWindow(this);
        Ui.Theme t = Ui.theme(this);
        LinearLayout root = Ui.vbox(this);
        root.setBackgroundColor(t.bg);
        root.setFitsSystemWindows(true);
        LinearLayout top = Ui.hbox(this);
        top.setPadding(Ui.dp(this, 8), Ui.dp(this, 8), Ui.dp(this, 16), Ui.dp(this, 4));
        TextView back = Ui.bold(this, "‹", 30, t.fg);
        back.setPadding(Ui.dp(this, 12), 0, Ui.dp(this, 14), Ui.dp(this, 4));
        back.setOnClickListener(v -> finish());
        top.addView(back);
        top.addView(Ui.bold(this, "Settings", 22, t.fg));
        root.addView(top);
        body = Ui.vbox(this);
        body.setPadding(Ui.dp(this, 16), 0, Ui.dp(this, 16), Ui.dp(this, 32));
        ScrollView s = new ScrollView(this);
        s.addView(body);
        root.addView(s, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);
        fill();
    }

    @Override
    protected void onResume() {
        super.onResume();
        fill();
    }

    private void fill() {
        body.removeAllViews();
        android.content.SharedPreferences p = Ui.prefs(this);

        body.addView(Ui.section(this, "Appearance"));
        String[] names = new String[Ui.THEMES.length];
        int cur = 0;
        for (int i = 0; i < names.length; i++) {
            names[i] = Ui.THEMES[i].name;
            if (names[i].equals(Ui.theme(this).name)) cur = i;
        }
        body.addView(Ui.row(this, "Theme", null, names[cur], v -> Ui.choose(this, "Theme", names,
                java.util.Arrays.asList(names).indexOf(Ui.theme(this).name), i -> {
                    p.edit().putString("theme", names[i]).apply();
                    build();
                })));

        body.addView(Ui.section(this, "Library"));
        File folder = Actions.libraryFolder(this);
        body.addView(Ui.row(this, "Library folder", folder.getAbsolutePath() + "\nGames and their .cnpack files here "
                + "are added by themselves. Send to phone on the PC puts them here.", "Change", v -> {
                    if (!Actions.hasAccess()) { Actions.requestAccess(this); return; }
                    new FileBrowser(this, "Choose the library folder", folder.isDirectory() ? folder : null,
                            FileBrowser.FOLDER, null, f -> {
                                p.edit().putString("library_folder", f.getAbsolutePath()).apply();
                                fill();
                            }).show();
                }));
        body.addView(Ui.row(this, "Rescan library folder", "Look for new or rebuilt games now.", null, v -> {
            if (!Actions.hasAccess()) { Actions.requestAccess(this); return; }
            Actions.background(this, "Scanning…", () -> {
                if (!folder.isDirectory()) return folder + " does not exist yet.";
                int n = Library.scanFolder(this, folder);
                return n == 0 ? "No games found in " + folder.getName() + "." : n + (n == 1 ? " game" : " games") + " found.";
            }, null);
        }));
        body.addView(Ui.row(this, "All files access", "Needed to read games where they sit on the phone.",
                Actions.hasAccess() ? "Allowed" : "Allow", v -> Actions.requestAccess(this)));

        body.addView(Ui.section(this, "Game defaults"));
        def("Frame rate cap", "For every game, unless its own page says otherwise.", Settings.CAP,
                Settings.CAP_LABELS, Settings.CAP_VALUES);
        def("Screen refresh rate", "How fast the screen refreshes during a game.", Settings.HZ,
                Settings.HZ_LABELS, Settings.HZ_VALUES);
        def("Screen orientation", "Landscape turns the game over when you turn the phone, on either screen.",
                Settings.ORIENT, Settings.ORIENT_LABELS, Settings.ORIENT_VALUES);
        def("Performance overlay", "Frames per second while you play.", Settings.OVERLAY,
                new String[] { "Off", "On" }, new String[] { "off", "on" });
        def("Game language", "The language the PS3 system reports to games.", Settings.LANG,
                Settings.LANG_LABELS, Settings.LANG_VALUES);
        def("Sound", null, Settings.SOUND, new String[] { "On", "Off" }, new String[] { "on", "off" });

        body.addView(Ui.section(this, "On-screen controls"));
        def("On-screen controls", "A touch PS3 controller over the game.", Settings.CONTROLS,
                Settings.CONTROLS_LABELS, Settings.CONTROLS_VALUES);
        def("Size", null, Settings.CONTROLS_SIZE, Settings.CONTROLS_SIZE_LABELS, Settings.CONTROLS_SIZE_VALUES);
        def("Opacity", null, Settings.CONTROLS_OPACITY, Settings.CONTROLS_OPACITY_LABELS, Settings.CONTROLS_OPACITY_VALUES);

        body.addView(Ui.section(this, "Lossless Scaling"));
        java.io.File dll = Settings.losslessDll(this);
        body.addView(Ui.row(this, "Lossless.dll", dll.isFile()
                ? "Frame generation is available. It stays on this phone."
                : "Frame generation uses your own copy of Lossless Scaling (Steam). Copy Lossless.dll from "
                  + "the PC (Steam > Lossless Scaling > Manage > Browse local files) to the phone, then choose it here.",
                dll.isFile() ? "Ready" : "Choose", v -> pickDll()));
        def("Frame generation", "Default for every game. A game's own page can change it.", Settings.FG,
                Settings.FG_LABELS, Settings.FG_VALUES);
        def("Frame generation mode", null, Settings.FG_MODE, Settings.FG_MODE_LABELS, Settings.FG_MODE_VALUES);

        body.addView(Ui.section(this, "While playing"));
        toggle("Keep screen on", "The screen stays on during a game.", "keep_screen_on", true);
        toggle("Haptics", "A light tick when you tap in CellNative.", "haptics", true);
        body.addView(Ui.row(this, "Controllers", "Connect a controller (Bluetooth or USB) before starting a game. "
                + "On-screen controls come in a later version.", null, null));

        body.addView(Ui.section(this, "Checks"));
        body.addView(Ui.row(this, "Readiness check", "Is this phone ready to run converted PS3 games?", null,
                v -> readiness()));
        body.addView(Ui.row(this, "Graphics self-test", "Runs the built-in test title: a quick check that the game "
                + "runtime and Vulkan work on this phone.", null, v -> Actions.selfTest(this)));
        body.addView(Ui.row(this, "Share log", "The log of the last game you played.", null, v -> {
            Library.Game last = null;
            for (Library.Game g : Library.load(this)) if (last == null || g.lastPlayed > last.lastPlayed) last = g;
            if (last == null) Actions.toast(this, "No games yet.");
            else Actions.shareLog(this, last);
        }));

        body.addView(Ui.section(this, "About"));
        String version = "?";
        try { version = getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (Exception ignored) { }
        body.addView(Ui.row(this, "CellNative", "Plays PS3 games converted to native Android code by CellNative on your "
                + "PC. Built on ps3recomp (MIT) and SDL (zlib). Frame generation: lsfg-vk (MIT) with pe-parse (MIT), "
                + "toml11 (MIT), volk (MIT) and DXVK's dxbc (zlib); Lossless Scaling's shaders come from your own "
                + "Lossless.dll and are not included. Bring your own legally dumped games.", version, null));
    }

    private void pickDll() {
        if (!Actions.hasAccess()) { Actions.requestAccess(this); return; }
        new FileBrowser(this, "Choose Lossless.dll", null, FileBrowser.FILES, ".dll", f -> Actions.background(this,
                "Copying…", () -> {
                    if (f.length() < 1_000_000) throw new Exception("that is not Lossless.dll (too small)");
                    java.io.File dst = Settings.losslessDll(this);
                    dst.getParentFile().mkdirs();
                    java.io.File tmp = new java.io.File(dst.getPath() + ".part");
                    try (java.io.InputStream in = new java.io.FileInputStream(f);
                         java.io.OutputStream o = new java.io.FileOutputStream(tmp)) {
                        byte[] b = new byte[1 << 16];
                        int n;
                        while ((n = in.read(b)) > 0) o.write(b, 0, n);
                    }
                    if (!tmp.renameTo(dst)) throw new Exception("could not save it");
                    return "Lossless.dll is ready. Turn on Frame generation below or on a game's page.";
                }, this::fill)).show();
    }

    private void def(String title, String explain, String key, String[] labels, String[] values) {
        String cur = Settings.get(this, null, key);
        body.addView(Ui.row(this, title, explain, Settings.label(labels, values, cur), v ->
                Ui.choose(this, title, labels, Settings.index(values, cur), i -> {
                    Settings.setDefault(this, key, values[i]);
                    fill();
                })));
    }

    private void toggle(String title, String explain, String key, boolean def) {
        boolean on = Ui.prefs(this).getBoolean(key, def);
        body.addView(Ui.row(this, title, explain, on ? "On" : "Off", v -> {
            Ui.prefs(this).edit().putBoolean(key, !on).apply();
            fill();
        }));
    }

    // ------------------------------------------------------------- readiness
    private void readiness() {
        StringBuilder r = new StringBuilder();
        boolean ok = true;

        boolean arm64 = false;
        for (String abi : Build.SUPPORTED_64_BIT_ABIS) if (abi.equals("arm64-v8a")) arm64 = true;
        ok &= line(r, arm64, "64-bit ARM processor", arm64 ? "arm64-v8a" : "not found: converted games are arm64 only");

        ok &= line(r, Build.VERSION.SDK_INT >= 31, "Android 12 or newer", "Android " + Build.VERSION.RELEASE);

        PackageManager pm = getPackageManager();
        boolean vk11 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x401000);
        boolean vk13 = pm.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x403000);
        ok &= line(r, vk11, "Vulkan 1.1 or newer", vk13 ? "Vulkan 1.3" : vk11 ? "Vulkan 1.1" : "not available");

        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        double gb = mi.totalMem / 1e9;
        ok &= line(r, gb >= 7.0, "8 GB of memory or more", String.format(java.util.Locale.US, "%.0f GB", gb));

        StatFs fs = new StatFs(getFilesDir().getAbsolutePath());
        long free = fs.getAvailableBytes();
        ok &= line(r, free > 2_000_000_000L, "2 GB free for converted code and saves", Ui.human(free) + " free");

        ok &= line(r, Actions.hasAccess(), "All files access", Actions.hasAccess() ? "allowed" : "not allowed yet (Settings > All files access)");

        int[] ids = android.view.InputDevice.getDeviceIds();
        boolean pad = false;
        for (int id : ids) {
            android.view.InputDevice d = android.view.InputDevice.getDevice(id);
            if (d != null && (d.getSources() & android.view.InputDevice.SOURCE_GAMEPAD) == android.view.InputDevice.SOURCE_GAMEPAD) pad = true;
        }
        line(r, pad, "Controller connected", pad ? "yes" : "none right now (connect one before playing)");

        List<Library.Game> games = Library.load(this);
        int ready = 0;
        for (Library.Game g : games) if (Actions.canPlay(g)) ready++;
        r.append("\n").append(games.size()).append(games.size() == 1 ? " game" : " games").append(" in the library, ")
                .append(ready).append(" ready to play.");

        new AlertDialog.Builder(this).setTitle(ok ? "Ready" : "Not quite ready").setMessage(r.toString())
                .setPositiveButton("OK", null)
                .setNeutralButton("Graphics self-test", (d, w) -> Actions.selfTest(this)).show();
    }

    private static boolean line(StringBuilder r, boolean good, String what, String detail) {
        r.append(good ? "✓  " : "✗  ").append(what).append("\n      ").append(detail).append("\n");
        return good;
    }
}
