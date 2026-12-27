/*
 * From Phantom Tracks (engine/android/.../StickArea.java), GPL-3.0. The joystick area and the
 * layout editor it belongs to are Dan's design (DsPad.java), used with his leave.
 */
package com.wiicompiled.spm;

/**
 * Where a touch starts the floating joystick: the stretch of the window's width between two edges (0..1 of it). The
 * player drags them on the screen (the menu's "Stick area"); until then the pad gives the edges that suit
 * the screen. Kept as "left,right".
 */
final class StickArea {
    static final float LEAST = 0.1f;  // (narrower is no room for a thumb)
    static final int LEFT = -1, RIGHT = 1;

    private boolean chosen;
    private float left, right = 1f;

    /** What text() gave, or null: not chosen by the player. */
    void load(String v) {
        chosen = false;
        final String[] f = v == null ? new String[0] : v.split(",");
        if (f.length != 2) return;
        try {
            final float l = Float.parseFloat(f[0]), r = Float.parseFloat(f[1]);
            if (!(l >= 0f && r <= 1f && r - l >= LEAST * 0.99f)) return;
            left = l;
            right = r;
            chosen = true;
        } catch (NumberFormatException e) {
            chosen = false;
        }
    }

    String text() { return chosen ? left + "," + right : null; }

    /** The edges while the player has chosen none. */
    void suit(float l, float r) {
        if (chosen) return;
        left = l;
        right = r;
    }

    /** The same area from the window's other side (the controls' sides were swapped). */
    void mirror() {
        final float l = left;
        left = 1f - right;
        right = 1f - l;
    }

    void reset() { chosen = false; }

    float left() { return left; }

    float right() { return right; }

    boolean contains(float x) { return x >= left && x <= right; }

    /** The edge a finger at `x` takes: the nearer one. */
    int edgeAt(float x) { return Math.abs(x - left) <= Math.abs(x - right) ? LEFT : RIGHT; }

    void drag(int edge, float x) {
        chosen = true;
        if (edge == LEFT) left = Math.max(0f, Math.min(right - LEAST, x));
        else right = Math.min(1f, Math.max(left + LEAST, x));
    }
}
