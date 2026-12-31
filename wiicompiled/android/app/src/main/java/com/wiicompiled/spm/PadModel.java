/*
 * GPL-3.0. The layout editor (its tools, its per-orientation layout, hiding) and the floating
 * joystick with its area are Dan's design, from Phantom Tracks' on-screen controls (DsPad.java),
 * used with his leave and credited in the README. Sliding between buttons, the hit areas and the
 * pinch are JSRF Encore's (TouchPadView.java). This is their own code for Super Paper Mario.
 */
package com.wiicompiled.spm;

/**
 * The on-screen Wii Remote: where every control is, what each finger is on, what that holds down,
 * and the two editors. No Android here, so tests run it on a computer (PadModelTest); TouchPadView
 * draws it and feeds it.
 *
 * <p>Every button is a control of its own: it has its own place, its own size (half to two and a
 * half times) and can be hidden, except the menu button, which can only be moved and sized. Glass
 * that is no control's and outside the stick's area aims Tippi.
 */
final class PadModel {
    /** What the pad does besides holding buttons. */
    interface Out {
        void buzz();
        void menu();
        void swap(boolean pixl);
        /** Tippi's pointer, as fractions of the screen; down is false on the finger's last report. */
        void aim(float x, float y, boolean down);
        /** An editor's Done. */
        void editorClosed();
    }

    /** Where layouts are kept (SharedPreferences "touch_layout"); null removes. */
    interface Store {
        String get(String key);
        void put(String key, String value);
    }

    /* VirtualRemote::TouchButton's bits (runtime/include/virtual_remote.h). */
    static final int LEFT = 0x001, RIGHT = 0x002, UP = 0x004, DOWN = 0x008, BIT_ONE = 0x010, BIT_TWO = 0x020,
            BIT_A = 0x040, BIT_PLUS = 0x080, BIT_MINUS = 0x100;

    static final int STICK = 0, TWO = 1, ONE = 2, A = 3, SHAKE = 4, HERO = 5, PIXL = 6, MINUS = 7, PLUS = 8, MENU = 9,
            COUNT = 10;
    static final String[] ID = {"stick", "2", "1", "a", "shake", "hero", "pixl", "minus", "plus", "menu"};
    private static final int[] BITS = {0, BIT_TWO, BIT_ONE, BIT_A, 0, 0, 0, BIT_MINUS, BIT_PLUS, 0};

    /*
     * Where each starts: how far from its side (0 left, 1 right, 2 the middle, 3 the middle but
     * unmoved by Swap sides) and from the bottom, its half width and half height. In units: the
     * screen's height, or UNIT_MAX_DP where that is less, so a tablet's buttons stay by the thumbs.
     */
    private static final float[][] START = {
        {0, .370f, .325f, .152f, .152f},  // stick
        {1, .214f, .259f, .112f, .112f},  // 2, jump
        {1, .468f, .185f, .094f, .094f},  // 1, Pixl
        {1, .325f, .482f, .088f, .088f},  // A, flip
        {1, .575f, .370f, .113f, .050f},  // shake
        {0, .171f, .565f, .069f, .069f},  // swap hero
        {0, .356f, .602f, .069f, .069f},  // swap Pixl
        {3, -.150f, .065f, .042f, .042f}, // -
        {3, .150f, .065f, .042f, .042f},  // +
        {3, 0f, .065f, .042f, .042f},     // menu
    };
    static final float UNIT_MAX_DP = 440f;

    static final float[] SIZE = {0.85f, 1f, 1.2f, 1.4f};
    static final float[] STICK_SIZE = {0.75f, 1f, 1.2f, 1.4f};
    static final float[] STICK_PUSH = {0.6f, 1f, 1.5f};
    /* The game has a D-pad: past this share of a full push Mario goes, at full speed. */
    static final float[] STICK_DEAD = {0.2f, 0.38f, 0.5f};
    /* A thumb lands off-centre: what it can hit is larger than what is drawn, and never under 24 dp. */
    static final float HIT_GROW = 1.3f, HIT_LEAST_DP = 24f;
    /* The stick's area until the player sets one: this much of the width, below this share of the height. */
    static final float AREA_WIDE = 0.42f, AREA_TOP = 0.3f;
    /* A tap on SHAKE lasts at least this long: the game looks at several frames of motion. */
    static final long SHAKE_LEAST_MS = 180;

