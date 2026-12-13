// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;
import android.view.animation.LinearInterpolator;

/**
 * A progress bar as iOS draws one: a thin capsule that fills, and, when the work has not said
 * how far it has got, a piece of light running along it rather than a spinning circle.
 */
public final class Progress extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private float shown, target = -1f, phase;
    private boolean first = true;
    private int colour = Palette.ACCENT;
    private boolean indeterminate;
    private float thickness = 6f;
    private ValueAnimator fill, sweep;

    public Progress(Context c) {
        super(c);
    }

    public Progress thickness(float dp) {
        thickness = dp;
        requestLayout();
        return this;
    }

    public Progress colour(int colour) {
        this.colour = colour;
        invalidate();
        return this;
    }

    /** How far the work has got, 0 to 1, eased from where the bar is now. */
    public void fraction(float f) {
        f = Math.max(0f, Math.min(1f, f));
        if (f == target) return;
        target = f;
        if (first) {  // a bar made for a page already at this value is there, not filling
            first = false;
            shown = f;
            invalidate();
            return;
        }
        if (fill != null) fill.cancel();
        fill = ValueAnimator.ofFloat(shown, f);
        fill.setDuration(420);
        fill.setInterpolator(Motion.EASE);
        fill.addUpdateListener(a -> {
            shown = (float) a.getAnimatedValue();
            invalidate();
        });
        fill.start();
    }

    public void indeterminate(boolean on) {
        if (indeterminate == on) return;
        indeterminate = on;
        // With animations turned off in the system's settings (the emulator does this), an
        // endless animator is a loop that never yields: the bar is drawn still instead.
        if (on && !ValueAnimator.areAnimatorsEnabled()) {
            invalidate();
            return;
        }
        if (sweep != null) {
            sweep.cancel();
            sweep = null;
        }
        if (on) {
            sweep = ValueAnimator.ofFloat(0f, 1f);
            sweep.setDuration(1250);
            sweep.setRepeatCount(ValueAnimator.INFINITE);
            sweep.setInterpolator(new LinearInterpolator());
            sweep.addUpdateListener(a -> {
                phase = (float) a.getAnimatedValue();
                invalidate();
            });
            sweep.start();
        } else {
            invalidate();
        }
    }

    @Override
    protected void onMeasure(int w, int h) {
        setMeasuredDimension(MeasureSpec.getSize(w), Palette.dp(getContext(), thickness));
    }

    @Override
    protected void onDetachedFromWindow() {
        if (sweep != null) sweep.cancel();
        if (fill != null) fill.cancel();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float h = getHeight(), r = h / 2f;
        rect.set(0, 0, getWidth(), h);
        paint.setColor(Palette.alpha(Palette.LABEL, 0.14f));
        canvas.drawRoundRect(rect, r, r, paint);
        paint.setColor(colour);
        if (indeterminate) {
            float w = getWidth() * 0.32f, x = (getWidth() + w) * phase - w;
            rect.set(x, 0, x + w, h);
            canvas.save();
            canvas.clipRect(0, 0, getWidth(), h);
            canvas.drawRoundRect(rect, r, r, paint);
            canvas.restore();
            return;
        }
        if (shown <= 0f) return;
        rect.set(0, 0, Math.max(h, getWidth() * shown), h);
        canvas.drawRoundRect(rect, r, r, paint);
    }
}
