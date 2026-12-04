package org.cellnative.player;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, manifest = Config.NONE)
public class TraceTest {
    @Test public void dropsTraces() throws Exception {
        android.content.Context c = RuntimeEnvironment.getApplication();
        Library.Game g = new Library.Game();
        g.id = "BLUS30849"; g.title = "SSX"; g.sourceKind = "iso"; g.sourcePath = "/x.iso"; g.added = 1;
        g.settings.put(Settings.EXTRA, "SPU_DMATRACE=all\nPS3_VERBOSE=1\nSPU_CHHIST=5\n");
        Library.put(c, g);
        Library.dropOneOffTraces(c);
        assertEquals("PS3_VERBOSE=1\n", Library.find(c, "BLUS30849").settings.optString(Settings.EXTRA));
        assertEquals("landscape", Settings.get(c, g, Settings.ORIENT));
    }
}