    /* The editors' buttons. */
    static final int T_SMALLER = 0, T_BIGGER = 1, T_HIDE = 2, T_RESET = 3, T_DONE = 4;
    static final int PLAY = 0, EDIT_LAYOUT = 1, EDIT_AREA = 2;

    private static final int FREE = -1, ON_STICK = -2, AIM = -3, SLID = -4;
    private static final int MAX_FINGERS = 12;

    private final Out out;
    private final Store store;
    private float w = 1, h = 1, dp = 1, inL, inR, unit = 1;
    private TouchSettings set = new TouchSettings();
    private boolean controls = true;
    private int mode = PLAY;

    private final float[] cx = new float[COUNT], cy = new float[COUNT], scale = new float[COUNT];
    private final boolean[] hidden = new boolean[COUNT];

    private final int[] finger = new int[MAX_FINGERS], on = new int[MAX_FINGERS];
    private final float[] lastX = new float[MAX_FINGERS], lastY = new float[MAX_FINGERS];
    private final TouchStick stick = new TouchStick();
    private int dpadBits;
    private long shakeUntil;
    private final StickArea area = new StickArea();

    /* The editors: the control picked, the finger dragging it and where on it that took hold, a
     * second finger pinching it, the toolbar's button held, the area's edge held. */
    private int picked = -1, dragFinger = -1, pinchFinger = -1, toolHeld = -1, edge;
    private float grabX, grabY, dragX, dragY, pinchX, pinchY, pinchD0, pinchS0;
    private final float[][] tool = new float[5][4];  // left, top, right, bottom; the area editor has the last two

    PadModel(Out out, Store store) {
        this.out = out;
        this.store = store;
        java.util.Arrays.fill(finger, FREE);
    }

    // ---- layout ------------------------------------------------------------------------------

    /** The screen in pixels, its density, and how far a camera cutout reaches in from each side. */
    void resize(float w, float h, float dp, float insetLeft, float insetRight) {
        this.w = Math.max(1f, w);
        this.h = Math.max(1f, h);
        this.dp = dp;
        inL = insetLeft;
        inR = insetRight;
        unit = Math.min(Math.min(this.w, this.h), UNIT_MAX_DP * dp);
        release();
        place();
    }

    void settings(TouchSettings s) {
        set = s;
        stick.follow(s.on(TouchSettings.STICK_FOLLOW));
        release();
        place();
    }

    /** False: only the menu button shows (a controller is connected, or the controls are off). */
    void showControls(boolean show) {
        if (show == controls) return;
        controls = show;
        release();
    }

    private String key(String what, String id) { return what + "_" + TouchLayout.orientation(w, h) + "_" + id; }

    private void place() {
        for (int c = 0; c < COUNT; ++c) {
            final float[] spot = TouchLayout.parse(store.get(key("lay", ID[c])));
            final float[] p = spot != null ? TouchLayout.pointOf(spot, w, h) : startOf(c);
            cx[c] = p[0];
            cy[c] = p[1];
            scale[c] = spot != null ? spot[3] : 1f;
            hidden[c] = c != MENU && store.get(key("hide", ID[c])) != null;
        }
        area.load(store.get(key("stick", "area")));
        area.suit(0f, AREA_WIDE);
    }

    private float[] startOf(int c) {
        final float[] s = START[c];
        final float grow = s[0] < 2 ? SIZE[set.get(TouchSettings.SIZE)] : 1f;
        final float dx = s[1] * unit * grow, y = h - s[2] * unit * grow;
        if (s[0] >= 2) return new float[] {w / 2f + dx, y};
        final boolean right = (s[0] == 1) != set.on(TouchSettings.SWAP_SIDES);
        return new float[] {right ? w - inR - dx : inL + dx, y};
    }

