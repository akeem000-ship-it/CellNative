package org.cellnative.player;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * The game library, Peanuts Native style: each game is the player's own dump
 * (a folder or a .iso) read in place where it sits on the phone, plus a small
 * pack from the CellNative converter (the game's code, translated for this
 * phone) kept in the app's private storage.
 *
 *   files/library.json        the games
 *   files/packs/<ID>/         pack.json, libgame.so, EBOOT.elf, icon.png
 *   files/saves/<ID>/         everything the game writes (saves, caches)
 */
final class Library {
    static final class Game {
        String id = "", title = "", version = "";
        String sourceKind = "none";        // "iso", "dir" or "none" (the test title)
        String sourcePath = "";
        String sourceName = "";            // the file/folder name the pack was made from
        String discKey = "";               // 32 hex digits, for encrypted .iso files
        long added, lastPlayed, playSeconds;
        JSONObject settings = new JSONObject();   // this game's overrides (Settings.java)

        JSONObject toJson() throws Exception {
            return new JSONObject().put("id", id).put("title", title).put("version", version)
                    .put("source_kind", sourceKind).put("source_path", sourcePath)
                    .put("source_name", sourceName).put("disc_key", discKey).put("added", added)
                    .put("last_played", lastPlayed).put("play_seconds", playSeconds).put("settings", settings);
        }

        static Game fromJson(JSONObject o) {
            Game g = new Game();
            g.id = o.optString("id");
            g.title = o.optString("title", g.id);
            g.version = o.optString("version");
            g.sourceKind = o.optString("source_kind", "none");
            g.sourcePath = o.optString("source_path");
            g.sourceName = o.optString("source_name");
            g.discKey = o.optString("disc_key");
            g.added = o.optLong("added");
            g.lastPlayed = o.optLong("last_played");
            g.playSeconds = o.optLong("play_seconds");
            JSONObject st = o.optJSONObject("settings");
            g.settings = st != null ? st : new JSONObject();
            return g;
        }

        boolean needsSource() {
            return !"none".equals(sourceKind);
        }

        boolean sourcePresent() {
            return !needsSource() || (!sourcePath.isEmpty() && new File(sourcePath).exists());
        }

        /** The data sources for the native side (apkfs.cpp), one per line. */
        String sourcesSpec() {
            if ("iso".equals(sourceKind)) return "iso:" + sourcePath + (discKey.isEmpty() ? "" : "|" + discKey);
            if ("dir".equals(sourceKind)) return "dir:" + sourcePath;
            return "";
        }
    }

    static File root(Context c) { return c.getFilesDir(); }
    static File packDir(Context c, String id) { return new File(new File(root(c), "packs"), id); }
    static File saveDir(Context c, String id) { return new File(new File(root(c), "saves"), id); }

    static File logFile(Context c, String id) {
        File base = c.getExternalFilesDir(null) != null ? c.getExternalFilesDir(null) : c.getFilesDir();
        File dir = new File(base, "logs");
        dir.mkdirs();
        return new File(dir, id + ".log");
    }

    // ------------------------------------------------------------- storage
    static List<Game> load(Context c) {
        List<Game> out = new ArrayList<>();
        try {
            File f = new File(root(c), "library.json");
            if (!f.isFile()) return out;
            JSONArray a = new JSONArray(readText(f));
            for (int i = 0; i < a.length(); i++) out.add(Game.fromJson(a.getJSONObject(i)));
        } catch (Exception ignored) {
        }
        return out;
    }

    static void save(Context c, List<Game> games) throws Exception {
        JSONArray a = new JSONArray();
        for (Game g : games) a.put(g.toJson());
        File tmp = new File(root(c), "library.json.tmp");
        try (OutputStream o = new FileOutputStream(tmp)) {
            o.write(a.toString(2).getBytes(StandardCharsets.UTF_8));
        }
        if (!tmp.renameTo(new File(root(c), "library.json"))) throw new IOException("could not save the library");
    }

    /** Trace switches used once while bringing a game up: they slow it a lot and fill the log. */
    private static final String[] ONE_OFF_TRACES = { "SPU_DMATRACE", "SPU_CHHIST", "SPU_ATOMTRACE", "SPU_PCSAMPLE",
            "PS3_SCTRACE" };

