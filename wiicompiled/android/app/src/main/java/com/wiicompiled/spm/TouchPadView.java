package com.wiicompiled.spm;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.SparseIntArray;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

/**
 * The on-screen gamepad, presented as a Nintendo pad: a left stick and cross-pad under the
 * left thumb, the X/Y/A/B diamond under the right one, L/ZL and R/ZR along the top edge,
 * - and + in the middle. It reports positional gamepad state (SDL gamepad buttons and
 * axes), which the runtime resolves through its Nintendo pad layout, so the pad answers
 * to the same bindings, prompts and button icons as a connected Nintendo controller.
 *
 * <p>What a pad cannot do gets its own control: SHAKE (the R/ZR shake binding, as one
 * wide button), TILT L / TILT R (the remote's tilt channel), and the pointer: a finger
 * that lands on empty space steers Tippi's pointer while it drags, and a short tap off
 * the controls is passed on as a tap, as before.
 *
 * <p>Every finger is tracked on its own. Buttons are pressed by whatever is under the
 * finger and follow it as it slides, so a thumb can roll across the diamond; the stick
 * and the cross-pad are captured by the finger that lands on them and keep steering
 * until it lifts. The menu button only opens when a press both starts and ends on it.
 */
final class TouchPadView extends View {
    /** Positional bits as the native side expects them (bit i = SDL_GamepadButton i). */
    static final int SOUTH = 1 << 0;    // the diamond's bottom button (Nintendo B)
    static final int EAST = 1 << 1;     // right (Nintendo A)
    static final int WEST = 1 << 2;     // left (Nintendo Y)
    static final int NORTH = 1 << 3;    // top (Nintendo X)
    static final int BACK = 1 << 4;     // -
    static final int START = 1 << 6;    // +
    static final int L = 1 << 9;
    static final int R = 1 << 10;
    static final int DPAD_UP = 1 << 11, DPAD_DOWN = 1 << 12, DPAD_LEFT = 1 << 13, DPAD_RIGHT = 1 << 14;
    /** Local extras, folded into the reported state by update(). */
    private static final int ZL = 1 << 20, ZR = 1 << 21;          // the trigger axes
    private static final int SHAKE = 1 << 22;                      // R and ZR together
    private static final int TILT_LEFT = 1 << 23, TILT_RIGHT = 1 << 24;
    private static final int MENU = 1 << 25;

    private static final int MODE_BUTTONS = 1;  // the finger presses whatever control it is over
    private static final int MODE_STICK = 2;    // the finger holds the stick until lifted
    private static final int MODE_PAD = 3;      // the finger steers the cross-pad until lifted
    private static final int MODE_POINTER = 4;  // the finger steers the pointer (and may be a tap)
    private static final int MODE_MENU = 5;     // the press started on the menu button

    interface Listener {
        /** The pad's state whenever it changes: positional buttons, stick and triggers (-1..1, 0..1), tilt buttons. */
        void onTouchPad(int buttons, float stickX, float stickY, float leftTrigger, float rightTrigger, float tilt);
        void onMenu();
        /** A tap on the game while its menus are up (menu mode), as fractions of the view. */
        void onTap(float x, float y);
        /** A finger steering the pointer: fractions of the view, down while it drags. */
        void onPointer(float x, float y, boolean down);
    }

    private static final class Button {
        final int bit;
        final String label;
        final float reach;  // hit radius as a multiple of the drawn radius
        float x, y, r;
        Button(int bit, String label, float reach) { this.bit = bit; this.label = label; this.reach = reach; }
        boolean hit(float px, float py) {
            final float dx = px - x, dy = py - y, radius = r * reach;
            return dx * dx + dy * dy <= radius * radius;
        }
    }

    private static final class Pill {
        final int bit;
        final String label;
        final RectF rect = new RectF();
        Pill(int bit, String label) { this.bit = bit; this.label = label; }
        boolean hit(float px, float py) {
            return px >= rect.left - rect.height() * 0.2f && px <= rect.right + rect.height() * 0.2f
                    && py >= rect.top - rect.height() * 0.35f && py <= rect.bottom + rect.height() * 0.35f;
        }
    }

