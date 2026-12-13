// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.widget.TextView;

/** The app's type: Roboto, the sizes of iOS's settings. */
public final class Type {
    public static final Typeface REGULAR = Typeface.create("sans-serif", Typeface.NORMAL);
    public static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    public static final Typeface BOLD = Typeface.create("sans-serif", Typeface.BOLD);
    public static final Typeface MONO = Typeface.create("monospace", Typeface.NORMAL);

    public static final float LARGE_TITLE = 34, TITLE = 22, HEADLINE = 17, BODY = 17, SUBHEAD = 15,
            FOOTNOTE = 13, CAPTION = 12;

    private Type() {}

    public static TextView text(Context c, float sp, Typeface face, int colour) {
        TextView t = new TextView(c);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTypeface(face);
        t.setTextColor(colour);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(0f, 1.18f);
        return t;
    }
}
