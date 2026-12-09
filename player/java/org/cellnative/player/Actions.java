package org.cellnative.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.Log;
import android.view.View;
import android.widget.EditText;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** What the library, the game page and Settings all do: add games, play, logs, saves. */
final class Actions {
    private static final Handler UI = new Handler(Looper.getMainLooper());

    interface Job { String run() throws Exception; }

    /* Imports still running, and what to do once none is (a game asked for over USB while its pack
     * was still being added: run82 and run83 of 8 December started the old pack). afterImport: UI thread only. */
    static final java.util.concurrent.atomic.AtomicInteger importing = new java.util.concurrent.atomic.AtomicInteger();
    static Runnable afterImport;

    static void toast(Activity a, String s) { Toast.makeText(a, s, Toast.LENGTH_LONG).show(); }

    /** Runs job off the main thread; its message (if any) is shown, then done runs. */
    static void background(Activity a, String label, Job job, Runnable done) {
        if (label != null) toast(a, label);
        new Thread(() -> {
            String result;
            try { result = job.run(); } catch (Exception e) { result = "That did not work: " + e.getMessage(); }
            final String r = result;
            UI.post(() -> {
                if (a.isFinishing()) return;
                if (r != null) toast(a, r);
                if (done != null) done.run();
            });
        }).start();
    }

    // ------------------------------------------------------------- storage access
    static boolean hasAccess() {
        try { return Environment.isExternalStorageManager(); } catch (RuntimeException e) { return false; }
    }

