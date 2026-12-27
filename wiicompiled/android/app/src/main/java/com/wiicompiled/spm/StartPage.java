package com.wiicompiled.spm;

import android.content.Context;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * The start screen's page. Until a game is in: the three steps that get it there, with the import
 * buttons in the third. After that: Play, and the few things worth doing before it.
 */
final class StartPage {
    interface Actions {
        void play();
        void importFolder();
        void importZip();
        void settings();
        void toggleSkip();
        void help();
        void credits();
    }

    static final int FILL = LinearLayout.LayoutParams.MATCH_PARENT, WRAP = LinearLayout.LayoutParams.WRAP_CONTENT;

    final ScrollView view;
    private final Context context;
    private final float dp;
    private final TextView note, skip;
    private final LinearLayout setup, ready;

    StartPage(Context context, Actions on, String version) {
        this.context = context;
        dp = context.getResources().getDisplayMetrics().density;
        final LinearLayout column = column();
        column.setPadding(dp(28), dp(20), dp(16), dp(20));

        final TextView title = text("Super Paper Mario", 32, Paper.INK, true);
        column.addView(title);
        final TextView under = text("On your phone, from your own disc", 16, Paper.FAINT, false);
        column.addView(under);

        // What is wrong, or what is going on. Gone when there is nothing to say.
        note = text("", 15, Paper.INK, false);
        note.setBackground(Paper.card(dp, 12, Paper.YELLOW, 4));
        note.setPadding(dp(16), dp(12), dp(20), dp(16));
        column.addView(note, at(FILL, 16));

        setup = column();
        setup.addView(step("1", Paper.RED, "In Dolphin on a computer, extract your disc",
                "Right-click Super Paper Mario and choose Properties, then Filesystem. Right-click the disc at "
                + "the top and choose Extract Entire Disc.\n"
                + "It has to be the USA disc, revision 0. The Info tab shows both.", null), at(FILL, 14));
        setup.addView(step("2", Paper.BLUE, "Copy the folder to this phone",
                "By USB cable, or as one zip through your cloud drive. Downloads is a fine place for it.", null), at(FILL, 10));
        final LinearLayout pick = column();
        pick.addView(button("Choose the folder", Paper.GREEN, true, 3, on::importFolder), at(FILL, 10));
        pick.addView(button("Choose a zip", Paper.CREAM, false, 5, on::importZip), at(FILL, 6));
        setup.addView(step("3", Paper.GREEN, "Bring it into the app",
                "The app checks that it's the right game, and tells you what's wrong if it isn't.", pick), at(FILL, 10));
        column.addView(setup, at(FILL, 0));

        ready = column();
        final TextView play = button("Play", Paper.RED, true, 1, on::play);
        play.setTextSize(TypedValue.COMPLEX_UNIT_SP, 26);
        play.setPadding(dp(16), dp(16), dp(20), dp(20));
        ready.addView(play, at(FILL, 20));
        skip = button("", Paper.CREAM, false, 2, on::toggleSkip);
        ready.addView(skip, at(FILL, 10));
        ready.addView(text("When it's on, the app opens right into the game. Quit game in the game's Options brings "
                + "you back to this page.", 14, Paper.FAINT, false), at(FILL, 4));
        final TextView again = text("Change the game files", 17, Paper.INK, true);
        ready.addView(again, at(FILL, 24));
        ready.addView(text("Your game is already in. Bring it in again only if something is wrong with it. "
                + "Your saves stay.", 14, Paper.FAINT, false), at(FILL, 2));
        final LinearLayout both = new LinearLayout(context);
        both.setOrientation(LinearLayout.HORIZONTAL);
        final LinearLayout.LayoutParams left = new LinearLayout.LayoutParams(0, WRAP, 1f), right = new LinearLayout.LayoutParams(0, WRAP, 1f);
        right.leftMargin = dp(8);
        both.addView(button("Folder", Paper.CREAM, false, 6, on::importFolder), left);
        both.addView(button("Zip", Paper.CREAM, false, 7, on::importZip), right);
        ready.addView(both, at(FILL, 8));
        column.addView(ready, at(FILL, 0));

        final LinearLayout foot = new LinearLayout(context);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        final String[] names = {"Settings", "Help", "Credits"};
        final Runnable[] does = {on::settings, on::help, on::credits};
        for (int i = 0; i < names.length; ++i) {
            final Runnable act = does[i];
            final TextView link = text(names[i], 17, Paper.BLUE, true);
            link.setPadding(0, dp(12), dp(24), dp(12));
            link.setOnClickListener(v -> act.run());
            foot.addView(link);
        }
        column.addView(foot, at(FILL, 14));
        column.addView(text(version, 13, Paper.FAINT, false));

        // A wide screen keeps the page a readable width, in the middle.
        final LinearLayout middle = new LinearLayout(context);
        middle.setGravity(Gravity.CENTER_HORIZONTAL);
        final int wide = Math.min(context.getResources().getDisplayMetrics().widthPixels, dp(600));
        middle.addView(column, new LinearLayout.LayoutParams(wide, WRAP));
        view = new ScrollView(context);
        view.setBackground(Paper.page(dp));
        view.addView(middle);
    }

