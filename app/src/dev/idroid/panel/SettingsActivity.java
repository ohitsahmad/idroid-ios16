// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.window.OnBackInvokedDispatcher;

import dev.idroid.panel.ui.Card;
import dev.idroid.panel.ui.Chrome;
import dev.idroid.panel.ui.Icons;
import dev.idroid.panel.ui.Motion;
import dev.idroid.panel.ui.Palette;
import dev.idroid.panel.ui.Section;
import dev.idroid.panel.ui.Type;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * The app's settings: what the launcher's shortcut opens (a long press on the app's icon,
 * res/xml/shortcuts.xml). Checking for a new version (UpdateCheck), reporting a problem on
 * GitHub with this device's facts filled in, about the app, and the licenses. A task of its
 * own (AndroidManifest.xml), so that opening it leaves iOS's where it is.
 */
public final class SettingsActivity extends Activity {
    private enum Page { MAIN, ABOUT, LICENSES, TEXT }

    static final String SITE = "https://idroid.run";
    static final String SOURCE = "https://github.com/" + UpdateCheck.REPO;

    private Chrome chrome;
    private Page page = Page.MAIN;
    private String textAsset;  // the TEXT page's: an asset of the APK (the licenses)
    private Card.Row updateRow, logsRow;
    private boolean checking, collecting;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        chrome = Chrome.of(this);
        if (saved != null) {
            page = Page.valueOf(saved.getString("page", Page.MAIN.name()));
            textAsset = saved.getString("text");
        }
        if (Build.VERSION.SDK_INT >= 33) takeBack();
        render();
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putString("page", page.name());
        out.putString("text", textAsset);
    }

    @android.annotation.TargetApi(33)
    private void takeBack() {
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::goBack);
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {  // before Android 13
        goBack();
    }

    private void goBack() {
        switch (page) {
            case MAIN: finish(); return;
            case TEXT: go(Page.LICENSES); return;
            default: go(Page.MAIN);
        }
    }

    private void go(Page p) {
        page = p;
        render();
        chrome.top();
    }

    private void render() {
        chrome.body.removeAllViews();
        updateRow = logsRow = null;
        switch (page) {
            case MAIN: main(); break;
            case ABOUT: about(); break;
            case LICENSES: licenses(); break;
            case TEXT: text(); break;
        }
    }

    // ---- the pages ----

    private void main() {
        chrome.title(getString(R.string.settings_title)).showBack(false);
        chrome.largeTitle(getString(R.string.settings_title));

        Section app = new Section(this, 6).heading(getString(R.string.settings_heading_app));
        Card c = app.card();
        updateRow = c.row(Icons.ARROW_DOWN_CIRCLE, Palette.TILE_BLUE, getString(R.string.settings_update),
                getString(R.string.settings_version, version()));
        updateRow.chevron().onTap(this::checkUpdate);
        if (checking) updateRow.detail(getString(R.string.update_checking));
        add(app, 0);

        Section help = new Section(this, 24).heading(getString(R.string.settings_heading_help));
        c = help.card();
        c.row(Icons.BUBBLE, Palette.TILE_GREEN, getString(R.string.settings_feedback),
                getString(R.string.settings_feedback_detail)).chevron().onTap(this::feedback);
        logsRow = c.row(Icons.DOC_TEXT, Palette.TILE_ORANGE, getString(R.string.settings_logs),
                getString(R.string.settings_logs_detail));
        logsRow.chevron().onTap(this::shareLogs);
        if (collecting) logsRow.detail(getString(R.string.logs_collecting));
        add(help, 1);

        Section about = new Section(this, 24);
        c = about.card();
        c.row(Icons.INFO, Palette.TILE_GREY, getString(R.string.settings_about), null)
                .chevron().onTap(() -> go(Page.ABOUT));
        c.row(Icons.DOC, Palette.TILE_GREY, getString(R.string.settings_licenses), null)
                .chevron().onTap(() -> go(Page.LICENSES));
        add(about, 2);
    }

    private void about() {
        chrome.title(getString(R.string.settings_about)).showBack(true);
        chrome.largeTitle(getString(R.string.settings_about));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(LinearLayout.VERTICAL);
        head.setGravity(Gravity.CENTER_HORIZONTAL);
        head.setPadding(0, dp(4), 0, dp(4));
        ImageView icon = new ImageView(this);
        icon.setImageDrawable(getApplicationInfo().loadIcon(getPackageManager()));
        GradientDrawable plate = new GradientDrawable();
        plate.setColor(Palette.CARD);
        plate.setCornerRadius(dp(20));
        icon.setBackground(plate);
        icon.setClipToOutline(true);
        head.addView(icon, new LinearLayout.LayoutParams(dp(88), dp(88)));
        TextView name = Type.text(this, 24, Type.BOLD, Palette.LABEL);
        name.setText(Brand.NAME);
        name.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout.LayoutParams nlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        nlp.topMargin = dp(12);
        head.addView(name, nlp);
        TextView ver = Type.text(this, Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
        ver.setText(getString(R.string.settings_version, version()));
        ver.setGravity(Gravity.CENTER_HORIZONTAL);
        head.addView(ver);
        chrome.body.addView(head);
        Motion.enter(head, 0);

        chrome.paragraph(getString(R.string.about_body));

        Section links = new Section(this, 22).heading(getString(R.string.settings_heading_links));
        Card c = links.card();
        c.row(getString(R.string.about_site), "idroid.run").mark(Icons.ARROW_UP_RIGHT, Palette.LABEL_3)
                .onTap(() -> UpdateCheck.open(this, SITE));
        c.row(getString(R.string.about_source), "github.com/" + UpdateCheck.REPO)
                .mark(Icons.ARROW_UP_RIGHT, Palette.LABEL_3).onTap(() -> UpdateCheck.open(this, SOURCE));
        c.row(getString(R.string.about_releases), null).mark(Icons.ARROW_UP_RIGHT, Palette.LABEL_3)
                .onTap(() -> UpdateCheck.open(this, SOURCE + "/releases"));
        add(links, 1);

        chrome.paragraph(getString(R.string.about_firmware));
        chrome.paragraph(getString(R.string.about_trademark));
    }

    private void licenses() {
        chrome.title(getString(R.string.settings_licenses)).showBack(true);
        chrome.largeTitle(getString(R.string.settings_licenses));
        chrome.paragraph(getString(R.string.licenses_body));

        Section app = new Section(this, 18);
        Card c = app.card();
        c.row(getString(R.string.licenses_gpl), "GPL-3.0-or-later").chevron().onTap(() -> showText("LICENSE"));
        if (hasAsset("NOTICES.txt"))
            c.row(getString(R.string.licenses_notices), null).chevron().onTap(() -> showText("NOTICES.txt"));
        add(app, 0);

        Section parts = new Section(this, 24).heading(getString(R.string.licenses_components));
        c = parts.card();
        part(c, "reims-vgpu", "GPL-2.0-or-later OR LGPL-3.0-or-later", "https://github.com/steelbrain/reims-vgpu");
        part(c, "metal2vulkan", "GPL-2.0-or-later OR LGPL-3.0-or-later", "https://github.com/steelbrain/metal2vulkan");
        part(c, "go-apfs", "Apache-2.0", "https://github.com/blacktop/go-apfs");
        part(c, "lzfse-cgo (LZFSE)", "MIT, BSD-3-Clause", "https://github.com/blacktop/lzfse-cgo");
        part(c, "go-plist", "BSD", "https://github.com/blacktop/go-plist");
        part(c, "golang-lru", "MPL-2.0", "https://github.com/hashicorp/golang-lru");
        part(c, "Go", "BSD-3-Clause", "https://go.dev/LICENSE");
        part(c, getString(R.string.licenses_robot), "CC BY 3.0",
                "https://developer.android.com/distribute/marketing-tools/brand-guidelines");
        add(parts, 1);
    }

    private void part(Card c, String name, String license, String url) {
        c.row(name, license).mark(Icons.ARROW_UP_RIGHT, Palette.LABEL_3).onTap(() -> UpdateCheck.open(this, url));
    }

    private void showText(String asset) {
        textAsset = asset;
        go(Page.TEXT);
    }

    private void text() {
        chrome.title("LICENSE".equals(textAsset) ? getString(R.string.licenses_gpl)
                : getString(R.string.licenses_notices)).showBack(true);
        chrome.largeTitle("LICENSE".equals(textAsset) ? getString(R.string.licenses_gpl)
                : getString(R.string.licenses_notices));
        Section s = new Section(this, 6);
        Card c = s.card();
        TextView t = Type.text(this, Type.CAPTION, Type.MONO, Palette.LABEL);
        t.setText(reflow(readAsset(textAsset)));
        t.setTextIsSelectable(true);
        t.setPadding(dp(16), dp(14), dp(16), dp(14));
        c.custom(t);
        add(s, 0);
    }

    /** Adds a piece of the page, rising in in its turn. */
    private void add(View v, int index) {
        chrome.body.addView(v);
        Motion.enter(v, index);
    }

    // ---- what the rows do ----

    private void checkUpdate() {
        if (checking) return;
        checking = true;
        if (updateRow != null) {
            updateRow.detail(getString(R.string.update_checking)).detailColour(Palette.LABEL_2);
        }
        UpdateCheck.check(this, (newer, error) -> {
            checking = false;
            if (isFinishing() || isDestroyed()) return;
            if (updateRow != null) {
                if (error != null) {
                    updateRow.detail(getString(R.string.update_failed, error)).detailColour(Palette.BAD);
                } else if (newer == null) {
                    updateRow.detail(getString(R.string.update_latest, version())).detailColour(Palette.OK);
                } else {
                    updateRow.detail(getString(R.string.update_available, newer.version)).detailColour(Palette.OK);
                }
                Motion.swapIn(updateRow);
            }
            if (newer != null) UpdateCheck.offer(this, newer, false);
        });
    }

    /** The logs in an archive (LogShare), made on a thread of its own, then the share sheet. */
    private void shareLogs() {
        if (collecting) return;
        collecting = true;
        if (logsRow != null) logsRow.detail(getString(R.string.logs_collecting)).detailColour(Palette.LABEL_2);
        final android.content.Context app = getApplicationContext();
        new Thread(() -> {
            java.io.File zip = null;
            String error = null;
            try {
                zip = LogShare.collect(app);
            } catch (IOException | RuntimeException e) {
                error = String.valueOf(e.getMessage());
            }
            final java.io.File z = zip;
            final String err = error;
            runOnUiThread(() -> {
                collecting = false;
                if (isFinishing() || isDestroyed()) return;
                if (logsRow != null) {
                    logsRow.detail(z != null ? getString(R.string.settings_logs_detail) : getString(R.string.logs_failed, err))
                            .detailColour(z != null ? Palette.OK : Palette.BAD);
                    Motion.swapIn(logsRow);
                }
                if (z != null) LogShare.share(this, z);
            });
        }, "logs").start();
    }

    private void feedback() {
        String issue = getString(R.string.feedback_template, version(), device(this));
        UpdateCheck.open(this, SOURCE + "/issues/new?body=" + Uri.encode(issue));
    }

    /** This device and app, as a Markdown list: a new issue's text, the logs' device.txt. */
    static String device(android.content.Context c) {
        StringBuilder s = new StringBuilder();
        s.append("- iDroid: ").append(UpdateCheck.currentVersion(c)).append('\n');
        s.append("- Device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
                .append(" (").append(Build.DEVICE).append(")\n");
        if (Build.VERSION.SDK_INT >= 31) s.append("- SoC: ").append(Build.SOC_MANUFACTURER).append(' ').append(Build.SOC_MODEL).append('\n');
        else s.append("- Hardware: ").append(Build.HARDWARE).append('\n');
        s.append("- Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        s.append("- ROM: ").append(Build.DISPLAY).append('\n');
        s.append("- Kernel: ").append(Setup.kernelRelease()).append('\n');
        s.append("- Memory: ").append(Setup.bytes(Setup.totalMemory(c))).append('\n');
        Setup.CpuCheck cpu = Setup.checkCpu();
        String missing = cpu.missingRequired;
        s.append("- CPU: ").append(missing == null ? "ok" : missing.isEmpty() ? "not arm64" : "missing " + missing)
                .append(cpu.emulated == null ? "" : ", in software: " + cpu.emulated).append('\n');
        s.append("- Setup: ").append(Setup.needed(c) ? "not done" : "done")
                .append(", firmware ").append(Kernel.hasFirmware(c) ? "installed" : "not installed").append('\n');
        return s.toString();
    }

    private String version() {
        return UpdateCheck.currentVersion(this);
    }

    /**
     * A license file's lines, broken for a terminal's 80 columns, made into paragraphs that the
     * screen breaks: a line goes on the one before it unless it is blank, or indented (a
     * paragraph's or a section's start), or the one before is blank or a part's heading
     * ("== name", scripts/build-apk.sh).
     */
    static String reflow(String text) {
        StringBuilder out = new StringBuilder();
        String before = "";
        for (String line : text.replace("\r\n", "\n").split("\n", -1)) {
            boolean joins = !before.trim().isEmpty() && !line.trim().isEmpty() && !line.startsWith(" ")
                    && !line.startsWith("\t") && !line.startsWith("==") && !before.startsWith("==");
            if (joins) out.append(' ').append(line.trim());
            else out.append(out.length() > 0 ? "\n" : "").append(line.trim());
            before = line;
        }
        return out.toString();
    }

    private int dp(float v) {
        return Palette.dp(this, v);
    }

    private boolean hasAsset(String name) {
        try (InputStream in = getAssets().open(name)) {
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private String readAsset(String name) {
        try (InputStream in = getAssets().open(name)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toString("UTF-8");
        } catch (IOException e) {
            return getString(R.string.licenses_missing, name);
        }
    }
}
