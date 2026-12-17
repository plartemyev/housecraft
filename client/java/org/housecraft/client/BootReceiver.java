package org.housecraft.client;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Brings the listener back after a boot (D45). */
public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            ListenerService.start(context);
        }
    }
}
