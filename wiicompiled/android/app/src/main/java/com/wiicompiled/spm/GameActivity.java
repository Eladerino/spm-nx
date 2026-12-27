package com.wiicompiled.spm;

import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.IOException;

/**
 * The game: SDL's activity running libmain.so (the translated game, its runtime, SDL and Dawn,
 * linked into one library), with the on-screen Wii Remote and the phone's motion on top. The
 * settings are all in the game's own Options menu, which the menu button and Back open.
 */
public final class GameActivity extends SDLActivity
        implements TouchPadView.Listener, MotionInput.Listener, InputManager.InputDeviceListener {
    private static final String TAG = "SPM";
    private static final int REQUEST_MOD = 11, REQUEST_CHEATS = 12;
    /* How often the menu's state and settings are looked at: a menu coming up hides the pad this soon. */
    private static final long POLL_MS = 50;

    /* runtime/src/android/android_bridge.cpp */
    static native void nativeSetTouchState(int buttons, boolean shake, float tilt, float stickX);
    static native void nativeSetTouchPointer(float x, float y, boolean down);
    static native void nativeMenuTouch(int id, int phase, float x, float y);
    static native void nativeSetInsets(float left, float right);
    static native void nativeMenuButton();
    static native void nativeQuickSwap(boolean pixl);
    /** Bits: 1 the Options menu, 2 the swap ring, 4 the start screen, 8 Prepare graphics. */
    static native int nativeOverlayState();
    /** TouchSettings' values and their revision, or null while `revision` is still the newest. */
    static native int[] nativeTouchSettings(int revision);
    /** TouchSettings.ASK_*: what a menu row wants of the app. */
    static native int nativeTakeRequest();
    /** "GPU name\n1|0": the GPU the game draws with and whether its compatibility fixes are on. */
    static native String nativeGraphicsInfo();

    private final TouchSettings set = new TouchSettings();
    private int revision = -1;
    private TouchPadView pad;
    private MotionInput motion;
    private InputManager input;
    private boolean nativeReady, resumed, controller;
    private int padButtons, overlay;
    private boolean padShake, motionShake;
    private float padStickX, motionTilt;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        try {
            AppFiles.prepareRuntime(this);
            AppFiles.prepareConfig(this);
            AppFiles.clearShaderCacheIfAsked(this);
            // Read by runtime/src/platform/host_platform.cpp before anything else starts.
            Os.setenv("WIICOMPILED_RUNTIME_DIR", AppFiles.runtimeDir(this).getAbsolutePath(), true);
            Os.setenv("WIICOMPILED_DATA_DIR", AppFiles.dataDir(this).getAbsolutePath(), true);
        } catch (Exception e) {
            Log.e(TAG, "could not prepare the game's files", e);
            Toast.makeText(this, "Could not prepare the game's files: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
        super.onCreate(savedInstanceState);
        nativeReady = !SDLActivity.mBrokenLibraries;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        motion = new MotionInput(this, this);
        pad = new TouchPadView(this, this);
        addContentView(pad, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        input = (InputManager) getSystemService(Context.INPUT_SERVICE);
        input.registerInputDeviceListener(this, null);
        controller = controllerConnected();
        apply();
    }

    /** SDL is linked into libmain.so, so that one library is all there is to load. */
    @Override
    protected String[] getLibraries() { return new String[] {"main"}; }

    // --- the game's menus and settings -----------------------------------------------------------

    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            if (!nativeReady) return;
            final int[] values = nativeTouchSettings(revision);
            if (values != null) {
                revision = values[TouchSettings.COUNT];
                set.load(values);
                apply();
            }
            final int now = nativeOverlayState();
            if (now != overlay) {
                overlay = now;
                pad.setMenu(now != 0);
                apply();
            }
            onRequest(nativeTakeRequest());
            main.postDelayed(this, POLL_MS);
        }
    };

    /** The settings, a controller coming or going, or a menu: what shows and what is listened to. */
    private void apply() {
        final int controls = set.get(TouchSettings.CONTROLS);
        pad.settings(set);
        pad.showControls(controls == TouchSettings.ALWAYS || (controls == TouchSettings.AUTO && !controller));
        // In a menu, or with the app away, a shake is nobody's.
        final boolean listen = resumed && overlay == 0;
        motion.listen(listen && set.on(TouchSettings.TILT), listen ? set.get(TouchSettings.SHAKE) : 0);
    }

    private void onRequest(int request) {
        switch (request) {
            case TouchSettings.ASK_EDIT_LAYOUT: pad.edit(PadModel.EDIT_LAYOUT); break;
            case TouchSettings.ASK_STICK_AREA: pad.edit(PadModel.EDIT_AREA); break;
            case TouchSettings.ASK_QUIT: openLauncher(false); break;
            case TouchSettings.ASK_RESTART: openLauncher(true); break;
            case TouchSettings.ASK_SHARE_LOGS: shareLogs(); break;
            case TouchSettings.ASK_ADD_MOD: pick(REQUEST_MOD); break;
            case TouchSettings.ASK_ADD_CHEATS: pick(REQUEST_CHEATS); break;
            default: break;
        }
    }

    /** Back to the start screen, which starts the game again if asked; this process ends. */
    private void openLauncher(boolean restart) {
        startActivity(new Intent(this, LauncherActivity.class)
                .putExtra(restart ? LauncherActivity.EXTRA_RESTART_GAME : LauncherActivity.EXTRA_SHOW_START_MENU, true)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP));
        finish();
    }

    /** Called from the game thread (AndroidBridge::RestartGame). */
    void restartForSession() { runOnUiThread(() -> openLauncher(true)); }

    private void shareLogs() {
        try {
            final File zip = LogShareProvider.pack(this);
            if (zip == null) {
                Toast.makeText(this, "No logs yet", Toast.LENGTH_SHORT).show();
                return;
            }
            final Uri uri = LogShareProvider.uri(this);
            final Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip")
                    .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(ClipData.newRawUri("logs", uri));
            startActivity(Intent.createChooser(send, "Share logs"));
        } catch (IOException | ActivityNotFoundException e) {
            Toast.makeText(this, "Could not share the logs: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void pick(int request) {
        final Intent open = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        if (request == REQUEST_MOD) {
            open.putExtra(Intent.EXTRA_MIME_TYPES,
                    new String[] {"application/zip", "application/x-zip-compressed", "application/x-zip", "application/octet-stream"});
        }
        try {
            startActivityForResult(open, request);
        } catch (ActivityNotFoundException e) {
            Toast.makeText(this, "This phone has no file picker", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if ((request != REQUEST_MOD && request != REQUEST_CHEATS) || result != RESULT_OK || data == null || data.getData() == null) return;
        final boolean mod = request == REQUEST_MOD;
        final Uri uri = data.getData();
        new Thread(() -> {
            final String problem = mod ? AppFiles.addFile(this, uri, "mods", ".zip") : AppFiles.addFile(this, uri, "cheats", ".ini");
            main.post(() -> added(mod, problem));
        }, "add-file").start();
    }

    private void added(boolean mod, String problem) {
        if (isFinishing()) return;
        final AlertDialog.Builder say = new AlertDialog.Builder(this);
        if (problem != null) {
            say.setMessage(problem).setPositiveButton("OK", null).show();
            return;
        }
        say.setMessage((mod ? "The mod is added." : "The cheats file is added.")
                        + " It shows up in Options after the game starts again. Anything you haven't saved is lost.")
                .setPositiveButton("Restart now", (dialog, which) -> openLauncher(true))
                .setNegativeButton("Later", null).show();
    }

    // --- the activity ----------------------------------------------------------------------------

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        hideSystemBars();
        apply();
        main.removeCallbacks(poll);
        main.post(poll);
    }

    @Override
    protected void onPause() {
        resumed = false;
        main.removeCallbacks(poll);
        apply();
        pad.release();
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
        else if (pad != null) pad.release();  // a dialog or the shade took the screen: let go of every button
    }

    @Override
    protected void onDestroy() {
        input.unregisterInputDeviceListener(this);
        super.onDestroy();
        // The runtime starts once per process; the next start must get a fresh one.
        if (isFinishing()) Process.killProcess(Process.myPid());
    }

    private void hideSystemBars() {
        getWindow().setDecorFitsSystemWindows(false);
        final WindowInsetsController bars = getWindow().getInsetsController();
        if (bars != null) {
            bars.hide(WindowInsets.Type.systemBars());
            bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    // --- controllers -----------------------------------------------------------------------------

    @Override public void onInputDeviceAdded(int id) { controllersChanged(); }
    @Override public void onInputDeviceRemoved(int id) { controllersChanged(); }
    @Override public void onInputDeviceChanged(int id) { controllersChanged(); }

    private void controllersChanged() {
        controller = controllerConnected();
        apply();
    }

    /**
     * A gamepad with a stick or a D-pad. Being called a gamepad is not enough: phones list their
     * own side buttons or fingerprint reader as one, and those have no axes (found in JSRF Encore).
     */
    private static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual() || !(d.supportsSource(InputDevice.SOURCE_GAMEPAD) || d.supportsSource(InputDevice.SOURCE_JOYSTICK))) continue;
            int sticks = 0, hats = 0;
            for (InputDevice.MotionRange r : d.getMotionRanges()) {
                if (!r.isFromSource(InputDevice.SOURCE_CLASS_JOYSTICK)) continue;
                if (r.getAxis() == MotionEvent.AXIS_HAT_X || r.getAxis() == MotionEvent.AXIS_HAT_Y) ++hats;
                else ++sticks;
            }
            if (sticks >= 2 || hats >= 2) return true;
        }
        return false;
    }

    // --- input -----------------------------------------------------------------------------------

    /** SDL takes the Back key as keyboard input before onBackPressed: the menu gets it first. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // (A controller's B can arrive as Back too; that one is the game's.)
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && !event.isFromSource(InputDevice.SOURCE_GAMEPAD)) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) onMenuButton();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() { onMenuButton(); }

    @Override
    public void onMenuButton() {
        if (pad.editing()) pad.stopEditing();
        else if (nativeReady) nativeMenuButton();
    }

    @Override public void onSwap(boolean pixl) { if (nativeReady) nativeQuickSwap(pixl); }
    @Override public void onMenuTouch(int id, int phase, float x, float y) { if (nativeReady) nativeMenuTouch(id, phase, x, y); }
    @Override public void onAim(float x, float y, boolean down) { if (nativeReady) nativeSetTouchPointer(x, y, down); }
    @Override public void onInsets(float left, float right) { if (nativeReady) nativeSetInsets(left, right); }

    @Override
    public void onPad(int buttons, boolean shake, float stickX) {
        padButtons = buttons;
        padShake = shake;
        padStickX = stickX;
        push();
    }

    @Override
    public void onMotion(float tilt, boolean shake) {
        motionTilt = tilt;
        motionShake = shake;
        push();
    }

    private void push() {
        if (nativeReady) nativeSetTouchState(padButtons, padShake || motionShake, motionTilt, padStickX);
    }
}