    /** Once per app version 0.6.16: drop those from every game's Extra settings. */
    static void dropOneOffTraces(Context c) {
        android.content.SharedPreferences p = Ui.prefs(c);
        if (p.getBoolean("traces_cleared_0616", false)) return;
        try {
            List<Game> games = load(c);
            boolean changed = false;
            for (Game g : games) {
                String extra = g.settings.optString(Settings.EXTRA);
                if (extra.isEmpty()) continue;
                StringBuilder keep = new StringBuilder();
                for (String line : extra.split("\n")) {
                    boolean drop = false;
                    for (String t : ONE_OFF_TRACES) if (line.trim().startsWith(t + "=")) drop = true;
                    if (!drop && !line.trim().isEmpty()) keep.append(line.trim()).append('\n');
                }
                if (!keep.toString().equals(extra)) { g.settings.put(Settings.EXTRA, keep.toString()); changed = true; }
            }
            if (changed) save(c, games);
            p.edit().putBoolean("traces_cleared_0616", true).apply();
        } catch (Exception ignored) {
        }
    }

    static Game find(Context c, String id) {
        for (Game g : load(c)) if (g.id.equals(id)) return g;
        return null;
    }

    static void put(Context c, Game game) throws Exception {
        List<Game> games = load(c);
        boolean replaced = false;
        for (int i = 0; i < games.size(); i++)
            if (games.get(i).id.equals(game.id)) { games.set(i, game); replaced = true; }
        if (!replaced) games.add(game);
        save(c, games);
    }

    static void remove(Context c, String id) throws Exception {
        List<Game> games = load(c);
        List<Game> keep = new ArrayList<>();
        for (Game g : games) if (!g.id.equals(id)) keep.add(g);
        save(c, keep);
        deleteTree(packDir(c, id));      // saves stay unless the user removes the app
    }

    // ------------------------------------------------------------- packs
    /** pack.json of a .cnpack, without importing it. */
    static JSONObject readPackInfo(File cnpack) throws Exception {
        try (ZipFile z = new ZipFile(cnpack)) {
            ZipEntry e = z.getEntry("pack.json");
            if (e == null) throw new IOException(cnpack.getName() + " is not a CellNative pack");
            try (InputStream in = z.getInputStream(e)) {
                return new JSONObject(new String(readAll(in), StandardCharsets.UTF_8));
            }
        }
    }

    /** Unpack a .cnpack into private storage (code must live there to be loadable). */
    /** One import at a time: the PC's "add this pack" message and the library-folder scan can
     *  arrive together, and two unpacks of the same game used to delete each other's files. */
    private static final Object IMPORT_LOCK = new Object();

    /** A game's converted code is all there (libgame.so and EBOOT.elf). */
    static boolean installed(Context c, String id) {
        File d = packDir(c, id);
        return new File(d, "libgame.so").isFile() && new File(d, "EBOOT.elf").isFile()
                && new File(d, "pack.json").isFile();
    }

    static Game importPack(Context c, File cnpack) throws Exception {
        synchronized (IMPORT_LOCK) {
            return importPackLocked(c, cnpack);
        }
    }

    private static Game importPackLocked(Context c, File cnpack) throws Exception {
        JSONObject info = readPackInfo(cnpack);
        String id = info.getString("title_id").replaceAll("[^A-Za-z0-9_-]", "");
        if (id.isEmpty()) throw new IOException("the pack has no title id");
        int fmt = info.optInt("format", 1);
        if (fmt > 1) throw new IOException("this pack needs a newer CellNative app");
        File dir = packDir(c, id);
        boolean same = false;
        try {
            JSONObject have = new JSONObject(readText(new File(dir, "pack.json")));
            same = have.optString("elf_sha256").equals(info.optString("elf_sha256"))
                    && have.optString("built").equals(info.optString("built"))
                    && installed(c, id);
        } catch (Exception ignored) {
        }
        if (!same) unpack(cnpack, dir, id);
        Game g = find(c, id);
        if (g == null) {
            g = new Game();
            g.added = System.currentTimeMillis();
        } else if (same) {
            return g;
        }
        g.id = id;
        g.title = info.optString("title", id);
        g.version = info.optString("version");
        g.sourceKind = info.optString("source_kind", "none");
        g.sourceName = info.optString("source_name");
        String key = info.optString("disc_key");
        if (!key.isEmpty()) g.discKey = key;
        put(c, g);
        return g;
    }

