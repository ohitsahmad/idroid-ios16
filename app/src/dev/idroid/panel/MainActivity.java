package dev.idroid.panel;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

/**
 * The iPhone that runs on this device: boots it (Kernel) and shows its screen, and around
 * it the buttons a phone has on its sides. The Android volume keys are the phone's volume
 * keys.
 */
public final class MainActivity extends Activity {
    private PanelLink link;
    private PanelView panel;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().getAttributes().layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        panel = new PanelView(this);
        root.addView(panel, new FrameLayout.LayoutParams(-1, -1));
        link = new PanelLink(panel);
        panel.setLink(link);

        // The side button, on the right edge where the phone has it; volume on the left.
        root.addView(button("", PanelLink.USAGE_POWER), edge(Gravity.END | Gravity.TOP, 0.22f));
        root.addView(button("+", PanelLink.USAGE_VOLUME_UP), edge(Gravity.START | Gravity.TOP, 0.20f));
        root.addView(button("−", PanelLink.USAGE_VOLUME_DOWN), edge(Gravity.START | Gravity.TOP, 0.29f));
        setContentView(root);
    }

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private FrameLayout.LayoutParams edge(int gravity, float fromTop) {
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(dp(30), dp(64), gravity);
        lp.topMargin = (int) (getResources().getDisplayMetrics().heightPixels * fromTop);
        return lp;
    }

    /** A hardware button: down while pressed, as the real one is. */
    private View button(String label, final int usage) {
        TextView b = new TextView(this);
        b.setText(label);
        b.setTextColor(Color.LTGRAY);
        b.setGravity(Gravity.CENTER);
        b.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 16);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xFF3A3A3C);
        bg.setCornerRadius(dp(8));
        b.setBackground(bg);
        b.setOnTouchListener((v, e) -> {
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                v.setAlpha(0.6f);
                link.key(usage, true);
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) {
                v.setAlpha(1f);
                link.key(usage, false);
            }
            return true;
        });
        return b;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int usage;
        switch (e.getKeyCode()) {
            case KeyEvent.KEYCODE_VOLUME_UP: usage = PanelLink.USAGE_VOLUME_UP; break;
            case KeyEvent.KEYCODE_VOLUME_DOWN: usage = PanelLink.USAGE_VOLUME_DOWN; break;
            default: return super.dispatchKeyEvent(e);
        }
        if (e.getRepeatCount() == 0 && (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP))
            link.key(usage, e.getAction() == KeyEvent.ACTION_DOWN);
        return true;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) return;
        WindowInsetsController c = getWindow().getInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {  // (it looks for a running system over the network first)
            Kernel.State state = Kernel.boot(app);
            panel.setStatus(state == Kernel.State.NO_FIRMWARE ? "No iOS firmware installed"
                            : state == Kernel.State.FAILED ? "ikernel did not start" : "Starting iOS",
                    state == Kernel.State.NO_FIRMWARE ? "scripts/demo.sh installs it" : "");
        }, "boot").start();
        link.start();
    }

    @Override
    protected void onStop() {
        link.stop();
        link = new PanelLink(panel);
        panel.setLink(link);
        super.onStop();
    }
}
