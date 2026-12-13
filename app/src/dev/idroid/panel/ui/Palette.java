// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.content.Context;
import android.util.TypedValue;

/**
 * The app's colours and metrics: iOS dark, with the app's green as the one accent. The guide
 * and the settings are black like the panel they lead to, so that iOS arriving is a change of
 * picture, not of app.
 */
public final class Palette {
    public static final int BG = 0xFF000000;
    public static final int CARD = 0xFF1C1C1E;
    public static final int CARD_PRESSED = 0xFF2C2C2E;
    public static final int CARD_RAISED = 0xFF2C2C2E;
    public static final int SEPARATOR = 0xFF2E2E31;
    public static final int CODE = 0xFF131315;

    public static final int LABEL = 0xFFFFFFFF;
    public static final int LABEL_2 = 0x99EBEBF5;
    public static final int LABEL_3 = 0x4DEBEBF5;

    /** The one accent: the app's green, in the shade iOS dark uses for a system green. */
    public static final int ACCENT = 0xFF30D158;
    public static final int ACCENT_SOFT = 0x1F30D158;
    public static final int ON_ACCENT = 0xFF04240E;

    public static final int OK = 0xFF30D158, WARN = 0xFFFF9F0A, BAD = 0xFFFF453A, INFO = 0xFF0A84FF;

    // The tiles in front of a row's words, as iOS's settings have them: a colour per subject.
    public static final int TILE_BLUE = 0xFF0A84FF, TILE_GREEN = 0xFF30D158, TILE_ORANGE = 0xFFFF9F0A,
            TILE_RED = 0xFFFF453A, TILE_PURPLE = 0xFFBF5AF2, TILE_TEAL = 0xFF40C8E0, TILE_GREY = 0xFF48484A;

    public static final float CARD_RADIUS = 14f, TILE = 29f, TILE_RADIUS = 8f;

    private Palette() {}

    public static int dp(Context c, float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, c.getResources().getDisplayMetrics()));
    }

    /** A colour of this colour at another opacity, 0 to 1. */
    public static int alpha(int colour, float a) {
        return (colour & 0x00FFFFFF) | (Math.round(255 * a) << 24);
    }
}
