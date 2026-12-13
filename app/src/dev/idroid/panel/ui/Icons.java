// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.TypedValue;
import android.view.View;

/**
 * The app's icons: the filled Cupertino shapes, drawn here as paths on a 24 unit grid so that
 * they carry no font, no drawable and no licence of someone else's set. A stroke is two units
 * wide with round ends, which is what makes them read as iOS's at a glance.
 */
public final class Icons {
    public static final int NONE = 0, CHEVRON_RIGHT = 1, CHEVRON_LEFT = 2, CHECK = 3, XMARK = 4,
            EXCLAMATION = 5, ARROW_DOWN_CIRCLE = 6, BUBBLE = 7, DOC_TEXT = 8, DOC = 9, INFO = 10,
            SLIDERS = 11, ARROW_UP_RIGHT = 12, CHIP = 13, DISPLAY = 14, LAYERS = 15, DOWNLOAD = 16,
            BATTERY = 17, COPY = 18, FOLDER = 19, CLOCK = 20, SHIELD = 21;

    private static final Path[] PATHS = new Path[22];
    private static final boolean[] FILLED = new boolean[22];

    private Icons() {}

    private static void fill(int icon, Path p) {
        PATHS[icon] = p;
        FILLED[icon] = true;
    }

    private static void line(int icon, Path p) {
        PATHS[icon] = p;
        FILLED[icon] = false;
    }

    private static Path path() {
        return new Path();
    }

    private static Path line(Path p, float x1, float y1, float x2, float y2) {
        p.moveTo(x1, y1);
        p.lineTo(x2, y2);
        return p;
    }

    private static Path roundRect(Path p, float l, float t, float r, float b, float radius) {
        p.addRoundRect(new RectF(l, t, r, b), radius, radius, Path.Direction.CW);
        return p;
    }