    /** `problem`: why the game that is in can't be played, or null. */
    void show(boolean present, String problem, boolean skipOn) {
        final boolean plays = present && problem == null;
        ready.setVisibility(plays ? View.VISIBLE : View.GONE);
        setup.setVisibility(plays ? View.GONE : View.VISIBLE);
        say(present && problem != null ? "The game files in the app can't be played. " + problem : "");
        skip.setText("Skip this page: " + (skipOn ? "On" : "Off"));
    }

    void say(String what) {
        note.setText(what);
        note.setVisibility(what.isEmpty() ? View.GONE : View.VISIBLE);
    }

    // ---- pieces, for the dialogs too ----------------------------------------------------------

    LinearLayout column() {
        final LinearLayout column = new LinearLayout(context);
        column.setOrientation(LinearLayout.VERTICAL);
        return column;
    }

    TextView text(String value, int sp, int colour, boolean bold) {
        final TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        view.setTextColor(colour);
        view.setLineSpacing(dp(2), 1f);
        if (bold) view.setTypeface(Typeface.create("sans-serif-rounded", Typeface.BOLD));
        return view;
    }

    private LinearLayout step(String number, int colour, String title, String body, View more) {
        final LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setBackground(Paper.card(dp, 12, Paper.CREAM, number.charAt(0)));
        card.setPadding(dp(12), dp(14), dp(20), dp(20));
        final TextView disc = text(number, 19, 0xFFFFFFFF, true);
        disc.setGravity(Gravity.CENTER);
        disc.setPadding(0, 0, dp(3), dp(4));
        disc.setBackground(Paper.card(dp, 40, colour, number.charAt(0) + 3));
        card.addView(disc, new LinearLayout.LayoutParams(dp(42), dp(43)));
        final LinearLayout words = column();
        words.addView(text(title, 18, Paper.INK, true));
        words.addView(text(body, 15, Paper.INK, false), at(FILL, 4));
        if (more != null) words.addView(more, at(FILL, 0));
        final LinearLayout.LayoutParams beside = new LinearLayout.LayoutParams(0, WRAP, 1f);
        beside.leftMargin = dp(12);
        card.addView(words, beside);
        return card;
    }

    /** `light`: white letters, for a strong colour. */
    private TextView button(String label, int colour, boolean light, int seed, Runnable act) {
        final TextView view = text(label, 18, light ? 0xFFFFFFFF : Paper.INK, true);
        view.setGravity(Gravity.CENTER);
        view.setPadding(dp(16), dp(12), dp(20), dp(16));
        view.setBackground(Paper.button(dp, colour, seed));
        view.setFocusable(true);
        view.setOnClickListener(v -> act.run());
        return view;
    }

    private LinearLayout.LayoutParams at(int width, int above) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(width, WRAP);
        params.topMargin = dp(above);
        return params;
    }

    private int dp(int value) { return Math.round(value * dp); }
}
