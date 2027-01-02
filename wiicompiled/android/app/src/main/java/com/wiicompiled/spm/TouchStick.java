/*
 * From Phantom Tracks (engine/android/.../TouchStick.java), GPL-3.0, without its walk and run
 * curve: Super Paper Mario reads a D-pad, so a push is a direction or nothing (PadModel).
 */
package com.wiicompiled.spm;

/**
 * The thumb on the on-screen joystick (PadModel): where the stick's centre is and how far it is pushed. Plain arithmetic
 * in window pixels, no Android (TouchStickTest).
 *
 * Fixed: the centre is the drawn stick's, and the thumb may land off it. Floating: the centre is where the thumb
 * lands, so a touch alone does not move Mario, and it trails a thumb that goes past the rim, so turning round takes the
 * same short push wherever the thumb has got to.
 */
final class TouchStick {
    private boolean held, floating, follows = true;
    private float cx, cy, travel = 1f;
    private float x, y;

    /** A thumb at (px, py) on the stick drawn at (homeX, homeY), `travel` pixels from its centre to a full push, in a
     *  window `w` x `h`. A floating stick close to the window's edge has a shorter travel, down to half, so it can be
     *  pushed fully that way too; its centre keeps that far from the edge. */
    void down(float homeX, float homeY, float px, float py, float travel, boolean floating, float w, float h) {
        held = true;
        this.floating = floating;
        final float room = Math.min(Math.min(px, w - px), Math.min(py, h - py));
        this.travel = Math.max(1f, floating ? Math.max(travel / 2f, Math.min(travel, room)) : travel);
        cx = floating ? within(px, w) : homeX;
        cy = floating ? within(py, h) : homeY;
        move(px, py);
    }

    void move(float px, float py) {
        if (!held) return;
        final float dx = px - cx, dy = py - cy, d = (float) Math.hypot(dx, dy);
        final float over = Math.max(1f, d / travel);  // (past the rim: a full push that way)
        x = dx / travel / over;
        y = dy / travel / over;
        if (floating && follows && over > 1f) {
            cx = px - x * travel;
            cy = py - y * travel;
        }
    }

    void up() {
        held = false;
        x = y = 0f;
    }

    boolean held() { return held; }

    /** The push, -1..1 each way and never longer than 1 (y down); 0, 0 at rest. */
    float x() { return x; }
    float y() { return y; }

    /** A floating centre follows a thumb that goes past the rim (or stays where it landed). */
    void follow(boolean on) { follows = on; }

    /** The centre while held (window pixels). */
    float centreX() { return cx; }
    float centreY() { return cy; }

    private float within(float v, float size) { return Math.max(travel, Math.min(Math.max(travel, size - travel), v)); }
}
