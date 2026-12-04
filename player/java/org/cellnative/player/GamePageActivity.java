package org.cellnative.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Bundle;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONObject;

import java.io.File;
import java.text.DateFormat;
import java.util.Date;

/**
 * A game's page (hold its cover): Play, and tabs
 *   Performance  frame rate cap, performance overlay
 *   Game         game language, sound
 *   Saves        back up / restore / import / delete save data
 *   Storage      game files, disc key, pack, log, remove, reset to defaults
 * Every setting starts at the app default (Settings > Game defaults); changing
 * it here changes it for this game only.
 */
public class GamePageActivity extends Activity {
    static final String[] TABS = { "Performance", "Game", "Saves", "Storage" };

    private Library.Game g;
    private int tab;
    private LinearLayout body, tabs, header;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Ui.applyWindow(this);
        Ui.Theme t = Ui.theme(this);
        tab = savedInstanceState != null ? savedInstanceState.getInt("tab") : 0;

        LinearLayout root = Ui.vbox(this);
        root.setBackgroundColor(t.bg);
        root.setFitsSystemWindows(true);
        LinearLayout top = Ui.hbox(this);
        top.setPadding(Ui.dp(this, 8), Ui.dp(this, 8), Ui.dp(this, 16), 0);
        TextView back = Ui.bold(this, "‹", 30, t.fg);
        back.setPadding(Ui.dp(this, 12), 0, Ui.dp(this, 16), Ui.dp(this, 4));
        back.setOnClickListener(v -> finish());
        top.addView(back);
        root.addView(top);

        LinearLayout page = Ui.vbox(this);
        page.setPadding(Ui.dp(this, 16), 0, Ui.dp(this, 16), Ui.dp(this, 32));
        header = Ui.vbox(this);
        page.addView(header, Ui.fill());
        tabs = Ui.hbox(this);
        page.addView(tabs, Ui.margins(Ui.fill(), this, 0, 18, 0, 0));
        body = Ui.vbox(this);
        page.addView(body, Ui.fill());
        ScrollView s = new ScrollView(this);
        s.addView(page);
        root.addView(s, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("tab", tab);
    }

    @Override
    protected void onResume() {
        super.onResume();
        Library.countPlayTime(this);
        refresh();
    }

    private void refresh() {
        g = Library.find(this, getIntent().getStringExtra("id"));
        if (g == null) { finish(); return; }
        Ui.Theme t = Ui.theme(this);

        header.removeAllViews();
        LinearLayout h = Ui.hbox(this);
        ImageView img = new ImageView(this);
        img.setScaleType(ImageView.ScaleType.CENTER_CROP);
        img.setBackground(Ui.rounded(t.surface2, Ui.dp(this, 12)));
        img.setClipToOutline(true);
        File icon = new File(Library.packDir(this, g.id), "icon.png");
        Bitmap b = icon.isFile() ? BitmapFactory.decodeFile(icon.getAbsolutePath()) : null;
        if (b != null) img.setImageBitmap(b);
        h.addView(img, new LinearLayout.LayoutParams(Ui.dp(this, 176), Ui.dp(this, 97)));
        LinearLayout info = Ui.vbox(this);
        info.setPadding(Ui.dp(this, 16), 0, 0, 0);
        TextView title = Ui.bold(this, g.title, 20, t.fg);
        title.setMaxLines(3);
        info.addView(title);
        info.addView(Ui.text(this, g.id + (g.version.isEmpty() ? "" : "  ·  v" + g.version), 13, t.dim));
        info.addView(Ui.text(this, Ui.playTime(g.playSeconds) + (g.lastPlayed > 0 ? "  ·  last played "
                + DateFormat.getDateInstance(DateFormat.MEDIUM).format(new Date(g.lastPlayed)) : ""), 13, t.dim));
        h.addView(info, Ui.weight(1));
        header.addView(h, Ui.fill());
        TextView play = Ui.pill(this, Actions.canPlay(g) ? "▶  Play" : "Choose game files", true, v -> Actions.play(this, g));
        header.addView(play, Ui.margins(Ui.fill(), this, 0, 16, 0, 0));

        tabs.removeAllViews();
        for (int i = 0; i < TABS.length; i++) {
            final int ti = i;
            tabs.addView(Ui.chip(this, TABS[i], i == tab, v -> { tab = ti; refresh(); }),
                    Ui.margins(Ui.wrap(), this, 0, 0, 8, 0));
        }

        body.removeAllViews();
        switch (tab) {
            case 0: performance(); break;
            case 1: game(); break;
            case 2: saves(); break;
            default: storage(); break;
        }
    }

    // ------------------------------------------------------------- tabs
    private String suffix(String key) {
        return Settings.overridden(g, key) ? "" : "  (default)";
    }

