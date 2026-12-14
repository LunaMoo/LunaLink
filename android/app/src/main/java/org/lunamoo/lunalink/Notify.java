package org.lunamoo.lunalink;

/** Forwarding the phone's notifications to the watch (only the full build can see them). */
final class Notify {
    private Notify() {}

    static native void nativeOnNotification(String pkg, String app, String title, String text);

    /** Called from native code. */
    static void setForward(boolean on) { MediaListener.forward = on; }
}
