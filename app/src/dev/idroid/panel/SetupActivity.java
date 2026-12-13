// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import dev.idroid.panel.ui.Capsule;
import dev.idroid.panel.ui.Card;
import dev.idroid.panel.ui.Chrome;
import dev.idroid.panel.ui.Icons;
import dev.idroid.panel.ui.Motion;
import dev.idroid.panel.ui.Palette;
import dev.idroid.panel.ui.Progress;
import dev.idroid.panel.ui.Section;
import dev.idroid.panel.ui.Skeleton;
import dev.idroid.panel.ui.Type;

import java.util.Locale;

/**
 * The first-run guide: what a user who has only this app needs before iOS starts. This
 * device (can it run iOS at all), its GPU, Android's limits on an app's processes, the
 * firmware (downloaded from Apple's servers, DownloadService) and what the first start is
 * like. MainActivity opens it while Setup.needed says so.
 */
public final class SetupActivity extends Activity {
    private enum Step { WELCOME, DEVICE, GPU, BACKGROUND, FIRMWARE, FIRST_BOOT }

    private Step step = Step.WELCOME;
    private final Handler main = new Handler(Looper.getMainLooper());
    private Chrome chrome;
    private Capsule next;
    private Progress steps;

    /** The GPU's answer, once asked (it takes a few seconds). */
    private static Gpu.Probe gpu;
    private static boolean probing;

    // The firmware step's moving parts, updated in place while a download runs.
    private Progress progress;
    private TextView progressText, progressDetail;
    private String firmwareShape;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        chrome = Chrome.of(this);
        chrome.onBack(this::back);
        next = new Capsule(this, Capsule.FILLED, getString(R.string.next));
        next.wide().onTap(this::forward);
        chrome.bottom().addView(next);