    /** The path of an icon, made the first time it is asked for. */
    public static synchronized Path path(int icon) {
        Path p = PATHS[icon];
        if (p != null) return p;
        p = path();
        switch (icon) {
            case CHEVRON_RIGHT: line(p, 9f, 5f, 16f, 12f); p.lineTo(9f, 19f); line(icon, p); break;
            case CHEVRON_LEFT: line(p, 15f, 5f, 8f, 12f); p.lineTo(15f, 19f); line(icon, p); break;
            case CHECK: line(p, 4.8f, 12.6f, 9.6f, 17.4f); p.lineTo(19.2f, 6.6f); line(icon, p); break;
            case XMARK: line(p, 6f, 6f, 18f, 18f); line(p, 18f, 6f, 6f, 18f); line(icon, p); break;
            case EXCLAMATION:
                roundRect(p, 10.85f, 4.6f, 13.15f, 14.2f, 1.15f);
                p.addCircle(12f, 17.9f, 1.55f, Path.Direction.CW);
                fill(icon, p);
                break;
            case ARROW_DOWN_CIRCLE:
                p.addCircle(12f, 12f, 9f, Path.Direction.CW);
                line(p, 12f, 7.2f, 12f, 16.4f);
                line(p, 8.2f, 12.5f, 12f, 16.4f);
                line(p, 15.8f, 12.5f, 12f, 16.4f);
                line(icon, p);
                break;
            case BUBBLE:
                roundRect(p, 3f, 4f, 21f, 16.6f, 5f);
                p.moveTo(7.4f, 15.4f);
                p.lineTo(7.4f, 21f);
                p.lineTo(12.4f, 16.4f);
                p.close();
                fill(icon, p);
                break;
            case DOC_TEXT:
                roundRect(p, 5f, 3f, 19f, 21f, 3f);
                line(p, 8.4f, 8.6f, 15.6f, 8.6f);
                line(p, 8.4f, 12.2f, 15.6f, 12.2f);
                line(p, 8.4f, 15.8f, 13f, 15.8f);
                line(icon, p);
                break;
            case DOC:
                roundRect(p, 5f, 3f, 19f, 21f, 3f);
                line(icon, p);
                break;
            case INFO:
                p.addCircle(12f, 12f, 9f, Path.Direction.CW);
                line(icon, p);
                PATHS[icon] = p;
                // the i, drawn with the circle: a dot and a stem, filled
                p.addCircle(12f, 7.9f, 1.35f, Path.Direction.CW);
                roundRect(p, 10.95f, 10.6f, 13.05f, 17f, 1.05f);
                FILLED[icon] = false;
                MIXED[icon] = true;
                break;
            case SLIDERS:
                line(p, 3.6f, 7f, 20.4f, 7f);
                line(p, 3.6f, 12f, 20.4f, 12f);
                line(p, 3.6f, 17f, 20.4f, 17f);
                line(icon, p);
                PATHS[icon] = p;
                p.addCircle(9f, 7f, 2.5f, Path.Direction.CW);
                p.addCircle(15f, 12f, 2.5f, Path.Direction.CW);
                p.addCircle(8f, 17f, 2.5f, Path.Direction.CW);
                MIXED[icon] = true;
                break;
            case ARROW_UP_RIGHT:
                line(p, 7f, 17f, 16.6f, 7.4f);
                p.moveTo(9.6f, 7f);
                p.lineTo(17f, 7f);
                p.lineTo(17f, 14.4f);
                line(icon, p);
                break;
            case CHIP:
                roundRect(p, 6f, 6f, 18f, 18f, 2.4f);
                roundRect(p, 10f, 10f, 14f, 14f, 1.2f);
                line(p, 9.2f, 6f, 9.2f, 3.2f);
                line(p, 12f, 6f, 12f, 3.2f);
                line(p, 14.8f, 6f, 14.8f, 3.2f);
                line(p, 9.2f, 18f, 9.2f, 20.8f);
                line(p, 12f, 18f, 12f, 20.8f);
                line(p, 14.8f, 18f, 14.8f, 20.8f);
                line(p, 6f, 9.4f, 3.2f, 9.4f);
                line(p, 6f, 14.6f, 3.2f, 14.6f);
                line(p, 18f, 9.4f, 20.8f, 9.4f);
                line(p, 18f, 14.6f, 20.8f, 14.6f);
                line(icon, p);
                break;
            case DISPLAY:
                roundRect(p, 3f, 5f, 21f, 16f, 2.6f);
                line(p, 12f, 16f, 12f, 20f);
                line(p, 8.6f, 20f, 15.4f, 20f);
                line(icon, p);
                break;
            case LAYERS:
                p.moveTo(12f, 3.4f); p.lineTo(20f, 8f); p.lineTo(12f, 12.6f); p.lineTo(4f, 8f); p.close();
                p.moveTo(4f, 12f); p.lineTo(12f, 16.6f); p.lineTo(20f, 12f);
                p.moveTo(4f, 16.2f); p.lineTo(12f, 20.8f); p.lineTo(20f, 16.2f);
                line(icon, p);
                break;
            case DOWNLOAD:
                line(p, 12f, 3.4f, 12f, 15.2f);
                line(p, 7.2f, 10.4f, 12f, 15.2f);
                line(p, 16.8f, 10.4f, 12f, 15.2f);
                line(p, 4.4f, 20.2f, 19.6f, 20.2f);
                line(icon, p);
                break;
            case BATTERY:
                roundRect(p, 2.4f, 7f, 18.6f, 17f, 3.2f);
                line(icon, p);
                PATHS[icon] = p;
                roundRect(p, 19.4f, 10.2f, 21.4f, 13.8f, 1f);
                roundRect(p, 4.6f, 9.2f, 13f, 14.8f, 1.6f);
                MIXED[icon] = true;
                break;
            case COPY:
                roundRect(p, 3.6f, 3.6f, 15.4f, 15.4f, 3f);
                roundRect(p, 8.6f, 8.6f, 20.4f, 20.4f, 3f);
                line(icon, p);
                break;
            case FOLDER:
                p.moveTo(3.6f, 18.6f);
                p.lineTo(3.6f, 7.4f);
                p.lineTo(9.4f, 7.4f);
                p.lineTo(11.4f, 10f);
                p.lineTo(20.4f, 10f);
                p.lineTo(20.4f, 18.6f);
                p.close();
                line(icon, p);
                break;
            case CLOCK:
                p.addCircle(12f, 12f, 8.6f, Path.Direction.CW);
                line(p, 12f, 7.2f, 12f, 12.4f);
                line(p, 12f, 12.4f, 15.6f, 14.4f);
                line(icon, p);
                break;
            case SHIELD:
                p.moveTo(12f, 3f);
                p.lineTo(19.6f, 5.8f);
                p.lineTo(19.6f, 12f);
                p.quadTo(19.6f, 17.6f, 12f, 21f);
                p.quadTo(4.4f, 17.6f, 4.4f, 12f);
                p.lineTo(4.4f, 5.8f);
                p.close();
                line(icon, p);
                break;
            default: break;
        }
        return p;
    }

    /** Icons drawn as a line and a fill together (the i of info, the knobs of sliders). */
    private static final boolean[] MIXED = new boolean[22];

    public static boolean isMixed(int icon) {
        return MIXED[icon];
    }

    public static boolean isFilled(int icon) {
        return FILLED[icon];
    }

    /** An icon at a size, in a colour. */
    public static final class Glyph extends View {
        private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG), fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int icon;
        private float size;

        public Glyph(Context c) {
            super(c);
            stroke.setStyle(Paint.Style.STROKE);
            stroke.setStrokeWidth(2f);
            stroke.setStrokeCap(Paint.Cap.ROUND);
            stroke.setStrokeJoin(Paint.Join.ROUND);
            fillPaint.setStyle(Paint.Style.FILL);
            setIcon(NONE, Palette.LABEL);
            size = Palette.dp(c, 24);
        }

        public Glyph setIcon(int icon, int colour) {
            this.icon = icon;
            stroke.setColor(colour);
            fillPaint.setColor(colour);
            invalidate();
            return this;
        }

        public Glyph size(float dp) {
            size = Palette.dp(getContext(), dp);
            requestLayout();
            return this;
        }

        @Override
        protected void onMeasure(int w, int h) {
            int s = Math.round(size);
            setMeasuredDimension(s, s);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (icon == NONE) return;
            Path p = path(icon);
            float s = getWidth() / 24f;
            boolean filled = isFilled(icon);
            canvas.save();
            canvas.scale(s, s);
            if (filled || isMixed(icon)) canvas.drawPath(p, fillPaint);
            if (!filled) canvas.drawPath(p, stroke);
            canvas.restore();
        }
    }
}
