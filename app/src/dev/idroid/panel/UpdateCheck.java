// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;

import dev.idroid.panel.ui.Capsule;
import dev.idroid.panel.ui.Sheet;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.Locale;

/**
 * New versions of the app: the project's latest release on GitHub (drafts and pre-releases
 * are not "latest"), compared with this one's version name. At a start (onLaunch) a newer one
 * is offered in a dialog, unless the user put it off (a day) or skipped it; the settings'
 * check (SettingsActivity) offers it always. The download is the release's APK, in the
 * browser: Android installs it over this one (same signing key).
 */
final class UpdateCheck {
    /** This fork: its releases are the ones that install over this app, not upstream's. */
    static final String REPO = "ohitsahmad/idroid-ios16";
    private static final String API = "https://api.github.com/repos/" + REPO + "/releases/latest";
    private static final String PREFS = "update", SKIPPED = "skipped", LATER = "later-version", LATER_UNTIL = "later-until";
    private static final long LATER_FOR = 24 * 3600 * 1000L;
    private static boolean launched;  // one check a process (a start of the app)
    // A start's offer not answered yet, and the activity to show it on: an activity made anew
    // (a configuration change at the start) loses its dialog, and the new one shows it again.
    private static Release pending;
    private static java.lang.ref.WeakReference<Activity> showOn = new java.lang.ref.WeakReference<>(null);

    /**
     * A release: its version, the numbers its tag starts with ("v0.0.2-ios16-cpu" is 0.0.2), or
     * null where the tag has none to compare; notes for this language; where to get it, which is
     * null where no APK is attached; and whether it is a test build.
     */
    static final class Release {
        final String version, name, notes, download, page;
        final boolean test;

        Release(String version, String name, String notes, String download, String page, boolean test) {
            this.version = version;
            this.name = name;
            this.notes = notes;
            this.download = download;
            this.page = page;
            this.test = test;
        }
    }

    interface Result {
        /** On the main thread: the newer release, null if this is the latest, or failed with the reason. */
        void done(Release newer, String error);
    }

    private UpdateCheck() {}

    /** At a start of the app (an activity's onCreate): a newer release the user has not put off is offered. */
    static void onLaunch(Activity a) {
        showOn = new java.lang.ref.WeakReference<>(a);
        if (launched) {
            showPending();
            return;
        }
        launched = true;
        final Context app = a.getApplicationContext();
        check(app, (newer, error) -> {
            if (newer == null) return;
            SharedPreferences p = prefs(app);
            if (newer.version.equals(p.getString(SKIPPED, null))) return;
            if (newer.version.equals(p.getString(LATER, null)) && System.currentTimeMillis() < p.getLong(LATER_UNTIL, 0)) return;
            pending = newer;
            showPending();
        });
    }

    private static void showPending() {
        Activity a = showOn.get();
        if (pending == null || a == null || a.isFinishing() || a.isDestroyed()) return;
        offer(a, pending, true);
    }

