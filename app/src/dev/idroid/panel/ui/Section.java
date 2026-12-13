// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * A card with the small grey heading above it that iOS puts there, and, if it needs one, a
 * line of explanation under it. Call them in the order they read: heading, card, footer.
 */
public final class Section extends LinearLayout {
    private Card card;

    public Section(Context c, float topDp) {
        super(c);
        setOrientation(VERTICAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Palette.dp(c, topDp);
        setLayoutParams(lp);
    }

    public Section heading(CharSequence s) {
        TextView t = Type.text(getContext(), Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
        t.setText(s);
        t.setAllCaps(false);
        t.setLetterSpacing(0.04f);
        t.setPadding(Palette.dp(getContext(), 4), 0, Palette.dp(getContext(), 4), Palette.dp(getContext(), 8));
        addView(t);
        return this;
    }

    public Card card() {
        card = new Card(getContext());
        addView(card);
        return card;
    }

    public Section footer(CharSequence s) {
        TextView t = Type.text(getContext(), Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
        t.setText(s);
        t.setPadding(Palette.dp(getContext(), 4), Palette.dp(getContext(), 8),
                Palette.dp(getContext(), 4), 0);
        addView(t);
        return this;
    }
}
