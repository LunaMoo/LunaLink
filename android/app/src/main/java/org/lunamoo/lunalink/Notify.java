package org.lunamoo.lunalink;

import android.app.Notification;
import android.app.PendingIntent;
import android.app.RemoteInput;
import android.content.Intent;
import android.os.Bundle;

import java.util.LinkedHashMap;
import java.util.Map;

/** Forwarding the phone's notifications to the watch (only the full build can see them), and replying. */
final class Notify {
    private Notify() {}

    static native void nativeOnNotification(String key, String pkg, String app, String title, String text);

    // reply actions of recent notifications, by notification key
    private static final Map<String, Notification.Action> replies = new LinkedHashMap<String, Notification.Action>() {
        @Override protected boolean removeEldestEntry(Map.Entry<String, Notification.Action> e) { return size() > 50; }
    };

    /** Called from native code. */
    static void setForward(boolean on) { MediaListener.forward = on; }

    static synchronized void remember(String key, Notification n) {
        if (n.actions == null) return;
        for (Notification.Action a : n.actions) {
            RemoteInput[] ri = a.getRemoteInputs();
            if (ri != null && ri.length > 0 && ri[0].getAllowFreeFormInput()) {
                replies.put(key, a);
                return;
            }
        }
    }

    /** Called from native code: answer a notification with its own reply action (as Android Auto does). */
    static boolean reply(String key, String text) {
        Notification.Action a;
        synchronized (Notify.class) {
            a = replies.get(key);
        }
        LunaLinkActivity act = LunaLinkActivity.instance();
        if (a == null || act == null) return false;
        try {
            Intent i = new Intent();
            Bundle b = new Bundle();
            for (RemoteInput r : a.getRemoteInputs()) b.putCharSequence(r.getResultKey(), text);
            RemoteInput.addResultsToIntent(a.getRemoteInputs(), i, b);
            a.actionIntent.send(act.getApplicationContext(), 0, i);
            return true;
        } catch (PendingIntent.CanceledException e) {
            return false;
        }
    }
}
