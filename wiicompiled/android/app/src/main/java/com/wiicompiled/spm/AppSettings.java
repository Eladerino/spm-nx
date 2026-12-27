package com.wiicompiled.spm;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.util.Locale;

/**
 * The start screen's side of the settings. They live in Config.toml with the rest of the game's
 * (ConfigToml), so the start screen and the game's Options menu always show the same thing; only
 * Skip Start Menu, which the game knows nothing of, is the app's own.
 */
final class AppSettings {
    static final int ASPECT_4_3 = 0;
    static final int ASPECT_16_9 = 1;
    static final int ASPECT_FILL = 2;

    /** GPU driver workarounds: picked from the phone's GPU, or forced (AuroraGpuCompat). */
    static final int GPU_COMPAT_AUTO = 0;
    static final int GPU_COMPAT_ON = 1;
    static final int GPU_COMPAT_OFF = 2;

    /** Render scales the game takes; 1x renders 480 lines, whatever the aspect; 0 the screen's own. */
    static final float[] RESOLUTION_SCALES = {0f, 0.5f, 0.75f, 1f, 1.5f, 2f, 2.25f, 3f, 4f};
    static final float RESOLUTION_DEFAULT = 1.5f;

    private final SharedPreferences prefs;
    private final File file;

    AppSettings(Context context) {
        prefs = context.getSharedPreferences("settings", Context.MODE_PRIVATE);
        file = AppFiles.configFile(context);
    }

    private interface Reader<T> { T read(ConfigToml config); }

    private <T> T read(Reader<T> reader, T otherwise) {
        try {
            return reader.read(new ConfigToml(file));
        } catch (IOException e) {
            Log.w("SPM", "could not read Config.toml", e);
            return otherwise;
        }
    }

    private void write(String table, String key, String value) {
        try {
            final ConfigToml config = new ConfigToml(file);
            config.set(table, key, value);
            config.save();
        } catch (IOException e) {
            Log.w("SPM", "could not save Config.toml", e);
        }
    }

    int aspectMode() { return read(c -> c.getInt("video", "aspect_mode", ASPECT_FILL), ASPECT_FILL); }
    void setAspectMode(int mode) { write("video", "aspect_mode", String.valueOf(mode)); }

    float resolutionScale() {
        return read(c -> c.getFloat("video", "resolution_multiplier", RESOLUTION_DEFAULT), RESOLUTION_DEFAULT);
    }
    void setResolutionScale(float scale) {
        write("video", "resolution_multiplier", String.format(Locale.ROOT, "%.2f", scale));
    }

    int gpuCompat() { return read(c -> c.getInt("video", "gpu_compat", GPU_COMPAT_AUTO), GPU_COMPAT_AUTO); }
    void setGpuCompat(int mode) { write("video", "gpu_compat", String.valueOf(mode)); }

    boolean showFps() { return read(c -> c.getBoolean("video", "show_fps", false), false); }
    void setShowFps(boolean show) { write("video", "show_fps", String.valueOf(show)); }

    /** One of the on-screen controls' settings (TouchSettings). */
    int touch(int id) {
        final int at = read(c -> c.getInt("touch", TouchSettings.KEY[id], TouchSettings.DEFAULT[id]), TouchSettings.DEFAULT[id]);
        return Math.max(0, Math.min(TouchSettings.STEPS[id] - 1, at));
    }
    void stepTouch(int id) {
        write("touch", TouchSettings.KEY[id], String.valueOf((touch(id) + 1) % TouchSettings.STEPS[id]));
    }

    /** Open the game straight away when the app starts; the game's Quit game leads back here. */
    boolean skipStartMenu() { return prefs.getBoolean("skip_start_menu", false); }
    void setSkipStartMenu(boolean on) { prefs.edit().putBoolean("skip_start_menu", on).apply(); }

    /** "2× (960p)": the scale and the number of lines it renders, as the menu shows it. */
    static String resolutionLabel(float scale) {
        if (scale <= 0f) return "Match screen";
        final String factor = scale == Math.rint(scale)
                ? String.valueOf((int) scale) : String.valueOf(scale);
        return factor + "× (" + Math.round(480 * scale) + "p)";
    }
}
