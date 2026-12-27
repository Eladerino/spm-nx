package com.wiicompiled.spm;

import android.app.Activity;
import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.SystemClock;
import android.view.Display;
import android.view.Surface;

/**
 * The phone as the remote's body. A phone held in landscape is held like a sideways Wii Remote, so
 * turning it like a steering wheel tilts the remote, and a sharp jolt in any direction is a shake
 * (ShakeSense).
 */
final class MotionInput implements SensorEventListener {
    interface Listener {
        void onMotion(float tilt, boolean shake);
    }

    private static final float TILT_DEAD_ZONE_DEG = 4f;   // a slightly crooked grip does nothing
    private static final float TILT_FULL_DEG = 30f;       // phone angle that is a full remote tilt
    private static final float MIN_IN_PLANE = 3f;         // m/s^2; less means the phone lies flat

    private final Activity activity;
    private final Listener listener;
    private final SensorManager sensors;
    private final Sensor accelerometer;
    private final ShakeSense sense = new ShakeSense();
    private boolean running, tiltOn;
    private int shakeStrength;
    private float lastTilt;
    private boolean lastShake;

    MotionInput(Activity activity, Listener listener) {
        this.activity = activity;
        this.listener = listener;
        sensors = (SensorManager) activity.getSystemService(Context.SENSOR_SERVICE);
        accelerometer = sensors != null ? sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) : null;
    }

    /** What to listen for: the menu's Shake the phone (0 is off) and Tilt the phone. */
    void listen(boolean tilt, int shake) {
        tiltOn = tilt;
        shakeStrength = shake;
        final boolean want = accelerometer != null && (tilt || shake > 0);
        if (want == running) return;
        if (want) {
            sense.reset();
            running = sensors.registerListener(this, accelerometer, SensorManager.SENSOR_DELAY_GAME);
        } else {
            sensors.unregisterListener(this);
            running = false;
            report(0f, false);
        }
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        final long now = SystemClock.uptimeMillis();
        sense.feel(event.values[0], event.values[1], event.values[2], now, shakeStrength);
        report(tiltOn ? tilt() : 0f, sense.shaking(now));
    }

    private float tilt() {
        // Gravity in screen coordinates (x right, y up) for the way the phone is turned.
        final float gx = sense.gravity[0], gy = sense.gravity[1];
        float sx = gx, sy = gy;
        final Display display = activity.getDisplay();
        switch (display != null ? display.getRotation() : Surface.ROTATION_90) {
            case Surface.ROTATION_90: sx = -gy; sy = gx; break;
            case Surface.ROTATION_180: sx = -gx; sy = -gy; break;
            case Surface.ROTATION_270: sx = gy; sy = -gx; break;
            default: break;
        }
        if (Math.hypot(sx, sy) < MIN_IN_PLANE) return 0f;
        // Turning the phone clockwise moves "up" counter-clockwise on the screen.
        final float degrees = (float) Math.toDegrees(Math.atan2(-sx, sy));
        final float magnitude = Math.max(0f, Math.abs(degrees) - TILT_DEAD_ZONE_DEG);
        return Math.min(1f, magnitude / (TILT_FULL_DEG - TILT_DEAD_ZONE_DEG)) * Math.signum(degrees);
    }

    private void report(float tilt, boolean shake) {
        if (Math.abs(tilt - lastTilt) < 0.01f && shake == lastShake) return;
        lastTilt = tilt;
        lastShake = shake;
        listener.onMotion(tilt, shake);
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}
}
