// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;
import android.view.animation.LinearInterpolator;

/**
 * Where something is still being fetched: a dark block with a sheen passing over it, so the
 * page keeps its shape while the answer comes, instead of jumping when it does.
 */
public final class Skeleton extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final Matrix shift = new Matrix();
    private LinearGradient sheen;
    private float phase;
    private ValueAnimator anim;

    public Skeleton(Context c) {
        super(c);
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        sheen = new LinearGradient(-w, 0, 0, 0, new int[] {Palette.CARD, Palette.CARD_RAISED, Palette.CARD},
                new float[] {0f, 0.5f, 1f}, Shader.TileMode.CLAMP);
        paint.setShader(sheen);
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (!ValueAnimator.areAnimatorsEnabled()) {  // animations off: a still block, not a spin
            invalidate();
            return;
        }
        anim = ValueAnimator.ofFloat(0f, 2f);
        anim.setDuration(1400);
        anim.setRepeatCount(ValueAnimator.INFINITE);
        anim.setInterpolator(new LinearInterpolator());
        anim.addUpdateListener(a -> {
            phase = (float) a.getAnimatedValue();
            invalidate();
        });
        anim.start();
    }

    @Override
    protected void onDetachedFromWindow() {
        if (anim != null) anim.cancel();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (sheen == null) return;
        float w = getWidth(), h = getHeight(), r = Math.min(h / 2f, Palette.dp(getContext(), 8));
        shift.setTranslate(phase * w, 0);
        sheen.setLocalMatrix(shift);
        rect.set(0, 0, w, h);
        canvas.drawRoundRect(rect, r, r, paint);
    }
}
