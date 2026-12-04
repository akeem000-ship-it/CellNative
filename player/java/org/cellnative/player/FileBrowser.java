package org.cellnative.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Environment;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.Arrays;

/**
 * A plain folder browser over the phone's storage (CellNative has all files
 * access). Modes:
 *   GAMES   folders, .iso and .cnpack; a PS3 game folder is picked with
 *           "Use this folder" once inside it, or by long-pressing it
 *   FOLDER  any folder ("Use this folder")
 *   FILES   folders and files with the given ending (".zip" for save backups)
 */
final class FileBrowser {
    interface Picked { void onPicked(File f); }

    static final int GAMES = 0, FOLDER = 1, FILES = 2;

    private final Activity a;
    private final String title;
    private final Picked picked;
    private final int mode;
    private final String ending;
    private File dir;
    private AlertDialog dialog;
    private LinearLayout rows;
    private TextView where;

    FileBrowser(Activity a, String title, File start, Picked picked) {
        this(a, title, start, GAMES, null, picked);
    }

    FileBrowser(Activity a, String title, File start, int mode, String ending, Picked picked) {
        this.a = a;
        this.title = title;
        this.picked = picked;
        this.mode = mode;
        this.ending = ending;
        this.dir = start != null && start.isDirectory() ? start : Environment.getExternalStorageDirectory();
    }

    private boolean usable(File d) {
        return mode == FOLDER || (mode == GAMES && Library.isGameFolder(d));
    }

    void show() {
        Ui.Theme t = Ui.theme(a);
        LinearLayout box = Ui.vbox(a);
        box.setPadding(Ui.dp(a, 20), Ui.dp(a, 4), Ui.dp(a, 20), 0);
        where = Ui.text(a, "", 12, t.dim);
        box.addView(where);
        rows = Ui.vbox(a);
        ScrollView s = new ScrollView(a);
        s.addView(rows);
        box.addView(s, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Ui.dp(a, 380)));
        AlertDialog.Builder b = new AlertDialog.Builder(a).setTitle(title).setView(box)
                .setNegativeButton("Cancel", null)
                .setNeutralButton("Up", null);
        if (mode != FILES) b.setPositiveButton("Use this folder", null);
        dialog = b.create();
        dialog.setOnShowListener(d -> {
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
                File up = dir.getParentFile();
                if (up != null && up.canRead()) { dir = up; fill(); }
            });
            if (mode != FILES) dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                if (usable(dir)) { dialog.dismiss(); picked.onPicked(dir); }
                else Toast.makeText(a, "This folder is not a PS3 game (no PS3_GAME, or PARAM.SFO + USRDIR).",
                        Toast.LENGTH_LONG).show();
            });
            fill();
        });
        dialog.show();
    }

    private void fill() {
        Ui.Theme t = Ui.theme(a);
        boolean game = Library.isGameFolder(dir);
        where.setText(dir.getAbsolutePath() + (game && mode == GAMES ? "\n✓ This is a PS3 game folder" : ""));
        if (mode != FILES) dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(usable(dir));
        rows.removeAllViews();
        File[] files = dir.listFiles();
        if (files == null) files = new File[0];
        Arrays.sort(files, (x, y) -> {
            if (x.isDirectory() != y.isDirectory()) return x.isDirectory() ? -1 : 1;
            return x.getName().compareToIgnoreCase(y.getName());
        });
        for (File f : files) {
            String n = f.getName();
            if (n.startsWith(".")) continue;
            String low = n.toLowerCase();
            boolean isGame = f.isDirectory() && mode == GAMES && Library.isGameFolder(f);
            if (!f.isDirectory()) {
                if (mode == FOLDER) continue;
                if (mode == GAMES && !low.endsWith(".iso") && !low.endsWith(".cnpack")) continue;
                if (mode == FILES && ending != null && !low.endsWith(ending)) continue;
            }
            String label = f.isDirectory() ? (isGame ? "🎮 " : "📁 ") + n + (isGame ? "  (game folder)" : "")
                    : (low.endsWith(".iso") ? "💿 " : "📦 ") + n + "  " + Ui.human(f.length());
            TextView row = Ui.text(a, label, 16, f.isDirectory() && !isGame ? t.fg : t.accent);
            row.setPadding(0, Ui.dp(a, 10), 0, Ui.dp(a, 10));
            row.setOnClickListener(v -> {
                if (f.isDirectory()) { dir = f; fill(); }
                else { dialog.dismiss(); picked.onPicked(f); }
            });
            row.setOnLongClickListener(v -> {
                if (isGame) { dialog.dismiss(); picked.onPicked(f); return true; }
                return false;
            });
            rows.addView(row);
        }
        if (rows.getChildCount() == 0) rows.addView(Ui.text(a, "(nothing to choose here)", 14, t.dim));
    }
}