    /** A setting row whose first choice is "Use default". */
    private void setting(String title, String explain, String key, String[] labels, String[] values) {
        String cur = Settings.get(this, g, key);
        body.addView(Ui.row(this, title, explain, Settings.label(labels, values, cur) + suffix(key), v -> {
            String[] opts = new String[labels.length + 1];
            String def = Settings.get(this, null, key);
            opts[0] = "Use default (" + Settings.label(labels, values, def) + ")";
            System.arraycopy(labels, 0, opts, 1, labels.length);
            int sel = Settings.overridden(g, key) ? Settings.index(values, cur) + 1 : 0;
            Ui.choose(this, title, opts, sel, i -> {
                try {
                    if (i == 0) { g.settings.remove(key); Library.put(this, g); }
                    else Settings.setForGame(this, g, key, values[i - 1]);
                } catch (Exception e) {
                    Actions.toast(this, e.getMessage());
                }
                refresh();
            });
        }));
    }

    private void performance() {
        body.addView(Ui.section(this, "Performance"));
        setting("Frame rate cap", "Holds the game to a steady rate. Saves battery and keeps the phone cooler.",
                Settings.CAP, Settings.CAP_LABELS, Settings.CAP_VALUES);
        setting("Screen refresh rate", "120 Hz is smoothest; 60 Hz saves battery. 40 fps looks even at 120 Hz.",
                Settings.HZ, Settings.HZ_LABELS, Settings.HZ_VALUES);
        setting("Frame generation", Settings.losslessDll(this).isFile()
                        ? "Lossless Scaling adds in-between frames: smoother, with a little more input delay. Experimental."
                        : "Needs your Lossless.dll first: Settings > Lossless Scaling.",
                Settings.FG, Settings.FG_LABELS, Settings.FG_VALUES);
        setting("Frame generation mode", "Quality looks best; Performance is lightest on the phone.",
                Settings.FG_MODE, Settings.FG_MODE_LABELS, Settings.FG_MODE_VALUES);
        setting("Screen orientation", "Landscape follows the phone between both landscape sides, on the inner and the cover screen.",
                Settings.ORIENT, Settings.ORIENT_LABELS, Settings.ORIENT_VALUES);
        setting("Performance overlay", "Frames per second and frame time in the corner while you play.",
                Settings.OVERLAY, new String[] { "Off", "On" }, new String[] { "off", "on" });
        setting("CPU profile", "Records which parts of the game use the most time. Convert again with the phone "
                        + "connected and CellNative optimises those parts harder. Runs a little slower while on.",
                Settings.PROFILE, new String[] { "Off", "On" }, new String[] { "off", "on" });
        note("The frame rate cap can also be changed while playing: press Back.");
    }

    private void game() {
        body.addView(Ui.section(this, "Game"));
        setting("Game language", "The language the PS3 system reports. Games without that language use their default.",
                Settings.LANG, Settings.LANG_LABELS, Settings.LANG_VALUES);
        setting("Sound", "Turn off to play silently.", Settings.SOUND,
                new String[] { "On", "Off" }, new String[] { "on", "off" });
        body.addView(Ui.section(this, "Controls"));
        setting("On-screen controls", "Automatic hides them while you use a controller; tap the screen to bring them back.",
                Settings.CONTROLS, Settings.CONTROLS_LABELS, Settings.CONTROLS_VALUES);
        setting("Size", null, Settings.CONTROLS_SIZE, Settings.CONTROLS_SIZE_LABELS, Settings.CONTROLS_SIZE_VALUES);
        setting("Opacity", null, Settings.CONTROLS_OPACITY, Settings.CONTROLS_OPACITY_LABELS,
                Settings.CONTROLS_OPACITY_VALUES);
    }

    private void saves() {
        File dir = Library.saveDir(this, g.id);
        body.addView(Ui.section(this, "Save data"));
        body.addView(Ui.row(this, "Save data", dir.getAbsolutePath(), Ui.human(Library.dirSize(dir)), null));
        body.addView(Ui.row(this, "Back up save data", "Copies it to " + Actions.backupFolder(this).getAbsolutePath()
                + " as a .zip.", null, v -> Actions.background(this, "Backing up…", () -> Actions.backUpSaves(this, g), this::refresh)));
        body.addView(Ui.row(this, "Restore save data", "From one of your backups. Replaces the current save data.", null,
                v -> {
                    File start = Actions.backupFolder(this);
                    new FileBrowser(this, "Choose a backup", start.isDirectory() ? start : null, FileBrowser.FILES, ".zip",
                            f -> confirmReplace(f)).show();
                }));
        body.addView(Ui.row(this, "Import save data", "From a folder (for example a copy of this game's save folder).",
                null, v -> new FileBrowser(this, "Choose a save data folder", null, FileBrowser.FOLDER, null,
                        f -> confirmReplace(f)).show()));
        body.addView(Ui.row(this, "Delete save data", "Starts the game fresh. Back up first if unsure.", null, v ->
                new AlertDialog.Builder(this).setTitle("Delete " + g.title + "'s save data?")
                        .setMessage("This cannot be undone.")
                        .setPositiveButton("Delete", (d, w) -> {
                            Library.deleteTree(dir);
                            Actions.toast(this, "Save data deleted.");
                            refresh();
                        })
                        .setNegativeButton("Cancel", null).show()));
    }

