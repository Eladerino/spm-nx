package com.wiicompiled.spm;

import android.app.Activity;
import android.app.AlertDialog;
import android.util.DisplayMetrics;

/**
 * The start screen's settings: the few that matter before the game is up (a picture the phone can
 * draw, controls that can reach the rest). They are Config.toml's, the same the game's own Options
 * menu shows (AppSettings), so a change in either place is a change in both.
 */
final class SettingsMenu {
    private final Activity activity;
    private final AppSettings settings;

    private SettingsMenu(Activity activity) {
        this.activity = activity;
        this.settings = new AppSettings(activity);
    }

    static void show(Activity activity) {
        new SettingsMenu(activity).showMain();
    }

    private void showMain() {
        final String[] items = {"Display", "Controls"};
        new AlertDialog.Builder(activity)
                .setTitle("Settings")
                .setItems(items, (dialog, which) -> {
                    if (which == 0) showDisplayMenu();
                    else showControlsMenu();
                })
                .setNegativeButton("Done", null)
                .show();
    }

    private void showDisplayMenu() {
        final String[] items = {
            "Aspect Ratio: " + aspectLabel(settings.aspectMode()),
            "Render Resolution: " + AppSettings.resolutionLabel(settings.resolutionScale()),
            "FPS Counter: " + (settings.showFps() ? "On" : "Off"),
            "Graphics Compatibility: " + gpuCompatLabel(settings.gpuCompat()),
        };
        new AlertDialog.Builder(activity)
                .setTitle("Display")
                .setItems(items, (dialog, which) -> {
                    if (which == 0) showAspectChoice();
                    else if (which == 1) showResolutionChoice();
                    else if (which == 2) { settings.setShowFps(!settings.showFps()); showDisplayMenu(); }
                    else showGpuCompatChoice();
                })
                .setNegativeButton("Back", (dialog, which) -> showMain())
                .show();
    }

    private static String gpuCompatLabel(int mode) {
        if (mode == AppSettings.GPU_COMPAT_ON) return "On";
        if (mode == AppSettings.GPU_COMPAT_OFF) return "Off";
        return "Auto";
    }

    /**
     * Fixes for phone GPUs whose drivers break the game's 3D models (scrambled textures, exploding
     * characters). Auto turns them on for the GPUs known to need them; On and Off force them.
     */
    private void showGpuCompatChoice() {
        final String[] labels = {
            "Auto (recommended): on for the GPUs that need it",
            "On: always use the GPU fixes",
            "Off: never use them",
        };
        new AlertDialog.Builder(activity)
                .setTitle("Graphics Compatibility")
                .setSingleChoiceItems(labels, settings.gpuCompat(), (dialog, which) -> {
                    settings.setGpuCompat(which);
                    dialog.dismiss();
                    showDisplayMenu();
                })
                .setNegativeButton("Back", (dialog, which) -> showDisplayMenu())
                .show();
    }

    private static String aspectLabel(int mode) {
        switch (mode) {
            case AppSettings.ASPECT_4_3: return "Original 4:3";
            case AppSettings.ASPECT_16_9: return "16:9";
            default: return "Fill Screen";
        }
    }

    private void showAspectChoice() {
        final String[] labels = {"Original 4:3", "16:9", "Fill Screen"};
        new AlertDialog.Builder(activity)
                .setTitle("Aspect Ratio")
                .setSingleChoiceItems(labels, settings.aspectMode(), (dialog, which) -> {
                    settings.setAspectMode(which);
                    dialog.dismiss();
                    showDisplayMenu();
                })
                .setNegativeButton("Back", (dialog, which) -> showDisplayMenu())
                .show();
    }

    /** The aspect the game renders: Fill follows the screen (landscape), never narrower than 16:9. */
    private float renderAspect() {
        switch (settings.aspectMode()) {
            case AppSettings.ASPECT_4_3: return 4f / 3f;
            case AppSettings.ASPECT_16_9: return 16f / 9f;
            default: {
                final DisplayMetrics m = activity.getResources().getDisplayMetrics();
                final int w = Math.max(m.widthPixels, m.heightPixels);
                final int h = Math.min(m.widthPixels, m.heightPixels);
                return h > 0 ? Math.max((float) w / h, 16f / 9f) : 16f / 9f;
            }
        }
    }

    private void showResolutionChoice() {
        final float[] scales = AppSettings.RESOLUTION_SCALES;
        final String[] labels = new String[scales.length];
        final float aspect = renderAspect();
        int selected = 4;
        for (int i = 0; i < scales.length; ++i) {
            if (scales[i] <= 0f) {
                final DisplayMetrics m = activity.getResources().getDisplayMetrics();
                labels[i] = AppSettings.resolutionLabel(0f) + "  ·  " + Math.max(m.widthPixels, m.heightPixels)
                        + "×" + Math.min(m.widthPixels, m.heightPixels);
                if (settings.resolutionScale() <= 0f) selected = i;
                continue;
            }
            final int lines = Math.round(480 * scales[i]);
            labels[i] = AppSettings.resolutionLabel(scales[i]) + "  ·  " + Math.round(lines * aspect) + "×" + lines;
            if (Math.abs(scales[i] - settings.resolutionScale()) < 0.01f) selected = i;
        }
        new AlertDialog.Builder(activity)
                .setTitle("Render Resolution")
                .setSingleChoiceItems(labels, selected, (dialog, which) -> {
                    settings.setResolutionScale(scales[which]);
                    dialog.dismiss();
                    showDisplayMenu();
                })
                .setNegativeButton("Back", (dialog, which) -> showDisplayMenu())
                .show();
    }

    private static final String[] CONTROLS = {"Auto", "Always", "Off"};
    private static final String[] MOVE_WITH = {"Floating stick", "Fixed stick", "D-pad"};
    private static final String[] SHAKE = {"Off", "Light", "Normal", "Firm"};
    private static final String[] ON_OFF = {"Off", "On"};

    private void showControlsMenu() {
        final int[] ids = {TouchSettings.CONTROLS, TouchSettings.MOVE_WITH, TouchSettings.SHAKE, TouchSettings.TILT, TouchSettings.VIBRATE};
        final String[] names = {"On-Screen Controls", "Move With", "Shake the Phone", "Tilt the Phone", "Vibration"};
        final String[][] values = {CONTROLS, MOVE_WITH, SHAKE, ON_OFF, ON_OFF};
        final String[] items = new String[ids.length];
        for (int i = 0; i < ids.length; ++i) items[i] = names[i] + ": " + values[i][settings.touch(ids[i])];
        new AlertDialog.Builder(activity)
                .setTitle("Controls (the rest is in the game's Options)")
                .setItems(items, (dialog, which) -> {
                    settings.stepTouch(ids[which]);
                    showControlsMenu();
                })
                .setNegativeButton("Back", (dialog, which) -> showMain())
                .show();
    }
}
