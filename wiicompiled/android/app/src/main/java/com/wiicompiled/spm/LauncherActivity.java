package com.wiicompiled.spm;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ContentResolver;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Start screen: play, or import the player's own game the way Dolphin extracts it (the folder, or
 * a zip of it). StartPage is what it looks like; this does what its buttons say.
 */
public final class LauncherActivity extends Activity implements StartPage.Actions {
    private static final int REQUEST_IMPORT = 1;
    private static final int REQUEST_ZIP = 2;
    /** Set by the game when it wants a fresh start: open it again once its old process is gone. */
    static final String EXTRA_RESTART_GAME = "restartGame";
    /** Set by the game's Quit game: show this screen even with Skip this page on. */
    static final String EXTRA_SHOW_START_MENU = "showStartMenu";

    static final String PROJECT_URL = "https://github.com/Eladerino/spm-nx";

    private AppSettings settings;
    private StartPage page;
    private boolean restarting;
    private final Handler main = new Handler(Looper.getMainLooper());

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        settings = new AppSettings(this);
        // Skip this page: straight into the game, unless the game sent the player here or is
        // restarting itself.
        final Intent launch = getIntent();
        final boolean asked = launch != null && (launch.getBooleanExtra(EXTRA_SHOW_START_MENU, false)
                || launch.getBooleanExtra(EXTRA_RESTART_GAME, false));
        if (savedInstanceState == null && !asked && settings.skipStartMenu() && AppFiles.gameReady(this)) {
            startActivity(new Intent(this, GameActivity.class));
            overridePendingTransition(0, 0);
            finish();
            return;
        }
        page = new StartPage(this, this, versionText());
        setContentView(page.view);
        restartGameIfAsked(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        restartGameIfAsked(intent);
    }

    /** The game asked to be started again (a new mod, a setting that needs it). */
    private void restartGameIfAsked(Intent intent) {
        if (intent == null || !intent.getBooleanExtra(EXTRA_RESTART_GAME, false)) {
            return;
        }
        intent.removeExtra(EXTRA_RESTART_GAME);
        restarting = true;  // (the page is drawn once more on its way up: refresh keeps this on it)
        page.say("Starting the game again...");
        main.postDelayed(() -> {
            restarting = false;
            play();
        }, 700);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    private void refresh() {
        final boolean present = AppFiles.hasGameData(this);
        page.show(present, present ? AppFiles.gameProblem(AppFiles.gameDir(this)) : null, settings.skipStartMenu());
        if (restarting) page.say("Starting the game again...");
    }

    @Override public void play() { startActivity(new Intent(this, GameActivity.class)); }
    @Override public void importFolder() { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQUEST_IMPORT); }
    @Override public void importZip() { pickZip(); }
    @Override public void settings() { SettingsMenu.show(this); }

    @Override
    public void toggleSkip() {
        settings.setSkipStartMenu(!settings.skipStartMenu());
        refresh();
    }

    @Override
    public void help() {
        final LinearLayout column = dialogColumn();
        section(column, "Playing", "Your left thumb moves Mario from wherever it lands. 2 jumps, 1 uses your Pixl and A "
                + "flips between 2D and 3D. SHAKE, or a shake of the phone, is the Wii Remote's shake. Drag anywhere clear "
                + "of the buttons to point with Tippi. A controller works too.");
        section(column, "Making it yours", "In the game, the menu button or Back opens Options. Under Controls you can move "
                + "and resize every button, pick their look and opacity, and set the stick, the shake and the vibration.");
        section(column, "Which disc", "Super Paper Mario for the USA, revision 0. In Dolphin, right-click the game and choose "
                + "Properties, then Info: the game ID is R8PE01 and the revision is 0. The folder you want is the one that Extract "
                + "Entire Disc makes, with files and sys inside (or a DATA folder that holds them).");
        section(column, "If the game won't start", "Share the logs: they are the last runs' logs in one zip, with no save or "
                + "game file in it.");
        column.addView(link("Share the logs", v -> LogShareProvider.share(this)));
        column.addView(link("Project page on GitHub", v -> openWeb(PROJECT_URL)));
        showColumn("Help", column);
    }

