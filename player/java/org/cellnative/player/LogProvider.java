package org.cellnative.player;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;

/**
 * Hands a game's whole log to the app the user shares it with (read-only):
 * content://org.cellnative.app.logs/<GAME ID>. Only the log files, nothing else.
 */
public class LogProvider extends ContentProvider {
    static Uri uri(String id) {
        return Uri.parse("content://org.cellnative.app.logs/" + Uri.encode(id));
    }

    private File file(Uri u) throws FileNotFoundException {
        String id = u.getLastPathSegment();
        if (id == null || !id.matches("[A-Za-z0-9_.-]+")) throw new FileNotFoundException(String.valueOf(u));
        File f = Library.logFile(getContext(), id);
        if (!f.isFile()) throw new FileNotFoundException(f.getPath());
        return f;
    }

    @Override public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        return ParcelFileDescriptor.open(file(u), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri u, String[] projection, String sel, String[] args, String sort) {
        MatrixCursor c = new MatrixCursor(new String[] { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE });
        try {
            File f = file(u);
            c.addRow(new Object[] { "CellNative " + u.getLastPathSegment() + " log.txt", f.length() });
        } catch (FileNotFoundException ignored) {
        }
        return c;
    }

    @Override public String getType(Uri u) { return "text/plain"; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String s, String[] a) { return 0; }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { return 0; }
}
