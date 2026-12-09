package org.cellnative.player;

import android.app.Activity;
import android.content.Intent;
import android.util.Log;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/**
 * Home, Peanuts Native style: a grid of covers. Tap a cover to play, hold it
 * for the game page. Continue / New rows on top, filters (All, Ready, Needs
 * files), Find, and sorting by last played, name, recently added or play time.
 *
 * Games are added from the library folder (Settings), with +, or from the PC:
 *   am start -n org.cellnative.app/org.cellnative.player.LibraryActivity
 *       --es import_pack <path.cnpack> [--es import_source <folder or .iso>]
 */
public class LibraryActivity extends Activity {
    static final String[] SORTS = { "Last played", "Name", "Recently added", "Play time" };
    static final String[] FILTERS = { "All", "Ready", "Needs files" };

    private LinearLayout content, chips;
    private EditText find;
    private TextView sortButton, banner;
    private LinearLayout bannerBox;
    private String query = "";
    private boolean scanned;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Ui.applyWindow(this);
        Library.dropOneOffTraces(this);
        build();
        Actions.handleImportIntent(this, getIntent(), this::refresh);
        playFromIntent(getIntent());
    }

    /* A test run started over USB, with nobody at the phone (docs/unattended-runs.md):
     *     adb shell am start -n org.cellnative.app/org.cellnative.player.LibraryActivity --es play BLUS30849
     * starts that game as a tap on its tile would. The game screen itself is not exported, so the shell
     * cannot open it; this screen is (it is the launcher's). Only a game already in the library starts,
     * with its own settings. The extra is taken off the intent so a rotation does not start it again. */
    private void playFromIntent(Intent intent) {
        if (intent == null) return;
        final String id = intent.getStringExtra("play");
        if (id == null || id.isEmpty()) return;
        intent.removeExtra("play");
        if (Actions.importing.get() > 0) {   /* the pack being added may be this game's: start it after */
            Log.i("CellNative", "play: " + id + " waits for the import still running");
            Actions.afterImport = () -> startAsked(id);
            return;
        }
        startAsked(id);
    }

    private void startAsked(String id) {
        if (isFinishing()) return;
        Library.Game g = Library.find(this, id);
        if (g == null) { Log.w("CellNative", "play: no game " + id + " in the library"); return; }
        Log.i("CellNative", "play: starting " + id + " (asked for over USB)");
        Actions.play(this, g);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        Actions.handleImportIntent(this, intent, this::refresh);
        playFromIntent(intent);
    }

    private String themeShown;

    @Override
    protected void onResume() {
        super.onResume();
        if (themeShown != null && !themeShown.equals(Ui.theme(this).name)) { recreate(); return; }
        Library.countPlayTime(this);
        refresh();
        // Look for new packs in the library folder once per visit, quietly.
        if (!scanned && Actions.hasAccess() && Actions.libraryFolder(this).isDirectory()) {
            scanned = true;
            File dir = Actions.libraryFolder(this);
            Actions.background(this, null, () -> { Library.scanFolder(this, dir); return null; }, this::refresh);
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        scanned = false;
    }

    // ------------------------------------------------------------- layout
    private void build() {
        Ui.Theme t = Ui.theme(this);
        themeShown = t.name;
        LinearLayout root = Ui.vbox(this);
        root.setBackgroundColor(t.bg);
        root.setFitsSystemWindows(true);

        // top bar: name, Find, Add, Settings
        LinearLayout top = Ui.hbox(this);
        top.setPadding(Ui.dp(this, 20), Ui.dp(this, 14), Ui.dp(this, 12), Ui.dp(this, 6));
        TextView name = Ui.bold(this, "CellNative", 26, t.fg);
        top.addView(name, Ui.weight(1));
        top.addView(icon("⌕", v -> toggleFind()));
        top.addView(icon("+", v -> Actions.addGame(this, this::refresh)));
        top.addView(icon("⚙", v -> startActivity(new Intent(this, SettingsActivity.class))));
        root.addView(top);

        find = new EditText(this);
        find.setHint("Find a game");
        find.setSingleLine(true);
        find.setTextColor(t.fg);
        find.setHintTextColor(t.dim);
        find.setBackground(Ui.rounded(t.surface, Ui.dp(this, 22)));
        find.setPadding(Ui.dp(this, 18), Ui.dp(this, 10), Ui.dp(this, 18), Ui.dp(this, 10));
        find.setVisibility(View.GONE);
        find.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
            public void onTextChanged(CharSequence s, int a, int b, int c) { }
            public void afterTextChanged(Editable s) { query = s.toString().trim().toLowerCase(Locale.ROOT); refresh(); }
        });
        root.addView(find, Ui.margins(Ui.fill(), this, 16, 4, 16, 6));

        // filters + sort
        LinearLayout bar = Ui.hbox(this);
        bar.setPadding(Ui.dp(this, 16), Ui.dp(this, 4), Ui.dp(this, 16), Ui.dp(this, 4));
        chips = Ui.hbox(this);
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        hs.addView(chips);
        bar.addView(hs, Ui.weight(1));
        sortButton = Ui.bold(this, "", 13, t.dim);
        sortButton.setPadding(Ui.dp(this, 10), Ui.dp(this, 8), Ui.dp(this, 4), Ui.dp(this, 8));
        sortButton.setOnClickListener(v -> Ui.choose(this, "Sort by", SORTS, sort(), i -> {
            Ui.prefs(this).edit().putInt("sort", i).apply();
            refresh();
        }));
        bar.addView(sortButton, Ui.wrap());
        root.addView(bar);

        // all files access banner
        bannerBox = Ui.vbox(this);
        bannerBox.setPadding(Ui.dp(this, 16), Ui.dp(this, 14), Ui.dp(this, 16), Ui.dp(this, 14));
        bannerBox.setBackground(Ui.rounded(t.surface, Ui.dp(this, 16)));
        banner = Ui.text(this, "CellNative reads your games where they are on the phone, so it needs all files access.",
                14, t.fg);
        bannerBox.addView(banner);
        TextView allow = Ui.pill(this, "Allow all files access", true, v -> Actions.requestAccess(this));
        bannerBox.addView(allow, Ui.margins(Ui.wrap(), this, 0, 10, 0, 0));
        root.addView(bannerBox, Ui.margins(Ui.fill(), this, 16, 8, 16, 4));

        content = Ui.vbox(this);
        content.setPadding(Ui.dp(this, 12), 0, Ui.dp(this, 12), Ui.dp(this, 24));
        ScrollView scroll = new ScrollView(this);
        scroll.addView(content);
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);
    }

    private TextView icon(String glyph, View.OnClickListener l) {
        Ui.Theme t = Ui.theme(this);
        TextView b = Ui.bold(this, glyph, 22, t.fg);
        b.setGravity(Gravity.CENTER);
        b.setBackground(Ui.rounded(t.surface, Ui.dp(this, 21)));
        b.setOnClickListener(v -> { Ui.haptic(this); l.onClick(v); });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(Ui.dp(this, 42), Ui.dp(this, 42));
        lp.leftMargin = Ui.dp(this, 8);
        b.setLayoutParams(lp);
        return b;
    }

    private void toggleFind() {
        InputMethodManager im = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        if (find.getVisibility() == View.VISIBLE) {
            find.setText("");
            find.setVisibility(View.GONE);
            im.hideSoftInputFromWindow(find.getWindowToken(), 0);
        } else {
            find.setVisibility(View.VISIBLE);
            find.requestFocus();
            im.showSoftInput(find, 0);
        }
    }

    private int sort() { return Ui.prefs(this).getInt("sort", 0); }
    private int filter() { return Ui.prefs(this).getInt("filter", 0); }

    // ------------------------------------------------------------- contents
    private void refresh() {
        if (content == null) return;
        Ui.Theme t = Ui.theme(this);
        bannerBox.setVisibility(Actions.hasAccess() ? View.GONE : View.VISIBLE);
        sortButton.setText("⇅ " + SORTS[sort()]);

        List<Library.Game> all = Library.load(this);
        chips.removeAllViews();
        for (int i = 0; i < FILTERS.length; i++) {
            final int fi = i;
            int n = 0;
            for (Library.Game g : all) if (matches(g, i)) n++;
            TextView c = Ui.chip(this, FILTERS[i] + (all.isEmpty() ? "" : "  " + n), i == filter(), v -> {
                Ui.prefs(this).edit().putInt("filter", fi).apply();
                refresh();
            });
            chips.addView(c, Ui.margins(Ui.wrap(), this, 0, 0, 8, 0));
        }

        content.removeAllViews();
        if (all.isEmpty()) {
            empty(t);
            return;
        }
        List<Library.Game> shown = new ArrayList<>();
        for (Library.Game g : all)
            if (matches(g, filter()) && (query.isEmpty() || g.title.toLowerCase(Locale.ROOT).contains(query)
                    || g.id.toLowerCase(Locale.ROOT).contains(query))) shown.add(g);
        Collections.sort(shown, comparator());

        boolean plain = query.isEmpty() && filter() == 0;
        if (plain) {
            Library.Game last = null;
            for (Library.Game g : all) if (g.lastPlayed > 0 && (last == null || g.lastPlayed > last.lastPlayed)) last = g;
            if (last != null) {
                content.addView(Ui.section(this, "Continue"));
                content.addView(continueCard(last));
            }
            List<Library.Game> fresh = new ArrayList<>();
            long week = System.currentTimeMillis() - 7L * 24 * 3600 * 1000;
            for (Library.Game g : all) if (g.lastPlayed == 0 && g.added > week && g.needsSource()) fresh.add(g);
            if (!fresh.isEmpty()) {
                Collections.sort(fresh, (a, b) -> Long.compare(b.added, a.added));
                content.addView(Ui.section(this, "New"));
                grid(fresh);
            }
            content.addView(Ui.section(this, "All games"));
        }
        if (shown.isEmpty()) {
            TextView none = Ui.text(this, query.isEmpty() ? "Nothing here." : "No game matches “" + query + "”.", 15, t.dim);
            none.setPadding(Ui.dp(this, 8), Ui.dp(this, 24), 0, 0);
            content.addView(none);
            return;
        }
        grid(shown);
        TextView hint = Ui.text(this, "Tap a game to play · hold it for its settings", 12, t.dim);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(0, Ui.dp(this, 18), 0, 0);
        content.addView(hint, Ui.fill());
    }

    private boolean matches(Library.Game g, int f) {
        switch (f) {
            case 1: return Actions.canPlay(g);
            case 2: return !Actions.canPlay(g);
        }
        return true;
    }

    private Comparator<Library.Game> comparator() {
        switch (sort()) {
            case 1: return (a, b) -> a.title.compareToIgnoreCase(b.title);
            case 2: return (a, b) -> Long.compare(b.added, a.added);
            case 3: return (a, b) -> Long.compare(b.playSeconds, a.playSeconds);
        }
        return (a, b) -> a.lastPlayed != b.lastPlayed ? Long.compare(b.lastPlayed, a.lastPlayed)
                : a.title.compareToIgnoreCase(b.title);
    }

    private void empty(Ui.Theme t) {
        LinearLayout box = Ui.vbox(this);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        box.setPadding(Ui.dp(this, 24), Ui.dp(this, 48), Ui.dp(this, 24), 0);
        TextView big = Ui.bold(this, "No games yet", 20, t.fg);
        big.setGravity(Gravity.CENTER);
        box.addView(big);
        TextView how = Ui.text(this, "Convert a game with CellNative on your PC, then put the game (its folder or "
                + ".iso) and its .cnpack side by side in " + Actions.libraryFolder(this).getAbsolutePath()
                + ". They show up here by themselves. Send to phone on the PC does all of this for you.", 14, t.dim);
        how.setGravity(Gravity.CENTER);
        how.setPadding(0, Ui.dp(this, 10), 0, Ui.dp(this, 18));
        box.addView(how);
        box.addView(Ui.pill(this, "+ Add game", true, v -> Actions.addGame(this, this::refresh)), Ui.wrap());
        content.addView(box, Ui.fill());
    }

    // ------------------------------------------------------------- covers
    private Bitmap cover(Library.Game g) {
        File f = new File(Library.packDir(this, g.id), "icon.png");
        return f.isFile() ? BitmapFactory.decodeFile(f.getAbsolutePath()) : null;
    }

    private void grid(List<Library.Game> games) {
        float widthDp = getResources().getDisplayMetrics().widthPixels / getResources().getDisplayMetrics().density - 24;
        int cols = Math.max(2, (int) (widthDp / 170));
        LinearLayout row = null;
        for (int i = 0; i < games.size(); i++) {
            if (i % cols == 0) {
                row = Ui.hbox(this);
                row.setGravity(Gravity.TOP);
                content.addView(row, Ui.fill());
            }
            View c = coverCard(games.get(i));
            row.addView(c, Ui.margins(Ui.weight(1), this, 4, 4, 4, 10));
        }
        if (row != null) for (int k = games.size() % cols; k != 0 && k < cols; k++) row.addView(new View(this), Ui.weight(1));
    }

    private View coverCard(Library.Game g) {
        Ui.Theme t = Ui.theme(this);
        LinearLayout card = Ui.vbox(this);
        FrameLayout art = new FrameLayout(this);
        art.setBackground(Ui.rounded(t.surface2, Ui.dp(this, 12)));
        art.setClipToOutline(true);
        ImageView img = new ImageView(this) {
            @Override
            protected void onMeasure(int w, int h) {
                int width = MeasureSpec.getSize(w);
                setMeasuredDimension(width, width * 176 / 320);   // PS3 ICON0 shape
            }
        };
        img.setScaleType(ImageView.ScaleType.CENTER_CROP);
        Bitmap b = cover(g);
        if (b != null) img.setImageBitmap(b);
        art.addView(img);
        TextView badge = badge(g);
        if (badge != null) {
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.START);
            lp.setMargins(Ui.dp(this, 6), Ui.dp(this, 6), 0, 0);
            art.addView(badge, lp);
        }
        card.addView(art, Ui.fill());
        TextView title = Ui.bold(this, g.title, 13.5f, t.fg);
        title.setMaxLines(2);
        title.setPadding(Ui.dp(this, 2), Ui.dp(this, 6), 0, 0);
        card.addView(title);
        TextView sub = Ui.text(this, g.playSeconds > 0 ? Ui.playTime(g.playSeconds) : g.id, 11.5f, t.dim);
        sub.setPadding(Ui.dp(this, 2), 0, 0, 0);
        card.addView(sub);
        card.setOnClickListener(v -> { Ui.haptic(this); Actions.play(this, g); });
        card.setOnLongClickListener(v -> { Ui.haptic(this); openPage(g); return true; });
        return card;
    }

    private TextView badge(Library.Game g) {
        Ui.Theme t = Ui.theme(this);
        String text;
        int color;
        if (!g.needsSource()) { text = "Self-test"; color = t.accent; }
        else if (g.sourcePath.isEmpty()) { text = "Needs files"; color = t.warn; }
        else if (!g.sourcePresent()) { text = "Files missing"; color = t.bad; }
        else if (g.lastPlayed == 0) { text = "Ready"; color = t.ok; }
        else return null;
        TextView b = Ui.bold(this, text, 10.5f, Color.BLACK);
        b.setPadding(Ui.dp(this, 8), Ui.dp(this, 2), Ui.dp(this, 8), Ui.dp(this, 2));
        GradientDrawable d = Ui.rounded(color, Ui.dp(this, 10));
        b.setBackground(d);
        return b;
    }

    private View continueCard(Library.Game g) {
        Ui.Theme t = Ui.theme(this);
        LinearLayout card = Ui.hbox(this);
        card.setBackground(Ui.rounded(t.surface, Ui.dp(this, 16)));
        card.setPadding(Ui.dp(this, 10), Ui.dp(this, 10), Ui.dp(this, 14), Ui.dp(this, 10));
        ImageView img = new ImageView(this);
        img.setScaleType(ImageView.ScaleType.CENTER_CROP);
        img.setBackground(Ui.rounded(t.surface2, Ui.dp(this, 10)));
        img.setClipToOutline(true);
        Bitmap b = cover(g);
        if (b != null) img.setImageBitmap(b);
        card.addView(img, new LinearLayout.LayoutParams(Ui.dp(this, 160), Ui.dp(this, 88)));
        LinearLayout info = Ui.vbox(this);
        info.setPadding(Ui.dp(this, 14), 0, Ui.dp(this, 8), 0);
        TextView title = Ui.bold(this, g.title, 17, t.fg);
        title.setMaxLines(2);
        info.addView(title);
        info.addView(Ui.text(this, Ui.playTime(g.playSeconds) + " played", 12.5f, t.dim));
        card.addView(info, Ui.weight(1));
        card.addView(Ui.pill(this, "▶  Play", true, v -> Actions.play(this, g)), Ui.wrap());
        card.setOnLongClickListener(v -> { Ui.haptic(this); openPage(g); return true; });
        card.setOnClickListener(v -> openPage(g));
        card.setLayoutParams(Ui.margins(Ui.fill(), this, 4, 0, 4, 4));
        return card;
    }

    private void openPage(Library.Game g) {
        Intent i = new Intent(this, GamePageActivity.class);
        i.putExtra("id", g.id);
        startActivity(i);
    }
}
