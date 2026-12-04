package org.cellnative.player;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONObject;

/**
 * Game settings: app-wide defaults (Settings > Game defaults) and per-game
 * overrides (the game page). Only settings the runtime really has are here;
 * each becomes an environment variable for the game (android_entry.cpp).
 */
final class Settings {
    // frame-rate cap
    static final String[] CAP_LABELS = { "Off (as fast as the game runs)", "20 fps", "25 fps", "30 fps", "40 fps",
            "45 fps", "50 fps", "60 fps", "72 fps", "90 fps", "120 fps" };
    static final String[] CAP_VALUES = { "0", "20", "25", "30", "40", "45", "50", "60", "72", "90", "120" };
    // screen refresh rate while playing ("auto" = whatever the phone picks)
    static final String[] HZ_LABELS = { "Automatic", "60 Hz", "90 Hz", "120 Hz" };
    static final String[] HZ_VALUES = { "auto", "60", "90", "120" };
    // game language (PS3 system language codes cellSysutil understands); "" = the phone's language
    static final String[] LANG_LABELS = { "Phone's language", "English (US)", "English (UK)", "French", "Spanish",
            "German", "Italian", "Dutch", "Portuguese", "Portuguese (Brazil)", "Russian", "Japanese", "Korean",
            "Chinese (Traditional)", "Chinese (Simplified)", "Finnish", "Swedish", "Danish", "Norwegian", "Polish",
            "Turkish" };
    static final String[] LANG_VALUES = { "", "en-us", "en-gb", "fr", "es", "de", "it", "nl", "pt", "pt-br", "ru",
            "ja", "ko", "zh-tw", "zh-cn", "fi", "sv", "da", "no", "pl", "tr" };

    static final String CAP = "fps_cap", OVERLAY = "overlay", LANG = "language", SOUND = "sound", HZ = "refresh",
            FG = "framegen", FG_MODE = "framegen_mode", EXTRA = "extra_env",
            CONTROLS = "touch_controls", CONTROLS_SIZE = "touch_size", CONTROLS_OPACITY = "touch_opacity",
            ORIENT = "orientation", PROFILE = "cpu_profile";
    // screen orientation while playing
    static final String[] ORIENT_LABELS = { "Landscape", "Any direction", "Portrait" };
    static final String[] ORIENT_VALUES = { "landscape", "auto", "portrait" };
    // on-screen controls
    static final String[] CONTROLS_LABELS = { "Automatic", "Always show", "Off" };
    static final String[] CONTROLS_VALUES = { "auto", "on", "off" };
    static final String[] CONTROLS_SIZE_LABELS = { "Small", "Medium", "Large" };
    static final String[] CONTROLS_SIZE_VALUES = { "small", "medium", "large" };
    static final String[] CONTROLS_OPACITY_LABELS = { "Faint", "Normal", "Solid" };
    static final String[] CONTROLS_OPACITY_VALUES = { "35", "60", "85" };
    // Lossless Scaling frame generation (lsfg-vk layer, needs the user's own Lossless.dll)
    static final String[] FG_LABELS = { "Off", "2× frames", "3× frames", "4× frames" };
    static final String[] FG_VALUES = { "off", "2", "3", "4" };
    static final String[] FG_MODE_LABELS = { "Quality", "Balanced", "Performance" };
    static final String[] FG_MODE_VALUES = { "quality", "balanced", "performance" };

    /** Where the user's Lossless.dll is kept (copied in from Settings > Lossless Scaling). */
    static java.io.File losslessDll(Context c) {
        return new java.io.File(new java.io.File(c.getFilesDir(), "lossless"), "Lossless.dll");
    }

    static SharedPreferences defaults(Context c) { return Ui.prefs(c); }

