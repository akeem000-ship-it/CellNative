package org.cellnative.player;

import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;

import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.util.Locale;

/**
 * Runs one game from the library, in its own process (":game"), so the game
 * ending returns to the library. SDL comes from this APK; the game's code
 * (libgame.so) comes from its pack in private storage. SDL_main is in
 * native/android_entry.cpp, which gets getArguments().
 *
 * Back (button or edge swipe) opens the in-game panel: Resume, performance
 * overlay on/off, Stop the game.
 */
public class GameActivity extends SDLActivity {
    private Library.Game game;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView overlay;
    private View panel;
    private boolean overlayOn, statsWork = true;
    private long sessionStart;
    private ClockLimit clockLimit;

    /** {display fps, game fps, average frame ms, 95th percentile ms}; -1 until known. In android_entry.cpp. */
    private static native float[] nativeStats();

    /** Change the frame-rate cap while playing (0 = off); false if the game's runtime is too old. */
    private static native boolean nativeSetFpsCap(float fps);
    private static native boolean nativeCaptureFrame(String dir);

    /** The on-screen controls as pad port 0; false if the game's runtime is too old. */
    private static native boolean nativeSetPad(int buttons, int lx, int ly, int rx, int ry);

    private String capNow;
    private TouchControls touch;
    private String touchMode = "auto";
    private boolean padWorks = true;

