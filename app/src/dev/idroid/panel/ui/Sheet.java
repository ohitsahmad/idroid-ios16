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
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * A sheet from the bottom of the screen, as iOS asks a question: a title, what it is about, and
 * the choices as capsules, the one that goes ahead filled. It rises into place rather than
 * appearing, and the rest of the screen dims behind it.
 *
 * Its width is the screen's, set three ways (the window's layout, the content's own parameters,
 * and a minimum width of the display) because a dialog's window measures its content before the
 * layout it is given takes effect: with only the window's layout, a long text measured against
 * nothing at all and the sheet collapsed to the width of its longest word.
 */
public final class Sheet extends Dialog {
    private final LinearLayout column;
    private final FrameLayout wrap;
    private final int width;

    public Sheet(Activity a, CharSequence title, CharSequence message) {
        super(a);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        // A sheet is the screen less a margin, as iOS draws it, not the screen itself.
        width = a.getResources().getDisplayMetrics().widthPixels - 2 * Palette.dp(a, 8);

        column = new LinearLayout(a);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setMinimumWidth(width);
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
            boolean long_ = message.length() > 320;  // release notes rather than a sentence
            TextView m = Type.text(a, Type.SUBHEAD, Type.REGULAR, Palette.LABEL_2);
            m.setText(message);
            m.setGravity(long_ ? Gravity.START : Gravity.CENTER_HORIZONTAL);
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT);
            mlp.topMargin = Palette.dp(a, 8);
            if (long_) {
                Capped scroll = new Capped(a, Math.max(Palette.dp(a, 200), width * 2 / 5));
                scroll.setVerticalScrollBarEnabled(false);
                scroll.addView(m, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                        FrameLayout.LayoutParams.WRAP_CONTENT));
                column.addView(scroll, mlp);
            } else {
                column.addView(m, mlp);
            }
        }

        // The content, in a frame that is the screen's width, set as the content view with its
        // own parameters rather than left to the window's measurement.
        wrap = new FrameLayout(a);
        wrap.addView(column, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));
        setContentView(wrap, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT));
        fit();
    }

    /** The window: at the bottom, the width of the screen, dimming what is behind it. */
    private void fit() {
        Window w = getWindow();
        if (w == null) return;
        w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        w.setGravity(Gravity.BOTTOM);
        w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        WindowManager.LayoutParams lp = w.getAttributes();
        lp.width = width;
        lp.height = WindowManager.LayoutParams.WRAP_CONTENT;
        lp.dimAmount = 0.45f;
        w.setAttributes(lp);
        w.setLayout(width, WindowManager.LayoutParams.WRAP_CONTENT);
        // The phone's navigation bar, if it has one, is room the sheet's last button needs.
        wrap.setOnApplyWindowInsetsListener((v, in) -> {
            int bottom = in.getSystemWindowInsetBottom();
            column.setPadding(column.getPaddingLeft(), column.getPaddingTop(), column.getPaddingRight(),
                    Palette.dp(getContext(), 26) + bottom);
            return in;
        });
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
        fit();  // the window's layout again, once it is on the screen: some devices keep the first
        column.setTranslationY(Palette.dp(getContext(), 48));
        column.setAlpha(0f);
        column.animate().translationY(0f).alpha(1f).setDuration(280).setInterpolator(Motion.EASE).start();
    }
}