    private void confirmReplace(File from) {
        new AlertDialog.Builder(this).setTitle("Replace save data?")
                .setMessage(g.title + "'s current save data will be replaced with " + from.getName() + ".")
                .setPositiveButton("Replace", (d, w) -> Actions.background(this, "Restoring…",
                        () -> Actions.restoreSaves(this, g, from), this::refresh))
                .setNegativeButton("Cancel", null).show();
    }

    private void storage() {
        body.addView(Ui.section(this, "Game files"));
        if (g.needsSource()) {
            String where = g.sourcePath.isEmpty() ? "Not chosen yet"
                    : (g.sourcePresent() ? "" : "Missing: ") + g.sourcePath;
            String size = g.sourcePresent() && !g.sourcePath.isEmpty()
                    ? ("iso".equals(g.sourceKind) ? Ui.human(new File(g.sourcePath).length()) : "Folder") : "Choose";
            body.addView(Ui.row(this, "Game files", where, size, v -> Actions.pickSource(this, g, this::refresh)));
            if ("iso".equals(g.sourceKind))
                body.addView(Ui.row(this, "Disc key", "Only for encrypted .iso files (raw disc rips).",
                        g.discKey.isEmpty() ? "None" : "Set", v -> Actions.editKey(this, g, this::refresh)));
        } else {
            body.addView(Ui.row(this, "Game files", "Built-in self-test: needs none.", null, null));
        }
        JSONObject p = Library.packInfo(this, g.id);
        File pack = Library.packDir(this, g.id);
        body.addView(Ui.row(this, "Converted code", "Made by CellNative " + p.optString("cellnative", "?") + " on "
                + p.optString("built", "?") + ".", Ui.human(Library.dirSize(pack)), null));

        body.addView(Ui.section(this, "Troubleshooting"));
        body.addView(Ui.row(this, "Show log", "What happened the last time the game ran.", null, v -> Actions.showLog(this, g)));
        body.addView(Ui.row(this, "Share log", "Send it to whoever is helping you.", null, v -> Actions.shareLog(this, g)));
        String extra = g.settings.optString(Settings.EXTRA).trim();
        body.addView(Ui.row(this, "Extra settings", extra.isEmpty()
                ? "For troubleshooting: NAME=value lines passed to the game. Leave empty normally."
                : extra.replace("\n", "  ·  "), extra.isEmpty() ? "None" : "Edit", v -> editExtra()));
        body.addView(Ui.row(this, "Reset to defaults", "This game goes back to the settings in Settings > Game defaults.",
                null, v -> {
                    try { Settings.resetGame(this, g); } catch (Exception e) { Actions.toast(this, e.getMessage()); }
                    Actions.toast(this, "Back to the defaults.");
                    refresh();
                }));
        body.addView(Ui.row(this, "Remove from library", "Removes the converted code. Your game files and saves stay.",
                null, v -> new AlertDialog.Builder(this).setTitle("Remove " + g.title + "?")
                        .setMessage("Your game files and save data stay on the phone.")
                        .setPositiveButton("Remove", (d, w) -> {
                            try { Library.remove(this, g.id); } catch (Exception e) { Actions.toast(this, e.getMessage()); }
                            finish();
                        })
                        .setNegativeButton("Cancel", null).show()));
        note("To rebuild a game, convert it again with CellNative on your PC: the new pack replaces this one.");
    }

    private void editExtra() {
        android.widget.EditText e = new android.widget.EditText(this);
        e.setText(g.settings.optString(Settings.EXTRA));
        e.setHint("PS3_SCTRACE=1");
        e.setMinLines(3);
        e.setTypeface(android.graphics.Typeface.MONOSPACE);
        e.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        new AlertDialog.Builder(this).setTitle("Extra settings")
                .setMessage("One NAME=value per line. Only use what you were asked to; clear it when done.")
                .setView(e)
                .setPositiveButton("Save", (d, w) -> {
                    try {
                        String v = e.getText().toString().trim();
                        if (v.isEmpty()) g.settings.remove(Settings.EXTRA); else g.settings.put(Settings.EXTRA, v);
                        Library.put(this, g);
                    } catch (Exception ex) {
                        Actions.toast(this, ex.getMessage());
                    }
                    refresh();
                })
                .setNegativeButton("Cancel", null).show();
    }

    private void note(String s) {
        TextView n = Ui.text(this, s, 12.5f, Ui.theme(this).dim);
        n.setPadding(Ui.dp(this, 4), Ui.dp(this, 6), 0, 0);
        n.setGravity(Gravity.START);
        body.addView(n);
    }
}
