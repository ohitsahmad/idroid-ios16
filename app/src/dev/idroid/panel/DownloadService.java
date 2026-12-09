package dev.idroid.panel;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.graphics.drawable.Icon;
import android.net.wifi.WifiManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;

/**
 * The firmware's download (FirmwareDownload), in the foreground with a notification, so that
 * it goes on while the user is elsewhere and the screen is off: it takes a while.
 */
public final class DownloadService extends Service {
    static final String START = "dev.idroid.panel.download.START", PAUSE = "dev.idroid.panel.download.PAUSE";
    private static final String CHANNEL = "download";
    private static final int NOTIFICATION = 1;

    private static FirmwareDownload running;  // main thread
    private final Handler main = new Handler(Looper.getMainLooper());
    private PowerManager.WakeLock wake;
    private WifiManager.WifiLock wifi;

    static void start(Context c) {
        c.startForegroundService(new Intent(c, DownloadService.class).setAction(START));
    }

    static void pause(Context c) {
        c.startService(new Intent(c, DownloadService.class).setAction(PAUSE));
    }

    static boolean running() {
        return running != null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (PAUSE.equals(action)) {
            if (running != null) running.stop();
            else stopSelf();
            return START_NOT_STICKY;
        }
        startForeground(NOTIFICATION, notification());
        if (running != null) return START_NOT_STICKY;
        final FirmwareDownload d = new FirmwareDownload(this);
        running = d;
        wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "iDroid:download");
        wake.acquire();
        wifi = getSystemService(WifiManager.class).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "iDroid:download");
        wifi.acquire();
        new Thread(() -> {
            d.run();
            main.post(() -> {
                running = null;
                wake.release();
                wifi.release();
                stopForeground(STOP_FOREGROUND_REMOVE);
                stopSelf();
            });
        }, "firmware download").start();
        main.postDelayed(update, 1000);
        return START_NOT_STICKY;
    }

    private final Runnable update = new Runnable() {
        @Override
        public void run() {
            if (running == null) return;
            getSystemService(NotificationManager.class).notify(NOTIFICATION, notification());
            main.postDelayed(this, 1000);
        }
    };

    private Notification notification() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.notification_channel),
                NotificationManager.IMPORTANCE_LOW));
        FirmwareDownload.Status s = FirmwareDownload.status;
        String text = getString(R.string.firmware_progress, Setup.bytes(s.done), Setup.bytes(FirmwareDownload.TOTAL));
        if (s.phase == FirmwareDownload.Phase.DOWNLOADING && s.speed > 0)
            text += " · " + getString(R.string.firmware_speed, Setup.bytes((long) s.speed),
                    Setup.duration(this, (long) ((FirmwareDownload.TOTAL - s.done) / s.speed)));
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, SetupActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent pause = PendingIntent.getService(this, 1,
                new Intent(this, DownloadService.class).setAction(PAUSE), PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(getString(R.string.notification_title))
                .setContentText(text)
                .setProgress(1000, (int) (s.done * 1000 / FirmwareDownload.TOTAL), false)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(open)
                .addAction(new Notification.Action.Builder(
                        Icon.createWithResource(this, R.drawable.ic_launcher_monochrome),
                        getString(R.string.firmware_pause), pause).build())
                .build();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