    /** Who made this. The game itself no longer opens on a credit, so this is where the app names them. */
    @Override
    public void credits() {
        final LinearLayout column = dialogColumn();
        section(column, "JosiahG", "New Super Paper Bros., the PC version this one comes from, and the Options menu.");
        section(column, "Elad", "The Switch and Android ports.");
        section(column, "patchzyy and contributors", "WiiCompiled, which turns the Wii game into code a phone can run.");
        section(column, "Luke Street and contributors", "Aurora, which draws it.");
        section(column, "Dan (dguillot-gh)", "The design of the touch controls and their editor, from Phantom Tracks.");
        section(column, "Kenney", "The controller button icons.");
        section(column, "The game", "Super Paper Mario and its characters belong to Nintendo. This is a fan project with no tie "
                + "to Nintendo, and it plays only from your own disc.");
        section(column, "Licence", "Free software under the GNU General Public License, version 3, with no warranty. The source, "
                + "the licence and the full list of components are on the project page.");
        column.addView(link("Project page on GitHub", v -> openWeb(PROJECT_URL)));
        showColumn("Credits", column);
    }

    private LinearLayout dialogColumn() {
        final LinearLayout column = page.column();
        column.setPadding(dp(24), dp(16), dp(24), dp(8));
        return column;
    }

    private void showColumn(String title, LinearLayout column) {
        final ScrollView scroll = new ScrollView(this);
        scroll.addView(column);
        new AlertDialog.Builder(this).setTitle(title).setView(scroll).setPositiveButton("Done", null).show();
    }

    private void section(LinearLayout column, String title, String body) {
        column.addView(page.text(title, 18, Paper.INK, true));
        final TextView text = page.text(body, 15, Paper.INK, false);
        text.setPadding(0, dp(4), 0, dp(16));
        column.addView(text);
    }

