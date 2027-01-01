package com.wiicompiled.spm;

/** PadTilt on a computer: tools/android/tests/run_java_tests.sh. */
public final class PadTiltTest {
    private static int checks, failed;
    private static final int L = PadModel.LEFT, R = PadModel.RIGHT, U = PadModel.UP, D = PadModel.DOWN;

    private static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            ++failed;
            System.out.println("FAILED: " + what);
        }
    }

    private static boolean near(float a, float b) { return Math.abs(a - b) < 0.0005f; }

    private static PadTilt leaning(int held) {
        final PadTilt t = new PadTilt();
        t.step(held, 0, true);
        return t;
    }

    /** How far edge `way` (0 right, 1 down, 2 left, 3 up) is drawn from the middle. */
    private static float reach(float[] c, int way) {
        switch (way) {
            case 0: return (c[2] + c[4]) / 2f;
            case 1: return (c[5] + c[7]) / 2f;
            case 2: return -(c[0] + c[6]) / 2f;
            default: return -(c[1] + c[3]) / 2f;
        }
    }

    /** How long edge `way` is drawn: the far one is shorter. */
    private static float edge(float[] c, int way) {
        final int a = new int[] {1, 2, 3, 0}[way], b = (a + 1) % 4;
        return (float) Math.hypot(c[2 * a] - c[2 * b], c[2 * a + 1] - c[2 * b + 1]);
    }

    public static void main(String[] args) {
        final float[] c = new float[8], s = new float[8];

        final PadTilt rest = new PadTilt();
        check(!rest.step(0, 5, false) && rest.amount() == 0f, "nothing held: flat, and no more frames asked for");
        rest.face(100, 50, 40, c);
        rest.shadow(100, 50, 40, 3, 4, s);
        for (int n = 0; n < 4; ++n) {
            check(near(c[2 * n], 100 + 40 * PadTilt.cornerX(n)) && near(c[2 * n + 1], 50 + 40 * PadTilt.cornerY(n)), "flat face, corner " + n);
            check(near(s[2 * n], c[2 * n] + 3) && near(s[2 * n + 1], c[2 * n + 1] + 4), "flat shadow, corner " + n);
        }

        final int[] ways = {R, D, L, U};
        for (int way = 0; way < 4; ++way) {
            final PadTilt t = leaning(ways[way]);
            final int far = (way + 2) % 4, side = (way + 1) % 4, other = (way + 3) % 4;
            check(near(t.amount(), 1f), "a full lean, way " + way);
            t.face(0, 0, 1, c);
            check(reach(c, way) > 0.88f && reach(c, way) < 0.93f, "the pressed edge goes away, way " + way + ": " + reach(c, way));
            check(reach(c, far) > 1.03f && reach(c, far) < 1.15f, "the far edge comes up, way " + way + ": " + reach(c, far));
            check(edge(c, way) < edge(c, far) - 0.25f, "and is drawn bigger, way " + way);
            check(near(reach(c, side), reach(c, other)), "no lean to either side, way " + way);
            t.shadow(0, 0, 1, 0.3f, 0.3f, s);
            final float[] none = new float[8];
            t.shadow(0, 0, 1, 0, 0, none);
            final int a = new int[] {1, 2, 3, 0}[way], b = (a + 1) % 4, e = (a + 2) % 4;
            check(near(s[2 * a], none[2 * a] + 0.09f) && near(s[2 * b + 1], none[2 * b + 1] + 0.09f), "little shadow past the pressed edge, way " + way);
            check(near(s[2 * e], none[2 * e] + 0.51f), "more shadow under the lifted one, way " + way);
        }

        final int[][] corners = {{U | L, 0}, {U | R, 1}, {D | R, 2}, {D | L, 3}};
        for (int[] k : corners) {
            final PadTilt t = leaning(k[0]);
            check(near(t.amount(), 1f), "a diagonal leans as far as a straight one");
            t.face(0, 0, 1, c);
            final int n = k[1], f = (n + 2) % 4, p = (n + 1) % 4, q = (n + 3) % 4;
            final double down = Math.hypot(c[2 * n], c[2 * n + 1]), up = Math.hypot(c[2 * f], c[2 * f + 1]);
            check(down < 1.33 && up > 1.45, "toward the corner between the two ways, " + n + ": " + down + " " + up);
            check(near((float) Math.hypot(c[2 * p], c[2 * p + 1]), (float) Math.hypot(c[2 * q], c[2 * q + 1])), "evenly, " + n);
        }
        check(leaning(L | R).amount() == 0f && leaning(U | D).amount() == 0f, "two opposite ways stay flat");

        for (int hz : new int[] {30, 60, 120}) {
            final PadTilt t = new PadTilt();
            long now = 1000;
            float before = 0;
            int frames = 0;
            boolean more = t.step(R, now, false);
            check(t.x() > 0.3f && t.x() < 0.6f, "the first frame shows it, " + hz + " Hz");
            while (more && frames < 200) {
                check(t.x() > before && t.x() <= 1f && t.y() == 0f, "it only goes on toward the press, " + hz + " Hz");
                before = t.x();
                now += 1000 / hz;
                ++frames;
                more = t.step(R, now, false);
            }
            check(t.x() == 1f && now - 1000 >= 80 && now - 1000 <= 170, "there in about a tenth of a second, " + hz + " Hz: " + (now - 1000));
            check(!t.step(R, now + 5000, false) && t.x() == 1f, "a held way asks for no more frames, " + hz + " Hz");

            more = t.step(U, now + 6000, false);
            check(more && t.x() > 0f && t.x() < 1f && t.y() < 0f, "rolls over from one way to the next, " + hz + " Hz");
            now += 6000;
            for (frames = 0; more && frames < 200; ++frames) more = t.step(0, now += 1000 / hz, false);
            check(!more && t.amount() == 0f, "flat again after a release, " + hz + " Hz");
        }

        final PadTilt stall = new PadTilt();
        stall.step(R, 0, false);
        stall.step(R, 10000, false);
        check(stall.x() < 1f, "a stall does not skip the lean");
        stall.step(R, 5000, false);
        check(stall.x() <= 1f && stall.x() > 0f, "a clock that steps back does no harm");
        check(!new PadTilt().step(R, 0, true), "with animations off it leans at once");

        System.out.println("pad_tilt: " + checks + " checks, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }
}
