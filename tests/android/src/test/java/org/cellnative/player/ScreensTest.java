package org.cellnative.player;

import android.content.Intent;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import java.io.File;
import java.io.FileOutputStream;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, manifest = Config.NONE)
public class ScreensTest {
    @Test public void libraryEmpty() {
        Robolectric.buildActivity(LibraryActivity.class).setup().pause().resume();
    }
    @Test public void libraryWithGames() throws Exception {
        android.content.Context c = RuntimeEnvironment.getApplication();
        Library.Game g = new Library.Game();
        g.id = "BLUS30849"; g.title = "SSX"; g.sourceKind = "iso"; g.sourcePath = "/nope.iso"; g.added = System.currentTimeMillis();
        Library.put(c, g);
        Library.Game t = new Library.Game();
        t.id = "CELLTEST1"; t.title = "CellNative Test"; t.lastPlayed = 5; t.playSeconds = 4000;
        Library.put(c, t);
        Robolectric.buildActivity(LibraryActivity.class).setup();
        Intent i = new Intent(); i.putExtra("id", "BLUS30849");
        for (int tab = 0; tab < 4; tab++) {
            org.robolectric.android.controller.ActivityController<GamePageActivity> a =
                Robolectric.buildActivity(GamePageActivity.class, new Intent(i)).setup();
        }
        Robolectric.buildActivity(SettingsActivity.class).setup();
    }
}