        if (saved != null) step = Step.valueOf(saved.getString("step", Step.WELCOME.name()));
        else if (DownloadService.running()) step = Step.FIRMWARE;
        else if (Kernel.hasFirmware(this) && Setup.phantom(this) == Setup.Phantom.ON) step = Step.BACKGROUND;
        UpdateCheck.onLaunch(this);  // a newer release on GitHub: offered in a dialog
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putString("step", step.name());
    }

    @Override
    protected void onResume() {
        super.onResume();
        render();  // what the user did elsewhere (Settings) shows on coming back
        main.post(tick);
    }

    @Override
    protected void onPause() {
        main.removeCallbacks(tick);
        super.onPause();
    }

    private int ticks;
    /** Whether this build of the page animates in, or is a refresh of one already on screen. */
    private boolean animate = true;
    private Setup.Phantom shownPhantom;
    private boolean shownSpace, shownLocal;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (step == Step.FIRMWARE) {
                if (!firmwareShape().equals(firmwareShape)) render(false);
                else updateProgress();
            } else if (step == Step.DEVICE && ++ticks % 2 == 0) {
                // Room freed, or the file that says to ignore it put there, while the page is
                // open (Setup.storageOk): the page says so without a tap.
                if (Setup.storageOk(SetupActivity.this) != shownSpace
                        || Setup.storageOkLocal(SetupActivity.this) != shownLocal) render(false);
            } else if (step == Step.BACKGROUND && ++ticks % 2 == 0) {
                // Lifted with ADB while the page is open: it says so without a round trip.
                if (Setup.phantom(SetupActivity.this) != shownPhantom) render(false);
            }
            main.postDelayed(this, 500);
        }
    };

    private void forward() {
        if (step.ordinal() + 1 < Step.values().length) go(Step.values()[step.ordinal() + 1]);
    }

    private void back() {
        if (step.ordinal() > 0) go(Step.values()[step.ordinal() - 1]);
    }

    private void go(Step s) {
        step = s;
        render(true);
        chrome.top();
    }

    /** The step's name, for the bar once the page has scrolled under it. */
    private String name(Step s) {
        switch (s) {
            case DEVICE: return getString(R.string.device_title);
            case GPU: return getString(R.string.gpu_title);
            case BACKGROUND: return getString(R.string.background_title);
            case FIRMWARE: return getString(R.string.firmware_title);
            case FIRST_BOOT: return getString(R.string.first_boot_title);
            default: return getString(R.string.welcome_title);
        }
    }

    private void render() {
        render(true);
    }

    private void render(boolean animate) {
        this.animate = animate;
        chrome.body.removeAllViews();
        progress = null;
        int n = step.ordinal(), of = Step.values().length - 1;
        chrome.title(name(step)).showBack(n > 0);

        // The steps' line is what the page is part of, so it comes before the title that names
        // this one, not after it.
        steps = new Progress(this).thickness(4f);
        steps.fraction(of == 0 ? 1f : n / (float) of);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                Palette.dp(this, 4));
        slp.bottomMargin = Palette.dp(this, 18);
        chrome.body.addView(steps, slp);
        enter(steps, 0);
        chrome.largeTitle(name(step));

        next.setEnabled(true);
        next.onTap(this::forward);
        switch (step) {
            case WELCOME: welcome(); break;
            case DEVICE: device(); break;
            case GPU: gpu(); break;
            case BACKGROUND: background(); break;
            case FIRMWARE: firmware(); break;
            case FIRST_BOOT: firstBoot(); break;
        }
    }

    // ---- the steps ----

    private void welcome() {
        LinearLayout hero = new LinearLayout(this);
        hero.setOrientation(LinearLayout.VERTICAL);
        hero.setGravity(android.view.Gravity.CENTER_HORIZONTAL);
        hero.setPadding(0, Palette.dp(this, 8), 0, Palette.dp(this, 22));
        android.widget.ImageView icon = new android.widget.ImageView(this);
        icon.setImageDrawable(getApplicationInfo().loadIcon(getPackageManager()));
        android.graphics.drawable.GradientDrawable plate = new android.graphics.drawable.GradientDrawable();
        plate.setColor(Palette.CARD);
        plate.setCornerRadius(Palette.dp(this, 18));
        icon.setBackground(plate);
        icon.setClipToOutline(true);
        hero.addView(icon, new LinearLayout.LayoutParams(Palette.dp(this, 76), Palette.dp(this, 76)));
        TextView name = Type.text(this, Type.TITLE, Type.BOLD, Palette.LABEL);
        name.setText(Brand.NAME);
        LinearLayout.LayoutParams nlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        nlp.topMargin = Palette.dp(this, 10);
        hero.addView(name, nlp);
        chrome.body.addView(hero);
        enter(hero, 1);

        TextView body = chrome.paragraph(getString(R.string.welcome_body, Setup.bytes(FirmwareDownload.TOTAL)));
        enter(body, 2);
        next.label(getString(R.string.welcome_start));
    }

    private void device() {
        boolean ok = true;
        TextView why = chrome.paragraph(getString(R.string.device_body));
        enter(why, 0);
        Section s = new Section(this, 0);
        Card c = s.card();
        chrome.body.addView(s);
        enter(s, 1);

        Setup.CpuCheck cpu = Setup.checkCpu();
        String missing = cpu.missingRequired;
        ok &= missing == null;
        String finding;
        int colour;
        if (missing != null) {
            finding = missing.isEmpty() ? getString(R.string.device_cpu_not64)
                    : getString(R.string.device_cpu_bad, missing);
            colour = Palette.BAD;
        } else if (cpu.emulated != null) {
            finding = getString(R.string.device_cpu_emulated, cpu.emulated);
            colour = Palette.WARN;
        } else {
            finding = getString(R.string.device_cpu_ok);
            colour = Palette.OK;
        }
        check(c, Icons.CHIP, Palette.TILE_BLUE, getString(R.string.device_cpu), finding, colour);

        boolean kernel = Setup.kernelOk(cpu.pauth);
        ok &= kernel;
        String release = Setup.kernelRelease();
        String shortRelease = release.split("-")[0];
        check(c, Icons.SHIELD, Palette.TILE_PURPLE, getString(R.string.device_kernel),
                kernel ? getString(R.string.device_kernel_ok, shortRelease)
                        : getString(R.string.device_kernel_bad, shortRelease, "5." + Setup.kernelMinor(cpu.pauth)),
                kernel ? Palette.OK : Palette.BAD);

        long mem = Setup.totalMemory(this);
        double gib = mem / (double) (1L << 30);
        int sold = 32;  // as sold: the size the device's memory is sold as, above what the system reports
        for (int g : new int[] {2, 3, 4, 6, 8, 10, 12, 16, 18, 20, 24}) if (g >= gib) { sold = g; break; }
        String memText = sold + " GB";
        boolean memOk = mem >= Setup.MEMORY_RECOMMENDED;
        check(c, Icons.LAYERS, Palette.TILE_TEAL, getString(R.string.device_memory),
                getString(memOk ? R.string.device_memory_ok : R.string.device_memory_low, memText),
                memOk ? Palette.OK : Palette.WARN);

        // The space is reported, not enforced: the row says how much there is and whether that is
        // enough, and it does not stop the guide. See Setup.storageOk().
        boolean roomy = Kernel.hasFirmware(this) || Setup.freeStorage(this) >= Setup.STORAGE_NEEDED;
        shownSpace = roomy;
        shownLocal = roomy;
        ok &= Setup.storageOkLocal(this);
        String free = Setup.bytes(Setup.freeStorage(this));
        check(c, Icons.FOLDER, Palette.TILE_ORANGE, getString(R.string.device_storage),
                Kernel.hasFirmware(this) ? getString(R.string.device_storage_installed, free)
                        : roomy ? getString(R.string.device_storage_ok, free)
                        : Setup.STORAGE_ENFORCED
                                ? getString(R.string.device_storage_low, free, Setup.bytes(Setup.STORAGE_NEEDED))
                                : getString(R.string.device_storage_tight, free, Setup.bytes(Setup.STORAGE_NEEDED)),
                roomy ? Palette.OK : Palette.WARN);

        if (!ok) {
            boolean onlySpace = missing == null && kernel;
            if (onlySpace) action(getString(R.string.retry), this::render);
            else {
                TextView no = chrome.paragraph(getString(R.string.device_unsupported));
                no.setTextColor(Palette.BAD);
            }
        }
        next.setEnabled(ok);
    }

    private void gpu() {
        TextView why = chrome.paragraph(getString(R.string.gpu_body));
        enter(why, 0);
        Section s = new Section(this, 0);
        Card c = s.card();
        chrome.body.addView(s);
        enter(s, 1);

        if (gpu == null) {
            check(c, Icons.DISPLAY, Palette.TILE_BLUE, getString(R.string.gpu_title),
                    getString(R.string.gpu_checking), Palette.LABEL_2);
            // The row already says what is being waited for; a block with a sheen under it says
            // that something is happening, without a bar claiming to know how far it has got.
            Skeleton shimmer = new Skeleton(this);
            LinearLayout.LayoutParams shlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    Palette.dp(this, 10));
            shlp.leftMargin = Palette.dp(this, 16);
            shlp.rightMargin = Palette.dp(this, 16);
            shlp.topMargin = Palette.dp(this, 4);
            shlp.bottomMargin = Palette.dp(this, 16);
            shimmer.setLayoutParams(shlp);
            c.custom(shimmer);
            next.setEnabled(false);
            if (!probing) {
                probing = true;
                final android.content.Context app = getApplicationContext();
                new Thread(() -> {
                    Gpu.Probe p2 = Gpu.probe(app);
                    main.post(() -> {
                        gpu = p2;
                        probing = false;
                        if (step == Step.GPU && !isFinishing()) render();
                    });
                }, "gpu probe").start();
            }
            return;
        }
        int what = gpu == Gpu.Probe.YES ? R.string.gpu_ok
                : gpu == Gpu.Probe.NO_HOST ? R.string.gpu_no_host : R.string.gpu_refused;
        check(c, Icons.DISPLAY, Palette.TILE_BLUE, getString(R.string.gpu_title), getString(what),
                gpu == Gpu.Probe.YES ? Palette.OK : Palette.WARN);
    }

    private void background() {
        Setup.Phantom p = Setup.phantom(this);
        shownPhantom = p;
        TextView why = chrome.paragraph(getString(R.string.background_body));
        enter(why, 0);

        Section s = new Section(this, 0);
        Card c = s.card();
        chrome.body.addView(s);
        enter(s, 1);
        switch (p) {
            case NONE:
                check(c, Icons.SLIDERS, Palette.TILE_PURPLE, getString(R.string.phantom_item),
                        getString(R.string.phantom_not_needed), Palette.OK);
                break;
            case OFF:
                check(c, Icons.SLIDERS, Palette.TILE_PURPLE, getString(R.string.phantom_item),
                        getString(R.string.phantom_off), Palette.OK);
                break;
            case ADB:
                check(c, Icons.SLIDERS, Palette.TILE_PURPLE, getString(R.string.phantom_item),
                        getString(R.string.phantom_adb_confirmed), Palette.OK);
                break;
            default:
                check(c, Icons.SLIDERS, Palette.TILE_PURPLE, getString(R.string.phantom_item),
                        getString(R.string.phantom_on), Palette.BAD);
                break;
        }

        boolean battery = Setup.batteryUnrestricted(this);
        check(c, Icons.BATTERY, Palette.TILE_GREEN, getString(R.string.battery_item),
                getString(battery ? R.string.battery_off : R.string.battery_on), battery ? Palette.OK : Palette.WARN);

        if (p == Setup.Phantom.ON) {
            // Android 14 has a switch for it in Developer options (some 13s too); 12 only ADB.
            if (Build.VERSION.SDK_INT >= 33) {
                if (!Setup.developerOptions(this)) {
                    enter(chrome.paragraph(getText(R.string.phantom_how_devoptions)), 2);
                    action(getString(R.string.phantom_open_about), () -> open(Settings.ACTION_DEVICE_INFO_SETTINGS));
                } else {
                    enter(chrome.paragraph(getText(R.string.phantom_how_settings)), 2);
                    action(getString(R.string.phantom_open_devoptions),
                            () -> open(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS));
                }
                enter(chrome.paragraph(getString(R.string.phantom_how_adb_fallback)), 3);
            } else {
                enter(chrome.paragraph(getString(R.string.phantom_how_adb)), 2);
            }
            String maker = Build.MANUFACTURER.toLowerCase(Locale.ROOT);
            if (maker.contains("xiaomi") || maker.contains("redmi") || maker.contains("poco")) {
                TextView hint = chrome.paragraph(getText(R.string.phantom_adb_xiaomi));
                hint.setTextColor(Palette.WARN);
            }
            code(Setup.PHANTOM_ADB_COMMANDS);
            action(getString(R.string.phantom_copy), () -> {
                getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("adb", Setup.PHANTOM_ADB_COMMANDS));
                main.postDelayed(this::render, 120);
            });
            action(getString(R.string.phantom_did_adb), () -> {
                Setup.phantomLiftedWithAdb(this);
                render();
            });
            enter(chrome.paragraph(getString(R.string.phantom_adb_note)), 6);
        }

        if (!battery) action(getString(R.string.battery_allow), () -> {
            try {
                startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                        Uri.parse("package:" + getPackageName())));
            } catch (RuntimeException e) {
                open(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS);
            }
        });
        String vendor = Build.MANUFACTURER.toLowerCase(Locale.ROOT);
        for (String m : new String[] {"xiaomi", "redmi", "huawei", "honor", "oppo", "vivo", "realme", "oneplus", "meizu"})
            if (vendor.contains(m)) {
                enter(chrome.paragraph(getString(R.string.vendor_hint)), 7);
                break;
            }
        next.setEnabled(p != Setup.Phantom.ON);
    }

    /** What the firmware step looks like, other than its numbers: rebuilt when this changes. */
    private String firmwareShape() {
        FirmwareDownload.Status s = FirmwareDownload.status;
        return Kernel.hasFirmware(this) + "/" + FirmwareDownload.downloaded(this) + "/" + DownloadService.running()
                + "/" + (s.phase == FirmwareDownload.Phase.FAILED) + "/" + DownloadService.installing()
                + "/" + FirmwareInstall.status.phase + "/" + DownloadService.localRunning()
                + "/" + (FirmwareDownload.have(this) == 0);
    }

    /** The install's step, in words (the notification shows it too). */
    static String installStep(android.content.Context c) {
        String step = FirmwareInstall.stepName();
        if (step == null) return c.getString(R.string.install_starting);
        switch (step) {
            case "system": return c.getString(R.string.install_system);
            case "cryptex": return c.getString(R.string.install_cryptex);
            case "cache": return c.getString(R.string.install_cache);
            case "registry": return c.getString(R.string.install_registry);
            default: return c.getString(R.string.install_data);
        }
    }

    private void firmware() {
        firmwareShape = firmwareShape();
        if (Kernel.hasFirmware(this)) {
            Section done = new Section(this, 0);
            Card card = done.card();
            chrome.body.addView(done);
            enter(done, 1);
            check(card, Icons.DOWNLOAD, Palette.TILE_BLUE, getString(R.string.firmware_title),
                    getString(R.string.firmware_installed), Palette.OK);
            return;
        }
        next.setEnabled(false);
        String total = Setup.bytes(FirmwareDownload.TOTAL);
        enter(chrome.paragraph(getString(R.string.firmware_body, FirmwareDownload.VERSION,
                FirmwareDownload.BUILD, FirmwareDownload.DEVICE_NAME, total)), 0);

        Section s = new Section(this, 0);
        Card c = s.card();
        chrome.body.addView(s);
        enter(s, 1);

        if (DownloadService.localRunning()) {
            check(c, Icons.FOLDER, Palette.TILE_ORANGE, getString(R.string.local_install), null, Palette.LABEL_2);
            bar(c);
            action(getString(R.string.local_cancel), () -> DownloadService.pause(this));
            return;
        }
        if (!DownloadService.running() && !FirmwareDownload.downloaded(this)
                && FirmwareDownload.have(this) == 0 && Setup.storageOkLocal(this)) {
            if (FirmwareInstall.status.phase == FirmwareInstall.Phase.FAILED && !FirmwareDownload.downloaded(this)) {
                TextView failed = chrome.paragraph(getString(R.string.install_failed, FirmwareInstall.status.error));
                failed.setTextColor(Palette.BAD);
            }
            action(getString(R.string.local_open), () -> {
                Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE);
                pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                startActivityForResult(pick, 42);
            });
            enter(chrome.paragraph(getString(R.string.local_hint)), 2);
        }
        if (FirmwareDownload.downloaded(this)) {
            // Downloaded: made into the root on this device (FirmwareInstall), which takes minutes.
            check(c, Icons.DOWNLOAD, Palette.TILE_BLUE, getString(R.string.firmware_title),
                    getString(R.string.firmware_downloaded), Palette.OK);
            enter(chrome.paragraph(getString(R.string.install_body)), 2);
            if (DownloadService.installing() || DownloadService.running()) {
                bar(c);
            } else {
                if (FirmwareInstall.status.phase == FirmwareInstall.Phase.FAILED) {
                    TextView failed = chrome.paragraph(getString(R.string.install_failed, FirmwareInstall.status.error));
                    failed.setTextColor(Palette.BAD);
                }
                action(getString(R.string.install_start), () -> {
                    DownloadService.start(this);
                    FirmwareInstall.status.phase = FirmwareInstall.Phase.RUNNING;
                    main.postDelayed(this::render, 100);
                });
                action(getString(R.string.firmware_delete), () -> {
                    FirmwareDownload.delete(this);
                    render();
                });
            }
            return;
        }
        boolean running = DownloadService.running();
        if (!running && getSystemService(ConnectivityManager.class).isActiveNetworkMetered()) {
            TextView metered = chrome.paragraph(getString(R.string.firmware_metered, total));
            metered.setTextColor(Palette.WARN);
        }
        check(c, Icons.DOWNLOAD, Palette.TILE_BLUE,
                FirmwareDownload.VERSION + " (" + FirmwareDownload.BUILD + ")",
                FirmwareDownload.DEVICE_NAME + " · " + total, Palette.LABEL_2);
        bar(c);

        if (running) {
            action(getString(R.string.firmware_pause), () -> DownloadService.pause(this));
        } else if (!Setup.storageOk(this)) {
            TextView low = chrome.paragraph(getString(R.string.device_storage_low, Setup.bytes(Setup.freeStorage(this)),
                    Setup.bytes(Setup.STORAGE_NEEDED)));
            low.setTextColor(Palette.BAD);
            action(getString(R.string.retry), this::render);
        } else {
            boolean started = FirmwareDownload.have(this) > 0;
            action(getString(started ? R.string.firmware_resume : R.string.firmware_download), () -> {
                if (Build.VERSION.SDK_INT >= 33
                        && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
                    requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 1);
                DownloadService.start(this);
                FirmwareDownload.status.phase = FirmwareDownload.Phase.CONNECTING;
                main.postDelayed(this::render, 100);
            });
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == 42 && result == RESULT_OK && data != null && data.getData() != null
                && !DownloadService.running() && !Kernel.hasFirmware(this)
                && !FirmwareDownload.downloaded(this) && FirmwareDownload.have(this) == 0
                && Setup.storageOkLocal(this)) {
            DownloadService.startLocal(this, data.getData());
            main.postDelayed(this::render, 100);
        }
    }

    private void firstBoot() {
        boolean firmware = Kernel.hasFirmware(this);
        enter(chrome.paragraph(getText(R.string.first_boot_body)), 0);
        Section s = new Section(this, 0);
        Card c = s.card();
        chrome.body.addView(s);
        enter(s, 1);
        check(c, Icons.CLOCK, Palette.TILE_BLUE, getString(R.string.first_boot_title),
                firmware ? getString(R.string.firmware_installed) : getString(R.string.first_boot_no_firmware),
                firmware ? Palette.OK : Palette.BAD);
        next.label(getString(R.string.first_boot_start));
        next.setEnabled(firmware);
        next.onTap(() -> {
            Setup.markDone(this);
            startActivity(new Intent(this, MainActivity.class));
            finish();
        });
    }

    private void updateProgress() {
        if (progress == null) return;
        if (FirmwareDownload.downloaded(this) || DownloadService.localRunning()) {
            FirmwareInstall.Status i = FirmwareInstall.status;
            boolean on = DownloadService.installing();
            float f = on ? (float) (i.done / (double) Math.max(1L, FirmwareInstall.total())) : 0f;
            progress.fraction(f);
            progressText.setText(on ? installStep(this) + " · " + Math.round(f * 100) + " %" : "");
            progressDetail.setText(on && i.rate > 0
                    ? getString(R.string.time_left, Setup.duration(this, (long) ((FirmwareInstall.total() - i.done) / i.rate)))
                    : on ? getString(R.string.install_keep_open) : "");
            progressDetail.setTextColor(Palette.LABEL_2);
            return;
        }
        FirmwareDownload.Status s = FirmwareDownload.status;
        boolean running = DownloadService.running();
        long done = running ? s.done : FirmwareDownload.have(this);
        progress.fraction((float) (done / (double) Math.max(1L, FirmwareDownload.TOTAL)));
        progressText.setText(getString(R.string.firmware_progress, Setup.bytes(done), Setup.bytes(FirmwareDownload.TOTAL)));
        String detail = "";
        int colour = Palette.LABEL_2;
        switch (s.phase) {
            case CONNECTING: detail = getString(R.string.firmware_connecting); break;
            case DOWNLOADING:
                if (s.speed > 0) detail = getString(R.string.firmware_speed, Setup.bytes((long) s.speed),
                        Setup.duration(this, (long) ((FirmwareDownload.TOTAL - done) / s.speed)));
                break;
            case WAITING: detail = getString(R.string.firmware_waiting, s.retryIn); colour = Palette.WARN; break;
            case VERIFYING: detail = getString(R.string.firmware_verifying); break;
            case PAUSED: detail = getString(R.string.firmware_paused); break;
            case FAILED:
                detail = getString(R.string.firmware_error, s.noSpace ? getString(R.string.firmware_no_space) : s.error);
                colour = Palette.BAD;
                break;
            default: break;
        }
        progressDetail.setText(detail);
        progressDetail.setTextColor(colour);
    }

    /** A piece of the page rising in, unless this is the same page being refreshed. */
    private void enter(View v, int index) {
        if (animate) Motion.enter(v, index);
    }

    // ---- the pieces ----

    /** A check's line: what was looked at, what was found, and the verdict at its end. */
    private void check(Card c, int icon, int tile, String label, String finding, int colour) {
        Card.Row r = c.row(icon, tile, label, finding);
        if (colour != Palette.OK) r.subtitleColour(colour);
        int mark = colour == Palette.OK ? Icons.CHECK : colour == Palette.BAD ? Icons.XMARK : Icons.EXCLAMATION;
        r.mark(mark, colour);
    }

    /** The progress line of the firmware step, with what it is doing under it. */
    private void bar(Card c) {
        progress = new Progress(this);
        LinearLayout stack = new LinearLayout(this);
        stack.setOrientation(LinearLayout.VERTICAL);
        stack.setPadding(Palette.dp(this, 16), 0, Palette.dp(this, 16), Palette.dp(this, 16));
        stack.addView(progress, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        progressText = Type.text(this, Type.SUBHEAD, Type.MEDIUM, Palette.LABEL);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        tlp.topMargin = Palette.dp(this, 10);
        stack.addView(progressText, tlp);
        progressDetail = Type.text(this, Type.FOOTNOTE, Type.REGULAR, Palette.LABEL_2);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        dlp.topMargin = Palette.dp(this, 3);
        stack.addView(progressDetail, dlp);
        c.custom(stack);
        updateProgress();
    }

    /** A choice of the page, under its card: a command to copy, a file to pick, a switch to open. */
    private void action(String label, final Runnable r) {
        Capsule b = new Capsule(this, Capsule.TINTED, label);
        b.wide().onTap(r);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Palette.dp(this, 10);
        chrome.body.addView(b, lp);
        enter(b, chrome.body.getChildCount());
    }

    /** The ADB commands, in a card of their own, to read or copy. */
    private void code(String s) {
        Section section = new Section(this, 14);
        Card c = section.card();
        chrome.body.addView(section);
        enter(section, chrome.body.getChildCount() - 1);
        TextView t = Type.text(this, Type.CAPTION, Type.MONO, Palette.LABEL);
        t.setText(s);
        t.setTextIsSelectable(true);
        t.setLineSpacing(0f, 1.35f);
        t.setPadding(Palette.dp(this, 14), Palette.dp(this, 12), Palette.dp(this, 14), Palette.dp(this, 12));
        c.custom(t);
    }

    private View padded(View v, float l, float t, float r, float b) {
        android.widget.FrameLayout f = new android.widget.FrameLayout(this);
        f.setPadding(Palette.dp(this, l), Palette.dp(this, t), Palette.dp(this, r), Palette.dp(this, b));
        f.addView(v, new android.widget.FrameLayout.LayoutParams(android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT));
        return f;
    }

    private void open(String action) {
        try {
            startActivity(new Intent(action));
        } catch (RuntimeException e) {
            startActivity(new Intent(Settings.ACTION_SETTINGS));
        }
    }
}
