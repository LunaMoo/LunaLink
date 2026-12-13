package org.lunamoo.lunalink;

import android.content.Intent;

/** Bridge between native code (the watch's camera buttons) and CameraActivity. */
final class PhoneCamera {
    private PhoneCamera() {}

    /** The camera screen opened (true) or closed: native code tells the watch. */
    static native void nativeOnCamera(boolean open);

    /** Called from native code: shows the camera screen. */
    static void open() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (CameraActivity.current != null) return;
            Intent i = new Intent(a, CameraActivity.class);
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
            try {
                a.startActivity(i);
            } catch (Exception ignored) {
                // Android may refuse while LunaLink is in the background
            }
        });
    }

    /** Called from native code: takes count photos (the watch's shutter or burst). */
    static void shoot(int count) {
        CameraActivity c = CameraActivity.current;
        if (c != null) c.runOnUiThread(() -> c.shoot(count));
    }

    static void close() {
        CameraActivity c = CameraActivity.current;
        if (c != null) c.runOnUiThread(c::finish);
    }

    static boolean isOpen() {
        return CameraActivity.current != null;
    }

    static void notifyNative(boolean open) {
        if (LunaLinkActivity.nativeReady) nativeOnCamera(open);
    }
}
