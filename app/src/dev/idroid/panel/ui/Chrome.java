// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * A page of the app: a bar that stays, a title that scrolls away under it, and the cards. The
 * bar's title fades in as the large one goes, which is how iOS says "this is still the page you
 * are on" without a bar of its own at rest.
 */
public final class Chrome {
    public final LinearLayout root;
    public final FrameLayout bar;
    public final ScrollView scroll;
    public final LinearLayout body;

    private final TextView inline;
    private final Icons.Glyph back;

    private Chrome(Activity a) {
        root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Palette.BG);

        bar = new FrameLayout(a);
        bar.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                Palette.dp(a, 52)));

        back = new Icons.Glyph(a).setIcon(Icons.CHEVRON_LEFT, Palette.ACCENT).size(22);
        back.setPadding(Palette.dp(a, 12), Palette.dp(a, 12), Palette.dp(a, 12), Palette.dp(a, 12));
        back.setVisibility(View.GONE);
        FrameLayout.LayoutParams blp = new FrameLayout.LayoutParams(Palette.dp(a, 46), Palette.dp(a, 46),
                Gravity.START | Gravity.CENTER_VERTICAL);
        blp.leftMargin = Palette.dp(a, 4);
        bar.addView(back, blp);

        inline = Type.text(a, Type.HEADLINE, Type.MEDIUM, Palette.LABEL);
        inline.setGravity(Gravity.CENTER);
        inline.setSingleLine(true);
        // Room for the back button at either side, so a long page name shortens instead of
        // running under it.
        inline.setMaxWidth(a.getResources().getDisplayMetrics().widthPixels - 2 * Palette.dp(a, 56));
        inline.setEllipsize(android.text.TextUtils.TruncateAt.END);
        inline.setAlpha(0f);
        bar.addView(inline, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        root.addView(bar);

        scroll = new ScrollView(a);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setClipToPadding(false);
        body = new LinearLayout(a);
        body.setOrientation(LinearLayout.VERTICAL);
        int side = Palette.dp(a, 20);
        body.setPadding(side, 0, side, Palette.dp(a, 28));
        scroll.addView(body, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));

        scroll.setOnScrollChangeListener((v, x, y, ox, oy) ->
                inline.setAlpha(Math.max(0f, Math.min(1f, (y - 26f) / 34f))));
    }

    public static Chrome of(Activity a) {
        Chrome c = new Chrome(a);
        a.setContentView(c.root);
        c.insets();
        return c;
    }

    /** The status and navigation bars' room, taken by the page rather than given to it. */
    @SuppressWarnings("deprecation")
    private void insets() {
        root.setOnApplyWindowInsetsListener((v, in) -> {
            v.setPadding(0, in.getSystemWindowInsetTop(), 0, in.getSystemWindowInsetBottom());
            return in;
        });
    }

    /** Whether the bar has a way back: not on the page the app opened on. */
    public Chrome showBack(boolean show) {
        back.setVisibility(show ? View.VISIBLE : View.GONE);
        return this;
    }

    public Chrome onBack(final Runnable r) {
        back.setVisibility(View.VISIBLE);
        back.setOnClickListener(v -> {
            Haptics.tap(v);
            r.run();
        });
        return this;
    }

    /** The large title at the top of the page; the bar's own fades in as this one leaves. */
    public TextView largeTitle(CharSequence s) {
        TextView t = Type.text(body.getContext(), Type.LARGE_TITLE, Type.BOLD, Palette.LABEL);
        t.setText(s);
        t.setLetterSpacing(-0.015f);
        t.setPadding(0, Palette.dp(body.getContext(), 4), 0, Palette.dp(body.getContext(), 14));
        body.addView(t);
        return t;
    }

    /** A bar that stays under the page: the one thing a screen wants reachable at its end. */
    public LinearLayout bottom() {
        LinearLayout b = new LinearLayout(root.getContext());
        b.setOrientation(LinearLayout.VERTICAL);
        int side = Palette.dp(root.getContext(), 20);
        b.setPadding(side, Palette.dp(root.getContext(), 8), side, Palette.dp(root.getContext(), 16));
        b.setBackgroundColor(Palette.BG);
        root.addView(b);
        return b;
    }

    public Chrome title(CharSequence s) {
        inline.setText(s);
        return this;
    }

    public void top() {
        scroll.scrollTo(0, 0);
        inline.setAlpha(0f);
    }

    /** A line of words under everything, the way iOS says where a version came from. */
    public TextView footnote(CharSequence s) {
        TextView t = Type.text(body.getContext(), Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
        t.setText(s);
        t.setPadding(Palette.dp(body.getContext(), 4), Palette.dp(body.getContext(), 22),
                Palette.dp(body.getContext(), 4), 0);
        body.addView(t);
        return t;
    }

    /** A paragraph between cards: the app explaining itself. */
    public TextView paragraph(CharSequence s) {
        TextView t = Type.text(body.getContext(), Type.SUBHEAD, Type.REGULAR, Palette.LABEL_2);
        t.setText(s);
        t.setLineSpacing(0f, 1.32f);
        t.setPadding(Palette.dp(body.getContext(), 4), Palette.dp(body.getContext(), 18),
                Palette.dp(body.getContext(), 4), 0);
        body.addView(t);
        return t;
    }

    static View rule(Activity a) {
        View v = new View(a);
        v.setBackground(new ColorDrawable(Color.TRANSPARENT));
        return v;
    }
}