    static void requestAccess(Activity a) {
        try {
            a.startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + a.getPackageName())));
        } catch (Exception e) {
            a.startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    static File libraryFolder(Activity a) {
        return new File(Ui.prefs(a).getString("library_folder",
                new File(Environment.getExternalStorageDirectory(), "CellNative").getAbsolutePath()));
    }

    // ------------------------------------------------------------- play
    static boolean canPlay(Library.Game g) {
        return g.sourcePresent() && (hasAccess() || !g.needsSource());
    }

    /** Whether every core in /proc/cpuinfo lists a processor feature ("atomics"); true when it cannot be read. */
    static boolean cpuHas(String feature) {
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader("/proc/cpuinfo"))) {
            String line;
            boolean any = false;
            while ((line = r.readLine()) != null) {
                if (!line.startsWith("Features")) continue;
                any = true;
                if (!(" " + line.substring(line.indexOf(':') + 1) + " ").contains(" " + feature + " ")) return false;
            }
            return true;
        } catch (Exception ignored) {
        }
        return true;
    }

    static void play(Activity a, Library.Game g) {
        if (!canPlay(g)) {
            if (g.needsSource() && !hasAccess()) { requestAccess(a); return; }
            new AlertDialog.Builder(a).setTitle(g.title)
                    .setMessage(g.sourcePath.isEmpty() ? "Choose this game's files (its folder or .iso) first."
                            : "The game files are not where they were:\n" + g.sourcePath + "\n\nChoose them again.")
                    .setPositiveButton("Choose game files", (d, w) -> pickSource(a, g, null))
                    .setNegativeButton("Cancel", null).show();
            return;
        }
        if (!Library.installed(a, g.id)) {          // converted code incomplete: reinstall it from its pack
            File pack = g.sourcePath.isEmpty() ? null : Library.packNextTo(new File(g.sourcePath));
            if (pack == null) {
                File f = Actions.libraryFolder(a);
                File[] all = f.listFiles();
                if (all != null) for (File x : all)
                    if (x.getName().toLowerCase().endsWith(".cnpack") && x.getName().contains(g.id)) pack = x;
            }
            if (pack == null) {
                toast(a, "This game's converted code is incomplete. Send it to the phone again from the PC.");
                return;
            }
            final File p = pack;
            background(a, "Repairing " + g.title + "…", () -> {
                Library.Game fixed = Library.importPack(a, p);
                UI.post(() -> play(a, fixed));
                return null;
            }, null);
            return;
        }
        // Packs made by CellNative 0.6.27+ use processor instructions from 2018 on (ARMv8.1 atomics).
        // Starting one on an older chip would just crash: say so instead.
        if ("armv8.2".equals(Library.packInfo(a, g.id).optString("cpu")) && !cpuHas("atomics")) {
            toast(a, "This phone's processor is too old for this pack (it needs ARMv8.2).");
            return;
        }
        // A pack tuned for one phone ("Tune for the connected phone") lists what it needs.
        org.json.JSONArray need = Library.packInfo(a, g.id).optJSONArray("cpu_features");
        if (need != null) for (int k = 0; k < need.length(); k++) {
            if (!cpuHas(need.optString(k))) {
                toast(a, "This pack was tuned for a different phone's processor. Convert it again with this "
                        + "phone connected, or with \"Tune for the connected phone\" off.");
                return;
            }
        }
        g.lastPlayed = System.currentTimeMillis();
        try { Library.put(a, g); } catch (Exception ignored) { }
        Intent i = new Intent(a, GameActivity.class);
        i.putExtra("id", g.id);
        a.startActivity(i);
    }

    // ------------------------------------------------------------- adding games
    static void addGame(Activity a, Runnable done) {
        if (!hasAccess()) { requestAccess(a); return; }
        File start = libraryFolder(a);
        new FileBrowser(a, "Choose a game folder, a .iso or a .cnpack", start.isDirectory() ? start : null,
                f -> picked(a, f, done)).show();
    }

    private static void picked(Activity a, File f, Runnable done) {
        background(a, "Adding…", () -> {
            if (f.getName().toLowerCase().endsWith(".cnpack")) {
                Library.Game g = Library.importPack(a, f);
                if (!g.needsSource()) return "Added " + g.title + ".";
                File game = Library.gameNextTo(f, g);
                if (game != null) {
                    Library.attachSource(a, g, game);
                    return "Added " + g.title + ".";
                }
                UI.post(() -> {
                    toast(a, "Pack added. Now choose " + g.title + "'s game files (folder or .iso).");
                    pickSource(a, g, done);
                });
                return null;
            }
            File pack = Library.packNextTo(f);
            if (pack == null) {
                UI.post(() -> new AlertDialog.Builder(a).setTitle("No pack found")
                        .setMessage("CellNative needs this game's .cnpack, made by CellNative on your PC, in the same "
                                + "folder as " + f.getName() + ".\n\nConvert the game on the PC, copy the .cnpack next "
                                + "to it, and add it again.")
                        .setPositiveButton("OK", null).show());
                return null;
            }
            Library.Game g = Library.importPack(a, pack);
            Library.attachSource(a, g, f);
            return "Added " + g.title + ".";
        }, done);
    }

    static void pickSource(Activity a, Library.Game g, Runnable done) {
        if (!hasAccess()) { requestAccess(a); return; }
        File cur = g.sourcePath.isEmpty() ? null : new File(g.sourcePath).getParentFile();
        new FileBrowser(a, "Choose " + g.title + "'s game files", cur, f -> background(a, null, () -> {
            if (f.getName().toLowerCase().endsWith(".cnpack")) throw new Exception("choose the game (folder or .iso), not a pack.");
            Library.attachSource(a, g, f);
            return "Game files set for " + g.title + ".";
        }, done)).show();
    }

    static void handleImportIntent(Activity a, Intent intent, Runnable done) {
        if (intent == null) return;
        String pack = intent.getStringExtra("import_pack");
        String source = intent.getStringExtra("import_source");
        if (pack == null) return;
        intent.removeExtra("import_pack");
        importing.incrementAndGet();
        Log.i("CellNative", "import: adding " + pack);
        background(a, "Adding…", () -> {
            try {
                Library.Game g = Library.importPack(a, new File(pack));
                if (source != null && !source.isEmpty()) Library.attachSource(a, g, new File(source));
                else if (g.needsSource()) {
                    File game = Library.gameNextTo(new File(pack), g);
                    if (game != null) Library.attachSource(a, g, game);
                }
                Log.i("CellNative", "import: " + g.id + " added from " + pack);
                return "Added " + g.title + ".";
            } catch (Exception e) {
                Log.w("CellNative", "import: " + pack + " failed: " + e.getMessage());
                throw e;
            } finally {
                importing.decrementAndGet();   /* here, so a screen closed meanwhile cannot leave it up */
            }
        }, () -> {
            if (done != null) done.run();
            if (importing.get() == 0 && afterImport != null) { Runnable r = afterImport; afterImport = null; r.run(); }
        });
    }

    static void editKey(Activity a, Library.Game g, Runnable done) {
        EditText e = new EditText(a);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        e.setText(g.discKey);
        e.setHint("32 hex digits");
        new AlertDialog.Builder(a).setTitle("Disc key for " + g.id)
                .setMessage("Only for encrypted .iso files (raw disc rips). Decrypted images and folders need none.")
                .setView(e)
                .setPositiveButton("Save", (d, w) -> {
                    String k = e.getText().toString().trim().replaceAll("\\s", "");
                    if (!k.isEmpty() && !k.matches("[0-9A-Fa-f]{32}")) { toast(a, "A disc key is 32 hex digits."); return; }
                    g.discKey = k;
                    try { Library.put(a, g); } catch (Exception ex) { toast(a, ex.getMessage()); }
                    if (done != null) done.run();
                })
                .setNegativeButton("Cancel", null).show();
    }

    // ------------------------------------------------------------- logs
    static String tail(File f, int max) {
        if (!f.isFile()) return null;
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long len = r.length();
            int n = (int) Math.min(len, max);
            r.seek(len - n);
            byte[] b = new byte[n];
            r.readFully(b);
            return new String(b, StandardCharsets.UTF_8);
        } catch (Exception e) {
            return "Could not read the log: " + e;
        }
    }

    static void showLog(Activity a, Library.Game g) {
        String text = tail(Library.logFile(a, g.id), 24 * 1024);
        if (text == null) text = "No log yet: play the game first.";
        TextView t = Ui.text(a, text, 11, Ui.theme(a).fg);
        t.setTypeface(Typeface.MONOSPACE);
        t.setTextIsSelectable(true);
        t.setPadding(Ui.dp(a, 16), Ui.dp(a, 8), Ui.dp(a, 16), Ui.dp(a, 8));
        ScrollView s = new ScrollView(a);
        s.addView(t);
        s.post(() -> s.fullScroll(View.FOCUS_DOWN));
        new AlertDialog.Builder(a).setTitle("Log: " + g.title).setView(s)
                .setPositiveButton("Close", null)
                .setNeutralButton("Share", (d, w) -> shareLog(a, g)).show();
    }

    /** Share the whole log as a file (LogProvider), so nothing from the start of the run is lost. */
    static void shareLog(Activity a, Library.Game g) {
        File f = Library.logFile(a, g.id);
        if (!f.isFile()) { toast(a, "No log yet: play the game first."); return; }
        android.net.Uri u = LogProvider.uri(g.id);
        Intent i = new Intent(Intent.ACTION_SEND);
        i.setType("text/plain");
        i.putExtra(Intent.EXTRA_SUBJECT, "CellNative log: " + g.title + " (" + g.id + ")");
        i.putExtra(Intent.EXTRA_STREAM, u);
        i.setClipData(android.content.ClipData.newRawUri("log", u));
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        a.startActivity(Intent.createChooser(i, "Share log (" + Ui.human(f.length()) + ")"));
    }

    // ------------------------------------------------------------- saves
    static File backupFolder(Activity a) {
        return new File(libraryFolder(a), "Save backups");
    }

    static String backUpSaves(Activity a, Library.Game g) throws Exception {
        File src = Library.saveDir(a, g.id);
        if (Library.dirSize(src) == 0) return "There is no save data to back up yet.";
        File dir = backupFolder(a);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new Exception("could not make " + dir);
        String stamp = new SimpleDateFormat("yyyy-MM-dd HH-mm", Locale.US).format(new Date());
        File out = new File(dir, g.id + " " + stamp + ".zip");
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(out))) {
            zipTree(z, src, "");
        }
        return "Backed up to " + out.getAbsolutePath();
    }

    private static void zipTree(ZipOutputStream z, File f, String name) throws Exception {
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) zipTree(z, k, name.isEmpty() ? k.getName() : name + "/" + k.getName());
            return;
        }
        z.putNextEntry(new ZipEntry(name));
        try (InputStream in = new FileInputStream(f)) { copy(in, z); }
        z.closeEntry();
    }

    /** Replace the game's save data with a backup (.zip) or a folder. */
    static String restoreSaves(Activity a, Library.Game g, File from) throws Exception {
        File dst = Library.saveDir(a, g.id);
        File tmp = new File(dst.getParentFile(), g.id + ".restoring");
        Library.deleteTree(tmp);
        tmp.mkdirs();
        if (from.isDirectory()) {
            copyTree(from, tmp);
        } else {
            String root = tmp.getCanonicalPath() + File.separator;
            try (ZipInputStream z = new ZipInputStream(new FileInputStream(from))) {
                ZipEntry e;
                while ((e = z.getNextEntry()) != null) {
                    File out = new File(tmp, e.getName());
                    if (!out.getCanonicalPath().startsWith(root)) continue;   // no "../" escapes
                    if (e.isDirectory()) { out.mkdirs(); continue; }
                    out.getParentFile().mkdirs();
                    try (OutputStream o = new FileOutputStream(out)) { copy(z, o); }
                }
            }
        }
        Library.deleteTree(dst);
        if (!tmp.renameTo(dst)) throw new Exception("could not put the save data in place");
        return "Save data restored from " + from.getName() + ".";
    }

    private static void copyTree(File src, File dst) throws Exception {
        if (src.isDirectory()) {
            dst.mkdirs();
            File[] kids = src.listFiles();
            if (kids != null) for (File k : kids) copyTree(k, new File(dst, k.getName()));
            return;
        }
        try (InputStream in = new FileInputStream(src); OutputStream o = new FileOutputStream(dst)) { copy(in, o); }
    }

    private static void copy(InputStream in, OutputStream o) throws Exception {
        byte[] buf = new byte[1 << 16];
        int n;
        while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
    }

    // ------------------------------------------------------------- self-test
    /** Settings > Graphics self-test: the built-in test title (assets/selftest.cnpack). */
    static void selfTest(Activity a) {
        background(a, "Starting the self-test…", () -> {
            File f = new File(a.getCacheDir(), "selftest.cnpack");
            try (InputStream in = a.getAssets().open("selftest.cnpack"); OutputStream o = new FileOutputStream(f)) {
                copy(in, o);
            }
            Library.Game g = Library.importPack(a, f);
            f.delete();
            UI.post(() -> play(a, g));
            return null;
        }, null);
    }
}
