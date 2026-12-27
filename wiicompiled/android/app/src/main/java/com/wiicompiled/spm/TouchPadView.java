/*
 * GPL-3.0. The on-screen controls' layout editor, joystick area and floating joystick are Dan's
 * design, from Phantom Tracks (DsPad.java), used with his leave and credited in the README; how
 * they are drawn and fed here follows JSRF Encore's TouchPadView.java.
 */
package com.wiicompiled.spm;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Insets;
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
        void onAim(float x, float y, boolean down);
        void onMenuButton();
        void onSwap(boolean pixl);
        /** A finger while a menu is up. phase: 0 down, 1 move, 2 up, 3 cancelled. */
        void onMenuTouch(int id, int phase, float x, float y);
        void onInsets(float left, float right);
    }

    private static final float[] OPACITY = {0.85f, 0.6f, 0.4f, 0.25f};
    /* What each button is called: the Wii Remote's own name, as the game's prompts show it, and what it does. */
    private static final String[] NAME = {"", "2", "1", "A", "SHAKE", "swap", "swap", "−", "+", ""};
    private static final String[] DOES = {"", "jump", "Pixl", "flip", "", "hero", "Pixl", "", "", ""};
    private static final String[] TOOLS = {"Smaller", "Bigger", "Hide / show", "Reset all", "Done"};
    private static final int INK = Color.rgb(70, 70, 74), WHITE = Color.WHITE, PICKED = Color.rgb(255, 224, 92);

    private final Listener listener;
    private final PadModel pad = new PadModel(this, this);
    private final SharedPreferences layouts;
    private final float dp;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final DashPathEffect dashes;
    private final RectF box = new RectF();
    private final Path arrow = new Path();
    private TouchSettings set = new TouchSettings();
    private boolean menu;
    private float insetL, insetR;
    private int sentButtons;
    private boolean sentShake;
    private float sentStick;

    TouchPadView(Context context, Listener listener) {
        super(context);
        this.listener = listener;
        dp = context.getResources().getDisplayMetrics().density;
        layouts = context.getSharedPreferences("touch_layout", Context.MODE_PRIVATE);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create("sans-serif-rounded", Typeface.BOLD));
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

    private void drawControl(Canvas c, int i, float strength, boolean dashed) {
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
        } else if (i == PadModel.HERO || i == PadModel.PIXL) {
            write(c, NAME[i], x, y - h * 0.27f, h * 0.44f, ink, held);
            write(c, DOES[i], x, y + h * 0.27f, h * 0.44f, ink, held);
        } else if (DOES[i].isEmpty()) {
            write(c, NAME[i], x, y, h * (NAME[i].length() > 1 ? 0.8f : 1.2f), ink, held);
        } else {
            write(c, NAME[i], x, y - h * 0.14f, h * 0.8f, ink, held);
            write(c, DOES[i], x, y + h * 0.5f, h * 0.32f, ink, held);
        }
    }

    private void drawDpad(Canvas c, float x, float y, float r, float ink) {
        final int held = pad.dpadHeld();
        final int[] bits = {PadModel.RIGHT, PadModel.DOWN, PadModel.LEFT, PadModel.UP};
        final float arm = r * 0.36f;
        arrow.rewind();
        arrow.moveTo(x - arm, y - r);
        final float[][] corners = {{arm, -r}, {arm, -arm}, {r, -arm}, {r, arm}, {arm, arm}, {arm, r}, {-arm, r}, {-arm, arm},
                {-r, arm}, {-r, -arm}, {-arm, -arm}};
        for (float[] p : corners) arrow.lineTo(x + p[0], y + p[1]);
        arrow.close();
        c.drawPath(arrow, fill);
        c.drawPath(arrow, line);
        for (int way = 0; way < 4; ++way) {
            c.save();
            c.rotate(way * 90, x, y);
            arrow.rewind();
            arrow.moveTo(x + r * 0.84f, y);
            arrow.lineTo(x + r * 0.58f, y - r * 0.18f);
            arrow.lineTo(x + r * 0.58f, y + r * 0.18f);
            arrow.close();
            fill.setColor(fade((held & bits[way]) != 0 ? PICKED : WHITE, ink));
            c.drawPath(arrow, fill);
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
