package org.housecraft.client;

import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;

import java.io.File;

/**
 * The Java side of the net thread (12 §7.3): its directory and the two
 * locks Android keeps — the processor held for a session, the multicast
 * frames let in while the application is in front. The logic is in C
 * (app/src/platform.c, net.c); these are the shims of D40, a few lines
 * each. The service and the activity share one bridge per process.
 */
public class NetBridge extends ContextWrapper {
    private static NetBridge instance;

    private PowerManager.WakeLock wake;
    private WifiManager.MulticastLock multicast;

    private NetBridge(Context base) {
        super(base.getApplicationContext());
    }

    /** Start the net thread once; the listener service and the activity both
     * call it. The passphrase is the lab provision of the spike (a key made
     * alike on every device); it is NULL when the key exists, which is the
     * service's case. Pairing replaces it (spike 3). Wipe empties the store
     * before it is opened — the lab's "a phone cleared" (12 §13.3); it does
     * nothing once the thread runs. */
    public static synchronized void start(Context context, String passphrase, boolean wipe) {
        if (instance == null) {
            instance = new NetBridge(context);
        }
        nativeStart(instance, passphrase, wipe);
    }

    static synchronized NetBridge get() {
        return instance;
    }

    /** The application's files directory: the key, the device id, the log. */
    public String filesDir() {
        return getFilesDir().getAbsolutePath();
    }

    /** Hold the processor for at most ms milliseconds, or let it go. A
     * newer lease replaces the old timeout instead of being ignored. */
    public synchronized void wakeLock(boolean on, int ms) {
        if (on) {
            if (wake == null) {
                PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
                wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "housecraft:sync");
                wake.setReferenceCounted(false);
            }
            if (ms > 0) {
                wake.acquire(ms);
            }
        } else if (wake != null && wake.isHeld()) {
            wake.release();
        }
    }

    /** Let multicast and broadcast frames in: only in front (D45). */
    public synchronized void multicastLock(boolean on) {
        if (multicast == null) {
            WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wifi == null) {
                return; /* no Wi-Fi: nothing to let in */
            }
            multicast = wifi.createMulticastLock("housecraft:announce");
            multicast.setReferenceCounted(false);
        }
        if (on && !multicast.isHeld()) {
            multicast.acquire();
        } else if (!on && multicast.isHeld()) {
            multicast.release();
        }
    }

    /** Whether the user has exempted the application from battery optimisation. */
    public boolean batteryExempt() {
        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        return pm != null && pm.isIgnoringBatteryOptimizations(getPackageName());
    }

    /** Show the system date and time settings; an app cannot set the clock. */
    public void openTimeSettings() {
        Intent i = new Intent(Settings.ACTION_DATE_SETTINGS);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            startActivity(i);
        } catch (RuntimeException e) {
            /* no such screen on this device */
        }
    }

    /** Offer an exported bundle to the share sheet (12 §7.3, 13 §4). */
    public void shareFile(final String path) {
        if (path == null) return;
        final File file = new File(path);
        if (!file.isFile()) return;
        final Uri uri = BackupProvider.uriFor(path);
        final Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("application/octet-stream");
        send.putExtra(Intent.EXTRA_STREAM, uri);
        send.putExtra(Intent.EXTRA_SUBJECT, file.getName());
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        final Intent chooser = Intent.createChooser(send,
            getString(R.string.backup_share_title));
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override
            public void run() {
                try {
                    chooser.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    startActivity(chooser);
                } catch (RuntimeException e) {
                    /* no share target on this device */
                }
            }
        });
    }

    /** The daily scheduled backup settings, kept in the application's private
     * preferences: the passphrase never leaves the app's sandbox (it is the
     * same place the device key lives). Enabling starts the listener service
     * whose alarm performs the export when a day has passed. */
    public synchronized boolean setScheduledBackup(String passphrase, boolean on) {
        SharedPreferences prefs = getSharedPreferences("backup", MODE_PRIVATE);
        if (on) {
            if (passphrase == null || passphrase.isEmpty()) {
                return false;
            }
            prefs.edit().putBoolean("scheduled", true)
                .putString("passphrase", passphrase).putLong("last_ms", 0L).commit();
            ListenerService.start(this);
        } else {
            prefs.edit().putBoolean("scheduled", false)
                .remove("passphrase").remove("last_ms").commit();
        }
        return true;
    }

    public boolean scheduledBackupEnabled() {
        return getSharedPreferences("backup", MODE_PRIVATE)
            .getBoolean("scheduled", false);
    }

    public static native void nativeStart(NetBridge bridge, String passphrase, boolean wipe);
    /** The listener's alarm calls this when the daily export is due. */
    public static native void scheduledBackup(String path, String passphrase);
    public static native void knock();
    public static native void search();
    public static native void foreground(boolean on);
    /** The user's answer to a safety number on the pairing screen (12 §7.6). */
    public static void pairAnswer(boolean match) {
        answer(match);
    }

    public static native boolean running();
    public static native void answer(boolean match);

    static {
        System.loadLibrary("SDL3");
        System.loadLibrary("main");
    }
}
