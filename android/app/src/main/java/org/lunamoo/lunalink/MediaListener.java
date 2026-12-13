package org.lunamoo.lunalink;

import android.service.notification.NotificationListenerService;

/**
 * Notification access: the one way Android lets an app see and control other apps' music sessions.
 * (Forwarding notifications to the watch will hook in here too.)
 */
public class MediaListener extends NotificationListenerService {
    @Override
    public void onListenerConnected() {
        Media.listenerConnected(this);
    }

    @Override
    public void onListenerDisconnected() {
        Media.listenerDisconnected();
    }
}
