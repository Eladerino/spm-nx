package com.wiicompiled.spm;

/**
 * The on-screen controls' settings, as the game's Options menu keeps them ([touch] in Config.toml).
 * The keys, their order, defaults and steps are runtime/include/touch_settings.h's;
 * tools/android/tests/check_touch_settings.py fails when the two differ.
 */
final class TouchSettings {
    static final int CONTROLS = 0, MOVE_WITH = 1, OPACITY = 2, SIZE = 3, SWAP_SIDES = 4, VIBRATE = 5, STICK_SIZE = 6,
            STICK_PUSH = 7, STICK_DEAD = 8, STICK_FOLLOW = 9, STICK_HIDE = 10, SHAKE = 11, TILT = 12, LOOK = 13,
            MENU_FULL = 14, SWAP_LOOK = 15, COUNT = 16;

    static final String[] KEY = {
        "controls", "move_with", "opacity", "size", "swap_sides", "vibrate", "stick_size", "stick_push", "stick_dead",
        "stick_follow", "stick_hide", "shake", "tilt", "look", "menu_full",
        "swap_look",
    };
    static final int[] DEFAULT = {0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 0, 2, 1, 0, 0, 0};
    static final int[] STEPS = {3, 3, 4, 4, 2, 2, 4, 3, 3, 2, 2, 4, 2, 2, 2, 2};

    /* CONTROLS */
    static final int AUTO = 0, ALWAYS = 1, OFF = 2;
    /* MOVE_WITH */
    static final int FLOATING = 0, FIXED = 1, DPAD = 2;

    /* What the menu asks the app to do (TouchSettings::Request). */
    static final int ASK_NONE = 0, ASK_EDIT_LAYOUT = 1, ASK_STICK_AREA = 2, ASK_QUIT = 3, ASK_RESTART = 4,
            ASK_SHARE_LOGS = 5, ASK_ADD_MOD = 6, ASK_ADD_CHEATS = 7;

    private final int[] values = DEFAULT.clone();

    int get(int id) { return values[id]; }

    boolean on(int id) { return values[id] != 0; }

    void set(int id, int value) { values[id] = Math.max(0, Math.min(STEPS[id] - 1, value)); }

    /** The game's values, in order (anything after them is ignored). */
    void load(int[] from) {
        for (int i = 0; i < COUNT && i < from.length; ++i) set(i, from[i]);
    }
}
