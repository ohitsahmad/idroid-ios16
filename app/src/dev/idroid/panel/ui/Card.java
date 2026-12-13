// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * A card of rows, as iOS's settings have them: rounded, dark, one hairline between rows that
 * starts at the words rather than at the edge, and rows that dim under a finger instead of
 * rippling like a Material list.
 */
public final class Card extends LinearLayout {
    private boolean rows;

    public Card(Context c) {
        super(c);
        setOrientation(VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Palette.CARD);
        bg.setCornerRadius(Palette.dp(c, Palette.CARD_RADIUS));
        setBackground(bg);
        setClipToOutline(true);
        setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
    }

    /** A row with a tile in front of its words; {@link Icons#NONE} for words alone. */
    public Row row(int icon, int tileColour, CharSequence title, CharSequence subtitle) {
        if (rows) {
            View hairline = new View(getContext());
            hairline.setBackgroundColor(Palette.SEPARATOR);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    Math.max(1, Palette.dp(getContext(), 0.5f)));
            lp.leftMargin = Palette.dp(getContext(), icon == Icons.NONE ? 16 : 57);
            addView(hairline, lp);
        }
        rows = true;
        Row r = new Row(getContext(), icon, tileColour, title, subtitle);
        addView(r);
        return r;
    }

    public Row row(CharSequence title, CharSequence subtitle) {
        return row(Icons.NONE, 0, title, subtitle);
    }

    public Row row(CharSequence title) {
        return row(Icons.NONE, 0, title, null);
    }

    /** Something that is not a row: a code block, a picture, a paragraph inside the card. */
    public <T extends View> T custom(T v) {
        addView(v);
        return v;
    }

    static Drawable pressed(Context c) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] {android.R.attr.state_pressed}, new ColorDrawable(Palette.CARD_PRESSED));
        s.addState(new int[] {}, new ColorDrawable(Color.TRANSPARENT));
        return s;
    }

    /** A row: a tile, its title and a line under it, something at the end, and what it does. */
    public static final class Row extends LinearLayout {
        private final TextView titleView, subtitleView, detailView;
        private final Icons.Glyph chevron;
        private int detailColour = Palette.LABEL_2;

        Row(Context c, int icon, int tileColour, CharSequence title, CharSequence subtitle) {
            super(c);
            setOrientation(HORIZONTAL);
            setGravity(Gravity.CENTER_VERTICAL);
            int side = Palette.dp(c, 16);
            setPadding(side, Palette.dp(c, 11), Palette.dp(c, 14), Palette.dp(c, 11));
            setMinimumHeight(Palette.dp(c, 52));
            setBackground(pressed(c));
            Motion.press(this);

            if (icon != Icons.NONE) {
                FrameLayout tile = new FrameLayout(c);
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(tileColour);
                bg.setCornerRadius(Palette.dp(c, Palette.TILE_RADIUS));
                tile.setBackground(bg);
                Icons.Glyph glyph = new Icons.Glyph(c).setIcon(icon, Color.WHITE).size(18);
                tile.addView(glyph, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                        FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(Palette.dp(c, Palette.TILE),
                        Palette.dp(c, Palette.TILE));
                lp.rightMargin = Palette.dp(c, 12);
                addView(tile, lp);
            }

            LinearLayout words = new LinearLayout(c);
            words.setOrientation(VERTICAL);
            titleView = Type.text(c, Type.HEADLINE, Type.REGULAR, Palette.LABEL);
            titleView.setText(title);
            words.addView(titleView);
            subtitleView = Type.text(c, Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
            subtitleView.setText(subtitle);
            subtitleView.setVisibility(subtitle == null || subtitle.length() == 0 ? GONE : VISIBLE);
            LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT);
            slp.topMargin = Palette.dp(c, 2);
            words.addView(subtitleView, slp);
            addView(words, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

            detailView = Type.text(c, Type.SUBHEAD, Type.REGULAR, Palette.LABEL_2);
            detailView.setGravity(Gravity.END);
            // A version, a state, an error: two lines of it rather than a sentence cut off.
            detailView.setMaxLines(2);
            detailView.setEllipsize(android.text.TextUtils.TruncateAt.END);
            LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT);
            dlp.leftMargin = Palette.dp(c, 10);
            addView(detailView, dlp);

            chevron = new Icons.Glyph(c).setIcon(Icons.CHEVRON_RIGHT, Palette.LABEL_3).size(13);
            chevron.setVisibility(GONE);
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT);
            clp.leftMargin = Palette.dp(c, 10);
            addView(chevron, clp);
        }

        /** What the row says at its end: a version, a state, the answer to its tap. */
        public Row detail(CharSequence s) {
            detailView.setText(s);
            detailView.setVisibility(s == null || s.length() == 0 ? GONE : VISIBLE);
            return this;
        }

        public Row detailColour(int colour) {
            detailColour = colour;
            detailView.setTextColor(colour);
            return this;
        }

        public Row chevron() {
            chevron.setVisibility(VISIBLE);
            return this;
        }

        public Row title(CharSequence s) {
            titleView.setText(s);
            return this;
        }

        public Row subtitleColour(int colour) {
            subtitleView.setTextColor(colour);
            return this;
        }

        public Row subtitle(CharSequence s) {
            subtitleView.setText(s);
            subtitleView.setVisibility(s == null || s.length() == 0 ? GONE : VISIBLE);
            return this;
        }

        /** A tick, a cross, a warning: the row's verdict, in place of its chevron. */
        public Row mark(int icon, int colour) {
            chevron.setIcon(icon, colour).size(17);
            chevron.setVisibility(VISIBLE);
            return this;
        }

        public Row onTap(final Runnable r) {
            setOnClickListener(v -> {
                Haptics.tap(v);
                r.run();
            });
            return this;
        }
    }
}
