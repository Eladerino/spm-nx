/*
 * GPL-3.0. The on-screen controls' layout editor, joystick area and floating joystick are Dan's
 * design, from Phantom Tracks (DsPad.java), used with his leave and credited in the README; how
 * they are drawn and fed here follows JSRF Encore's TouchPadView.java.
 */
package com.wiicompiled.spm;

import android.animation.ValueAnimator;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Insets;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

import java.util.Arrays;

/**
 * The on-screen Wii Remote, over the game: PadModel decides what every finger does, this draws it
 * and hands it the fingers. While one of the game's own menus takes touches (the Options menu, the
 * swap ring, the start screen) nothing is drawn and every finger goes to that menu.
 */
final class TouchPadView extends View implements PadModel.Out, PadModel.Store {
    interface Listener {
        /** PadModel's bits (VirtualRemote::TouchButton), SHAKE, and how far the stick is pushed across. */
        void onPad(int buttons, boolean shake, float stickX);
        /** The stick's whole vector for analog movement; (0, 0) while the pad is a D-pad. */
        void onMove(float x, float y);
        void onAim(float x, float y, boolean down);
        void onMenuButton();
        void onSwap(boolean pixl);
        /** A finger while a menu is up. phase: 0 down, 1 move, 2 up, 3 cancelled. */
        void onMenuTouch(int id, int phase, float x, float y);
        void onInsets(float left, float right);
    }

    private static final float[] OPACITY = {0.85f, 0.6f, 0.4f, 0.25f};
    /* What each button is called: the Wii Remote's own name, as the game's prompts show it, and what it does. */
    private static final String[] NAME = {"", "2", "1", "A", "SHAKE", "", "", "−", "+", ""};
    private static final String[] DOES = {"", "jump", "Pixl", "flip", "", "", "", "", "", ""};
    private static final String[] TOOLS = {"Smaller", "Bigger", "Hide / show", "Reset all", "Done"};
    private static final int INK = Color.rgb(70, 70, 74), WHITE = Color.WHITE, PICKED = Color.rgb(255, 224, 92);
    /* The Paper look: discs cut out of cream paper, one colour for each control, brown ink. */
    private static final int PAPER = Color.rgb(255, 248, 224), BROWN = Color.rgb(58, 40, 34), KNOB = Color.rgb(240, 132, 52);
    /* The Paper D-pad's recessed inner well: warm cream base, lighter top band, tan edge, soft shadow. */
    private static final int DPAD_FACE = Color.rgb(247, 236, 203), DPAD_TOP = Color.rgb(255, 251, 236),
            DPAD_EDGE = Color.rgb(204, 182, 148);
    private static final float[] DPAD_SH_OFF = {0.020f, 0.013f, 0.007f},
            DPAD_SH_WIDTH = {0.072f, 0.044f, 0.024f};
    private static final int[] DPAD_SH_ALPHA = {12, 18, 26};
    /* Subtle hand-cut corner offsets and edge bows for the twelve-corner cross, in shares of r. */
    private static final float[][] DPAD_BOW = {
        {0f, -0.018f}, {0.010f, 0f}, {0f, -0.008f}, {0.022f, 0f}, {0f, 0.008f}, {0.008f, 0f},
        {0f, 0.016f}, {-0.010f, 0f}, {0f, 0.008f}, {-0.022f, 0f}, {0f, -0.008f}, {-0.008f, 0f}
    };
    private static final int[] DPAD_BITS = {PadModel.RIGHT, PadModel.DOWN, PadModel.LEFT, PadModel.UP};
    private static final int[] COLOUR = {0, Color.rgb(226, 72, 56), Color.rgb(56, 128, 214), Color.rgb(64, 164, 84),
            Color.rgb(246, 184, 38), SwapArt.HERO, SwapArt.PIXL, 0, 0, 0};

    private final Listener listener;
    private final PadModel pad = new PadModel(this, this);
    private final SharedPreferences layouts;
    private final float dp;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final DashPathEffect dashes;
    private final SwapArt art;
    private final RectF box = new RectF();
    private final Path arrow = new Path(), cut = new Path(), inset = new Path();
    private final float[][] dpadPts = new float[12][2];
    /* The Paper D-pad's lean toward the held ways, and the square it bends, kept so a frame allocates nothing. */
    private final PadTilt tilt = new PadTilt();
    private final Matrix lean = new Matrix();
    private final float[] flat = new float[8], bent = new float[8];
    private TouchSettings set = new TouchSettings();
    private boolean menu;
    private float insetL, insetR;
    private int sentButtons;
    private boolean sentShake;
    private float sentStick;
    private float sentMoveX, sentMoveY;

