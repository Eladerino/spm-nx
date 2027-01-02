package com.wiicompiled.spm;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Where the game's files live on the phone.
 *
 * <ul>
 * <li>Runtime files (DSP ROM, pipeline cache, Wii bootstrap NAND, CA bundle) travel in the APK's
 * assets/runtime and are unpacked to internal storage once per install or update; the native side
 * finds them through WIICOMPILED_RUNTIME_DIR.</li>
 * <li>User data (Config.toml, NAND with the saves, caches, logs) and the player's game data
 * (game/files, game/sys) live in the app's external files directory,
 * Android/data/com.wiicompiled.spm/files, which a PC can reach over USB; WIICOMPILED_DATA_DIR.</li>
 * </ul>
 */
final class AppFiles {
    private AppFiles() {}

    static File dataDir(Context context) {
        final File external = context.getExternalFilesDir(null);
        final File dir = external != null ? external : new File(context.getFilesDir(), "data");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        return dir;
    }

    static File gameDir(Context context) { return new File(dataDir(context), "game"); }

    static File runtimeDir(Context context) { return new File(context.getFilesDir(), "runtime"); }

    /** An extracted disc: sys/main.dol and the files/ tree. */
    static boolean isGameRoot(File dir) {
        return new File(dir, "sys/main.dol").isFile() && new File(dir, "files").isDirectory();
    }

    static boolean hasGameData(Context context) { return isGameRoot(gameDir(context)); }

    /** Imported, and the one game and revision this port runs. */
    static boolean gameReady(Context context) {
        return hasGameData(context) && gameProblem(gameDir(context)) == null;
    }

    /** Why the extracted game at `root` can't be played, or null when it can. */
    static String gameProblem(File root) {
        if (!isGameRoot(root)) {
            return "That isn't an extracted game: it needs the files and sys folders Dolphin's "
                    + "Extract Entire Disc makes.";
        }
        final byte[] header = new byte[8];
        try (InputStream in = new FileInputStream(new File(root, "sys/boot.bin"))) {
            if (readFully(in, header) < header.length) {
                return "Its sys/boot.bin is too short, so the game can't be identified.";
            }
        } catch (IOException e) {
            return "It has no sys/boot.bin, so the game can't be identified.";
        }
        return headerProblem(header);
    }

    /**
     * The first 8 bytes of sys/boot.bin name the game (6 characters) and its revision (byte 7).
     * This build runs Super Paper Mario for the USA, revision 0 (the code the translation was made from).
     */
    static String headerProblem(byte[] header) {
        final String id = new String(header, 0, 6, StandardCharsets.US_ASCII);
        final int revision = header[7] & 0xFF;
        if (!id.equals("R8PE01")) {
            return "That is " + id.trim() + ", not Super Paper Mario for the USA (R8PE01).";
        }
        if (revision != 0) {
            return "That is Super Paper Mario revision " + revision + ". This build runs only revision 0.";
        }
        return null;
    }

    static int readFully(InputStream in, byte[] buffer) throws IOException {
        int total = 0;
        while (total < buffer.length) {
            final int read = in.read(buffer, total, buffer.length - total);
            if (read <= 0) {
                break;
            }
            total += read;
        }
        return total;
    }

    /** Unpacks assets/runtime when this APK has not done it yet. */
    static void prepareRuntime(Context context) throws IOException {
        final File dir = runtimeDir(context);
        final File stampFile = new File(dir, ".apk-stamp");
        final String stamp = apkStamp(context);
        if (stamp.equals(readText(stampFile))) {
            return;
        }
        deleteRecursively(dir);
        if (!dir.mkdirs() && !dir.isDirectory()) {
            throw new IOException("cannot create " + dir);
        }
        copyAssetTree(context.getAssets(), "runtime", dir);
        // The controller prompts are looked for beside the player's own textures (UserData on the PC).
        final File icons = new File(dir, "button_icons"), place = new File(dataDir(context), "button_icons");
        if (icons.isDirectory()) {
            deleteRecursively(place);
            copyAssetTree(context.getAssets(), "runtime/button_icons", place);
            deleteRecursively(icons);
        }
        writeText(stampFile, stamp);
    }

    static File configFile(Context context) { return new File(dataDir(context), "Config.toml"); }

