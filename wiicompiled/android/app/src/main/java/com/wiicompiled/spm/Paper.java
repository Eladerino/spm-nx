package com.wiicompiled.spm;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;

/**
 * What the start screen is made of: a ruled notebook page, and the cards and buttons cut out of
 * paper that lie on it (the same cream, ink and wobbly edge as the Paper look's buttons).
 */
final class Paper extends Drawable {
    static final int PAGE = Color.rgb(250, 241, 214), CREAM = Color.rgb(255, 250, 234), INK = Color.rgb(58, 40, 34),
            FAINT = Color.rgb(112, 92, 80), RED = Color.rgb(214, 60, 46), BLUE = Color.rgb(44, 112, 196),
            GREEN = Color.rgb(46, 138, 68), YELLOW = Color.rgb(255, 214, 92);
    private static final int RULE = Color.argb(56, 120, 168, 214), MARGIN = Color.argb(90, 214, 84, 72);

    private final float dp, radius;
    private final int colour, seed;
    private final boolean page, button;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path cut = new Path();
    private boolean pressed;

    private Paper(float dp, float radius, int colour, int seed, boolean page, boolean button) {
        this.dp = dp;
        this.radius = radius * dp;
        this.colour = colour;
        this.seed = seed;
        this.page = page;
        this.button = button;
        line.setStyle(Paint.Style.STROKE);
    }

    static Paper page(float dp) { return new Paper(dp, 0, PAGE, 0, true, false); }

    /** A cut-out with rounded corners. A button goes down onto its shadow while it is pressed. */
    static Paper card(float dp, float radius, int colour, int seed) { return new Paper(dp, radius, colour, seed, false, false); }
    static Paper button(float dp, int colour, int seed) { return new Paper(dp, 14, colour, seed, false, true); }

    @Override
    public void draw(Canvas c) {
        final Rect b = getBounds();
        if (page) {
            fill.setColor(colour);
            c.drawRect(b.left, b.top, b.right, b.bottom, fill);
            line.setStrokeWidth(1.2f * dp);
            line.setColor(RULE);
            for (float y = b.top + 28 * dp; y < b.bottom; y += 28 * dp) c.drawLine(b.left, y, b.right, y, line);
            line.setColor(MARGIN);
            c.drawLine(b.left + 12 * dp, b.top, b.left + 12 * dp, b.bottom, line);
            return;
        }
        // Room for the shadow on the right and below, so nothing is drawn outside the view.
        final float drop = pressed ? 2 * dp : 0, edge = 1.5f * dp;
        final float l = b.left + edge, t = b.top + edge, r = b.right - 4 * dp, d = b.bottom - 5 * dp;
        if (!pressed) {
            outline(l + 2.5f * dp, t + 3.5f * dp, r + 2.5f * dp, d + 3.5f * dp);
            fill.setColor(Color.argb(60, 0, 0, 0));
            c.drawPath(cut, fill);
        }
        outline(l + drop, t + drop, r + drop, d + drop);
        fill.setColor(colour);
        c.drawPath(cut, fill);
        if (pressed) {
            fill.setColor(Color.argb(40, 255, 255, 255));
            c.drawPath(cut, fill);
        }
        line.setStrokeWidth((button ? 2f : 1.6f) * dp);
        line.setColor(INK);
        c.drawPath(cut, line);
    }

    /** A rounded box whose edges stray by up to a dp and a bit, as scissors leave them. */
    private void outline(float l, float t, float r, float b) {
        final float round = Math.min(radius, Math.min(r - l, b - t) / 2);
        cut.rewind();
        boolean first = true;
        for (int corner = 0; corner < 4; ++corner) {
            final float cx = corner == 0 || corner == 3 ? r - round : l + round, cy = corner < 2 ? b - round : t + round;
            for (int n = 0; n <= 6; ++n) {
                final double a = Math.PI / 2 * (corner + n / 6.0);
                final double stray = dp * 0.6 * Math.sin(seed * 1.7 + 3 * a);
                final float x = (float) (cx + Math.cos(a) * (round + stray)), y = (float) (cy + Math.sin(a) * (round + stray));
                if (first) cut.moveTo(x, y);
                else cut.lineTo(x, y);
                first = false;
            }
        }
        cut.close();
    }

    @Override public boolean isStateful() { return button; }

    @Override
    protected boolean onStateChange(int[] state) {
        boolean down = false;
        for (int s : state) down |= s == android.R.attr.state_pressed || s == android.R.attr.state_focused;
        if (!button || down == pressed) return false;
        pressed = down;
        invalidateSelf();
        return true;
    }

    @Override public void setAlpha(int alpha) {}
    @Override public void setColorFilter(ColorFilter filter) {}
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