    TouchPadView(Context context, Listener listener) {
        super(context);
        this.listener = listener;
        dp = context.getResources().getDisplayMetrics().density;
        layouts = context.getSharedPreferences("touch_layout", Context.MODE_PRIVATE);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create("sans-serif-rounded", Typeface.BOLD));
        art = new SwapArt(dp);
        dashes = new DashPathEffect(new float[] {6 * dp, 5 * dp}, 0);
        setHapticFeedbackEnabled(true);
        setFocusable(false);
    }

    // ---- what the activity sets --------------------------------------------------------------

    void settings(TouchSettings s) {
        set = s;
        pad.settings(s);
        changed();
    }

    /** False: only the menu button (a controller is connected, or the controls are off). */
    void showControls(boolean show) {
        pad.showControls(show);
        changed();
    }

    /** One of the game's menus takes every touch, or has gone again. */
    void setMenu(boolean up) {
        if (up == menu) return;
        menu = up;
        release();
    }

    void edit(int mode) {
        text.setTextSize(15 * dp);
        final float[] widths = new float[TOOLS.length];
        for (int t = 0; t < TOOLS.length; ++t) widths[t] = text.measureText(TOOLS[t]) + 32 * dp;
        pad.edit(mode);
        pad.toolSizes(widths, 48 * dp);
        changed();
    }

    boolean editing() { return pad.mode() != PadModel.PLAY; }

    /** Back while editing: Done. */
    void stopEditing() { edit(PadModel.PLAY); }

    /** Lets go of everything (a dialog, a menu or another app took the screen). */
    void release() {
        pad.release();
        changed();
    }

    // ---- PadModel's side ---------------------------------------------------------------------

    @Override public void buzz() {
        if (set.on(TouchSettings.VIBRATE)) performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
    }
    @Override public void menu() { listener.onMenuButton(); }
    @Override public void swap(boolean pixl) { listener.onSwap(pixl); }
    @Override public void aim(float x, float y, boolean down) { listener.onAim(x, y, down); }
    @Override public void editorClosed() { invalidate(); }

    @Override public String get(String key) { return layouts.getString(key, null); }
    @Override public void put(String key, String value) {
        if (value == null) layouts.edit().remove(key).apply();
        else layouts.edit().putString(key, value).apply();
    }

    private final Runnable shakeOver = this::changed;

    /** Tells the game what is held now, and draws it. */
    private void changed() {
        final int buttons = pad.buttons();
        final boolean shake = pad.shaking(SystemClock.uptimeMillis());
        final float x = pad.stickX();
        if (buttons != sentButtons || shake != sentShake || x != sentStick) {
            sentButtons = buttons;
            sentShake = shake;
            sentStick = x;
            listener.onPad(buttons, shake, x);
        }
        final float mx = pad.moveX();
        final float my = pad.moveY();
        if (mx != sentMoveX || my != sentMoveY) {
            sentMoveX = mx;
            sentMoveY = my;
            listener.onMove(mx, my);
        }
        removeCallbacks(shakeOver);
        if (shake && !pad.held(PadModel.SHAKE)) postDelayed(shakeOver, 20);
        invalidate();
    }

    // ---- the view ----------------------------------------------------------------------------

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        final Insets cut = insets.getInsets(WindowInsets.Type.displayCutout());
        if (cut.left != insetL || cut.right != insetR) {
            insetL = cut.left;
            insetR = cut.right;
            layout(getWidth(), getHeight());
        }
        return super.onApplyWindowInsets(insets);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        super.onSizeChanged(w, h, oldW, oldH);
        layout(w, h);
    }

    private void layout(int w, int h) {
        if (w <= 0 || h <= 0) return;
        pad.resize(w, h, dp, insetL, insetR);
        listener.onInsets(insetL / w, insetR / w);
        // A thumb that starts at the edge is on the stick, not the system's Back gesture (Android
        // lets an app keep 200 dp of each side).
        final int top = (int) (h - 200 * dp);
        setSystemGestureExclusionRects(Arrays.asList(new Rect(0, top, w / 4, h), new Rect(w - w / 4, top, w, h)));
        changed();
    }

    @Override
    @SuppressWarnings("ClickableViewAccessibility")
    public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked(), i = e.getActionIndex();
        final long now = e.getEventTime();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                if (action == MotionEvent.ACTION_DOWN) requestUnbufferedDispatch(e);
                if (menu) menuTouch(e, i, 0);
                else pad.down(e.getPointerId(i), e.getX(i), e.getY(i), now);
                break;
            case MotionEvent.ACTION_MOVE:
                for (int p = 0; p < e.getPointerCount(); ++p) {
                    if (menu) menuTouch(e, p, 1);
                    else pad.move(e.getPointerId(p), e.getX(p), e.getY(p), now);
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                // A palm the system took back is no press.
                final boolean cancelled = (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
                if (menu) menuTouch(e, i, cancelled ? 3 : 2);
                else pad.up(e.getPointerId(i), e.getX(i), e.getY(i), cancelled);
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                for (int p = 0; p < e.getPointerCount(); ++p) {
                    if (menu) menuTouch(e, p, 3);
                    else pad.up(e.getPointerId(p), e.getX(p), e.getY(p), true);
                }
                break;
            default:
                return super.onTouchEvent(e);
        }
        changed();
        return true;
    }

    private void menuTouch(MotionEvent e, int i, int phase) {
        listener.onMenuTouch(e.getPointerId(i), phase, e.getX(i) / Math.max(1, getWidth()), e.getY(i) / Math.max(1, getHeight()));
    }

    // ---- drawing -----------------------------------------------------------------------------

    @Override
    protected void onDraw(Canvas c) {
        if (menu) return;
        final int mode = pad.mode();
        if (mode == PadModel.EDIT_AREA) {
            drawArea(c);
            return;
        }
        final boolean edit = mode == PadModel.EDIT_LAYOUT;
        if (edit) c.drawColor(Color.argb(110, 0, 0, 0));
        final float strength = edit ? 1f : OPACITY[set.get(TouchSettings.OPACITY)];
        for (int i = 0; i < PadModel.COUNT; ++i) {
            if (edit) drawControl(c, i, pad.hidden(i) ? 0.4f : strength, pad.hidden(i));
            else if (pad.shown(i)) drawControl(c, i, strength, false);
        }
        if (!edit) return;
        final int picked = pad.picked();
        if (picked >= 0) {
            line.setPathEffect(null);
            line.setColor(PICKED);
            line.setStrokeWidth(3 * dp);
            final float rx = pad.halfW(picked) + 6 * dp, ry = pad.halfH(picked) + 6 * dp, r = Math.min(rx, ry);
            box.set(pad.x(picked) - rx, pad.y(picked) - ry, pad.x(picked) + rx, pad.y(picked) + ry);
            c.drawRoundRect(box, r, r, line);
        }
        if (pad.dragging()) return;  // (the tools step aside, so a button can go anywhere)
        drawTools(c, PadModel.T_SMALLER, picked < 0 ? "Drag a button to move it, or tap it to pick it."
                : "Drag to move it. Pinch, or tap Smaller and Bigger, to size it.");
    }

    private static int fade(int colour, float a) {
        return Color.argb(Math.round(255 * Math.max(0f, Math.min(1f, a))), Color.red(colour), Color.green(colour), Color.blue(colour));
    }

    private void write(Canvas c, String s, float x, float y, float size, float a) { write(c, s, x, y, size, a, false); }

    /** `dark`: ink on a lit button, where white would vanish. */
    private void write(Canvas c, String s, float x, float y, float size, float a, boolean dark) {
        text.setTextSize(size);
        final float at = y - (text.ascent() + text.descent()) / 2f;
        if (!dark) {
            text.setStyle(Paint.Style.STROKE);  // (an edge, so it reads over a white picture too)
            text.setStrokeWidth(size * 0.16f);
            text.setColor(fade(Color.BLACK, a * 0.6f));
            c.drawText(s, x, at, text);
        }
        text.setStyle(Paint.Style.FILL);
        text.setColor(fade(dark ? Color.BLACK : WHITE, a));
        c.drawText(s, x, at, text);
    }

    private static boolean swaps(int i) { return i == PadModel.HERO || i == PadModel.PIXL; }

    /** Everything drawn on `c` until restoreToCount is faded as one. */
    private int layer(Canvas c, float x, float y, float w, float h, float a) {
        final float room = 8 * dp;
        box.set(x - w * 1.2f - room, y - h * 1.2f - room, x + w * 1.2f + room, y + h * 1.2f + room);
        return c.saveLayerAlpha(box, Math.round(255 * a));
    }

    /** A swap button as two small cards, in either look. */
    private void drawCards(Canvas c, int i, float strength, boolean dashed) {
        final boolean held = !editing() && pad.held(i), paper = set.get(TouchSettings.LOOK) == 1, pixl = i == PadModel.PIXL;
        final float r = Math.min(pad.halfW(i), pad.halfH(i));
        final float x = pad.x(i) + (held && paper ? 2 * dp : 0), y = pad.y(i) + (held && paper ? 2.5f * dp : 0);
        int layer = layer(c, x, y, r, r, strength);
        art.cards(c, pixl, x, y, r, paper, held, dashed ? dashes : null);
        c.restoreToCount(layer);
        layer = layer(c, x, y, r, r, Math.min(1f, strength + 0.3f));
        art.onCards(c, pixl, x, y, r, paper);
        c.restoreToCount(layer);
    }

    private void drawControl(Canvas c, int i, float strength, boolean dashed) {
        if (swaps(i) && set.get(TouchSettings.SWAP_LOOK) == 1) {
            drawCards(c, i, strength, dashed);
            return;
        }
        if (set.get(TouchSettings.LOOK) == 1) {
            drawPaper(c, i, strength, dashed);
            return;
        }
        final boolean held = !editing() && pad.held(i);
        // Letters and rings stay readable where the plate is faint.
        final float ink = Math.min(1f, strength + 0.3f);
        final float w = pad.halfW(i), h = pad.halfH(i);
        final float x = i == PadModel.STICK ? pad.stickCentreX() : pad.x(i), y = i == PadModel.STICK ? pad.stickCentreY() : pad.y(i);
        fill.setColor(fade(held && i != PadModel.STICK ? WHITE : INK, strength * (held ? 0.75f : 0.6f)));
        line.setColor(fade(WHITE, ink));
        line.setStrokeWidth(2 * dp);
        line.setPathEffect(dashed ? dashes : null);
        if (i == PadModel.STICK && pad.dpad()) {
            drawDpad(c, x, y, w, ink);
        } else {
            box.set(x - w, y - h, x + w, y + h);
            final float r = Math.min(w, h);
            c.drawRoundRect(box, r, r, fill);
            c.drawRoundRect(box, r, r, line);
        }
        line.setPathEffect(null);
        if (i == PadModel.STICK) {
            if (pad.dpad()) return;
            final float kx = x + pad.stickX() * w * 0.75f, ky = y + pad.stickY() * w * 0.75f;
            fill.setColor(fade(WHITE, strength + 0.1f));
            c.drawCircle(kx, ky, w * 0.46f, fill);
        } else if (i == PadModel.MENU) {
            line.setStrokeWidth(Math.max(2f, h * 0.16f));
            for (int n = -1; n <= 1; ++n) c.drawLine(x - w * 0.42f, y + n * h * 0.34f, x + w * 0.42f, y + n * h * 0.34f, line);
        } else if (swaps(i)) {
            final int layer = layer(c, x, y, w, h, ink);
            art.ring(c, i == PadModel.PIXL, x, y, Math.min(w, h), false);
            c.restoreToCount(layer);
        } else if (DOES[i].isEmpty()) {
            write(c, NAME[i], x, y, h * (NAME[i].length() > 1 ? 0.8f : 1.2f), ink, held);
        } else {
            write(c, NAME[i], x, y - h * 0.14f, h * 0.8f, ink, held);
            write(c, DOES[i], x, y + h * 0.5f, h * 0.32f, ink, held);
        }
    }

    private void cross(float x, float y, float r) {
        final float arm = r * 0.36f;
        arrow.rewind();
        arrow.moveTo(x - arm, y - r);
        final float[][] corners = {{arm, -r}, {arm, -arm}, {r, -arm}, {r, arm}, {arm, arm}, {arm, r}, {-arm, r}, {-arm, arm},
                {-r, arm}, {-r, -arm}, {-arm, -arm}};
        for (float[] p : corners) arrow.lineTo(x + p[0], y + p[1]);
        arrow.close();
    }

    private void drawDpad(Canvas c, float x, float y, float r, float ink) {
        cross(x, y, r);
        c.drawPath(arrow, fill);
        c.drawPath(arrow, line);
        drawWays(c, x, y, r, 0.84f, 0.58f, 0.18f, fade(WHITE, ink), fade(PICKED, ink));
    }

    /** Four arrow heads, `tip` and `foot` of the way out; the held ones in `lit`. */
    private void drawWays(Canvas c, float x, float y, float r, float tip, float foot, float half, int colour, int lit) {
        final int held = pad.dpad() ? pad.dpadHeld() : 0;
        final int[] bits = {PadModel.RIGHT, PadModel.DOWN, PadModel.LEFT, PadModel.UP};
        for (int way = 0; way < 4; ++way) {
            c.save();
            c.rotate(way * 90, x, y);
            arrow.rewind();
            arrow.moveTo(x + r * tip, y);
            arrow.lineTo(x + r * foot, y - r * half);
            arrow.lineTo(x + r * foot, y + r * half);
            arrow.close();
            fill.setColor((held & bits[way]) != 0 ? lit : colour);
            c.drawPath(arrow, fill);
            c.restore();
        }
    }

    // ---- the Paper look ----

    /** A disc or a pill as scissors leave it: never quite round. `seed` makes each one its own. */
    private Path cutOut(float x, float y, float rx, float ry, int seed) {
        final float r = Math.min(rx, ry);
        cut.rewind();
        for (int n = 0; n < 72; ++n) {
            final double a = Math.PI * n / 36, wobble = 1 + 0.012 * Math.sin(5 * a + seed) + 0.009 * Math.sin(9 * a + seed * 2.1);
            final float px = (float) (x + Math.signum(Math.round(100 * Math.cos(a))) * (rx - r) + Math.cos(a) * r * wobble);
            final float py = (float) (y + Math.signum(Math.round(100 * Math.sin(a))) * (ry - r) + Math.sin(a) * r * wobble);
            if (n == 0) cut.moveTo(px, py);
            else cut.lineTo(px, py);
        }
        cut.close();
        return cut;
    }

    /** One solid piece: its shadow, the cream paper and, inside it, `colour` (0: the paper alone). */
    private void piece(Canvas c, float x, float y, float rx, float ry, int colour, int seed, boolean held, boolean dashed) {
        if (!held) {
            fill.setColor(Color.argb(72, 0, 0, 0));
            c.drawPath(cutOut(x + 3 * dp, y + 4 * dp, rx, ry, seed), fill);
        }
        cutOut(x, y, rx, ry, seed);
        fill.setColor(PAPER);
        c.drawPath(cut, fill);
        line.setColor(BROWN);
        line.setStrokeWidth(1.6f * dp);
        line.setPathEffect(dashed ? dashes : null);
        c.drawPath(cut, line);
        line.setPathEffect(null);
        if (colour == 0) return;
        final float rim = Math.min(rx, ry) * 0.13f;
        final int shown = held ? SwapArt.lighter(colour, 0.35f) : colour;
        cutOut(x, y, rx - rim, ry - rim, seed + 1);
        fill.setColor(shown);
        c.drawPath(cut, fill);
        c.save();
        c.clipPath(cut);
        fill.setColor(SwapArt.lighter(shown, 0.22f));  // (the light falls on the top of it)
        c.drawRect(x - rx, y - ry, x + rx, y - ry * 0.14f, fill);
        c.restore();
    }

    private void letters(Canvas c, String s, float x, float y, float size, float a) {
        text.setTextSize(size);
        final float at = y - (text.ascent() + text.descent()) / 2f;
        text.setStyle(Paint.Style.STROKE);
        text.setStrokeWidth(size * 0.2f);
        text.setColor(fade(BROWN, a));
        c.drawText(s, x, at, text);
        text.setStyle(Paint.Style.FILL);
        text.setColor(fade(WHITE, a));
        c.drawText(s, x, at, text);
    }

    private void drawPaper(Canvas c, int i, float strength, boolean dashed) {
        final boolean held = !editing() && pad.held(i);
        final float ink = Math.min(1f, strength + 0.3f), w = pad.halfW(i), h = pad.halfH(i);
        final boolean stick = i == PadModel.STICK;
        float x = stick ? pad.stickCentreX() : pad.x(i), y = stick ? pad.stickCentreY() : pad.y(i);
        // The pieces are drawn solid on a layer of their own and the layer is faded as one, so the
        // Opacity setting never shows a shadow or a rim through the paper on top of it.
        int layer = layer(c, x, y, w, h, strength);
        if (stick) drawPaperStick(c, x, y, w, dashed);
        else {
            // A pressed button goes down onto its shadow.
            if (held) {
                x += 2 * dp;
                y += 2.5f * dp;
            }
            piece(c, x, y, w, h, COLOUR[i], i * 7, held, dashed);
            if (held && COLOUR[i] == 0) {
                fill.setColor(fade(BROWN, 0.25f));
                c.drawPath(cut, fill);
            }
        }
        c.restoreToCount(layer);
        if (stick) return;
        if (COLOUR[i] == 0) {  // −, + and the menu: ink on the paper
            line.setColor(fade(BROWN, ink));
            line.setStrokeWidth(Math.max(2f, h * (i == PadModel.MENU ? 0.16f : 0.2f)));
            if (i == PadModel.MENU) {
                for (int n = -1; n <= 1; ++n) c.drawLine(x - w * 0.42f, y + n * h * 0.34f, x + w * 0.42f, y + n * h * 0.34f, line);
            } else {
                c.drawLine(x - w * 0.4f, y, x + w * 0.4f, y, line);
                if (i == PadModel.PLUS) c.drawLine(x, y - h * 0.4f, x, y + h * 0.4f, line);
            }
        } else if (swaps(i)) {
            layer = layer(c, x, y, w, h, ink);
            art.ring(c, i == PadModel.PIXL, x, y, Math.min(w, h), true);
            c.restoreToCount(layer);
        } else if (DOES[i].isEmpty()) {
            letters(c, NAME[i], x, y, h * 0.8f, ink);
        } else {
            letters(c, NAME[i], x, y - h * 0.14f, h * 0.82f, ink);
            letters(c, DOES[i], x, y + h * 0.48f, h * 0.31f, ink);
        }
    }

    private void drawPaperStick(Canvas c, float x, float y, float r, boolean dashed) {
        line.setColor(BROWN);
        line.setStrokeWidth(1.6f * dp);
        if (pad.dpad()) {
            drawPaperDpad(c, x, y, r, dashed);
            return;
        }
        // The base is thin paper: the game shows through it, more than through the knob.
        cutOut(x, y, r, r, 3);
        fill.setColor(fade(PAPER, 0.55f));
        c.drawPath(cut, fill);
        line.setPathEffect(dashed ? dashes : null);
        c.drawPath(cut, line);
        line.setPathEffect(dashes);
        line.setColor(fade(BROWN, 0.47f));
        box.set(x - r * 0.84f, y - r * 0.84f, x + r * 0.84f, y + r * 0.84f);
        c.drawRoundRect(box, r, r, line);
        line.setPathEffect(null);
        drawWays(c, x, y, r, 0.74f, 0.58f, 0.1f, fade(BROWN, 0.6f), 0);
        piece(c, x + pad.stickX() * r * 0.75f, y + pad.stickY() * r * 0.75f, r * 0.44f, r * 0.44f, KNOB, 5, false, false);
    }

    /** A hand-cut cross with softly rounded corners and slightly bowed arm edges. */
    private Path handCutCross(Path out, float x, float y, float r, float rim) {
        final float arm = r * 0.365f - rim, tip = r - rim;
        final float cr = Math.max(1f, r * 0.036f - rim * 0.10f), er = Math.max(1f, r * 0.048f);
        final float[][] p = dpadPts;
        p[0][0] = -arm;                 p[0][1] = -tip + r * 0.008f;
        p[1][0] = arm;                  p[1][1] = -tip - r * 0.010f;
        p[2][0] = arm;                  p[2][1] = -arm;
        p[3][0] = tip + r * 0.008f;     p[3][1] = -arm;
        p[4][0] = tip - r * 0.006f;     p[4][1] = arm;
        p[5][0] = arm;                  p[5][1] = arm;
        p[6][0] = arm - r * 0.006f;     p[6][1] = tip;
        p[7][0] = -arm - r * 0.004f;    p[7][1] = tip - r * 0.008f;
        p[8][0] = -arm;                 p[8][1] = arm;
        p[9][0] = -tip - r * 0.010f;    p[9][1] = arm + r * 0.008f;
        p[10][0] = -tip + r * 0.006f;   p[10][1] = -arm - r * 0.006f;
        p[11][0] = -arm;                p[11][1] = -arm;

        out.rewind();
        final int n = p.length;
        float lastX = 0f, lastY = 0f;
        for (int i = 0; i < n; ++i) {
            final float[] prev = p[(i + n - 1) % n], curr = p[i], next = p[(i + 1) % n];
            final float rad = (i % 3) == 2 ? er : cr;
            final float v1x = curr[0] - prev[0], v1y = curr[1] - prev[1];
            final float l1 = (float) Math.hypot(v1x, v1y);
            final float v2x = next[0] - curr[0], v2y = next[1] - curr[1];
            final float l2 = (float) Math.hypot(v2x, v2y);
            final float a1x = curr[0] - v1x / l1 * rad, a1y = curr[1] - v1y / l1 * rad;
            final float a2x = curr[0] + v2x / l2 * rad, a2y = curr[1] + v2y / l2 * rad;
            if (i == 0) {
                out.moveTo(x + a1x, y + a1y);
            } else {
                final float[] b = DPAD_BOW[i - 1];
                out.quadTo(x + (lastX + a1x) * 0.5f + b[0] * r, y + (lastY + a1y) * 0.5f + b[1] * r,
                        x + a1x, y + a1y);
            }
            out.quadTo(x + curr[0], y + curr[1], x + a2x, y + a2y);
            lastX = a2x;
            lastY = a2y;
        }
        final float[] prev0 = p[n - 1], curr0 = p[0], b0 = DPAD_BOW[n - 1];
        final float v1x = curr0[0] - prev0[0], v1y = curr0[1] - prev0[1];
        final float l1 = (float) Math.hypot(v1x, v1y);
        final float endX = curr0[0] - v1x / l1 * cr, endY = curr0[1] - v1y / l1 * cr;
        out.quadTo(x + (lastX + endX) * 0.5f + b0[0] * r, y + (lastY + endY) * 0.5f + b0[1] * r,
                x + endX, y + endY);
        out.close();
        return out;
    }

    /** The Paper D-pad: wobbly cut-paper cross, recessed well with top-left shade, outlined knob-orange held arrows, leaning toward what is held. */
    private void drawPaperDpad(Canvas c, float x, float y, float r, boolean dashed) {
        final int heldBits = editing() ? 0 : pad.dpadHeld();
        if (tilt.step(heldBits, SystemClock.uptimeMillis(), !ValueAnimator.areAnimatorsEnabled())) postInvalidateOnAnimation();
        // Its middle goes down a little too: half of what a pressed button does.
        final float midX = x + dp * tilt.amount(), midY = y + 1.25f * dp * tilt.amount();
        for (int n = 0; n < 4; ++n) {
            flat[2 * n] = x + r * PadTilt.cornerX(n);
            flat[2 * n + 1] = y + r * PadTilt.cornerY(n);
        }
        c.save();
        tilt.shadow(midX, midY, r, 3 * dp, 4 * dp, bent);
        lean.setPolyToPoly(flat, 0, bent, 0, 4);
        c.concat(lean);
        fill.setColor(Color.argb(72, 0, 0, 0));
        c.drawPath(handCutCross(cut, x, y, r, 0f), fill);
        c.restore();
        c.save();
        tilt.face(midX, midY, r, bent);
        lean.setPolyToPoly(flat, 0, bent, 0, 4);
        c.concat(lean);
        final float rim = r * 0.074f;
        handCutCross(cut, x, y, r, 0f);
        handCutCross(inset, x, y, r, rim);
        fill.setColor(PAPER);
        c.drawPath(cut, fill);
        c.save();
        c.clipPath(inset);
        fill.setColor(DPAD_FACE);
        c.drawPath(inset, fill);
        fill.setColor(DPAD_TOP);
        c.drawRect(x - r, y - r, x + r, y - r * 0.12f, fill);
        line.setPathEffect(null);
        line.setStrokeJoin(Paint.Join.ROUND);
        for (int s = 0; s < DPAD_SH_OFF.length; ++s) {
            final float off = r * DPAD_SH_OFF[s];
            c.save();
            c.translate(off, off * 1.15f);
            line.setColor(Color.argb(DPAD_SH_ALPHA[s], 105, 76, 48));
            line.setStrokeWidth(r * DPAD_SH_WIDTH[s]);
            c.drawPath(inset, line);
            c.restore();
        }
        c.restore();
        line.setColor(DPAD_EDGE);
        line.setStrokeWidth(Math.max(1f * dp, r * 0.022f));
        c.drawPath(inset, line);
        // The light is at the top left: leaning that way the paper catches it, the other way it dims.
        final float lit = -(tilt.x() * 0.6f + tilt.y() * 0.8f);
        fill.setColor(lit > 0 ? Color.argb(Math.round(60 * lit), 255, 255, 255) : Color.argb(Math.round(-28 * lit), 58, 40, 34));
        c.drawPath(cut, fill);
        line.setColor(BROWN);
        line.setStrokeWidth(Math.max(1.6f * dp, r * 0.026f));
        line.setPathEffect(dashed ? dashes : null);
        c.drawPath(cut, line);
        line.setPathEffect(null);
        drawPaperWays(c, x, y, r, heldBits);
        c.restore();
        line.setStrokeJoin(Paint.Join.MITER);
    }

    private void drawPaperWays(Canvas c, float x, float y, float r, int held) {
        final float tip = r * 0.835f, foot = r * 0.510f, half = r * 0.210f;
        line.setColor(BROWN);
        line.setStrokeWidth(Math.max(1.2f * dp, r * 0.022f));
        line.setPathEffect(null);
        line.setStrokeJoin(Paint.Join.ROUND);
        for (int way = 0; way < 4; ++way) {
            c.save();
            c.rotate(way * 90, x, y);
            arrow.rewind();
            arrow.moveTo(x + tip, y);
            arrow.lineTo(x + foot, y - half);
            arrow.lineTo(x + foot, y + half);
            arrow.close();
            fill.setColor((held & DPAD_BITS[way]) != 0 ? KNOB : BROWN);
            c.drawPath(arrow, fill);
            c.drawPath(arrow, line);
            c.restore();
        }
    }

    private void drawArea(Canvas c) {
        c.drawColor(Color.argb(110, 0, 0, 0));
        final float[] a = pad.areaBox();
        fill.setColor(fade(PICKED, 0.28f));
        c.drawRect(a[0], a[1], a[2], a[3], fill);
        final float grip = 20 * dp, middle = (a[1] + a[3]) / 2f;
        fill.setColor(PICKED);
        for (float x : new float[] {a[0], a[2]}) {
            c.drawRect(x - 2 * dp, a[1], x + 2 * dp, a[3], fill);
            c.drawCircle(Math.max(grip, Math.min(getWidth() - grip, x)), middle, grip, fill);
        }
        drawTools(c, PadModel.T_RESET, "Drag the two edges. The stick starts wherever your thumb lands between them.");
    }

    private void drawTools(Canvas c, int first, String say) {
        final float[] top = pad.tool(first);
        text.setTextSize(15 * dp);
        final float w = text.measureText(say) / 2f + 14 * dp, y = top[1] - 22 * dp;
        box.set(getWidth() / 2f - w, y - 14 * dp, getWidth() / 2f + w, y + 14 * dp);
        fill.setColor(Color.argb(200, 24, 24, 30));
        c.drawRoundRect(box, 14 * dp, 14 * dp, fill);
        write(c, say, getWidth() / 2f, y, 15 * dp, 1f);
        for (int t = first; t < TOOLS.length; ++t) {
            final float[] r = pad.tool(t);
            final boolean idle = first == PadModel.T_SMALLER && t <= PadModel.T_HIDE
                    && (pad.picked() < 0 || (t == PadModel.T_HIDE && pad.picked() == PadModel.MENU));
            box.set(r[0], r[1], r[2], r[3]);
            fill.setColor(pad.toolHeld() == t ? Color.rgb(110, 110, 120) : Color.rgb(48, 48, 56));
            fill.setAlpha(idle ? 110 : 235);
            c.drawRoundRect(box, 12 * dp, 12 * dp, fill);
            // Narrow screens squeeze the buttons: their words shrink with them.
            text.setTextSize(15 * dp);
            final float fit = Math.min(1f, (r[2] - r[0] - 12 * dp) / text.measureText(TOOLS[t]));
            write(c, TOOLS[t], box.centerX(), box.centerY(), 15 * dp * fit, idle ? 0.4f : 1f);
        }
    }

}