    private final Button[] buttons = {
        new Button(NORTH, "X", 1.3f), new Button(WEST, "Y", 1.3f),
        new Button(EAST, "A", 1.3f), new Button(SOUTH, "B", 1.3f),
        new Button(BACK, "−", 1.35f), new Button(START, "+", 1.35f),
    };
    private final Pill[] pills = {
        new Pill(L, "L"), new Pill(ZL, "ZL"), new Pill(R, "R"), new Pill(ZR, "ZR"),
        new Pill(SHAKE, "SHAKE"), new Pill(TILT_LEFT, "TILT L"), new Pill(TILT_RIGHT, "TILT R"),
        new Pill(MENU, "MENU"),
    };
    private float stickX, stickY, stickBaseR, stickTravel, stickKnobR;
    private float padX, padY, padR;
    private final SparseIntArray pointerModes = new SparseIntArray();  // pointer id -> MODE_*
    private final SparseIntArray pointerBits = new SparseIntArray();   // pointer id -> bits it holds
    private final android.util.SparseArray<float[]> tapStarts = new android.util.SparseArray<>();
    private final android.util.SparseLongArray tapTimes = new android.util.SparseLongArray();
    private int stickPointer = -1;
    private float stickVecX, stickVecY;  // the stick's current throw, -1..1, y down
    private int sentButtons;
    private float sentStickX, sentStickY, sentLeftTrigger, sentRightTrigger, sentTilt;
    private Listener listener;
    private float opacity = 0.6f;
    private boolean controlsVisible = true;
    private boolean menuMode;  // the game's menus are up: no pad, taps go to the game
    private boolean haptics = true;

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path arrow = new Path();
    private final RectF rect = new RectF();

    TouchPadView(Context context) {
        super(context);
        stroke.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        setFocusable(false);
    }

    void setListener(Listener listener) { this.listener = listener; }

    void setOpacity(float opacity) { this.opacity = opacity; invalidate(); }

    void setHaptics(boolean haptics) { this.haptics = haptics; }

    /** Hidden controls still leave the menu button, so the settings stay reachable. */
    void setControlsVisible(boolean visible) {
        controlsVisible = visible;
        release();
        invalidate();
    }

    /**
     * Menu mode, while the game's own menus are up (title, file select, player count, LAN menus):
     * the pad is hidden apart from the menu button, and a tap on the game is passed on as one.
     */
    void setMenuMode(boolean on) {
        if (menuMode == on) return;
        menuMode = on;
        release();
        invalidate();
    }

    private boolean showsControls() { return controlsVisible && !menuMode; }

