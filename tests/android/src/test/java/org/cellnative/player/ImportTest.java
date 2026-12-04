package org.cellnative.player;

import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import java.io.File;
import java.io.FileOutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;
import static org.junit.Assert.assertTrue;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, manifest = Config.NONE)
public class ImportTest {
    static File pack(File dir, String built) throws Exception {
        File f = new File(dir, "SSX [BLUS30849].cnpack");
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(f))) {
            z.putNextEntry(new ZipEntry("pack.json"));
            z.write(("{\"format\":1,\"title\":\"SSX\",\"title_id\":\"BLUS30849\",\"source_kind\":\"iso\","
                    + "\"source_name\":\"SSX.iso\",\"elf_sha256\":\"ab\",\"built\":\"" + built + "\"}").getBytes());
            z.putNextEntry(new ZipEntry("libgame.so")); z.write(new byte[3_000_000]);
            z.putNextEntry(new ZipEntry("EBOOT.elf")); z.write(new byte[3_000_000]);
        }
        return f;
    }

    @Test public void twoImportsAtOnceLeaveACompleteGame() throws Exception {
        android.content.Context c = RuntimeEnvironment.getApplication();
        File dir = new File(c.getCacheDir(), "lib"); dir.mkdirs();
        for (int round = 0; round < 5; round++) {
            File p = pack(dir, "2026-12-03 15:0" + round);
            Thread[] ts = new Thread[3];
            for (int i = 0; i < ts.length; i++) {
                ts[i] = new Thread(() -> { try { Library.importPack(c, p); } catch (Exception e) { throw new RuntimeException(e); } });
                ts[i].start();
            }
            for (Thread t : ts) t.join();
            assertTrue("round " + round, Library.installed(c, "BLUS30849"));
        }
        System.out.println("IMPORT OK");
    }
}
