package org.lunamoo.lunalink;

import android.app.Notification;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;

/**
 * Notification access (declared only in the full build): the one way Android lets an app see and control
 * other apps' music sessions, and see their notifications, which LunaLink forwards to the watch when that is
 * switched on.
 */
public class MediaListener extends NotificationListenerService {
    static volatile boolean forward;
    private static String last = "";

    @Override
    public void onListenerConnected() {
        Media.listenerConnected(this);
    }

    @Override
    public void onListenerDisconnected() {
        Media.listenerDisconnected();
    }

    @Override
    public void onNotificationPosted(StatusBarNotification sbn) {
        if (!forward || !LunaLinkActivity.nativeReady) return;
        try {
            Notification n = sbn.getNotification();
            String pkg = sbn.getPackageName();
            if (pkg.equals(getPackageName()) || sbn.isOngoing()) return;
            if ((n.flags & Notification.FLAG_GROUP_SUMMARY) != 0) return;
            if (Notification.CATEGORY_TRANSPORT.equals(n.category) || Notification.CATEGORY_PROGRESS.equals(n.category)
                || Notification.CATEGORY_SERVICE.equals(n.category)) return;
            Bundle e = n.extras;
            CharSequence title = e.getCharSequence(Notification.EXTRA_TITLE);
            CharSequence text = e.getCharSequence(Notification.EXTRA_BIG_TEXT);
            if (text == null) text = e.getCharSequence(Notification.EXTRA_TEXT);
            if (title == null && text == null) return;
            String t = title == null ? "" : title.toString(), x = text == null ? "" : text.toString();
            // apps repost a notification when they update it (same key and time); a new message with the
            // same text is a new notification and goes through
            String key = sbn.getKey() + "|" + n.when + "|" + t + "|" + x;
            if (key.equals(last)) return;
            last = key;
            String label = pkg;
            try {
                PackageManager pm = getPackageManager();
                ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
                label = pm.getApplicationLabel(ai).toString();
            } catch (Throwable ignored) {
            }
            Notify.remember(sbn.getKey(), n);
            Notify.nativeOnNotification(sbn.getKey(), pkg, label, t, x);
        } catch (Throwable ignored) {
        }
    }
}