    /** Lets go of everything, e.g. when the app loses focus or a menu opens. */
    void release() {
        for (int i = 0; i < pointerModes.size(); ++i) {
            if (pointerModes.valueAt(i) == MODE_POINTER && !menuMode && listener != null) {
                listener.onPointer(0, 0, false);
            }
        }
        pointerModes.clear();
        pointerBits.clear();
        stickPointer = -1;
        stickVecX = 0;
        stickVecY = 0;
        update();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        layoutControls(w, h);
    }

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets insets) {
        layoutControls(getWidth(), getHeight());
        return super.onApplyWindowInsets(insets);
    }

    private void layoutControls(int w, int h) {
        if (w == 0 || h == 0) return;
        // Keep the thumbs' controls clear of a camera cutout on either short edge.
        float left = 0, right = 0;
        final WindowInsets insets = getRootWindowInsets();
        if (insets != null && insets.getDisplayCutout() != null) {
            left = insets.getDisplayCutout().getSafeInsetLeft();
            right = insets.getDisplayCutout().getSafeInsetRight();
        }
        final float u = h;  // everything scales with the short side
        stickBaseR = 0.125f * u;
        stickTravel = 0.082f * u;
        stickKnobR = 0.052f * u;
        stickX = left + 0.20f * u;
        stickY = 0.36f * u;
        padR = 0.105f * u;
        padX = left + 0.20f * u;
        padY = 0.75f * u;
        final float fx = w - right - 0.20f * u, fy = 0.58f * u, off = 0.10f * u, fr = 0.058f * u;
        place(NORTH, fx, fy - off, fr);
        place(WEST, fx - off, fy, fr);
        place(EAST, fx + off, fy, fr);
        place(SOUTH, fx, fy + off, fr);
        place(BACK, w / 2f - 0.115f * u, 0.065f * u, 0.030f * u);
        place(START, w / 2f + 0.045f * u, 0.065f * u, 0.030f * u);
        placePill(L, left + 0.13f * u, 0.062f * u, 0.15f * u, 0.048f * u);
        placePill(ZL, left + 0.325f * u, 0.062f * u, 0.11f * u, 0.048f * u);
        placePill(R, w - right - 0.13f * u, 0.062f * u, 0.15f * u, 0.048f * u);
        placePill(ZR, w - right - 0.325f * u, 0.062f * u, 0.11f * u, 0.048f * u);
        placePill(SHAKE, fx, 0.86f * u, 0.19f * u, 0.052f * u);
        placePill(TILT_LEFT, w / 2f - 0.105f * u, 0.90f * u, 0.115f * u, 0.048f * u);
        placePill(TILT_RIGHT, w / 2f + 0.105f * u, 0.90f * u, 0.115f * u, 0.048f * u);
        placePill(MENU, w / 2f + 0.175f * u, 0.065f * u, 0.095f * u, 0.048f * u);
        invalidate();
    }

    private void place(int bit, float x, float y, float r) {
        for (Button b : buttons) {
            if (b.bit == bit) { b.x = x; b.y = y; b.r = r; }
        }
    }

    private void placePill(int bit, float cx, float cy, float w, float h) {
        for (Pill p : pills) {
            if (p.bit == bit) p.rect.set(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2);
        }
    }

    private Pill pill(int bit) {
        for (Pill p : pills) {
            if (p.bit == bit) return p;
        }
        return null;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            final int i = e.getActionIndex();
            tapStarts.put(e.getPointerId(i), new float[] {e.getX(i), e.getY(i)});
            tapTimes.put(e.getPointerId(i), e.getEventTime());
            press(e.getPointerId(i), e.getX(i), e.getY(i));
        } else if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < e.getPointerCount(); ++i) {
                slide(e.getPointerId(i), e.getX(i), e.getY(i));
            }
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                || action == MotionEvent.ACTION_CANCEL) {
            final int i = e.getActionIndex();
            final int id = e.getPointerId(i);
            final int mode = pointerModes.get(id, 0);
            final boolean openMenu = mode == MODE_MENU && pill(MENU).hit(e.getX(i), e.getY(i));
            final float[] start = tapStarts.get(id);
            if (mode == MODE_POINTER && start != null && listener != null
                    && Math.hypot(e.getX(i) - start[0], e.getY(i) - start[1]) < 0.06f * getHeight()
                    && e.getEventTime() - tapTimes.get(id) < 800 && getWidth() > 0 && getHeight() > 0) {
                listener.onTap(e.getX(i) / getWidth(), e.getY(i) / getHeight());
            }
            if (mode == MODE_POINTER && !menuMode && listener != null) {
                listener.onPointer(e.getX(i) / getWidth(), e.getY(i) / getHeight(), false);
            }
            if (mode == MODE_STICK) {
                stickPointer = -1;
                stickVecX = 0;
                stickVecY = 0;
            }
            tapStarts.remove(id);
            tapTimes.delete(id);
            pointerModes.delete(id);
            pointerBits.delete(id);
            if (openMenu && listener != null) {
                listener.onMenu();
            }
        }
        update();
        return true;
    }

    private void press(int id, float x, float y) {
        if (pill(MENU).hit(x, y)) {
            pointerModes.put(id, MODE_MENU);
            pointerBits.put(id, MENU);
        } else if (!showsControls()) {
            pointerModes.put(id, MODE_POINTER);
            pointerBits.put(id, 0);
        } else if (onStick(x, y)) {
            pointerModes.put(id, MODE_STICK);
            pointerBits.put(id, 0);
            stickPointer = id;
            steerStick(x, y);
        } else if (onPad(x, y)) {
            pointerModes.put(id, MODE_PAD);
            pointerBits.put(id, padDirection(x, y));
        } else {
            final int bits = controlsAt(x, y);
            if (bits != 0) {
                pointerModes.put(id, MODE_BUTTONS);
                pointerBits.put(id, bits);
            } else {
                pointerModes.put(id, MODE_POINTER);
                pointerBits.put(id, 0);
                if (listener != null) listener.onPointer(x / getWidth(), y / getHeight(), true);
            }
        }
    }

    private void slide(int id, float x, float y) {
        final int mode = pointerModes.get(id, 0);
        if (mode == MODE_STICK) {
            steerStick(x, y);
        } else if (mode == MODE_PAD) {
            pointerBits.put(id, padDirection(x, y));
        } else if (mode == MODE_BUTTONS) {
            if (onPad(x, y)) {
                pointerModes.put(id, MODE_PAD);
                pointerBits.put(id, padDirection(x, y));
            } else {
                pointerBits.put(id, controlsAt(x, y));
            }
        } else if (mode == MODE_POINTER) {
            if (!menuMode && listener != null && getWidth() > 0 && getHeight() > 0) {
                listener.onPointer(x / getWidth(), y / getHeight(), true);
            }
        } else if (mode == MODE_MENU) {
            pointerBits.put(id, pill(MENU).hit(x, y) ? MENU : 0);
        }
    }

    private void steerStick(float x, float y) {
        float dx = (x - stickX) / stickTravel, dy = (y - stickY) / stickTravel;
        final float len = (float) Math.hypot(dx, dy);
        if (len > 1) { dx /= len; dy /= len; }
        stickVecX = dx;
        stickVecY = dy;
    }

    private boolean onStick(float x, float y) {
        final float dx = x - stickX, dy = y - stickY, reach = stickBaseR * 1.25f;
        return dx * dx + dy * dy <= reach * reach;
    }

    private boolean onPad(float x, float y) {
        final float dx = x - padX, dy = y - padY, reach = padR * 1.26f;
        return dx * dx + dy * dy <= reach * reach;
    }

    /** Every round button and pill under the point; never the menu. */
    private int controlsAt(float x, float y) {
        if (!showsControls()) return 0;
        int bits = 0;
        for (Button b : buttons) {
            if (b.hit(x, y)) bits |= b.bit;
        }
        for (Pill p : pills) {
            if (p.bit != MENU && p.hit(x, y)) bits |= p.bit;
        }
        return bits;
    }

    /** Eight-way: a direction counts within 67.5 degrees of its axis, so diagonals press two. */
    private int padDirection(float x, float y) {
        final float dx = x - padX, dy = y - padY;
        if (dx * dx + dy * dy < (0.22f * padR) * (0.22f * padR)) return 0;
        int bits = 0;
        final float slope = 0.4142136f;  // tan(22.5 degrees)
        if (Math.abs(dx) >= slope * Math.abs(dy)) bits |= dx < 0 ? DPAD_LEFT : DPAD_RIGHT;
        if (Math.abs(dy) >= slope * Math.abs(dx)) bits |= dy < 0 ? DPAD_UP : DPAD_DOWN;
        return bits;
    }

    /** Recompute the pad's state from every finger and report it when it changed. */
    private void update() {
        int bits = 0;
        for (int i = 0; i < pointerBits.size(); ++i) {
            bits |= pointerBits.valueAt(i);
        }
        final int outButtons = (bits & 0x7FFF) | ((bits & SHAKE) != 0 ? R : 0);
        final float lt = (bits & ZL) != 0 ? 1f : 0f;
        final float rt = (bits & ZR) != 0 || (bits & SHAKE) != 0 ? 1f : 0f;
        final float tilt = ((bits & TILT_RIGHT) != 0 ? 1f : 0f) - ((bits & TILT_LEFT) != 0 ? 1f : 0f);
        final float sx = stickPointer >= 0 ? stickVecX : 0f;
        final float sy = stickPointer >= 0 ? stickVecY : 0f;
        if (outButtons == sentButtons && sx == sentStickX && sy == sentStickY
                && lt == sentLeftTrigger && rt == sentRightTrigger && tilt == sentTilt) {
            invalidate();
            return;
        }
        final int pressed = outButtons & ~sentButtons;
        sentButtons = outButtons;
        sentStickX = sx;
        sentStickY = sy;
        sentLeftTrigger = lt;
        sentRightTrigger = rt;
        sentTilt = tilt;
        if (pressed != 0 && haptics) {
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        }
        if (listener != null) {
            listener.onTouchPad(outButtons, sx, sy, lt, rt, tilt);
        }
        invalidate();
    }

    private int heldBits() {
        int bits = 0;
        for (int i = 0; i < pointerBits.size(); ++i) {
            bits |= pointerBits.valueAt(i);
        }
        return bits;
    }

    @Override
    protected void onDraw(Canvas canvas) {
        final int base = Math.round(255 * opacity);
        final int held = heldBits();
        if (showsControls()) {
            drawStick(canvas, base);
            drawPad(canvas, base);
            for (Button b : buttons) {
                drawButton(canvas, b, base, (held & b.bit) != 0);
            }
            for (Pill p : pills) {
                drawPill(canvas, p, base, (held & p.bit) != 0);
            }
        } else {
            drawPill(canvas, pill(MENU), base, (held & MENU) != 0);
        }
    }

    private void drawButton(Canvas canvas, Button b, int base, boolean down) {
        fill.setColor(Color.argb(down ? base * 3 / 4 : base / 3, 255, 255, 255));
        canvas.drawCircle(b.x, b.y, b.r, fill);
        stroke.setStrokeWidth(Math.max(2f, b.r * 0.06f));
        stroke.setColor(Color.argb(base, 255, 255, 255));
        canvas.drawCircle(b.x, b.y, b.r, stroke);
        text.setColor(Color.argb(Math.min(255, base + 60), down ? 30 : 255, down ? 30 : 255, down ? 30 : 255));
        text.setTextSize(b.label.length() > 2 ? b.r * 0.42f : b.r * 0.9f);
        canvas.drawText(b.label, b.x, b.y - (text.descent() + text.ascent()) / 2, text);
    }

    private void drawPill(Canvas canvas, Pill p, int base, boolean down) {
        fill.setColor(Color.argb(down ? base * 3 / 4 : base / 3, 255, 255, 255));
        final float radius = p.rect.height() / 2;
        canvas.drawRoundRect(p.rect, radius, radius, fill);
        stroke.setStrokeWidth(Math.max(2f, p.rect.height() * 0.05f));
        stroke.setColor(Color.argb(base, 255, 255, 255));
        canvas.drawRoundRect(p.rect, radius, radius, stroke);
        text.setColor(Color.argb(Math.min(255, base + 60), down ? 30 : 255, down ? 30 : 255, down ? 30 : 255));
        text.setTextSize(p.rect.height() * 0.42f);
        canvas.drawText(p.label, p.rect.centerX(), p.rect.centerY() - (text.descent() + text.ascent()) / 2, text);
    }

    private void drawStick(Canvas canvas, int base) {
        fill.setColor(Color.argb(base / 3, 255, 255, 255));
        canvas.drawCircle(stickX, stickY, stickBaseR, fill);
        stroke.setStrokeWidth(Math.max(2f, stickBaseR * 0.03f));
        stroke.setColor(Color.argb(base, 255, 255, 255));
        canvas.drawCircle(stickX, stickY, stickBaseR, stroke);
        final boolean down = stickPointer >= 0;
        final float kx = stickX + stickVecX * stickTravel, ky = stickY + stickVecY * stickTravel;
        fill.setColor(Color.argb(down ? base * 3 / 4 : base / 2, 255, 255, 255));
        canvas.drawCircle(kx, ky, stickKnobR, fill);
        stroke.setColor(Color.argb(base, 255, 255, 255));
        canvas.drawCircle(kx, ky, stickKnobR, stroke);
    }

    private void drawPad(Canvas canvas, int base) {
        final float arm = padR * 0.36f;  // half the width of each bar
        fill.setColor(Color.argb(base / 3, 255, 255, 255));
        stroke.setStrokeWidth(Math.max(2f, padR * 0.025f));
        stroke.setColor(Color.argb(base, 255, 255, 255));
        rect.set(padX - padR, padY - arm, padX + padR, padY + arm);
        canvas.drawRoundRect(rect, arm * 0.4f, arm * 0.4f, fill);
        canvas.drawRoundRect(rect, arm * 0.4f, arm * 0.4f, stroke);
        rect.set(padX - arm, padY - padR, padX + arm, padY + padR);
        canvas.drawRoundRect(rect, arm * 0.4f, arm * 0.4f, fill);
        canvas.drawRoundRect(rect, arm * 0.4f, arm * 0.4f, stroke);
        drawArrow(canvas, base, DPAD_LEFT, -1, 0);
        drawArrow(canvas, base, DPAD_RIGHT, 1, 0);
        drawArrow(canvas, base, DPAD_UP, 0, -1);
        drawArrow(canvas, base, DPAD_DOWN, 0, 1);
    }

    private void drawArrow(Canvas canvas, int base, int bit, int ux, int uy) {
        final boolean down = (heldBits() & bit) != 0;
        final float tipX = padX + ux * padR * 0.86f, tipY = padY + uy * padR * 0.86f;
        final float backX = padX + ux * padR * 0.56f, backY = padY + uy * padR * 0.56f;
        final float half = padR * 0.16f;
        arrow.reset();
        arrow.moveTo(tipX, tipY);
        arrow.lineTo(backX - uy * half, backY - ux * half);
        arrow.lineTo(backX + uy * half, backY + ux * half);
        arrow.close();
        fill.setColor(Color.argb(down ? Math.min(255, base + 80) : base, 255, 255, 255));
        canvas.drawPath(arrow, fill);
    }
}