    private void openWeb(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            new AlertDialog.Builder(this).setMessage(url).setPositiveButton("OK", null).show();
        }
    }

    private String versionText() {
        try {
            final PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info.versionName + " · Build " + info.getLongVersionCode();
        } catch (PackageManager.NameNotFoundException e) {
            return "";
        }
    }

    private void pickZip() {
        final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES,
                new String[] {"application/zip", "application/x-zip-compressed", "application/x-zip"});
        startActivityForResult(intent, REQUEST_ZIP);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        final Uri uri = data.getData();
        if (requestCode == REQUEST_IMPORT) {
            runImport(progress -> copyGame(uri, progress));
        } else if (requestCode == REQUEST_ZIP) {
            runImport(progress -> copyZip(uri, progress));
        }
    }

    // --- import --------------------------------------------------------------------------------

    private interface Progress { void update(int done, int total, String text); }

    private interface ImportJob { String run(Progress progress) throws IOException; }

    private static final class Entry {
        final String id, name;
        final boolean directory;
        Entry(String id, String name, boolean directory) { this.id = id; this.name = name; this.directory = directory; }
    }

    private void runImport(ImportJob job) {
        final ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        final TextView label = page.text("Looking at the game files…", 15, Paper.INK, false);
        final LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(16), dp(24), dp(8));
        box.addView(bar);
        box.addView(label);
        final AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle("Bringing the game in").setView(box).setCancelable(false).show();

        new Thread(() -> {
            String result;
            try {
                result = job.run((done, total, text) -> main.post(() -> {
                    bar.setIndeterminate(total <= 0);
                    if (total > 0) {
                        bar.setMax(total);
                        bar.setProgress(done);
                    }
                    label.setText(text);
                }));
            } catch (Exception e) {
                AppFiles.deleteRecursively(stagingDir());
                result = "Import failed: " + e.getMessage() + "\n\nNothing was changed.";
            }
            final String message = result;
            main.post(() -> {
                dialog.dismiss();
                refresh();
                new AlertDialog.Builder(this).setMessage(message).setPositiveButton("OK", null).show();
            });
        }, "game-import").start();
    }

    private File stagingDir() { return new File(AppFiles.dataDir(this), "game.importing"); }

    /** The checked game at `root` (inside the staging folder) becomes the game; saves stay. */
    private String install(File root, int fileCount) throws IOException {
        final File staging = stagingDir();
        final String problem = AppFiles.gameProblem(root);
        if (problem != null) {
            AppFiles.deleteRecursively(staging);
            return problem + "\n\nNothing was changed.";
        }
        final File game = AppFiles.gameDir(this);
        AppFiles.deleteRecursively(game);
        if (!root.renameTo(game)) throw new IOException("cannot move the imported data into place");
        AppFiles.deleteRecursively(staging);
        return "Your game is in: " + fileCount + " files, checked. Tap Play to start.";
    }

    /** A folder from the document picker: copied into the staging folder, checked, then swapped in. */
    private String copyGame(Uri tree, Progress progress) throws IOException {
        final ContentResolver resolver = getContentResolver();
        String rootId = DocumentsContract.getTreeDocumentId(tree);
        if (!looksLikeGame(resolver, tree, rootId)) {
            String nested = null;
            for (Entry e : list(resolver, tree, rootId)) {
                if (e.directory && e.name.equalsIgnoreCase("DATA") && looksLikeGame(resolver, tree, e.id)) nested = e.id;
            }
            if (nested == null) {
                return "That folder is not an extracted game: it needs files/ and sys/ (or a DATA folder holding "
                        + "them), as Dolphin's Extract Entire Disc makes.";
            }
            rootId = nested;
        }
        // Which game and revision, before copying anything.
        final String problem = treeProblem(resolver, tree, rootId);
        if (problem != null) {
            return problem + "\n\nNothing was changed.";
        }
        final List<String[]> files = new ArrayList<>();  // {documentId, relative path}
        collect(resolver, tree, rootId, "", files);

        final File staging = stagingDir();
        AppFiles.deleteRecursively(staging);
        for (int i = 0; i < files.size(); ++i) {
            final File target = new File(staging, files.get(i)[1]);
            final File parent = target.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("cannot create " + parent);
            final Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, files.get(i)[0]);
            try (InputStream in = resolver.openInputStream(document); OutputStream out = new FileOutputStream(target)) {
                if (in == null) throw new IOException("cannot read " + files.get(i)[1]);
                AppFiles.copy(in, out);
            }
            progress.update(i + 1, files.size(), (i + 1) + " of " + files.size() + " files");
        }
        return install(staging, files.size());
    }

    /** sys/boot.bin of the picked folder names the game and its revision. */
    private String treeProblem(ContentResolver resolver, Uri tree, String rootId) throws IOException {
        String sysId = null;
        for (Entry e : list(resolver, tree, rootId)) {
            if (e.directory && e.name.equals("sys")) sysId = e.id;
        }
        String bootId = null;
        if (sysId != null) {
            for (Entry e : list(resolver, tree, sysId)) {
                if (!e.directory && e.name.equals("boot.bin")) bootId = e.id;
            }
        }
        if (bootId == null) {
            return "That folder has no sys/boot.bin, so the game can't be identified.";
        }
        final byte[] header = new byte[8];
        try (InputStream in = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, bootId))) {
            if (in == null || AppFiles.readFully(in, header) < header.length) {
                return "That folder's sys/boot.bin is too short, so the game can't be identified.";
            }
        }
        return AppFiles.headerProblem(header);
    }

    /** A zip of the folder Dolphin extracted: unpacked into the staging folder, checked, swapped in. */
    private String copyZip(Uri zip, Progress progress) throws IOException {
        final long size = documentSize(zip);
        final File staging = stagingDir();
        AppFiles.deleteRecursively(staging);
        if (!staging.mkdirs()) throw new IOException("cannot create " + staging);
        final String stagingPath = staging.getCanonicalPath() + File.separator;
        int count = 0;
        try (InputStream raw = getContentResolver().openInputStream(zip)) {
            if (raw == null) throw new IOException("cannot read the zip");
            final CountingInputStream counted = new CountingInputStream(new BufferedInputStream(raw, 1 << 16));
            try (ZipInputStream in = new ZipInputStream(counted)) {
                ZipEntry entry;
                while ((entry = in.getNextEntry()) != null) {
                    // Windows PowerShell's zips separate (and end folder entries) with backslashes.
                    final String name = entry.getName().replace('\\', '/');
                    final File target = new File(staging, name);
                    if (!target.getCanonicalPath().startsWith(stagingPath)) {
                        throw new IOException("the zip holds a path outside its folder: " + name);
                    }
                    if (entry.isDirectory() || name.endsWith("/")) {
                        if (!target.isDirectory() && !target.mkdirs()) throw new IOException("cannot create " + target);
                        continue;
                    }
                    final File parent = target.getParentFile();
                    if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("cannot create " + parent);
                    try (OutputStream out = new FileOutputStream(target)) {
                        AppFiles.copy(in, out);
                    }
                    ++count;
                    if (size > 0) {
                        final int permille = (int) Math.min(1000, counted.count * 1000 / size);
                        progress.update(permille, 1000, String.format(Locale.ROOT, "%d of %d MB",
                                counted.count >> 20, size >> 20));
                    } else {
                        progress.update(0, 0, count + " files");
                    }
                }
            }
        }
        final File root = findGameRoot(staging, 3);
        if (root == null) {
            AppFiles.deleteRecursively(staging);
            return "That zip doesn't hold an extracted game: zip the folder Dolphin's Extract Entire Disc made "
                    + "(the one with files and sys in it).\n\nNothing was changed.";
        }
        return install(root, count);
    }

    /** The extracted game inside an unpacked zip: its top, DATA, or a folder holding either. */
    private static File findGameRoot(File dir, int depth) {
        if (AppFiles.isGameRoot(dir)) return dir;
        if (depth == 0) return null;
        final File[] children = dir.listFiles(File::isDirectory);
        if (children == null) return null;
        for (File child : children) {
            if (child.getName().equals("__MACOSX")) continue;
            final File found = findGameRoot(child, depth - 1);
            if (found != null) return found;
        }
        return null;
    }

    private long documentSize(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getLong(0);
        } catch (RuntimeException ignored) {
            // no size: progress counts files instead
        }
        return -1;
    }

    private static final class CountingInputStream extends FilterInputStream {
        long count;
        CountingInputStream(InputStream in) { super(in); }
        @Override public int read() throws IOException {
            final int b = super.read();
            if (b >= 0) ++count;
            return b;
        }
        @Override public int read(byte[] buffer, int offset, int length) throws IOException {
            final int read = super.read(buffer, offset, length);
            if (read > 0) count += read;
            return read;
        }
        @Override public long skip(long n) throws IOException {
            final long skipped = super.skip(n);
            count += skipped;
            return skipped;
        }
    }

    private boolean looksLikeGame(ContentResolver resolver, Uri tree, String id) {
        boolean sys = false, filesDir = false;
        for (Entry e : list(resolver, tree, id)) {
            if (e.directory && e.name.equals("sys")) sys = true;
            if (e.directory && e.name.equals("files")) filesDir = true;
        }
        return sys && filesDir;
    }

    private void collect(ContentResolver resolver, Uri tree, String id, String prefix, List<String[]> out) {
        for (Entry e : list(resolver, tree, id)) {
            final String path = prefix.isEmpty() ? e.name : prefix + "/" + e.name;
            if (e.directory) collect(resolver, tree, e.id, path, out);
            else out.add(new String[] {e.id, path});
        }
    }

    private List<Entry> list(ContentResolver resolver, Uri tree, String id) {
        final List<Entry> entries = new ArrayList<>();
        final Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
        final String[] columns = {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
        };
        try (Cursor c = resolver.query(children, columns, null, null, null)) {
            while (c != null && c.moveToNext()) {
                entries.add(new Entry(c.getString(0), c.getString(1),
                        DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2))));
            }
        }
        return entries;
    }

    // --- views ---------------------------------------------------------------------------------

    private TextView link(String label, View.OnClickListener onClick) {
        final TextView view = page.text(label, 17, Paper.BLUE, true);
        view.setPadding(0, dp(8), 0, dp(12));
        view.setOnClickListener(onClick);
        return view;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }
}