    float x(int c) { return cx[c]; }
    float y(int c) { return cy[c]; }
    /** Half the drawn width and height. */
    float halfW(int c) { return START[c][3] * unit * grow(c); }
    float halfH(int c) { return START[c][4] * unit * grow(c); }

    private float grow(int c) {
        return SIZE[set.get(TouchSettings.SIZE)] * scale[c]
                * (c == STICK ? STICK_SIZE[set.get(TouchSettings.STICK_SIZE)] : 1f);
    }

    boolean hidden(int c) { return hidden[c]; }

    /** Whether to draw a control while playing. */
    boolean shown(int c) {
        if (c == MENU) return true;
        if (!controls || hidden[c]) return false;
        return c != STICK || !floating() || !set.on(TouchSettings.STICK_HIDE) || stick.held();
    }

    boolean dpad() { return set.get(TouchSettings.MOVE_WITH) == TouchSettings.DPAD; }
    boolean floating() { return set.get(TouchSettings.MOVE_WITH) == TouchSettings.FLOATING; }

    // ---- what is held ------------------------------------------------------------------------

    int buttons() {
        int bits = stickBits() | dpadBits;
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && on[i] >= 0) bits |= BITS[on[i]];
        return bits;
    }

    boolean held(int c) {
        if (c == STICK) return stick.held() || dpadBits != 0;
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && on[i] == c) return true;
        return false;
    }

    /** SHAKE held, or tapped a moment ago. */
    boolean shaking(long now) { return held(SHAKE) || now < shakeUntil; }

    boolean stickHeld() { return stick.held(); }
    float stickX() { return stick.x(); }
    float stickY() { return stick.y(); }
    /** The stick for analog movement: nothing where it presses nothing either (its own dead zone), or as a D-pad. */
    float moveX() { return steers() ? stick.x() : 0f; }
    float moveY() { return steers() ? stick.y() : 0f; }
    private boolean steers() { return !dpad() && stickBits() != 0; }
    float stickCentreX() { return stick.held() ? stick.centreX() : cx[STICK]; }
    float stickCentreY() { return stick.held() ? stick.centreY() : cy[STICK]; }
    int dpadHeld() { return dpadBits; }

    /**
     * The stick as the game's D-pad. The four ways are wider than the diagonals (60 degrees to 30),
     * so a thumb running right does not also duck, or go through a door it passes.
     */
    private int stickBits() {
        if (!stick.held()) return 0;
        final float sx = stick.x(), sy = stick.y();
        if (Math.hypot(sx, sy) < STICK_DEAD[set.get(TouchSettings.STICK_DEAD)]) return 0;
        return bitsAt(sx, sy, 60);
    }

    /** `along`: how many degrees round each of the four ways are that way alone. */
    private static int bitsAt(float dx, float dy, double along) {
        final double a = Math.toDegrees(Math.atan2(dy, dx)), reach = 90 - along / 2;  // 0 right, 90 down
        int bits = 0;
        if (Math.abs(a) < reach) bits |= RIGHT;
        if (Math.abs(a) > 180 - reach) bits |= LEFT;
        if (a > 90 - reach && a < 90 + reach) bits |= DOWN;
        if (a < -90 + reach && a > -90 - reach) bits |= UP;
        return bits;
    }

    /** Lets go of everything (a menu came up, the app lost the screen). */
    void release() {
        for (int i = 0; i < MAX_FINGERS; ++i) {
            if (finger[i] != FREE && on[i] == AIM) out.aim(lastX[i] / w, lastY[i] / h, false);
            finger[i] = FREE;
        }
        stick.up();
        dpadBits = 0;
        shakeUntil = 0;
        dragFinger = pinchFinger = toolHeld = -1;
    }

    // ---- fingers -----------------------------------------------------------------------------

    private int slotOf(int id) {
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] == id) return i;
        return -1;
    }

    private static boolean slides(int c) { return c == TWO || c == ONE || c == A || c == SHAKE; }

    /** The control under a finger, the nearest where two reach it. */
    private int controlAt(float x, float y, boolean editing) {
        int best = -1;
        float bestD = Float.MAX_VALUE;
        for (int c = 0; c < COUNT; ++c) {
            if (!editing && (hidden[c] || (!controls && c != MENU))) continue;
            if (c == STICK && !editing && floating()) continue;  // (its area is the control)
            final float rx = Math.max(halfW(c) * HIT_GROW, HIT_LEAST_DP * dp),
                    ry = Math.max(halfH(c) * HIT_GROW, HIT_LEAST_DP * dp);
            final float d = (float) Math.hypot((x - cx[c]) / rx, (y - cy[c]) / ry);
            // The stick is the largest: a button drawn over it wins.
            final float rank = c == STICK ? d + 10f : d;
            if (d <= 1f && rank < bestD) {
                best = c;
                bestD = rank;
            }
        }
        return best;
    }

    private boolean inArea(float x, float y) {
        final float at = set.on(TouchSettings.SWAP_SIDES) ? 1f - x / w : x / w;
        return area.contains(at) && y >= AREA_TOP * h;
    }

    void down(int id, float x, float y, long now) {
        if (mode == EDIT_LAYOUT) { editDown(id, x, y); return; }
        if (mode == EDIT_AREA) { areaDown(id, x, y); return; }
        final int slot = slotOf(FREE);
        if (slot < 0 || slotOf(id) >= 0) return;
        int c = controlAt(x, y, false);
        if (c == STICK) {
            if (stick.held() || dpadBits != 0) c = SLID;
            else if (dpad()) { c = ON_STICK; out.buzz(); }
            else { startStick(x, y, false); c = ON_STICK; }
        } else if (c >= 0) {
            out.buzz();
            press(c, now);
        } else if (controls && !hidden[STICK] && floating() && !stick.held() && inArea(x, y)) {
            startStick(x, y, true);
            c = ON_STICK;
        } else {
            c = AIM;
            for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && on[i] == AIM) c = SLID;  // (one points)
        }
        finger[slot] = id;
        on[slot] = c;
        lastX[slot] = x;
        lastY[slot] = y;
        if (c == ON_STICK && dpad()) dpadBits = dpadAt(x, y);
        if (c == AIM) out.aim(x / w, y / h, true);
    }

    private void press(int c, long now) {
        if (c == SHAKE) shakeUntil = now + SHAKE_LEAST_MS;
        else if (c == HERO || c == PIXL) out.swap(c == PIXL);
    }

    private void startStick(float x, float y, boolean floats) {
        stick.down(cx[STICK], cy[STICK], x, y, halfW(STICK) * STICK_PUSH[set.get(TouchSettings.STICK_PUSH)], floats, w, h);
    }

    private int dpadAt(float x, float y) {
        final float dx = x - cx[STICK], dy = y - cy[STICK];
        return Math.hypot(dx, dy) < halfW(STICK) * 0.22f ? 0 : bitsAt(dx, dy, 45);
    }

    void move(int id, float x, float y, long now) {
        if (mode == EDIT_LAYOUT) { editMove(id, x, y); return; }
        if (mode == EDIT_AREA) { areaMove(id, x); return; }
        final int i = slotOf(id);
        if (i < 0) return;
        lastX[i] = x;
        lastY[i] = y;
        if (on[i] == ON_STICK) {
            if (dpad()) dpadBits = dpadAt(x, y);
            else stick.move(x, y);
        } else if (on[i] == AIM) {
            out.aim(x / w, y / h, true);
        } else if (on[i] == SLID || (on[i] >= 0 && slides(on[i]))) {
            // From one button to the next without lifting; off them all, it holds nothing.
            final int c = controlAt(x, y, false);
            final int to = c >= 0 && slides(c) ? c : SLID;
            if (to != on[i]) {
                on[i] = to;
                if (to >= 0) {
                    out.buzz();
                    press(to, now);
                }
            }
        }
    }

    void up(int id, float x, float y, boolean cancelled) {
        if (mode == EDIT_LAYOUT) { editUp(id, x, y, cancelled); return; }
        if (mode == EDIT_AREA) { areaUp(id, x, y, cancelled); return; }
        final int i = slotOf(id);
        if (i < 0) return;
        final int was = on[i];
        finger[i] = FREE;
        if (was == ON_STICK) {
            stick.up();
            dpadBits = 0;
        } else if (was == AIM) {
            out.aim(x / w, y / h, false);
        } else if (was == MENU && !cancelled && controlAt(x, y, false) == MENU) {
            out.menu();
        }
    }

    // ---- the layout editor -------------------------------------------------------------------

    int mode() { return mode; }
    int picked() { return picked; }
    int toolHeld() { return toolHeld; }
    /** An editor's button: {left, top, right, bottom}. */
    float[] tool(int t) { return tool[t]; }
    boolean dragging() { return dragFinger >= 0 && picked >= 0; }

    void edit(int newMode) {
        release();
        mode = newMode;
        picked = -1;
        edge = 0;
        placeTools();
    }

    /** The view measured its words: how wide each button is, and how tall they all are. */
    private final float[] toolW = {90, 90, 110, 100, 80};
    private float toolH = 48;
    void toolSizes(float[] widths, float height) {
        System.arraycopy(widths, 0, toolW, 0, toolW.length);
        toolH = height;
        placeTools();
    }

    /* Across the top, over the game's own counters: nothing starts there. */
    private void placeTools() {
        final int first = mode == EDIT_AREA ? T_RESET : 0;
        final float gap = 8 * dp;
        float total = -gap;
        for (int t = first; t < tool.length; ++t) total += toolW[t] + gap;
        final float fit = Math.min(1f, (w - inL - inR - 24 * dp) / total);
        float x = (w - total * fit) / 2f;
        final float top = 0.15f * h;
        for (int t = 0; t < tool.length; ++t) {
            if (t < first) {
                java.util.Arrays.fill(tool[t], -1f);
                continue;
            }
            tool[t][0] = x;
            tool[t][1] = top;
            tool[t][2] = x + toolW[t] * fit;
            tool[t][3] = top + toolH;
            x += (toolW[t] + gap) * fit;
        }
    }

    private int toolAt(float x, float y, float slack) {
        for (int t = mode == EDIT_AREA ? T_RESET : 0; t < tool.length; ++t) {
            final float[] r = tool[t];
            if (x >= r[0] - slack && x <= r[2] + slack && y >= r[1] - slack && y <= r[3] + slack) return t;
        }
        return -1;
    }

    private void editDown(int id, float x, float y) {
        if (dragFinger >= 0) {  // a second finger, anywhere: the pinch
            if (pinchFinger < 0 && picked >= 0) {
                pinchFinger = id;
                pinchX = x;
                pinchY = y;
                pinchD0 = Math.max(1f, (float) Math.hypot(x - dragX, y - dragY));
                pinchS0 = scale[picked];
            }
            return;
        }
        if (toolHeld >= 0) return;
        toolHeld = toolAt(x, y, 4 * dp);
        if (toolHeld >= 0) return;
        // A finger on empty glass keeps the control picked, so a small one can be pinched from beside it.
        final int c = controlAt(x, y, true);
        if (c >= 0) {
            picked = c;
            out.buzz();
        }
        dragFinger = id;
        dragX = x;
        dragY = y;
        moving = c >= 0;
        if (picked >= 0) grab();
    }

    private boolean moving;

    private void grab() {
        grabX = cx[picked] - dragX;
        grabY = cy[picked] - dragY;
    }

    private void editMove(int id, float x, float y) {
        if (id == dragFinger) {
            dragX = x;
            dragY = y;
        } else if (id == pinchFinger) {
            pinchX = x;
            pinchY = y;
        } else {
            return;
        }
        if (picked < 0) return;
        if (pinchFinger >= 0) {
            scale[picked] = TouchLayout.clampScale(pinchS0 * (float) Math.hypot(pinchX - dragX, pinchY - dragY) / pinchD0);
        } else if (moving) {
            cx[picked] = Math.max(0, Math.min(w, x + grabX));
            cy[picked] = Math.max(0, Math.min(h, y + grabY));
        }
    }

    private void editUp(int id, float x, float y, boolean cancelled) {
        if (toolHeld >= 0) {
            final int t = toolHeld;
            toolHeld = -1;
            if (!cancelled && toolAt(x, y, 16 * dp) == t) useTool(t);
            return;
        }
        if (id != dragFinger && id != pinchFinger) return;
        if (picked >= 0 && (moving || pinchFinger >= 0)) save(picked);
        if (pinchFinger >= 0) {  // the finger left holds on where it is, without a jump
            if (id == dragFinger) {
                dragFinger = pinchFinger;
                dragX = pinchX;
                dragY = pinchY;
            }
            pinchFinger = -1;
            moving = false;  // (sizing is done: the other finger lifting must not nudge it)
            return;
        }
        dragFinger = -1;
    }

    private void save(int c) {
        store.put(key("lay", ID[c]), TouchLayout.format(TouchLayout.spotOf(cx[c], cy[c], w, h, scale[c])));
    }

    private void useTool(int t) {
        out.buzz();
        switch (t) {
            case T_SMALLER:
            case T_BIGGER:
                if (picked < 0) return;
                scale[picked] = TouchLayout.step(scale[picked], t == T_BIGGER);
                save(picked);
                return;
            case T_HIDE:
                if (picked < 0 || picked == MENU) return;
                hidden[picked] = !hidden[picked];
                store.put(key("hide", ID[picked]), hidden[picked] ? "1" : null);
                return;
            case T_RESET:
                for (String id : ID) {
                    store.put(key("lay", id), null);
                    store.put(key("hide", id), null);
                }
                picked = -1;
                place();
                return;
            default:
                edit(PLAY);
                out.editorClosed();
        }
    }

    // ---- the stick's area --------------------------------------------------------------------

    /** The area as the screen shows it: {left, top, right, bottom}. */
    float[] areaBox() {
        final boolean swap = set.on(TouchSettings.SWAP_SIDES);
        return new float[] {(swap ? 1f - area.right() : area.left()) * w, AREA_TOP * h,
                (swap ? 1f - area.left() : area.right()) * w, h};
    }

    private float areaX(float x) { return set.on(TouchSettings.SWAP_SIDES) ? 1f - x / w : x / w; }

    private void areaDown(int id, float x, float y) {
        if (dragFinger >= 0 || toolHeld >= 0) return;
        toolHeld = toolAt(x, y, 4 * dp);
        if (toolHeld >= 0) return;
        dragFinger = id;
        edge = area.edgeAt(areaX(x));
        grabX = (edge == StickArea.LEFT ? area.left() : area.right()) - areaX(x);
    }

    private void areaMove(int id, float x) {
        if (id == dragFinger) area.drag(edge, areaX(x) + grabX);
    }

    private void areaUp(int id, float x, float y, boolean cancelled) {
        if (toolHeld >= 0) {
            final int t = toolHeld;
            toolHeld = -1;
            if (cancelled || toolAt(x, y, 16 * dp) != t) return;
            out.buzz();
            if (t == T_RESET) {
                area.reset();
                area.suit(0f, AREA_WIDE);
                store.put(key("stick", "area"), null);
            } else {
                edit(PLAY);
                out.editorClosed();
            }
        } else if (id == dragFinger) {
            dragFinger = -1;
            store.put(key("stick", "area"), area.text());
        }
    }
}
