package com.wiicompiled.spm;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** The on-screen remote on a computer: java com.wiicompiled.spm.PadModelTest (tools/android/tests/run_java_tests.sh). */
public final class PadModelTest {
    private static int checks, failed;

    private static void check(boolean ok, String what) {
        ++checks;
        if (ok) return;
        ++failed;
        System.out.println("FAIL " + what + " (" + where + ")");
    }

    private static String where = "";

    private static final class Rig implements PadModel.Out, PadModel.Store {
        final Map<String, String> kept = new HashMap<>();
        final List<String> did = new ArrayList<>();
        final TouchSettings set = new TouchSettings();
        final float w, h, dp;
        PadModel pad;

        Rig(float w, float h, float dp) {
            this.w = w;
            this.h = h;
            this.dp = dp;
            start();
        }

        void start() {
            pad = new PadModel(this, this);
            pad.settings(set);
            pad.resize(w, h, dp, 0, 0);
        }

        @Override public void buzz() {}
        @Override public void menu() { did.add("menu"); }
        @Override public void swap(boolean pixl) { did.add(pixl ? "pixl" : "hero"); }
        @Override public void aim(float x, float y, boolean down) { did.add(down ? "aim" : "aimed"); }
        @Override public void editorClosed() { did.add("closed"); }
        @Override public String get(String key) { return kept.get(key); }
        @Override public void put(String key, String value) {
            if (value == null) kept.remove(key);
            else kept.put(key, value);
        }

        void down(int id, float x, float y) { pad.down(id, x, y, 1000); }
        void on(int id, int c) { down(id, pad.x(c), pad.y(c)); }
        void to(int id, float x, float y) { pad.move(id, x, y, 1000); }
        void up(int id) { pad.up(id, -999, -999, false); }
        void tap(int id, float x, float y) { down(id, x, y); pad.up(id, x, y, false); }
        void tool(int t) { tap(9, (pad.tool(t)[0] + pad.tool(t)[2]) / 2, (pad.tool(t)[1] + pad.tool(t)[3]) / 2); }
        boolean only(String s) { return did.size() == 1 && did.get(0).equals(s); }
    }

    /* A phone, a 16:9 phone, a small phone, a tablet, a foldable's inside. */
    private static final float[][] SCREENS = {
        {2340, 1080, 2.8f}, {1920, 1080, 3f}, {1280, 720, 2f}, {2560, 1600, 2f}, {2176, 1812, 2.6f},
    };