    private static void unpack(File cnpack, File dir, String id) throws Exception {
        File tmp = new File(dir.getParentFile(), id + ".importing-" + System.nanoTime());
        deleteTree(tmp);
        tmp.mkdirs();
        try (ZipFile z = new ZipFile(cnpack)) {
            for (String name : new String[] { "pack.json", "libgame.so", "EBOOT.elf", "icon.png" }) {
                ZipEntry e = z.getEntry(name);
                if (e == null) {
                    if (name.equals("icon.png")) continue;
                    throw new IOException(cnpack.getName() + " is missing " + name);
                }
                try (InputStream in = z.getInputStream(e); OutputStream o = new FileOutputStream(new File(tmp, name))) {
                    byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
                }
            }
        }
        deleteTree(dir);
        if (!tmp.renameTo(dir)) {
            deleteTree(tmp);
            throw new IOException("could not install the pack");
        }
    }

    /** pack.json of an installed game ({} if missing). */
    static JSONObject packInfo(Context c, String id) {
        try {
            return new JSONObject(readText(new File(packDir(c, id), "pack.json")));
        } catch (Exception e) {
            return new JSONObject();
        }
    }

    // ------------------------------------------------------------- play time
    /** GameActivity (its own process) writes files/session.json while a game runs:
     *  {"id", "start", "last"} in ms. The library adds what is new to the game's play time. */
    static void writeSession(Context c, String id, long start) {
        try (OutputStream o = new FileOutputStream(new File(root(c), "session.json"))) {
            o.write(new JSONObject().put("id", id).put("start", start).put("last", System.currentTimeMillis())
                    .toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }
    }

    static void countPlayTime(Context c) {
        try {
            File f = new File(root(c), "session.json");
            if (!f.isFile()) return;
            JSONObject s = new JSONObject(readText(f));
            long start = s.getLong("start"), last = s.getLong("last");
            android.content.SharedPreferences p = Ui.prefs(c);
            long from = p.getLong("counted_start", 0) == start ? p.getLong("counted_upto", start) : start;
            if (last <= from) return;
            Game g = find(c, s.getString("id"));
            if (g != null) {
                g.playSeconds += (last - from) / 1000;
                put(c, g);
            }
            p.edit().putLong("counted_start", start).putLong("counted_upto", last).apply();
        } catch (Exception ignored) {
        }
    }

    /** A game folder: PS3_GAME inside it, or PARAM.SFO + USRDIR at its top. */
    static boolean isGameFolder(File f) {
        return f.isDirectory() && (new File(f, "PS3_GAME/PARAM.SFO").isFile()
                || (new File(f, "PARAM.SFO").isFile() && new File(f, "USRDIR").isDirectory()));
    }

    static String folderTitleId(File f) {
        File sfo = new File(f, "PS3_GAME/PARAM.SFO");
        if (!sfo.isFile()) sfo = new File(f, "PARAM.SFO");
        try {
            byte[] d = readAll(new FileInputStream(sfo));
            if (d.length < 20 || d[0] != 0 || d[1] != 'P' || d[2] != 'S' || d[3] != 'F') return "";
            int keyTable = le32(d, 8), dataTable = le32(d, 12), count = le32(d, 16);
            for (int i = 0; i < count; i++) {
                int e = 20 + i * 16;
                int keyOff = (d[e] & 0xff) | (d[e + 1] & 0xff) << 8;
                int len = le32(d, e + 4), dataOff = le32(d, e + 12);
                int k = keyTable + keyOff, end = k;
                while (end < d.length && d[end] != 0) end++;
                if (new String(d, k, end - k, StandardCharsets.US_ASCII).equals("TITLE_ID")) {
                    int v = dataTable + dataOff, n = len;
                    while (n > 0 && d[v + n - 1] == 0) n--;
                    return new String(d, v, n, StandardCharsets.UTF_8);
                }
            }
        } catch (Exception ignored) {
        }
        return "";
    }

    /** Next to a game, the pack made from it; next to a pack, the game it was made from. */
    static File packNextTo(File game) {
        File dir = game.getParentFile();
        File[] files = dir == null ? null : dir.listFiles();
        if (files == null) return null;
        String id = game.isDirectory() ? folderTitleId(game) : "";
        for (File f : files) {
            if (!f.getName().toLowerCase().endsWith(".cnpack")) continue;
            try {
                JSONObject info = readPackInfo(f);
                if (game.getName().equals(info.optString("source_name"))
                        || (!id.isEmpty() && id.equals(info.optString("title_id")))) return f;
            } catch (Exception ignored) {
            }
        }
        return null;
    }

    static File gameNextTo(File cnpack, Game g) {
        File dir = cnpack.getParentFile();
        if (dir == null) return null;
        if (!g.sourceName.isEmpty()) {
            File f = new File(dir, g.sourceName);
            if (f.exists()) return f;
        }
        File[] files = dir.listFiles();
        if (files == null) return null;
        for (File f : files)
            if (isGameFolder(f) && g.id.equals(folderTitleId(f))) return f;
        return null;
    }

    static void attachSource(Context c, Game g, File source) throws Exception {
        if (source.isDirectory()) {
            File inner = new File(source, "PS3_GAME");
            g.sourceKind = "dir";
            g.sourcePath = source.getAbsolutePath();
            if (!new File(source, "PARAM.SFO").isFile() && !inner.isDirectory())
                throw new IOException(source.getName() + " is not a PS3 game folder");
        } else {
            g.sourceKind = "iso";
            g.sourcePath = source.getAbsolutePath();
        }
        put(c, g);
    }

    /** Settings > Library folder > Rescan: add every pack in the folder (and its subfolders, two
     *  levels) whose game sits next to it. Returns how many games were added or refreshed. */
    static int scanFolder(Context c, File dir) {
        int n = 0;
        java.util.ArrayDeque<File> todo = new java.util.ArrayDeque<>();
        java.util.ArrayDeque<Integer> depth = new java.util.ArrayDeque<>();
        todo.add(dir);
        depth.add(0);
        while (!todo.isEmpty()) {
            File d = todo.poll();
            int lvl = depth.poll();
            File[] files = d.listFiles();
            if (files == null) continue;
            for (File f : files) {
                if (f.isDirectory() && lvl < 2 && !isGameFolder(f) && !f.getName().startsWith(".")) {
                    todo.add(f);
                    depth.add(lvl + 1);
                } else if (f.getName().toLowerCase().endsWith(".cnpack")) {
                    try {
                        Game g = importPack(c, f);
                        if (g.needsSource() && !g.sourcePresent()) {
                            File game = gameNextTo(f, g);
                            if (game != null) attachSource(c, g, game);
                        }
                        n++;
                    } catch (Exception ignored) {
                    }
                }
            }
        }
        return n;
    }

    static long dirSize(File f) {
        if (f == null || !f.exists()) return 0;
        if (f.isFile()) return f.length();
        long t = 0;
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) t += dirSize(k);
        return t;
    }

    // ------------------------------------------------------------- helpers
    static int le32(byte[] d, int o) {
        return (d[o] & 0xff) | (d[o + 1] & 0xff) << 8 | (d[o + 2] & 0xff) << 16 | (d[o + 3] & 0xff) << 24;
    }

    static byte[] readAll(InputStream in) throws IOException {
        try (InputStream i = in) {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[1 << 14];
            int n;
            while ((n = i.read(buf)) > 0) b.write(buf, 0, n);
            return b.toByteArray();
        }
    }

    static String readText(File f) throws IOException {
        return new String(readAll(new FileInputStream(f)), StandardCharsets.UTF_8);
    }

    static void deleteTree(File f) {
        if (f == null || !f.exists()) return;
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }
}