    /** The effective value: the game's own override, else the app default. */
    static String get(Context c, Library.Game g, String key) {
        if (g != null && g.settings.has(key)) return g.settings.optString(key);
        switch (key) {
            case CAP: return defaults(c).getString("def_" + CAP, "0");
            case OVERLAY: return defaults(c).getString("def_" + OVERLAY, "off");
            case LANG: return defaults(c).getString("def_" + LANG, "");
            case SOUND: return defaults(c).getString("def_" + SOUND, "on");
            case HZ: return defaults(c).getString("def_" + HZ, "auto");
            case FG: return defaults(c).getString("def_" + FG, "off");
            case FG_MODE: return defaults(c).getString("def_" + FG_MODE, "balanced");
            case PROFILE: return "off";      // per game only, never a default
            case ORIENT: return defaults(c).getString("def_" + ORIENT, "landscape");
            case CONTROLS: return defaults(c).getString("def_" + CONTROLS, "auto");
            case CONTROLS_SIZE: return defaults(c).getString("def_" + CONTROLS_SIZE, "medium");
            case CONTROLS_OPACITY: return defaults(c).getString("def_" + CONTROLS_OPACITY, "60");
        }
        return "";
    }

    static boolean overridden(Library.Game g, String key) { return g != null && g.settings.has(key); }

    static void setDefault(Context c, String key, String value) {
        defaults(c).edit().putString("def_" + key, value).apply();
    }

    static void setForGame(Context c, Library.Game g, String key, String value) throws Exception {
        g.settings.put(key, value);
        Library.put(c, g);
    }

    static void resetGame(Context c, Library.Game g) throws Exception {
        g.settings = new JSONObject();
        Library.put(c, g);
    }

    static String label(String[] labels, String[] values, String value) {
        for (int i = 0; i < values.length; i++) if (values[i].equals(value)) return labels[i];
        return labels[0];
    }

    static int index(String[] values, String value) {
        for (int i = 0; i < values.length; i++) if (values[i].equals(value)) return i;
        return 0;
    }

    /** NAME=value lines for the native side. */
    static String environment(Context c, Library.Game g) {
        StringBuilder e = new StringBuilder();
        String cap = get(c, g, CAP);
        if (!cap.equals("0")) e.append("PS3RECOMP_FPS_CAP=").append(cap).append('\n');
        if (get(c, g, OVERLAY).equals("on")) e.append("PS3RECOMP_VK_FPS=1\n");
        String lang = get(c, g, LANG);
        if (!lang.isEmpty()) e.append("PS3_LANG=").append(lang).append('\n');
        if (get(c, g, SOUND).equals("off")) e.append("PS3_MUTE=1\n");
        if (g != null && get(c, g, PROFILE).equals("on")) {
            // Where the PC converter fetches it (adb pull) to optimise the busiest code harder.
            java.io.File f = new java.io.File(android.os.Environment.getExternalStorageDirectory(),
                    "CellNative/profiles/" + g.id + ".txt");
            e.append("CELLNATIVE_PROFILE=1\n").append("CELLNATIVE_PROFILE_FILE=").append(f.getAbsolutePath()).append('\n');
        }
        if (g != null) {
            // Where a counting build (converter option, profile-guided optimisation) saves its play
            // data; the next Convert fetches it. A normal build ignores this.
            java.io.File pgo = new java.io.File(android.os.Environment.getExternalStorageDirectory(),
                    "CellNative/profiles/" + g.id + ".profraw");
            e.append("CELLNATIVE_PGO_FILE=").append(pgo.getAbsolutePath()).append('\n');
        }
        // Game page > Storage > Extra settings: NAME=value lines for troubleshooting (this game only)
        if (g != null) for (String line : g.settings.optString(EXTRA).split("\n")) {
            line = line.trim();
            if (line.matches("[A-Za-z_][A-Za-z0-9_]*=.*")) e.append(line).append('\n');
        }
        String fg = get(c, g, FG);
        if (!fg.equals("off") && losslessDll(c).isFile()) {
            String mode = get(c, g, FG_MODE);
            e.append("PS3RECOMP_VK_LAYER=VK_LAYER_LS_frame_generation\n")
             .append("LSFG_LEGACY=1\n")
             .append("LSFG_DLL_PATH=").append(losslessDll(c).getAbsolutePath()).append('\n')
             .append("LSFG_MULTIPLIER=").append(fg).append('\n')
             .append("LSFG_FLOW_SCALE=").append(mode.equals("quality") ? "1.0" : mode.equals("balanced") ? "0.75" : "0.5").append('\n')
             .append("LSFG_PERFORMANCE_MODE=").append(mode.equals("performance") ? "1" : "0").append('\n')
             .append("TMPDIR=").append(c.getCacheDir().getAbsolutePath()).append('\n')
             .append("HOME=").append(c.getFilesDir().getAbsolutePath()).append('\n');
        }
        return e.toString();
    }
}
