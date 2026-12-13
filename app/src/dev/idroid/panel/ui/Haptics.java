// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui;

import android.view.HapticFeedbackConstants;
import android.view.View;

/** The phone's tick under a finger, as iOS gives one: short on a row, firmer on a choice. */
public final class Haptics {
    private Haptics() {}

    public static void tap(View v) {
        v.performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK);
    }

    public static void choose(View v) {
        v.performHapticFeedback(HapticFeedbackConstants.CONFIRM);
    }

    public static void refuse(View v) {
        v.performHapticFeedback(HapticFeedbackConstants.REJECT);
    }
}