    /**
     * Before every start: where the game's files are, and the few choices that suit a phone, for a
     * player who has made none. Everything else in Config.toml is the player's and stays.
     */
    static void prepareConfig(Context context) throws IOException {
        final ConfigToml config = new ConfigToml(configFile(context));
        config.set("paths", "dvd_root", "'" + gameDir(context).getAbsolutePath() + "'");
        config.ensure("video", "aspect_mode", String.valueOf(AppSettings.ASPECT_FILL));
        config.ensure("video", "resolution_multiplier", "1.50");
        config.ensure("audio", "mix_worker", "true");
        config.set("network", "enabled", "false");
        config.set("discord", "enabled", "false");
        config.save();
    }

    /** The Developer page's Clear shader cache leaves this for the next start: the caches can't go while in use. */
    static void clearShaderCacheIfAsked(Context context) {
        final File asked = new File(dataDir(context), "shader_cache.clear");
        if (!asked.exists()) return;
        final File cache = new File(dataDir(context), "Cache");
        for (String db : new String[] {"pipeline_cache.db", "dawn_cache.db"}) {
            for (String part : new String[] {"", "-wal", "-shm", "-journal"}) {
                final File file = new File(cache, db + part);
                if (file.exists() && !file.delete()) android.util.Log.w("SPM", "could not delete " + file.getName());
            }
        }
        if (!asked.delete()) android.util.Log.w("SPM", "could not delete " + asked.getName());
    }

    /**
     * A picked document copied into `folder` of the game's data (mods, cheats) under its own name.
     * Null when it arrived, else why not.
     */
    static String addFile(Context context, android.net.Uri document, String folder, String ending) {
        String name = null;
        try (android.database.Cursor c = context.getContentResolver().query(document,
                new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        } catch (RuntimeException e) {
            android.util.Log.w("SPM", "no name for the picked file", e);
        }
        name = name == null ? "" : name.replaceAll("[/\\\\:*?\"<>|\\p{Cntrl}]", "_");
        if (!name.toLowerCase(java.util.Locale.ROOT).endsWith(ending) || name.length() == ending.length()) {
            return "That isn't a " + ending + " file.";
        }
        final File dir = new File(dataDir(context), folder);
        final File part = new File(dir, name + ".part");
        try {
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + folder);
            try (InputStream in = context.getContentResolver().openInputStream(document);
                 OutputStream out = new FileOutputStream(part)) {
                if (in == null) throw new IOException("it can't be opened");
                copy(in, out);
            }
            if (!part.renameTo(new File(dir, name))) throw new IOException("it can't be put in " + folder);
            return null;
        } catch (IOException | RuntimeException e) {
            //noinspection ResultOfMethodCallIgnored
            part.delete();
            return "Could not add " + name + ": " + e.getMessage();
        }
    }

    private static String apkStamp(Context context) {
        try {
            final PackageInfo info = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
            return info.getLongVersionCode() + ":" + info.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            return "unknown";
        }
    }

    /** Copies an asset directory recursively. AssetManager.list() is empty for a file. */
    private static void copyAssetTree(AssetManager assets, String path, File target) throws IOException {
        final String[] children = assets.list(path);
        if (children == null || children.length == 0) {
            try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(target)) {
                copy(in, out);
            }
            return;
        }
        if (!target.mkdirs() && !target.isDirectory()) {
            throw new IOException("cannot create " + target);
        }
        for (String child : children) {
            copyAssetTree(assets, path + "/" + child, new File(target, child));
        }
    }

    static void copy(InputStream in, OutputStream out) throws IOException {
        final byte[] buffer = new byte[1 << 16];
        int read;
        while ((read = in.read(buffer)) > 0) {
            out.write(buffer, 0, read);
        }
    }

    static void deleteRecursively(File file) {
        final File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteRecursively(child);
            }
        }
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }

    private static String readText(File file) {
        if (!file.isFile()) {
            return "";
        }
        try (InputStream in = new FileInputStream(file)) {
            final byte[] bytes = new byte[(int) Math.min(file.length(), 4096)];
            final int read = in.read(bytes);
            return read > 0 ? new String(bytes, 0, read, StandardCharsets.UTF_8) : "";
        } catch (IOException e) {
            return "";
        }
    }

    private static void writeText(File file, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }
}
