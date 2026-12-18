package org.housecraft.client;

import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.net.wifi.WifiManager;
import android.os.PowerManager;
import android.provider.Settings;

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

    public static native void nativeStart(NetBridge bridge, String passphrase, boolean wipe);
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
