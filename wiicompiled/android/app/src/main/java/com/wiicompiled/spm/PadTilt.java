package com.wiicompiled.spm;

/**
 * How far the Paper D-pad leans, as plain arithmetic with no Android (PadTiltTest). Holding a way
 * pushes that edge of the cross down and lifts the far one, as a real D-pad rocks on its middle;
 * two ways at once lean it toward the corner between them. It eases over in about a tenth of a
 * second and back flat on release, at the same speed on a 60 Hz and a 120 Hz screen.
 */
final class PadTilt {
    /** Radians at a full lean. */
    static final float LEAN = 0.23f;
    /** How much of its height above the table an edge loses, or the far one gains. */
    static final float DROP = 0.7f;
    /** How far the eye is, in shares of the cross's radius: less is a stronger perspective. */
    private static final float EYE = 3f;
    private static final float TAU_MS = 32f, DIAGONAL = 0.70710678f;

    private float x, y;
    private long last;
    private boolean moving;

    /** Leans on toward the held ways. True while there is more of the way to go: draw again. */
    boolean step(int held, long nowMs, boolean atOnce) {
        float toX = ((held & PadModel.RIGHT) != 0 ? 1 : 0) - ((held & PadModel.LEFT) != 0 ? 1 : 0);
        float toY = ((held & PadModel.DOWN) != 0 ? 1 : 0) - ((held & PadModel.UP) != 0 ? 1 : 0);
        if (toX != 0 && toY != 0) {
            toX *= DIAGONAL;
            toY *= DIAGONAL;
        }
        // The first frame already shows some of it, and a stall does not skip the whole lean.
        final float ms = moving ? Math.max(0f, Math.min(34f, nowMs - last)) : 16f;
        last = nowMs;
        final float k = atOnce ? 1f : 1f - (float) Math.exp(-ms / TAU_MS);
        x += (toX - x) * k;
        y += (toY - y) * k;
        moving = Math.abs(toX - x) > 0.01f || Math.abs(toY - y) > 0.01f;
        if (!moving) {
            x = toX;
            y = toY;
        }
        return moving;
    }

    /** The lean so far, right and down, and its length from 0 (flat) to 1. */
    float x() { return x; }
    float y() { return y; }
    float amount() { return (float) Math.hypot(x, y); }

    /**
     * Where the four corners of the square round the cross (centre cx, cy, radius r; clockwise from
     * the top left) are drawn, into `out`: in perspective, the pressed side further away.
     */
    void face(float cx, float cy, float r, float[] out) {
        for (int n = 0; n < 4; ++n) {
            final float u = cornerX(n), v = cornerY(n), angle = LEAN * amount(), d = along(u, v);
            final float shut = d * (1f - (float) Math.cos(angle));
            final float scale = EYE / (EYE + d * (float) Math.sin(angle));
            out[2 * n] = cx + r * (u - dirX() * shut) * scale;
            out[2 * n + 1] = cy + r * (v - dirY() * shut) * scale;
        }
    }

    /**
     * The same corners of its shadow, which falls (offX, offY) from a flat cross: at the pressed
     * edge it closes up, as that edge is nearly down on the table, and under the lifted one it spreads.
     */
    void shadow(float cx, float cy, float r, float offX, float offY, float[] out) {
        face(cx, cy, r, out);
        for (int n = 0; n < 4; ++n) {
            final float high = 1f - DROP * (cornerX(n) * x + cornerY(n) * y);
            out[2 * n] += offX * high;
            out[2 * n + 1] += offY * high;
        }
    }

    static float cornerX(int n) { return n == 1 || n == 2 ? 1f : -1f; }
    static float cornerY(int n) { return n >= 2 ? 1f : -1f; }

    private float dirX() { return amount() == 0f ? 0f : x / amount(); }
    private float dirY() { return amount() == 0f ? 0f : y / amount(); }
    private float along(float u, float v) { return u * dirX() + v * dirY(); }
}
