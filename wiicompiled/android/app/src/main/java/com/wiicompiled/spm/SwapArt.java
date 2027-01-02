package com.wiicompiled.spm;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PathEffect;
import android.graphics.RectF;

/**
 * The pictures on the two swap buttons: a paper person (the hero) or a four-pointed spark (the
 * Pixl), either with two arrows chasing each other round it, or on a small hand of cards. Everything
 * here is drawn solid; TouchPadView fades it.
 */
final class SwapArt {
    private static final int CREAM = Color.rgb(255, 248, 224), BROWN = Color.rgb(58, 40, 34), GOLD = Color.rgb(255, 206, 64),
            GREY = Color.rgb(70, 70, 74), WHITE = Color.WHITE, BLACK = Color.BLACK;
    static final int HERO = Color.rgb(24, 150, 150), PIXL = Color.rgb(214, 84, 146);

    private final float dp;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF box = new RectF();

    SwapArt(float dp) {
        this.dp = dp;
        line.setStyle(Paint.Style.STROKE);
    }

    static int lighter(int colour, float by) {
        return Color.rgb(Math.round(Color.red(colour) + (255 - Color.red(colour)) * by),
                Math.round(Color.green(colour) + (255 - Color.green(colour)) * by),
                Math.round(Color.blue(colour) + (255 - Color.blue(colour)) * by));
    }

    /** What goes on the round button: the picture and its two arrows. */
    void ring(Canvas c, boolean pixl, float x, float y, float r, boolean paper) {
        final int ink = paper ? BROWN : BLACK;
        arrow(c, x, y, r * 0.66f, 200, 345, WHITE, ink, r * 0.055f, r * 0.045f);
        arrow(c, x, y, r * 0.66f, 20, 165, WHITE, ink, r * 0.055f, r * 0.045f);
        picture(c, pixl, x, y, r * 0.36f, ink, r);
    }

    /** The two cards, without the picture on the front one. */
    void cards(Canvas c, boolean pixl, float x, float y, float r, boolean paper, boolean held, PathEffect edge) {
        final int face = paper ? (pixl ? PIXL : HERO) : GREY;
        card(c, x + r * 0.26f, y - r * 0.1f, r * 0.5f, r * 0.7f, 14, lighter(face, 0.45f), paper, held, edge);
        card(c, x - r * 0.16f, y + r * 0.04f, r * 0.56f, r * 0.78f, -7, held ? lighter(face, 0.35f) : face, paper, held, edge);
    }

    /** The front card's picture and the swap badge. */
    void onCards(Canvas c, boolean pixl, float x, float y, float r, boolean paper) {
        final int ink = paper ? BROWN : BLACK;
        c.save();
        c.rotate(-7, x - r * 0.16f, y + r * 0.04f);
        picture(c, pixl, x - r * 0.16f, y + r * 0.04f, r * (pixl ? 0.36f : 0.42f), ink, r);
        c.restore();
        final float bx = x + r * 0.56f, by = y + r * 0.58f, size = r * 0.35f;
        fill.setColor(ink);
        c.drawCircle(bx, by, size, fill);
        fill.setColor(paper ? GOLD : WHITE);
        c.drawCircle(bx, by, size - 1.4f * dp, fill);
        arrow(c, bx, by, r * 0.18f, 200, 350, ink, ink, r * 0.028f, 0);
        arrow(c, bx, by, r * 0.18f, 20, 170, ink, ink, r * 0.028f, 0);
    }

    private void card(Canvas c, float x, float y, float w, float h, float turn, int face, boolean paper, boolean held, PathEffect edge) {
        final float round = w * 0.24f, rim = w * 0.17f;
        c.save();
        c.rotate(turn, x, y);
        if (paper && !held) {
            box.set(x - w + 3 * dp, y - h + 4 * dp, x + w + 3 * dp, y + h + 4 * dp);
            fill.setColor(Color.argb(72, 0, 0, 0));
            c.drawRoundRect(box, round, round, fill);
        }
        box.set(x - w, y - h, x + w, y + h);
        fill.setColor(paper ? CREAM : face);
        c.drawRoundRect(box, round, round, fill);
        line.setColor(paper ? BROWN : WHITE);
        line.setStrokeWidth((paper ? 1.6f : 2f) * dp);
        line.setPathEffect(edge);
        c.drawRoundRect(box, round, round, line);
        line.setPathEffect(null);
        if (paper) {
            box.set(x - w + rim, y - h + rim, x + w - rim, y + h - rim);
            fill.setColor(face);
            c.drawRoundRect(box, w * 0.14f, w * 0.14f, fill);
        }
        c.restore();
    }

    private void picture(Canvas c, boolean pixl, float x, float y, float s, int ink, float r) {
        final float edge = Math.max(1.3f * dp, r * 0.045f);
        line.setColor(ink);
        line.setStrokeWidth(edge * 2);
        fill.setColor(WHITE);
        path.rewind();
        if (pixl) {
            final float size = s * 1.3f;
            for (int n = 0; n < 64; ++n) {
                final double a = Math.PI * n / 32, cos = Math.cos(a), sin = Math.sin(a);
                final float px = (float) (x + cos * cos * cos * size), py = (float) (y + sin * sin * sin * size);
                if (n == 0) path.moveTo(px, py);
                else path.lineTo(px, py);
            }
            path.close();
            c.drawPath(path, line);
            c.drawPath(path, fill);
            return;
        }
        final float wide = 0.62f * s, head = 0.46f * s, hy = y - 0.48f * s;
        path.moveTo(x - wide, y + s);
        for (int n = 0; n <= 18; ++n) {
            final double a = Math.PI + Math.PI * n / 18;
            path.lineTo((float) (x + Math.cos(a) * wide), (float) (y + 0.55f * s + Math.sin(a) * wide));
        }
        path.lineTo(x + wide, y + s);
        path.close();
        c.drawPath(path, line);
        c.drawPath(path, fill);
        fill.setColor(ink);
        c.drawCircle(x, hy, head + edge, fill);
        fill.setColor(WHITE);
        c.drawCircle(x, hy, head, fill);
    }

    /** An arrow bent round (x, y), clockwise from one angle to the other; `edge`: its outline's width. */
    private void arrow(Canvas c, float x, float y, float r, double from, double to, int colour, int ink, float half, float edge) {
        if (edge > 0) bend(c, x, y, r, Math.toRadians(from) - edge / r, Math.toRadians(to), ink, half, edge);
        bend(c, x, y, r, Math.toRadians(from), Math.toRadians(to), colour, half, 0);
    }

    private void bend(Canvas c, float x, float y, float r, double from, double to, int colour, float half, float grow) {
        final int steps = 14;
        final double neck = to - 0.42, barb = neck - grow / r * 0.6, tip = to + grow * 1.7 / r;
        final float out = half + grow, wide = half * 2.6f + grow * 1.6f;
        path.rewind();
        for (int n = 0; n <= steps; ++n) point(x, y, r + out, from + (neck - from) * n / steps, n == 0);
        point(x, y, r + wide, barb, false);
        point(x, y, r, tip, false);
        point(x, y, r - wide, barb, false);
        for (int n = steps; n >= 0; --n) point(x, y, r - out, from + (neck - from) * n / steps, false);
        path.close();
        fill.setColor(colour);
        c.drawPath(path, fill);
    }

    private void point(float x, float y, float r, double a, boolean first) {
        final float px = (float) (x + Math.cos(a) * r), py = (float) (y + Math.sin(a) * r);
        if (first) path.moveTo(px, py);
        else path.lineTo(px, py);
    }
}
