// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/** A button as iOS draws one: a capsule, filled for the one that matters, tinted for the rest. */
public final class Capsule extends LinearLayout {
    public static final int FILLED = 0, TINTED = 1, PLAIN = 2;

    private final TextView labelView;
    private final Icons.Glyph glyph;
    private final GradientDrawable bg = new GradientDrawable();
    private int fill, ink;

    public Capsule(Context c, int style, CharSequence text) {
        super(c);
        setOrientation(HORIZONTAL);
        setGravity(Gravity.CENTER);
        setClickable(true);
        setFocusable(true);
        setMinimumHeight(Palette.dp(c, 50));
        setPadding(Palette.dp(c, 20), Palette.dp(c, 12), Palette.dp(c, 20), Palette.dp(c, 12));
        bg.setCornerRadius(Palette.dp(c, 25));
        setBackground(bg);
        Motion.press(this);

        glyph = new Icons.Glyph(c).size(17);
        glyph.setVisibility(GONE);
        addView(glyph);

        labelView = Type.text(c, Type.HEADLINE, Type.MEDIUM, Palette.LABEL);
        labelView.setText(text);
        labelView.setGravity(Gravity.CENTER);
        // A long word ("Disable child process restrictions") takes a second line rather than
        // being cut in half.
        labelView.setMaxLines(2);
        labelView.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = Palette.dp(c, 8);
        addView(labelView, lp);

        switch (style) {
            case FILLED: fill(Palette.ACCENT); ink(Palette.ON_ACCENT); break;
            case TINTED: fill(Palette.CARD_RAISED); ink(Palette.LABEL); break;
            default: fill(0x00000000); ink(Palette.ACCENT); break;
        }
    }

    public Capsule fill(int colour) {
        fill = colour;
        bg.setColor(colour);
        return this;
    }

    public Capsule ink(int colour) {
        ink = colour;
        labelView.setTextColor(colour);
        glyph.setIcon(glyphIcon, colour);
        return this;
    }

    public Capsule label(CharSequence s) {
        labelView.setText(s);
        return this;
    }

    public CharSequence label() {
        return labelView.getText();
    }

    private int glyphIcon = Icons.NONE;

    public Capsule icon(int icon) {
        glyphIcon = icon;
        glyph.setIcon(icon, ink).setVisibility(icon == Icons.NONE ? GONE : VISIBLE);
        return this;
    }

    public Capsule onTap(final Runnable r) {
        setOnClickListener(v -> {
            Haptics.choose(v);
            r.run();
        });
        return this;
    }

    @Override
    public void setEnabled(boolean on) {
        super.setEnabled(on);
        setAlpha(on ? 1f : 0.38f);
        setClickable(on);
    }

    /** A button that fills the width it is given. */
    public Capsule wide() {
        setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        return this;
    }
}
