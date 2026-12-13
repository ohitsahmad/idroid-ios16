// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * A sheet from the bottom of the screen, as iOS asks a question: a title, what it is about, and
 * the choices as capsules, the one that goes ahead filled. It rises into place rather than
 * appearing, and the rest of the screen dims behind it.
 */
public final class Sheet extends Dialog {
    private final LinearLayout column;

    public Sheet(Activity a, CharSequence title, CharSequence message) {
        super(a);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        Window w = getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM);
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            WindowManager.LayoutParams lp = w.getAttributes();
            lp.dimAmount = 0.45f;
            w.setAttributes(lp);
            w.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.WRAP_CONTENT);
        }

        column = new LinearLayout(a);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(Palette.dp(a, 20), Palette.dp(a, 10), Palette.dp(a, 20), Palette.dp(a, 26));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Palette.CARD_RAISED);
        float r = Palette.dp(a, 24);
        bg.setCornerRadii(new float[] {r, r, r, r, 0, 0, 0, 0});
        column.setBackground(bg);

        View grabber = new View(a);
        GradientDrawable gb = new GradientDrawable();
        gb.setColor(Palette.LABEL_3);
        gb.setCornerRadius(Palette.dp(a, 2.5f));
        grabber.setBackground(gb);
        LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(Palette.dp(a, 36), Palette.dp(a, 5));
        glp.gravity = Gravity.CENTER_HORIZONTAL;
        glp.bottomMargin = Palette.dp(a, 16);
        column.addView(grabber, glp);

        TextView t = Type.text(a, Type.TITLE, Type.BOLD, Palette.LABEL);
        t.setText(title);
        t.setGravity(Gravity.CENTER_HORIZONTAL);
        column.addView(t);

        if (message != null && message.length() > 0) {
            TextView m = Type.text(a, Type.SUBHEAD, Type.REGULAR, Palette.LABEL_2);
            m.setText(message);
            m.setGravity(Gravity.CENTER_HORIZONTAL);
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT);
            mlp.topMargin = Palette.dp(a, 8);
            // Long words (release notes) scroll in their own part, so the choices stay reachable.
            if (message.length() > 320) {
                Capped scroll = new Capped(a, Palette.dp(a, 260));
                scroll.setVerticalScrollBarEnabled(false);
                scroll.addView(m);
                column.addView(scroll, mlp);
            } else {
                column.addView(m, mlp);
            }
        }
        setContentView(column);
    }

    /** A part of the sheet that scrolls once it is taller than it is allowed to be. */
    private static final class Capped extends android.widget.ScrollView {
        private final int max;

        Capped(android.content.Context c, int max) {
            super(c);
            this.max = max;
        }

        @Override
        protected void onMeasure(int w, int h) {
            super.onMeasure(w, MeasureSpec.makeMeasureSpec(max, MeasureSpec.AT_MOST));
        }
    }

    /** A choice: filled for the one that goes ahead, tinted for the others. */
    public Sheet action(CharSequence label, int style, Runnable then) {
        Capsule c = new Capsule(getContext(), style, label);
        c.wide();
        c.onTap(() -> {
            dismiss();
            if (then != null) then.run();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Palette.dp(getContext(), 12);
        column.addView(c, lp);
        return this;
    }

    /** The choice that throws something away: red words, no fill. */
    public Sheet destructive(CharSequence label, Runnable then) {
        Capsule c = new Capsule(getContext(), Capsule.TINTED, label);
        c.ink(Palette.BAD).wide();
        c.onTap(() -> {
            dismiss();
            if (then != null) then.run();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Palette.dp(getContext(), 12);
        column.addView(c, lp);
        return this;
    }

    @Override
    public void show() {
        super.show();
        column.setTranslationY(Palette.dp(getContext(), 48));
        column.setAlpha(0f);
        column.animate().translationY(0f).alpha(1f).setDuration(280).setInterpolator(Motion.EASE).start();
    }
}
