package org.cellnative.player;

import android.app.Activity;
import android.content.Intent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.shadows.ShadowLooper;
import java.util.ArrayList;
import java.util.List;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, manifest = Config.NONE)
public class ClickTest {
    static void collect(View v, List<TextView> out) {
        if (v instanceof TextView) out.add((TextView) v);
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) collect(((ViewGroup) v).getChildAt(i), out);
    }
    static View find(Activity a, String text) {
        List<TextView> all = new ArrayList<>();
        collect(a.getWindow().getDecorView(), all);
        for (TextView t : all) if (t.getText().toString().startsWith(text)) {
            View v = t;
            while (v != null && !v.hasOnClickListeners()) v = v.getParent() instanceof View ? (View) v.getParent() : null;
            return v;
        }
        throw new AssertionError("no view " + text);
    }
    static void click(Activity a, String text) { find(a, text).performClick(); ShadowLooper.idleMainLooper(); }

    @Test public void everything() throws Exception {
        android.content.Context c = RuntimeEnvironment.getApplication();
        Library.Game g = new Library.Game();
        g.id = "BLUS30849"; g.title = "SSX"; g.sourceKind = "iso"; g.sourcePath = "/nope.iso"; g.added = System.currentTimeMillis();
        Library.put(c, g);
        Library.Game t = new Library.Game();
        t.id = "CELLTEST1"; t.title = "CellNative Test"; t.lastPlayed = 5; t.playSeconds = 4000;
        Library.put(c, t);

        Activity lib = Robolectric.buildActivity(LibraryActivity.class).setup().get();
        click(lib, "Ready"); click(lib, "Needs files"); click(lib, "All");
        click(lib, "⇅");   // sort dialog
        click(lib, "⌕");
        find(lib, "SSX").performLongClick();

        Intent i = new Intent(); i.putExtra("id", "BLUS30849");
        Activity page = Robolectric.buildActivity(GamePageActivity.class, i).setup().get();
        click(page, "Frame rate cap"); click(page, "Screen refresh rate"); click(page, "Frame generation");
        click(page, "Game"); click(page, "Game language"); click(page, "Sound");
        click(page, "Saves");
        click(page, "Storage"); click(page, "Extra settings"); click(page, "Reset to defaults"); click(page, "Show log");
        click(page, "Performance");

        Activity set = Robolectric.buildActivity(SettingsActivity.class).setup().get();
        click(set, "Readiness check");
        click(set, "Frame rate cap"); click(set, "Screen refresh rate"); click(set, "Haptics"); click(set, "Frame generation"); click(set, "Theme");
        System.out.println("ALL SCREENS OK");
    }
}
