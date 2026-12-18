package org.housecraft.client;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/**
 * The exported launcher surface, deliberately empty: it starts the real
 * activity without taking any intent extras from the caller, so no other
 * application can reach the lab switches or the pairing answer.
 */
public class LauncherActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        startActivity(new Intent(this, HousecraftActivity.class));
        finish();
    }
}
