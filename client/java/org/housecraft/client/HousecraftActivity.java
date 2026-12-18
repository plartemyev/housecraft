package org.housecraft.client;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;

import org.libsdl.app.SDLActivity;

/**
 * The application's one activity: an SDL activity that loads libSDL3.so
 * and then libmain.so, which holds SDL_main. Everything else is C. What
 * lives here is what only an activity can do: start the listener service
 * and tell the net thread when the application is in front, ask once for
 * the exemption from battery optimisation (D45), and hand the launch
 * intent's arguments to SDL_main.
 */
public class HousecraftActivity extends SDLActivity {
    private static final String ASKED_KEY = "battery-asked";

    /** `am start … --es args "--hc-skip a.b.c.d"`: the spike's switches. */
    @Override
    protected String[] getArguments() {
        String args = getIntent().getStringExtra("args");
        if (args == null || args.trim().isEmpty()) {
            return super.getArguments();
        }
        return args.trim().split("\\s+");
    }

    @Override
    protected void onResume() {
        super.onResume();
        NetBridge.start(this, argValue(getArguments(), "--hc-key"),
            argFlag(getArguments(), "--hc-wipe"));
        ListenerService.start(this);
        NetBridge.foreground(true);
        answerIfAsked(getIntent());
        if(getIntent().hasExtra("pair-answer") && !isTaskRoot()) {
            finish(); /* that instance was made for the answer alone */
        }
    }

    /**
     * The lab's way to answer a safety number with no screen for it yet
     * (12 §7.6): `am start … --ez pair-answer true|false`. With the standard
     * launch mode it makes another instance of this activity, which answers
     * in onResume and goes away again; to a single instance it arrives in
     * onNewIntent.
     */
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        answerIfAsked(intent);
    }

    private static void answerIfAsked(Intent intent) {
        if(intent.hasExtra("pair-answer")) {
            NetBridge.pairAnswer(intent.getBooleanExtra("pair-answer", false));
        }
    }

    private static boolean argFlag(String[] args, String name) {
        for (String arg : args) {
            if (name.equals(arg)) {
                return true;
            }
        }
        return false;
    }

    private static String argValue(String[] args, String name) {
        for (int i = 0; i + 1 < args.length; i++) {
            if (name.equals(args[i])) {
                return args[i + 1];
            }
        }
        return null;
    }

    @Override
    protected void onPause() {
        NetBridge.foreground(false);
        super.onPause();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (!getPreferences(MODE_PRIVATE).getBoolean(ASKED_KEY, false)) {
            getPreferences(MODE_PRIVATE).edit().putBoolean(ASKED_KEY, true).apply();
            Intent ask = new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                Uri.parse("package:" + getPackageName()));
            try {
                startActivity(ask);
            } catch (RuntimeException e) {
                /* no such screen on this device */
            }
        }
    }
}