    /** Asks GitHub on a thread of its own; the answer comes on the main thread. */
    static void check(Context c, Result result) {
        final String current = currentVersion(c);
        final boolean chinese = Locale.getDefault().getLanguage().equals("zh");
        Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            Release newer = null;
            String error = null;
            try {
                Release latest = fetch(current, chinese);
                // A tag with no version in it is not something to offer: say nothing instead.
                if (latest.version != null && compare(latest.version, current) > 0) newer = latest;
            } catch (Exception e) {
                error = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
            }
            final Release n = newer;
            final String err = error;
            main.post(() -> result.done(n, err));
        }, "update-check").start();
    }

    /** The sheet that offers a newer release; with "skip this version" at a start's. */
    static void offer(Activity a, Release r, boolean atLaunch) {
        String notes = r.notes.isEmpty() ? a.getString(R.string.update_no_notes) : r.notes;
        if (r.test) notes = a.getString(R.string.update_test_build) + "\n\n" + notes;
        if (r.download == null) notes = notes + "\n\n" + a.getString(R.string.update_no_asset);
        String primary = r.download == null ? a.getString(R.string.update_page) : a.getString(R.string.update_download);
        Sheet sheet = new Sheet(a, a.getString(R.string.update_title, r.version, currentVersion(a)), notes);
        if (atLaunch) {
            // Answered (a choice, or back): not shown again in this process.
            sheet.action(primary, Capsule.FILLED, () -> {
                pending = null;
                open(a, r.download == null ? r.page : r.download);
            });
            sheet.action(a.getString(R.string.update_later), Capsule.TINTED, () -> {
                pending = null;
                prefs(a).edit().putString(LATER, r.version).putLong(LATER_UNTIL, System.currentTimeMillis() + LATER_FOR).apply();
            });
            sheet.action(a.getString(R.string.update_skip), Capsule.PLAIN, () -> {
                pending = null;
                prefs(a).edit().putString(SKIPPED, r.version).apply();
            });
            sheet.setOnCancelListener(d -> pending = null);
        } else {
            sheet.action(primary, Capsule.FILLED, () -> open(a, r.download == null ? r.page : r.download));
            if (r.download != null) sheet.action(a.getString(R.string.update_page), Capsule.TINTED, () -> open(a, r.page));
            sheet.action(a.getString(R.string.update_later), Capsule.PLAIN, null);
        }
        sheet.show();
    }

    static String currentVersion(Context c) {
        try {
            String v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName;
            return v != null ? v : "0";
        } catch (PackageManager.NameNotFoundException e) {
            return "0";
        }
    }

    static void open(Context c, String url) {
        try {
            c.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(c, url, android.widget.Toast.LENGTH_LONG).show();
        }
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    private static Release fetch(String current, boolean chinese) throws Exception {
        HttpURLConnection h = (HttpURLConnection) new URL(API).openConnection();
        h.setConnectTimeout(10_000);
        h.setReadTimeout(15_000);
        h.setRequestProperty("Accept", "application/vnd.github+json");
        h.setRequestProperty("User-Agent", "iDroid/" + current);
        try {
            int code = h.getResponseCode();
            if (code != 200) throw new java.io.IOException("HTTP " + code);
            JSONObject j = new JSONObject(read(h.getInputStream()));
            String tag = j.getString("tag_name");
            String page = j.optString("html_url", "https://github.com/" + REPO + "/releases/latest");
            String download = null;  // where no APK is attached: the page is what can be opened
            JSONArray assets = j.optJSONArray("assets");
            for (int i = 0; assets != null && i < assets.length(); i++) {
                JSONObject asset = assets.getJSONObject(i);
                if (asset.optString("name").toLowerCase(Locale.ROOT).endsWith(".apk")) {
                    download = asset.optString("browser_download_url", null);
                    break;
                }
            }
            String version = versionOf(tag);
            String name = j.optString("name", tag);
            boolean test = j.optBoolean("prerelease", false) || isTest(tag) || isTest(name);
            return new Release(version, name, notes(j.optString("body", ""), chinese), download, page, test);
        } finally {
            h.disconnect();
        }
    }

    private static String read(InputStream in) throws java.io.IOException {
        try (InputStream i = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = i.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toString("UTF-8");
        }
    }

    /**
     * The release notes, in this language and as plain text. The project's notes are English,
     * then a line "---", then Chinese; the Markdown is taken out (headings, emphasis, links,
     * quotes, GitHub's [!NOTE] marks), lists become bullets.
     */
    static String notes(String body, boolean chinese) {
        body = body.replace("\r\n", "\n");
        String[] halves = body.split("\n---+\n");
        String part = halves[0];
        if (halves.length > 1) {
            for (String h : halves) {
                if (hasHan(h) == chinese) { part = h; break; }
            }
        }
        StringBuilder out = new StringBuilder();
        for (String line : part.split("\n")) {
            String l = line.trim();
            if (l.matches(">?\\s*\\[![A-Z]+\\]")) continue;
            l = l.replaceFirst("^>\\s?", "")
                    .replaceFirst("^#{1,6}\\s+", "")
                    .replaceFirst("^[-*]\\s+", "• ")
                    .replaceAll("\\[([^\\]]+)\\]\\([^)]+\\)", "$1")
                    .replace("**", "")
                    .replace("`", "");
            if (l.isEmpty() && (out.length() == 0 || out.toString().endsWith("\n\n"))) continue;
            out.append(l).append('\n');
        }
        return out.toString().trim();
    }

    private static boolean hasHan(String s) {
        for (int i = 0; i < s.length(); i++)
            if (Character.UnicodeScript.of(s.charAt(i)) == Character.UnicodeScript.HAN) return true;
        return false;
    }

    /**
     * Versions compared by their numbers: "0.10" after "0.9", "1.0" the same as "1". What follows
     * a "-" is not compared: a build after a tag (scripts/build-apk.sh: "0.2-3-gabc1234") is
     * that tag's version, so the next release is offered to it and the same one is not.
     */
    /**
     * The version a tag names: the numbers at its start, after an optional "v", and nothing
     * else. This fork's tags carry the port in them ("v0.0.2-ios16-cpu"), and read as numbers
     * alone that "16" would make every build newer than the one it is.
     */
    static String versionOf(String tag) {
        if (tag == null) return null;
        java.util.regex.Matcher m = java.util.regex.Pattern
                .compile("^[vV]?([0-9]+(?:\\.[0-9]+)*)").matcher(tag.trim());
        return m.find() ? m.group(1) : null;
    }

    /** A build of the port rather than a release of the app proper: every one of these is one. */
    static boolean isTest(String s) {
        String t = s == null ? "" : s.toLowerCase(Locale.ROOT);
        return t.contains("-cpu") || t.contains("ios16") || t.contains("(cpu)") || t.contains("test");
    }

    static int compare(String a, String b) {
        if (a == null || b == null) return 0;
        String[] x = release(a).split("[^0-9]+"), y = release(b).split("[^0-9]+");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            long p = i < x.length && !x[i].isEmpty() ? Long.parseLong(x[i]) : 0;
            long q = i < y.length && !y[i].isEmpty() ? Long.parseLong(y[i]) : 0;
            if (p != q) return p < q ? -1 : 1;
        }
        return 0;
    }

    private static String release(String version) {
        int dash = version.indexOf('-');
        return dash < 0 ? version : version.substring(0, dash);
    }
}
