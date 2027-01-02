/*
 * GPL-3.0. The layout editor's design (a control kept as its side, its distance from that side and
 * from the top in screen heights, and its own size, per way the phone is held) is Dan's, from
 * Phantom Tracks' on-screen controls (DsPad.java), used with his leave and credited in the README.
 * The arithmetic is JSRF Encore's (TouchLayout.java).
 */
package com.wiicompiled.spm;

import java.util.Locale;

/**
 * Where a control the player moved is kept, as plain arithmetic with no Android (PadModelTest). A
 * spot is "side,mx,my,scale": side 0 is the left edge and 1 the right, mx how far the control's
 * centre is from that edge and my how far from the top, both in screen heights, so a layout keeps
 * its shape on a phone of another width; scale is the control's own size on top of Button size.
 */
final class TouchLayout {
    private TouchLayout() {}

    static final float MIN_SCALE = 0.5f, MAX_SCALE = 2.5f, STEP = 1.1f;

    /** {side, mx, my, scale}, or null for a spot that does not read. */
    static float[] parse(String s) {
        if (s == null) return null;
        final String[] p = s.split(",");
        if (p.length != 4) return null;
        try {
            final float side = Float.parseFloat(p[0]), mx = Float.parseFloat(p[1]), my = Float.parseFloat(p[2]),
                    scale = Float.parseFloat(p[3]);
            if (side != 0f && side != 1f) return null;
            if (!(mx >= 0f && mx <= 10f && my >= 0f && my <= 10f && scale > 0f)) return null;
            return new float[] {side, mx, my, clampScale(scale)};
        } catch (NumberFormatException e) {
            return null;
        }
    }

    static String format(float[] spot) {
        return String.format(Locale.ROOT, "%d,%.4f,%.4f,%.3f", (int) spot[0], spot[1], spot[2], spot[3]);
    }

    /** The spot of a control centred at (x, y) on a w x h screen: kept from the nearer side. */
    static float[] spotOf(float x, float y, float w, float h, float scale) {
        final int side = x < w / 2f ? 0 : 1;
        final float hh = Math.max(1f, h);
        return new float[] {side, (side == 0 ? x : w - x) / hh, y / hh, clampScale(scale)};
    }

    /** The centre a spot puts a control at on a w x h screen, kept on the screen. */
    static float[] pointOf(float[] spot, float w, float h) {
        final float x = spot[0] == 0f ? spot[1] * h : w - spot[1] * h;
        return new float[] {Math.max(0f, Math.min(w, x)), Math.max(0f, Math.min(h, spot[2] * h))};
    }

    static float clampScale(float s) {
        return Math.max(MIN_SCALE, Math.min(MAX_SCALE, s));
    }

    /** One step bigger or smaller. */
    static float step(float s, boolean bigger) {
        return clampScale(bigger ? s * STEP : s / STEP);
    }

    /** "land" or "port": each way the phone is held keeps its own layout. */
    static String orientation(float w, float h) {
        return w >= h ? "land" : "port";
    }
}
