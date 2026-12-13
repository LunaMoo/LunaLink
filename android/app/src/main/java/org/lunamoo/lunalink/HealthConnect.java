package org.lunamoo.lunalink;

import android.os.Build;

/**
 * Health Connect (Android 14+, built into the system): LunaLink writes the watch's steps, distance, calories,
 * sleep, heart rate, SpO2 and HRV there, where Fit and other health apps read them. Called from native code.
 * The API 34 code lives in HealthConnectWriter so older Android never loads it.
 */
final class HealthConnect {
    private HealthConnect() {}

    static final int REQ_HEALTH = 4104;

    static boolean available() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        return Build.VERSION.SDK_INT >= 34 && a != null && HealthConnectWriter.available(a);
    }

    static boolean granted() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        return Build.VERSION.SDK_INT >= 34 && a != null && HealthConnectWriter.granted(a);
    }

    static void ask() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null || Build.VERSION.SDK_INT < 34) return;
        a.runOnUiThread(() -> a.requestPermissions(HealthConnectWriter.PERMISSIONS, REQ_HEALTH));
    }

    /** dayJson: one day of LunaLink's health store (see src/core/health.h) plus "date". */
    static void write(String dayJson) {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null || Build.VERSION.SDK_INT < 34) return;
        HealthConnectWriter.write(a.getApplicationContext(), dayJson);
    }
}
