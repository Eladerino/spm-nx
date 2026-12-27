package com.wiicompiled.spm;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Share logs: the last runs' logs in one zip, for the phone's share sheet. It answers for that one
 * file and nothing else, isn't exported, and a share lets the receiver read only what it was handed
 * (JSRF Encore's LogShareProvider, with a zip in place of its two logs).
 */
public final class LogShareProvider extends ContentProvider {
    private static final String NAME = "super-paper-mario-logs.zip";
    private static final int RUNS = 3;
    private static final long FILE_MOST = 8 << 20;  // the end of a log that ran away

    static Uri uri(Context context) {
        return new Uri.Builder().scheme("content").authority(context.getPackageName() + ".logs").appendPath(NAME).build();
    }

    /** Packs the logs and opens the share sheet: from Options, and from the start screen for a game that won't start. */
    static void share(Activity activity) {
        try {
            if (pack(activity) == null) {
                Toast.makeText(activity, "No logs yet", Toast.LENGTH_SHORT).show();
                return;
            }
            final Uri uri = uri(activity);
            final Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip")
                    .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(ClipData.newRawUri("logs", uri));
            activity.startActivity(Intent.createChooser(send, "Share logs"));
        } catch (IOException | ActivityNotFoundException e) {
            Toast.makeText(activity, "Could not share the logs: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private static File zip(Context context) { return new File(context.getCacheDir(), NAME); }

    /** Packs the newest runs' folders of Logs (Logs/<product>_<time>_pid<n>); null when there are none. */
    static File pack(Context context) throws IOException {
        final File logs = new File(AppFiles.dataDir(context), "Logs");
        final File[] runs = logs.listFiles(File::isDirectory);
        if (runs == null || runs.length == 0) return null;
        Arrays.sort(runs, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        final File out = zip(context);
        int packed = 0;
        try (ZipOutputStream zip = new ZipOutputStream(new FileOutputStream(out))) {
            for (int r = 0; r < Math.min(RUNS, runs.length); ++r) {
                final File[] files = runs[r].listFiles(File::isFile);
                if (files == null) continue;
                for (File file : files) {
                    if (!isLog(file.getName())) continue;
                    zip.putNextEntry(new ZipEntry(runs[r].getName() + "/" + file.getName()));
                    try (InputStream in = new FileInputStream(file)) {
                        long over = file.length() - FILE_MOST;
                        while (over > 0) {
                            final long skipped = in.skip(over);
                            if (skipped <= 0) break;
                            over -= skipped;
                        }
                        AppFiles.copy(in, zip);
                    }
                    zip.closeEntry();
                    ++packed;
                }
            }
        }
        return packed > 0 ? out : null;
    }

    /** Text only: nothing of the game's, and no dump of its memory, goes along. */
    private static boolean isLog(String name) {
        final String n = name.toLowerCase(java.util.Locale.ROOT);
        return n.endsWith(".log") || n.endsWith(".txt") || n.endsWith(".csv") || n.endsWith(".json");
    }

    @Override public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        final Context context = getContext();
        if (context == null || !"r".equals(mode) || !NAME.equals(uri.getLastPathSegment())) {
            throw new FileNotFoundException(String.valueOf(uri));
        }
        return ParcelFileDescriptor.open(zip(context), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    /** The name and size, which share targets ask for. */
    @Override
    public Cursor query(Uri uri, String[] columns, String where, String[] args, String order) {
        final MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        if (getContext() != null) c.addRow(new Object[] {NAME, zip(getContext()).length()});
        return c;
    }

    @Override public String getType(Uri uri) { return "application/zip"; }
    @Override public Uri insert(Uri uri, ContentValues values) { return null; }
    @Override public int delete(Uri uri, String where, String[] args) { return 0; }
    @Override public int update(Uri uri, ContentValues values, String where, String[] args) { return 0; }
}
