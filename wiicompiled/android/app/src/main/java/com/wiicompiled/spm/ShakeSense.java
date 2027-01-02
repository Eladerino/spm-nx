package com.wiicompiled.spm;

/**
 * When a moving phone is a shaken Wii Remote. No Android here (PadModelTest).
 *
 * <p>The accelerometer reads gravity and motion together; a slow average is gravity, and the rest
 * is the player. A jolt past the strength they picked is a shake for SHAKE_HOLD_MS, long enough for
 * the game's look at several frames, and shaking on keeps it going.
 */
final class ShakeSense {
    /** m/s^2 beyond gravity, by the menu's Off, Light, Normal, Firm. A tap on the glass stays under 5. */
    static final float[] NEEDS = {Float.MAX_VALUE, 8f, 13f, 20f};
    static final long SHAKE_HOLD_MS = 180;
    private static final float LOW_PASS = 0.15f;  // share of each sample that enters gravity

    final float[] gravity = new float[3];
    private boolean settled;
    private long until;

    void reset() {
        settled = false;
        until = 0;
    }

    /** One reading of the accelerometer. */
    void feel(float x, float y, float z, long now, int strength) {
        final float[] v = {x, y, z};
        if (!settled) {
            System.arraycopy(v, 0, gravity, 0, 3);
            settled = true;
            return;
        }
        float sum = 0;
        for (int i = 0; i < 3; ++i) {
            gravity[i] += (v[i] - gravity[i]) * LOW_PASS;
            sum += (v[i] - gravity[i]) * (v[i] - gravity[i]);
        }
        final float need = NEEDS[Math.max(0, Math.min(NEEDS.length - 1, strength))];
        if (Math.sqrt(sum) > need) until = now + SHAKE_HOLD_MS;
    }

    boolean shaking(long now) { return now < until; }
}
