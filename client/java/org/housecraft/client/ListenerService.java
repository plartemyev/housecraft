package org.housecraft.client;

import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkRequest;
import android.os.Build;
import android.os.IBinder;
import android.os.SystemClock;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * The listener of 12 §7.3 (D45): a foreground service of type
 * connectedDevice that keeps the net thread's sockets alive while it holds
 * no wake lock, knocks every fifteen minutes by an alarm that doze allows
 * (D51), knocks at once when a network appears, and comes back after a
 * boot. It is started when the application is first set up.
 */
public class ListenerService extends Service {
    static final String ACTION_KNOCK = "org.housecraft.client.KNOCK";
    private static final String CHANNEL = "listener";
    private static final int NOTICE = 1;
    /** D51: the quarter of the hour between knocks. */
    private static final long KNOCK_PERIOD_MS = 15L * 60L * 1000L;
    /** 13 §4: the scheduled backup is made at most once a day. */
    private static final long BACKUP_PERIOD_MS = 24L * 60L * 60L * 1000L;
    /** Short bridge lease while the net thread posts its own, only when it
     * actually has a peer to ask; no peer leaves the lock to expire at once. */
    private static final int KNOCK_HOLD_MS = 2000;

    private ConnectivityManager connectivity;
    private ConnectivityManager.NetworkCallback networks;

    public static void start(Context context) {
        Intent intent = new Intent(context, ListenerService.class);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            context.startForegroundService(intent);
        } else {
            context.startService(intent);
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        notice();
        NetBridge.start(this, null, false);
        watchNetworks();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        notice();
        scheduledBackup();
        if (intent != null && ACTION_KNOCK.equals(intent.getAction())) {
            /* the alarm's own hold ends when this returns: take ours before the knock */
            NetBridge bridge = NetBridge.get();
            if (bridge != null) {
                bridge.wakeLock(true, KNOCK_HOLD_MS);
            }
            NetBridge.knock();
        }
        schedule();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        if (networks != null && connectivity != null) {
            connectivity.unregisterNetworkCallback(networks);
            networks = null;
        }
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    /** D51: an alarm of the kind doze allows (at most once in nine minutes an application there). */
    private void schedule() {
        AlarmManager alarms = (AlarmManager) getSystemService(Context.ALARM_SERVICE);
        if (alarms == null) {
            return;
        }
        PendingIntent fire = PendingIntent.getService(this, 0,
            new Intent(this, ListenerService.class).setAction(ACTION_KNOCK),
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        long at = SystemClock.elapsedRealtime() + KNOCK_PERIOD_MS;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            alarms.setAndAllowWhileIdle(AlarmManager.ELAPSED_REALTIME_WAKEUP, at, fire);
        } else {
            alarms.setInexactRepeating(AlarmManager.ELAPSED_REALTIME_WAKEUP, at, KNOCK_PERIOD_MS, fire);
        }
    }

    /** 13 §4: the daily copy into the app's external folder (no permission
     * needed); the net thread writes the bundle when this device's alarm
     * fires after a day has passed since the last one. */
    private void scheduledBackup() {
        SharedPreferences prefs = getSharedPreferences("backup", MODE_PRIVATE);
        if (!prefs.getBoolean("scheduled", false)) {
            return;
        }
        if (System.currentTimeMillis() - prefs.getLong("last_ms", 0L) < BACKUP_PERIOD_MS) {
            return;
        }
        String pass = prefs.getString("passphrase", "");
        if (pass == null || pass.isEmpty()) {
            return;
        }
        File dir = getExternalFilesDir(null);
        if (dir == null) {
            dir = getFilesDir();
        }
        String name = "backup-"
            + new SimpleDateFormat("yyyy-MM-dd", Locale.US).format(new Date()) + ".hcb";
        File out = new File(dir, name);
        prefs.edit().putLong("last_ms", System.currentTimeMillis()).commit();
        NetBridge.scheduledBackup(out.getAbsolutePath(), pass);
    }

    /** D51: when a network or a VPN interface appears, knock without waiting. */
    private void watchNetworks() {
        connectivity = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
        if (connectivity == null) {
            return;
        }
        networks = new ConnectivityManager.NetworkCallback() {
            @Override
            public void onAvailable(Network network) {
                NetBridge bridge = NetBridge.get();
                if (bridge != null) {
                    bridge.wakeLock(true, KNOCK_HOLD_MS);
                }
                NetBridge.knock();
            }
        };
        try {
            connectivity.registerNetworkCallback(new NetworkRequest.Builder().build(), networks);
        } catch (SecurityException e) {
            /* ACCESS_NETWORK_STATE missing: knocks come from the alarm only */
        }
    }

    /** The notice a foreground service starts with (D45): its channel can be switched off. */
    private void notice() {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(CHANNEL,
                getString(R.string.listener_channel), NotificationManager.IMPORTANCE_MIN);
            nm.createNotificationChannel(channel);
        }
        Notification.Builder b = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            ? new Notification.Builder(this, CHANNEL) : new Notification.Builder(this);
        b.setSmallIcon(R.mipmap.ic_launcher)
            .setContentTitle(getString(R.string.listener_title))
            .setContentText(getString(R.string.listener_text))
            .setContentIntent(PendingIntent.getActivity(this, 0,
                new Intent(this, HousecraftActivity.class), PendingIntent.FLAG_IMMUTABLE))
            .setOngoing(true)
            .setPriority(Notification.PRIORITY_MIN)
            .setShowWhen(false);
        Notification n = b.build();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            startForeground(NOTICE, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
        } else {
            startForeground(NOTICE, n);
        }
    }
}
