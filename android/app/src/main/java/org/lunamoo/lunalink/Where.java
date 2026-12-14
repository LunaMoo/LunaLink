package org.lunamoo.lunalink;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.location.Address;
import android.location.Geocoder;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Looper;

import java.util.List;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** The phone's rough location (network/cell, city level) for the weather. */
final class Where {
    private Where() {}

    static final int REQ_LOCATION = 4106;

    static boolean granted() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        return a != null && a.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    static void ask() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        a.runOnUiThread(() -> a.requestPermissions(new String[] {Manifest.permission.ACCESS_COARSE_LOCATION}, REQ_LOCATION));
    }

    /**
     * Called from native code on a worker thread: "lat;lon;place" or "" when unknown. Uses a recent known
     * position, otherwise waits up to 15 s for a fresh one.
     */
    @SuppressWarnings({"MissingPermission", "deprecation"})
    static String current() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null || !granted()) return "";
        Context c = a.getApplicationContext();
        LocationManager lm = (LocationManager) c.getSystemService(Context.LOCATION_SERVICE);
        if (lm == null) return "";
        Location best = null;
        try {
            for (String p : lm.getProviders(true)) {
                Location l = lm.getLastKnownLocation(p);
                if (l != null && (best == null || l.getTime() > best.getTime())) best = l;
            }
        } catch (Throwable ignored) {
        }
        boolean fresh = best != null && System.currentTimeMillis() - best.getTime() < 30 * 60 * 1000L;
        if (!fresh) {
            String provider = lm.isProviderEnabled(LocationManager.NETWORK_PROVIDER) ? LocationManager.NETWORK_PROVIDER
                            : lm.isProviderEnabled(LocationManager.GPS_PROVIDER) ? LocationManager.GPS_PROVIDER : null;
            if (provider != null) {
                final Location[] got = {null};
                CountDownLatch done = new CountDownLatch(1);
                LocationListener ll = new LocationListener() {
                    @Override public void onLocationChanged(Location l) { got[0] = l; done.countDown(); }
                    @Override public void onStatusChanged(String p, int s, Bundle b) {}
                    @Override public void onProviderEnabled(String p) {}
                    @Override public void onProviderDisabled(String p) {}
                };
                try {
                    lm.requestSingleUpdate(provider, ll, Looper.getMainLooper());
                    done.await(15, TimeUnit.SECONDS);
                } catch (Throwable ignored) {
                } finally {
                    try { lm.removeUpdates(ll); } catch (Throwable ignored) {}
                }
                if (got[0] != null) best = got[0];
            }
        }
        if (best == null) return "";
        String place = "";
        try {
            if (Geocoder.isPresent()) {
                List<Address> list = new Geocoder(c, Locale.getDefault()).getFromLocation(best.getLatitude(), best.getLongitude(), 1);
                if (list != null && !list.isEmpty()) {
                    Address ad = list.get(0);
                    place = ad.getLocality() != null ? ad.getLocality()
                          : ad.getSubAdminArea() != null ? ad.getSubAdminArea() : ad.getAdminArea() != null ? ad.getAdminArea() : "";
                }
            }
        } catch (Throwable ignored) {
        }
        return best.getLatitude() + ";" + best.getLongitude() + ";" + place.replace(";", " ");
    }
}