    public static void main(String[] args) {
        for (float[] s : SCREENS) {
            where = (int) s[0] + "x" + (int) s[1];
            layout(s);
            buttons(s);
            stick(s);
            aim(s);
            editor(s);
            areaEditor(s);
        }
        where = "";
        shake();
        settings();
        System.out.println("pad_model: " + checks + " checks, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }

    private static void layout(float[] s) {
        for (int size = 0; size < 4; ++size)
            for (int swap = 0; swap < 2; ++swap) {
                final Rig r = new Rig(s[0], s[1], s[2]);
                r.set.set(TouchSettings.SIZE, size);
                r.set.set(TouchSettings.SWAP_SIDES, swap);
                r.pad.settings(r.set);
                for (int c = 0; c < PadModel.COUNT; ++c) {
                    final String what = PadModel.ID[c] + " size " + size + " swap " + swap;
                    check(r.pad.x(c) - r.pad.halfW(c) >= 0 && r.pad.x(c) + r.pad.halfW(c) <= s[0]
                            && r.pad.y(c) - r.pad.halfH(c) >= 0 && r.pad.y(c) + r.pad.halfH(c) <= s[1], what + " on the screen");
                    for (int d = 0; d < c; ++d) {
                        final float gapX = Math.abs(r.pad.x(c) - r.pad.x(d)) - r.pad.halfW(c) - r.pad.halfW(d),
                                gapY = Math.abs(r.pad.y(c) - r.pad.y(d)) - r.pad.halfH(c) - r.pad.halfH(d);
                        final double round = Math.hypot(r.pad.x(c) - r.pad.x(d), r.pad.y(c) - r.pad.y(d))
                                - r.pad.halfW(c) - r.pad.halfW(d);
                        check(gapX >= 0 || gapY >= 0 || (c != PadModel.SHAKE && d != PadModel.SHAKE && round >= 0),
                                what + " clear of " + PadModel.ID[d]);
                    }
                    if (c == PadModel.STICK) continue;
                    r.on(1, c);
                    check(r.pad.held(c), what + " is hit at its middle");
                    r.up(1);
                }
            }
    }

    private static void buttons(float[] s) {
        final Rig r = new Rig(s[0], s[1], s[2]);
        r.on(1, PadModel.TWO);
        check(r.pad.buttons() == PadModel.BIT_TWO, "2 holds 2");
        r.on(2, PadModel.ONE);
        check(r.pad.buttons() == (PadModel.BIT_TWO | PadModel.BIT_ONE), "two thumbs, two buttons");
        r.to(2, r.pad.x(PadModel.A), r.pad.y(PadModel.A));
        check(r.pad.buttons() == (PadModel.BIT_TWO | PadModel.BIT_A), "a slide from 1 to A");
        r.to(2, s[0] / 2, s[1] * 0.1f);
        check(r.pad.buttons() == PadModel.BIT_TWO, "slid off, it holds nothing");
        r.to(2, r.pad.x(PadModel.HERO), r.pad.y(PadModel.HERO));
        check(r.did.isEmpty(), "a slide does not swap, or aim");
        r.to(2, r.pad.x(PadModel.ONE), r.pad.y(PadModel.ONE));
        check(r.pad.buttons() == (PadModel.BIT_TWO | PadModel.BIT_ONE), "and slides back on");
        r.up(1);
        r.up(2);
        check(r.pad.buttons() == 0, "let go");
        r.on(1, PadModel.PLUS);
        check(r.pad.buttons() == PadModel.BIT_PLUS, "+");
        r.up(1);
        r.on(1, PadModel.MINUS);
        check(r.pad.buttons() == PadModel.BIT_MINUS, "-");
        r.up(1);
        r.on(1, PadModel.SHAKE);
        check(r.pad.shaking(5000), "SHAKE while held");
        r.up(1);
        check(r.pad.shaking(1100) && !r.pad.shaking(1300), "a tap on SHAKE is long enough");
        r.on(1, PadModel.HERO);
        r.on(2, PadModel.PIXL);
        check(r.did.equals(java.util.Arrays.asList("hero", "pixl")), "the swap buttons");
        r.up(1);
        r.up(2);
        r.did.clear();
        r.tap(1, r.pad.x(PadModel.MENU), r.pad.y(PadModel.MENU));
        check(r.only("menu"), "the menu button, on its release");
        r.did.clear();
        r.on(1, PadModel.MENU);
        r.pad.up(1, s[0] / 2, s[1] / 2, false);
        check(r.did.isEmpty(), "not when the finger leaves it");
        r.pad.showControls(false);
        for (int c = 0; c < PadModel.COUNT; ++c) check(r.pad.shown(c) == (c == PadModel.MENU), "away: only the menu button");
        r.on(1, PadModel.TWO);
        check(r.pad.buttons() == 0, "away: 2 is not there");
        r.up(1);
        r.did.clear();
        r.tap(1, r.pad.x(PadModel.MENU), r.pad.y(PadModel.MENU));
        check(r.only("menu"), "away: the menu button works");
    }

    private static void stick(float[] s) {
        final Rig r = new Rig(s[0], s[1], s[2]);
        final float x = s[0] * 0.2f, y = s[1] * 0.75f, reach = r.pad.halfW(PadModel.STICK);
        r.down(1, x, y);
        check(r.pad.stickHeld() && r.pad.buttons() == 0, "a thumb landing does not move Mario");
        r.to(1, x + reach, y);
        check(r.pad.buttons() == PadModel.RIGHT, "right");
        r.to(1, x + reach, y + reach * 0.45f);
        check(r.pad.buttons() == PadModel.RIGHT, "a little down is still right");
        final float cx = r.pad.stickCentreX(), cy = r.pad.stickCentreY();
        r.to(1, cx + reach, cy + reach);
        check(r.pad.buttons() == (PadModel.RIGHT | PadModel.DOWN), "a diagonal");
        r.to(1, r.pad.stickCentreX(), r.pad.stickCentreY() - reach);
        check(r.pad.buttons() == PadModel.UP, "up");
        r.to(1, r.pad.stickCentreX() - reach, r.pad.stickCentreY());
        check(r.pad.buttons() == PadModel.LEFT, "left");
        r.to(1, r.pad.stickCentreX() + reach * 0.3f, r.pad.stickCentreY());
        check(r.pad.buttons() == 0, "inside the dead zone");
        r.on(2, PadModel.TWO);
        r.to(1, r.pad.stickCentreX() + reach, r.pad.stickCentreY());
        check(r.pad.buttons() == (PadModel.RIGHT | PadModel.BIT_TWO), "running and jumping");
        r.up(1);
        check(r.pad.buttons() == PadModel.BIT_TWO, "the stick let go");
        r.up(2);
        r.down(1, s[0] * 0.2f, s[1] * 0.1f);
        check(!r.pad.stickHeld(), "the top of the screen is not the stick's");
        r.up(1);

        r.set.set(TouchSettings.STICK_HIDE, 1);
        r.pad.settings(r.set);
        check(!r.pad.shown(PadModel.STICK), "hidden until touched");
        r.down(1, x, y);
        check(r.pad.shown(PadModel.STICK), "then drawn");
        r.up(1);

        r.set.set(TouchSettings.MOVE_WITH, TouchSettings.FIXED);
        r.pad.settings(r.set);
        r.down(1, r.pad.x(PadModel.STICK) + reach * 0.8f, r.pad.y(PadModel.STICK));
        check(r.pad.buttons() == PadModel.RIGHT, "a fixed stick is pushed from its own middle");
        check(r.pad.shown(PadModel.STICK), "and is always drawn");
        r.up(1);

        // Analog movement steers wherever the stick presses a direction, whatever its dead zone, and nowhere else.
        for (int dead = 0; dead < PadModel.STICK_DEAD.length; ++dead) {
            r.set.set(TouchSettings.STICK_DEAD, dead);
            r.pad.settings(r.set);
            r.on(1, PadModel.STICK);
            boolean same = true, whole = true;
            for (int i = 0; i <= 40; ++i) {
                r.to(1, r.pad.x(PadModel.STICK) + reach * i * 0.03f, r.pad.y(PadModel.STICK) + reach * i * 0.01f);
                final boolean moves = r.pad.moveX() != 0 || r.pad.moveY() != 0;
                same &= moves == (r.pad.buttons() != 0);
                whole &= !moves || (r.pad.moveX() == r.pad.stickX() && r.pad.moveY() == r.pad.stickY());
            }
            check(same && whole, "analog movement and the buttons start together");
            check(r.pad.moveX() != 0, "and it steers");
            r.up(1);
            check(r.pad.moveX() == 0 && r.pad.moveY() == 0, "let go");
        }
        r.set.set(TouchSettings.STICK_DEAD, 1);

        r.set.set(TouchSettings.MOVE_WITH, TouchSettings.DPAD);
        r.pad.settings(r.set);
        r.on(1, PadModel.STICK);
        check(r.pad.buttons() == 0, "the middle of the D-pad");
        r.to(1, r.pad.x(PadModel.STICK), r.pad.y(PadModel.STICK) - reach * 0.7f);
        check(r.pad.buttons() == PadModel.UP, "D-pad up");
        check(r.pad.moveX() == 0 && r.pad.moveY() == 0, "a D-pad steers by its buttons");
        r.to(1, r.pad.x(PadModel.STICK) - reach * 0.6f, r.pad.y(PadModel.STICK) - reach * 0.6f);
        check(r.pad.buttons() == (PadModel.UP | PadModel.LEFT), "D-pad up and left");
        r.up(1);
        check(r.pad.buttons() == 0, "D-pad let go");

        r.set.set(TouchSettings.MOVE_WITH, TouchSettings.FLOATING);
        r.set.set(TouchSettings.SWAP_SIDES, 1);
        r.pad.settings(r.set);
        r.down(1, s[0] - x, y);
        check(r.pad.stickHeld(), "swapped: the stick is on the right");
        r.up(1);
    }

    private static void aim(float[] s) {
        final Rig r = new Rig(s[0], s[1], s[2]);
        r.down(1, s[0] / 2, s[1] * 0.4f);
        r.down(2, s[0] / 2, s[1] * 0.2f);
        check(r.only("aim"), "one finger aims");
        r.to(1, s[0] / 2, s[1] * 0.45f);
        r.up(2);
        r.up(1);
        check(r.did.equals(java.util.Arrays.asList("aim", "aim", "aimed")), "drags, then lets go");
        r.did.clear();
        r.down(1, s[0] / 2, s[1] * 0.4f);
        r.pad.release();
        check(r.did.get(r.did.size() - 1).equals("aimed"), "a menu coming up lets go of it");
        r.did.clear();
        r.to(1, s[0] / 2, s[1] * 0.5f);
        r.up(1);
        check(r.did.isEmpty(), "and that finger is spent");
    }

    private static void editor(float[] s) {
        final Rig r = new Rig(s[0], s[1], s[2]);
        r.pad.edit(PadModel.EDIT_LAYOUT);
        for (int c = 0; c < PadModel.COUNT; ++c) {
            final String id = PadModel.ID[c];
            r.on(1, c);
            check(r.pad.picked() == c, id + " is picked");
            // Moved on its own, then pinched on its own.
            final float x = r.pad.x(c), y = r.pad.y(c), tx = Math.max(20, x - 40), ty = y - 60;
            final float[] others = new float[PadModel.COUNT];
            for (int d = 0; d < PadModel.COUNT; ++d) others[d] = r.pad.x(d) + r.pad.y(d) + r.pad.halfW(d);
            r.to(1, tx, ty);
            check(Math.abs(r.pad.x(c) - tx) < 1 && Math.abs(r.pad.y(c) - ty) < 1, id + " follows the finger");
            final float was = r.pad.halfW(c);
            r.down(2, tx + 100, ty);
            r.to(2, tx + 180, ty);
            check(Math.abs(r.pad.halfW(c) / was - 1.8f) < 0.01f, id + " is pinched larger");
            r.to(2, tx + 5000, ty);
            check(Math.abs(r.pad.halfW(c) / was - 2.5f) < 0.01f, id + " up to two and a half times");
            r.to(2, tx + 10, ty);
            check(Math.abs(r.pad.halfW(c) / was - 0.5f) < 0.01f, id + " down to half");
            r.up(1);
            r.to(2, tx + 60, ty + 60);
            check(Math.abs(r.pad.x(c) - tx) < 1, id + " stays when the pinch ends");
            r.up(2);
            for (int d = 0; d < PadModel.COUNT; ++d)
                if (d != c) check(others[d] == r.pad.x(d) + r.pad.y(d) + r.pad.halfW(d), id + " leaves " + PadModel.ID[d]);
            r.tool(PadModel.T_BIGGER);
            check(Math.abs(r.pad.halfW(c) / was - 0.55f) < 0.01f, id + " a step bigger");
            r.tool(PadModel.T_SMALLER);
            r.tool(PadModel.T_HIDE);
            check(r.pad.hidden(c) == (c != PadModel.MENU), id + " hides, but for the menu button");
            // Kept: a new run has it as it was left.
            final float kx = r.pad.x(c), ky = r.pad.y(c), kw = r.pad.halfW(c);
            r.start();
            check(Math.abs(r.pad.x(c) - kx) < 1 && Math.abs(r.pad.y(c) - ky) < 1 && Math.abs(r.pad.halfW(c) - kw) < 1,
                    id + " is kept");
            check(r.pad.shown(c) == (c == PadModel.MENU), id + " stays hidden");
            r.pad.edit(PadModel.EDIT_LAYOUT);
            r.tool(PadModel.T_RESET);
            check(r.kept.isEmpty() && !r.pad.hidden(c) && Math.abs(r.pad.x(c) - x) < 1, id + " is put back by Reset");
        }
        // A small one, pinched from beside it.
        r.on(1, PadModel.PLUS);
        r.up(1);
        r.down(1, s[0] / 2, s[1] * 0.6f);
        check(r.pad.picked() == PadModel.PLUS, "empty glass keeps the control picked");
        final float px = r.pad.x(PadModel.PLUS), pw = r.pad.halfW(PadModel.PLUS);
        r.to(1, s[0] / 2, s[1] * 0.55f);
        check(r.pad.x(PadModel.PLUS) == px, "and does not drag it");
        r.down(2, s[0] / 2 + 100, s[1] * 0.55f);
        r.to(2, s[0] / 2 + 200, s[1] * 0.55f);
        check(Math.abs(r.pad.halfW(PadModel.PLUS) / pw - 2f) < 0.01f, "a pinch beside it sizes it");
        r.up(2);
        r.up(1);
        check(r.pad.buttons() == 0 && r.did.isEmpty(), "nothing reaches the game while editing");
        r.tool(PadModel.T_DONE);
        check(r.pad.mode() == PadModel.PLAY && r.only("closed"), "Done");
        for (int t = 0; t < 5; ++t) check(r.pad.tool(t)[0] >= 0 && r.pad.tool(t)[2] <= s[0], "the toolbar fits");
    }

    private static void areaEditor(float[] s) {
        for (int swap = 0; swap < 2; ++swap) {
            final Rig r = new Rig(s[0], s[1], s[2]);
            r.set.set(TouchSettings.SWAP_SIDES, swap);
            r.pad.settings(r.set);
            r.pad.edit(PadModel.EDIT_AREA);
            final float inner = swap == 0 ? r.pad.areaBox()[2] : r.pad.areaBox()[0];
            final float want = swap == 0 ? s[0] * 0.6f : s[0] * 0.4f;
            r.down(1, inner + 5, s[1] * 0.7f);
            r.to(1, want + 5, s[1] * 0.7f);
            r.up(1);
            check(Math.abs((swap == 0 ? r.pad.areaBox()[2] : r.pad.areaBox()[0]) - want) < 2, "the edge follows, swap " + swap);
            r.tool(PadModel.T_DONE);
            r.start();
            r.down(1, s[0] / 2, s[1] * 0.6f);
            check(r.pad.stickHeld(), "a wider area takes the middle, swap " + swap);
            r.up(1);
            r.pad.edit(PadModel.EDIT_AREA);
            r.tool(PadModel.T_RESET);
            r.tool(PadModel.T_DONE);
            r.down(1, s[0] / 2, s[1] * 0.6f);
            check(!r.pad.stickHeld() && r.kept.isEmpty(), "Reset puts it back, swap " + swap);
        }
    }

    private static void shake() {
        final float g = 9.81f;
        final int[][] cases = {{4, 0}, {10, 1}, {16, 2}, {24, 3}};  // a jolt this hard, felt up to this strength
        for (int[] c : cases)
            for (int strength = 0; strength < 4; ++strength) {
                final ShakeSense s = new ShakeSense();
                long t = 0;
                for (; t < 400; t += 20) s.feel(0, g, 0.5f, t, strength);
                check(!s.shaking(t), "still, no shake");
                s.feel(c[0] / 0.85f, g, 0.5f, t, strength);
                check(s.shaking(t) == (strength >= 1 && strength <= c[1]), "a jolt of " + c[0] + " at strength " + strength);
                check(!s.shaking(t + ShakeSense.SHAKE_HOLD_MS), "and it ends");
            }
        // Turning the phone over slowly is not a shake.
        final ShakeSense s = new ShakeSense();
        for (int i = 0; i < 100; ++i) {
            final double a = Math.PI * i / 100;
            s.feel((float) (g * Math.sin(a)), (float) (g * Math.cos(a)), 0, i * 20L, 1);
            check(!s.shaking(i * 20L), "turning is no shake");
        }
    }

    private static void settings() {
        final TouchSettings t = new TouchSettings();
        check(TouchSettings.KEY.length == TouchSettings.COUNT && TouchSettings.DEFAULT.length == TouchSettings.COUNT
                && TouchSettings.STEPS.length == TouchSettings.COUNT, "one of each per setting");
        t.load(new int[] {9, -1, 3});
        check(t.get(0) == 2 && t.get(1) == 0 && t.get(2) == 3 && t.get(3) == 1, "values stay in range");
    }
}
