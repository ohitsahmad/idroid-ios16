// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.view.MotionEvent;
import android.view.View;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.Interpolator;
import android.view.animation.PathInterpolator;

/**
 * How the app moves: the ease of iOS (fast out, settling), a row that dims and shrinks a
 * little under a finger, and a page whose pieces rise in in order rather than all at once.
 */
public final class Motion {
    public static final Interpolator EASE = new PathInterpolator(0.2f, 0f, 0f, 1f);
    public static final Interpolator DECEL = new DecelerateInterpolator(1.7f);

    private Motion() {}

    /** Under a finger: a row or a button presses in, and springs back when the finger goes. */
    public static void press(View v) {
        final float to = 0.975f;
        v.setOnTouchListener((view, e) -> {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    view.animate().cancel();
                    view.animate().scaleX(to).scaleY(to).setDuration(110).setInterpolator(EASE).start();
                    break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    view.animate().cancel();
                    view.animate().scaleX(1f).scaleY(1f).setDuration(220).setInterpolator(DECEL).start();
                    break;
                default:
                    break;
            }
            return false;  // the click still comes
        });
    }

    /** A page's pieces, rising in in order: the title first, then each card. */
    public static void enter(View v, int index) {
        v.setAlpha(0f);
        v.setTranslationY(Palette.dp(v.getContext(), 10));
        // Capped: a page with ten pieces would otherwise take a third of a second to finish
        // arriving, which reads as slowness rather than as motion.
        v.animate().alpha(1f).translationY(0f).setDuration(300).setStartDelay(Math.min(index, 6) * 28L)
                .setInterpolator(EASE).start();
    }

    /** Something arriving where something else was: the new one fades in over it. */
    public static void swapIn(View v) {
        v.setAlpha(0f);
        v.animate().alpha(1f).setDuration(220).setInterpolator(EASE).start();
    }
}