    private Library.Game game() {
        if (game == null) {
            String id = getIntent() != null ? getIntent().getStringExtra("id") : null;
            game = id != null ? Library.find(this, id) : null;
        }
        return game;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // Ask for the orientation before the window exists, so it never starts the other way round.
        try { setRequestedOrientation(orientation()); } catch (Exception ignored) { }
        super.onCreate(savedInstanceState);
        if (Ui.prefs(this).getBoolean("keep_screen_on", true))
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (game() == null) return;
        overlayOn = Settings.get(this, game(), Settings.OVERLAY).equals("on");
        capNow = Settings.get(this, game(), Settings.CAP);
        applyRefreshRate(Settings.get(this, game(), Settings.HZ));
        // Heat test (docs/heat.md): Android's sustained performance mode. The system is asked to hold a level it
        // can keep up for a long session instead of running flat out and then throttling. Off unless
        // CELLNATIVE_SUSTAINED=1 is in the game's Extra settings or in CellNative/settings/<ID>.txt.
        if ("1".equals(setting("CELLNATIVE_SUSTAINED"))) {
            String how;
            try {
                getWindow().setSustainedPerformanceMode(true);
                how = "asked for";
            } catch (Throwable t) {
                how = "refused: " + t;
            }
            final String said = how;
            ui.postDelayed(() -> logLine("[cellnative] sustained performance mode " + said + " (CELLNATIVE_SUSTAINED)"), 3000);
        }
        // Heat test (docs/heat.md): a limit on the CPU's and the GPU's clock through the performance service a
        // Samsung phone carries. Off unless a CELLNATIVE_SPERF_* setting asks for it (see ClockLimit).
        clockLimit = ClockLimit.begin(this, setting("CELLNATIVE_SPERF_CPU_MAX"), setting("CELLNATIVE_SPERF_GPU_MAX"),
                setting("CELLNATIVE_SPERF_MS"), setting("CELLNATIVE_SPERF_PROBE"), this::logLine);
        setRequestedOrientation(orientation());
        sessionStart = System.currentTimeMillis();
        ViewGroup layout = (ViewGroup) getContentView();
        if (layout != null) {
            overlay = new TextView(this);
            overlay.setTextColor(Color.WHITE);
            overlay.setTextSize(12);
            overlay.setTypeface(android.graphics.Typeface.MONOSPACE);
            overlay.setBackgroundColor(0x88000000);
            overlay.setPadding(14, 6, 14, 6);
            overlay.setVisibility(View.GONE);
            RelativeLayout.LayoutParams lp = new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            lp.addRule(RelativeLayout.ALIGN_PARENT_START);
            lp.setMargins(24, 24, 0, 0);
            addTouchControls(layout);
            layout.addView(overlay, lp);
        }
        ui.postDelayed(tick, 1000);
        ui.postDelayed(() -> logScreen("3 s after start"), 3000);
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            Library.Game g = game();
            if (g != null && !isFinishing()) Library.writeSession(GameActivity.this, g.id, sessionStart);
            updateOverlay();
            hintFrameRate();
            ui.postDelayed(this, 1000);
        }
    };

    private void updateOverlay() {
        if (overlay == null) return;
        if (!overlayOn || !statsWork) { overlay.setVisibility(View.GONE); return; }
        float[] s;
        try {
            s = nativeStats();
        } catch (UnsatisfiedLinkError e) {       // a pack made by an older CellNative
            statsWork = false;
            overlay.setVisibility(View.GONE);
            return;
        }
        overlay.setVisibility(View.VISIBLE);
        if (s == null || s[0] < 0) { overlay.setText("FPS  …"); return; }
        String text = String.format(Locale.US, "FPS %.0f  ·  game %.0f  ·  %.1f ms", s[0], s[1], s[2]);
        // GPU wait: how long each frame the CPU side waited on the GPU or the display
        // (near the frame time: the GPU is the limit; near 0: the CPU side is).
        if (s.length > 4 && s[4] >= 0) text += String.format(Locale.US, "  ·  GPU wait %.0f ms", s[4]);
        overlay.setText(text);
    }

    // ------------------------------------------------------------- on-screen controls
    private void addTouchControls(ViewGroup layout) {
        touchMode = Settings.get(this, game(), Settings.CONTROLS);
        String size = Settings.get(this, game(), Settings.CONTROLS_SIZE);
        int opacity;
        try { opacity = Integer.parseInt(Settings.get(this, game(), Settings.CONTROLS_OPACITY)); }
        catch (NumberFormatException e) { opacity = 60; }
        touch = new TouchControls(this, (b, lx, ly, rx, ry) -> {
            if (!padWorks) return;
            try {
                if (!nativeSetPad(b, lx, ly, rx, ry)) padTooOld();
            } catch (UnsatisfiedLinkError e) {
                padTooOld();
            }
        }, Ui.prefs(this).getBoolean("haptics", true));
        touch.configure(size.equals("small") ? 0.82f : size.equals("large") ? 1.22f : 1f, opacity);
        touch.onTouchWhileHidden = () -> { if (touchMode.equals("auto")) touch.setShown(true); };
        if (touchMode.equals("off")) touch.setVisibility(View.GONE);
        else touch.setShown(touchMode.equals("on") || !controllerConnected());
        layout.addView(touch, new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void padTooOld() {
        if (!padWorks) return;
        padWorks = false;
        ui.post(() -> Actions.toast(this, "Convert this game again to use the on-screen controls."));
    }

    private static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            int s = d.getSources();
            if ((s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        }
        return false;
    }

    /** A physical controller was used: in Automatic mode the on-screen ones step aside. */
    private void controllerUsed() {
        if (touch != null && touchMode.equals("auto") && touch.visibleNow()) touch.setShown(false);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if ((ev.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) controllerUsed();
        return super.dispatchGenericMotionEvent(ev);
    }

    private void toggleTouch() {
        if (touch == null) return;
        if (touch.getVisibility() == View.GONE) { touch.setVisibility(View.VISIBLE); touch.setShown(true); touchMode = "on"; }
        else if (touch.visibleNow()) { touch.setShown(false); touchMode = "hidden"; }
        else { touch.setShown(true); touchMode = "on"; }
    }

    // ------------------------------------------------------------- orientation
    @Override
    public void onConfigurationChanged(android.content.res.Configuration c) {
        super.onConfigurationChanged(c);
        logScreen("screen changed");
        enforceOrientation();
    }

    @Override
    protected void onResume() {
        super.onResume();
        enforceOrientation();
    }

    /** Ask again if something (SDL, the system) changed what we asked for. */
    private void enforceOrientation() {
        int want = orientation();
        if (getRequestedOrientation() != want) {
            logScreen("orientation request was changed to " + getRequestedOrientation() + "; asking again");
            setRequestedOrientation(want);
        }
    }

    /** What the screen is doing, for the game's log. */
    private String screenState() {
        android.util.DisplayMetrics m = getResources().getDisplayMetrics();
        android.content.res.Configuration c = getResources().getConfiguration();
        int rot = -1;
        try { rot = getDisplay().getRotation(); } catch (Exception ignored) { }
        return "want " + Settings.get(this, game(), Settings.ORIENT) + " (" + orientation() + "), requested "
                + getRequestedOrientation() + ", now " + (c.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE
                ? "landscape" : c.orientation == android.content.res.Configuration.ORIENTATION_PORTRAIT ? "portrait" : "?")
                + ", rotation " + rot + ", window " + m.widthPixels + "x" + m.heightPixels
                + ", smallest width " + c.smallestScreenWidthDp + "dp";
    }

    private static java.io.FileOutputStream gameLog;

    /** A NAME=value setting of this game, as the native side sees it: the game's own settings, then
     *  CellNative/settings/<ID>.txt on the phone's storage, which wins (see android_entry.cpp). Null: not set. */
    private String setting(String name) {
        String found = null;
        try {
            for (String line : Settings.environment(this, game()).split("\n"))
                if (line.startsWith(name + "=")) found = line.substring(name.length() + 1).trim();
        } catch (Exception ignored) {
        }
        try {
            String id = Library.logFile(this, game().id).getName();
            if (id.lastIndexOf('.') > 0) id = id.substring(0, id.lastIndexOf('.'));
            File f = new File(android.os.Environment.getExternalStorageDirectory(), "CellNative/settings/" + id + ".txt");
            try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
                String line;
                while ((line = r.readLine()) != null) {
                    line = line.trim();
                    if (line.startsWith(name + "=")) found = line.substring(name.length() + 1).trim();
                }
            }
        } catch (Exception ignored) {
        }
        return found;
    }

    /** One line into the game's log, appended to the log file itself (the native side opens it for
     *  appending too, a moment after the game starts), and to logcat. Lines written to file descriptor 1
     *  from here, which the native side sends to the log, never showed up in one. */
    private synchronized void logLine(String line) {
        android.util.Log.i("CellNative", line);
        try {
            if (gameLog == null) gameLog = new java.io.FileOutputStream(Library.logFile(this, game().id), true);   // kept open
            gameLog.write((line + "\n").getBytes("UTF-8"));
            gameLog.flush();
        } catch (Exception ignored) {
        }
    }

    private void logScreen(String why) {
        String state;
        try { state = screenState(); } catch (Exception e) { state = "not readable: " + e; }
        logLine("[cellnative] screen (" + why + "): " + state);
    }

    @Override
    protected void onDestroy() {
        if (clockLimit != null) clockLimit.end();
        super.onDestroy();
    }

    @Override
    protected void onPause() {
        if (touch != null) touch.releaseAll();
        Library.Game g = game();
        if (g != null && sessionStart != 0) Library.writeSession(this, g.id, sessionStart);
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    // ------------------------------------------------------------- in-game panel
    private static boolean fromController(KeyEvent e) {
        int s = e.getSource();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (fromController(event)) controllerUsed();
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && !fromController(event)) {
            if (event.getAction() == KeyEvent.ACTION_UP) togglePanel();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {
        togglePanel();
    }

    private void togglePanel() {
        if (panel != null) { closePanel(); return; }
        ViewGroup layout = (ViewGroup) getContentView();
        if (layout == null) return;
        Ui.Theme t = Ui.theme(this);
        FrameLayout shade = new FrameLayout(this);
        shade.setBackgroundColor(0xAA000000);
        shade.setClickable(true);
        shade.setOnClickListener(v -> closePanel());

        LinearLayout box = Ui.vbox(this);
        box.setBackground(Ui.rounded(t.surface, Ui.dp(this, 20)));
        box.setPadding(Ui.dp(this, 20), Ui.dp(this, 18), Ui.dp(this, 20), Ui.dp(this, 18));
        box.setClickable(true);
        TextView title = Ui.bold(this, game() != null ? game().title : "CellNative", 18, t.fg);
        box.addView(title);
        long played = (System.currentTimeMillis() - sessionStart) / 1000;
        box.addView(Ui.text(this, "This session: " + Ui.playTime(played).replace("Not played yet", "just started"),
                12.5f, t.dim));
        box.addView(Ui.pill(this, "Resume", true, v -> closePanel()), Ui.margins(Ui.fill(), this, 0, 16, 0, 0));
        box.addView(Ui.pill(this, "Performance overlay: " + (overlayOn ? "On" : "Off"), false, v -> {
            overlayOn = !overlayOn;
            updateOverlay();
            closePanel();
        }), Ui.margins(Ui.fill(), this, 0, 10, 0, 0));
        if (touch != null) box.addView(Ui.pill(this, "On-screen controls: "
                + (touch.getVisibility() == View.VISIBLE && touch.visibleNow() ? "Shown" : "Hidden"), false, v -> {
            toggleTouch();
            closePanel();
        }), Ui.margins(Ui.fill(), this, 0, 10, 0, 0));
        box.addView(Ui.pill(this, "Frame rate cap: " + Settings.label(Settings.CAP_LABELS, Settings.CAP_VALUES, capNow)
                .replace(" (as fast as the game runs)", ""), false, v -> chooseCap()), Ui.margins(Ui.fill(), this, 0, 10, 0, 0));
        box.addView(Ui.pill(this, "Capture this picture for a bug report", false, v -> {
            closePanel();
            captureGraphics();
        }), Ui.margins(Ui.fill(), this, 0, 10, 0, 0));
        box.addView(Ui.pill(this, "Stop the game", false, v -> stopGame()), Ui.margins(Ui.fill(), this, 0, 10, 0, 0));
        if (!statsWork) {
            TextView n = Ui.text(this, "This game's pack was made by an older CellNative: convert it again for the overlay.",
                    11.5f, t.dim);
            n.setPadding(0, Ui.dp(this, 10), 0, 0);
            box.addView(n);
        }
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(Ui.dp(this, 320),
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        shade.addView(box, lp);
        layout.addView(shade, new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        panel = shade;
    }

    private void chooseCap() {
        Ui.choose(this, "Frame rate cap", Settings.CAP_LABELS, Settings.index(Settings.CAP_VALUES, capNow), i -> {
            String v = Settings.CAP_VALUES[i];
            boolean live;
            try {
                live = nativeSetFpsCap(Float.parseFloat(v));
            } catch (UnsatisfiedLinkError e) {
                live = false;
            }
            try {
                Settings.setForGame(this, game(), Settings.CAP, v);   // also remembered for next time
            } catch (Exception ignored) {
            }
            if (live) capNow = v;
            closePanel();
            Actions.toast(this, live ? "Frame rate cap: " + Settings.CAP_LABELS[i]
                    : "Saved for the next time you start the game (convert this game again to change it while playing).");
        });
    }

    /** The orientation chosen in settings. Turning with the phone uses the sensor even when
     *  auto-rotate is off in the quick settings, as games on Android usually do. */
    private int orientation() {
        String o = game() != null ? Settings.get(this, game(), Settings.ORIENT) : "landscape";
        if (o.equals("portrait")) return android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT;
        if (o.equals("auto")) return android.content.pm.ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR;
        return android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
    }

    /** SDL asks for "any orientation" because the game window is resizable; keep ours. */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(orientation());
    }

    /** Write the next frame pass by pass (every image the game draws on the way to the screen)
     *  and zip it to CellNative/captures on the phone's storage, to send with a bug report. */
    private void captureGraphics() {
        final Library.Game g = game();
        final File root = new File(android.os.Environment.getExternalStorageDirectory(), "CellNative/captures");
        final File dir = new File(root, g.id);
        deleteTree(dir);
        if (!dir.mkdirs() && !dir.isDirectory()) { toastHere("Could not create " + dir); return; }
        boolean ok;
        try {
            ok = nativeCaptureFrame(dir.getAbsolutePath());
        } catch (UnsatisfiedLinkError e) {
            ok = false;
        }
        if (!ok) { toastHere("This game's pack was made by an older CellNative: convert it again to capture."); return; }
        toastHere("Capturing…");
        new Thread(() -> {
            File done = new File(dir, "done.txt");
            for (int i = 0; i < 300 && !done.exists(); i++) {
                try { Thread.sleep(100); } catch (InterruptedException e) { return; }
            }
            final File zip = new File(root, g.id + "-graphics.zip");
            String msg;
            try {
                File[] files = dir.listFiles();
                if (!done.exists() || files == null) throw new java.io.IOException("the game drew no frame in 30 s");
                try (java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(
                        new java.io.BufferedOutputStream(new java.io.FileOutputStream(zip)))) {
                    byte[] buf = new byte[1 << 16];
                    for (File f : files) {
                        z.putNextEntry(new java.util.zip.ZipEntry(f.getName()));
                        try (java.io.InputStream in = new java.io.FileInputStream(f)) {
                            for (int n; (n = in.read(buf)) > 0; ) z.write(buf, 0, n);
                        }
                        z.closeEntry();
                    }
                }
                deleteTree(dir);
                msg = "Saved: CellNative/captures/" + zip.getName() + " (send this file)";
            } catch (Exception e) {
                msg = "Capture failed: " + e.getMessage();
            }
            final String m = msg;
            ui.post(() -> toastHere(m));
        }, "capture").start();
    }

    private void toastHere(String s) {
        android.widget.Toast.makeText(this, s, android.widget.Toast.LENGTH_LONG).show();
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    private float hintedRate = -1f;

    /** Tell the display what rate the game's picture comes at (the frame cap), so it picks a
     *  refresh rate the cap divides evenly (30 on a 60 or 120 Hz mode) instead of one that makes
     *  frames land unevenly. Only when the user left the refresh rate on automatic. Checked every
     *  second: the surface appears after start, and the cap can change while playing. */
    private void hintFrameRate() {
        if (android.os.Build.VERSION.SDK_INT < 30) return;
        try {
            if (!"auto".equals(Settings.get(this, game(), Settings.HZ))) return;
            float cap = Float.parseFloat(capNow);
            if (cap == hintedRate || mSurface == null) return;
            android.view.Surface sf = mSurface.getHolder().getSurface();
            if (sf == null || !sf.isValid()) return;
            sf.setFrameRate(cap, cap > 0 ? android.view.Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE
                                         : android.view.Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
            hintedRate = cap;
            System.out.println("[cellnative] display told the game's frame rate: " + (cap > 0 ? (int) cap + " fps" : "no preference"));
        } catch (Exception ignored) {
        }
    }

    /** Ask the screen for a refresh rate (the phone may still choose otherwise, for example in power saving). */
    private void applyRefreshRate(String hz) {
        if (hz == null || hz.equals("auto")) return;
        try {
            float want = Float.parseFloat(hz);
            android.view.Display d = getWindowManager().getDefaultDisplay();
            android.view.Display.Mode cur = d.getMode(), best = null;
            for (android.view.Display.Mode m : d.getSupportedModes()) {
                if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
                if (best == null || Math.abs(m.getRefreshRate() - want) < Math.abs(best.getRefreshRate() - want)) best = m;
            }
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            if (best != null) lp.preferredDisplayModeId = best.getModeId();
            lp.preferredRefreshRate = want;
            getWindow().setAttributes(lp);
        } catch (Exception ignored) {
        }
    }

    private void closePanel() {
        if (panel == null) return;
        ((ViewGroup) panel.getParent()).removeView(panel);
        panel = null;
    }

    private void stopGame() {
        Library.Game g = game();
        if (g != null) Library.writeSession(this, g.id, sessionStart);
        ui.removeCallbacks(tick);
        finishAndRemoveTask();
        // The game runs in its own process (":game"); end it so nothing keeps running.
        ui.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }

    private String appVersion() {
        try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionName; }
        catch (Exception e) { return "?"; }
    }

    // ------------------------------------------------------------- SDL hooks
    private File gameLib() {
        return new File(Library.packDir(this, game().id), "libgame.so");
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    /** SDL from the APK, then the game's code from its pack (System.load takes a full path). */
    @Override
    public void loadLibraries() {
        SDL.loadLibrary("SDL2", this);
        System.load(gameLib().getAbsolutePath());
    }

    /** Where SDL looks up SDL_main. */
    @Override
    protected String getMainSharedObject() {
        return gameLib().getAbsolutePath();
    }

    @Override
    protected String[] getArguments() {
        Library.Game g = game();
        File saves = Library.saveDir(this, g.id);
        saves.mkdirs();
        // The once-a-second frame stats always run, so the overlay can be turned on mid-game.
        String env = Settings.environment(this, g);
        if (!env.contains("PS3RECOMP_VK_FPS=")) env += "PS3RECOMP_VK_FPS=1\n";
        // Which converter made this pack, first thing in the log (an old pack is then obvious).
        org.json.JSONObject p = Library.packInfo(this, g.id);
        env += "CELLNATIVE_SCREEN=" + screenState() + "\n";
        env += "CELLNATIVE_PACK=made by CellNative " + p.optString("cellnative", "?") + " on " + p.optString("built", "?")
                + "; app " + appVersion() + "\n";
        return new String[] {
            new File(Library.packDir(this, g.id), "EBOOT.elf").getAbsolutePath(),   // argv[1]
            saves.getAbsolutePath(),                                                 // argv[2] save root
            Library.logFile(this, g.id).getAbsolutePath(),                           // argv[3] log
            "",                                                                      // argv[4] APKs (unused)
            g.sourcesSpec(),                                                         // argv[5] game data
            env,                                                                     // argv[6] settings
        };
    }
}
