package org.lunamoo.lunalink;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.media.AudioManager;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.KeyEvent;

import java.util.List;

/** What the phone plays (for the watch's music screen) and the watch's music buttons. Main thread only. */
final class Media {
    private Media() {}

    /** state: 1 playing, 2 paused, 3 nothing. */
    static native void nativeOnMedia(int state, int positionS, int durationS, String title, String artist,
                                     int volume, int maxVolume, String app);

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static Context ctx;
    private static MediaSessionManager sessions;
    private static MediaController controller;

    private static final MediaSessionManager.OnActiveSessionsChangedListener changed = Media::pick;

    private static final MediaController.Callback callback = new MediaController.Callback() {
        @Override public void onPlaybackStateChanged(PlaybackState s) { push(); }
        @Override public void onMetadataChanged(MediaMetadata m) { push(); }
        @Override public void onSessionDestroyed() {
            controller = null;
            pickCurrent();
        }
    };

    static void listenerConnected(Context c) {
        ctx = c.getApplicationContext();
        sessions = (MediaSessionManager) ctx.getSystemService(Context.MEDIA_SESSION_SERVICE);
        try {
            ComponentName me = new ComponentName(ctx, MediaListener.class);
            sessions.addOnActiveSessionsChangedListener(changed, me, main);
            pick(sessions.getActiveSessions(me));
        } catch (SecurityException e) {
            sessions = null;  // access was taken back
        }
    }

    static void listenerDisconnected() {
        if (sessions != null) sessions.removeOnActiveSessionsChangedListener(changed);
        sessions = null;
        use(null);
    }

    private static void pickCurrent() {
        if (sessions == null) return;
        try {
            pick(sessions.getActiveSessions(new ComponentName(ctx, MediaListener.class)));
        } catch (SecurityException e) {
            use(null);
        }
    }

    // The session that plays wins; otherwise the most recent one.
    private static void pick(List<MediaController> list) {
        MediaController best = null;
        if (list != null) {
            for (MediaController c : list) {
                if (ctx != null && ctx.getPackageName().equals(c.getPackageName())) continue;  // LunaLink's own
                PlaybackState s = c.getPlaybackState();
                if (s != null && s.getState() == PlaybackState.STATE_PLAYING) { best = c; break; }
            }
            if (best == null)
                for (MediaController c : list)
                    if (ctx == null || !ctx.getPackageName().equals(c.getPackageName())) { best = c; break; }
        }
        use(best);
    }

    private static void use(MediaController c) {
        boolean same = controller != null && c != null && controller.getSessionToken().equals(c.getSessionToken());
        if (!same) {
            if (controller != null) controller.unregisterCallback(callback);
            controller = c;
            if (c != null) c.registerCallback(callback, main);
        }
        push();
    }

    private static boolean everPlayed;  // without a session: music was heard since LunaLink started

    private static void push() {
        if (!LunaLinkActivity.nativeReady) return;
        int state = 3, pos = 0, dur = 0, vol = 0, max = 0;
        String title = "", artist = "", app = "";
        Context ac = ctx != null ? ctx : LunaLinkActivity.instance();
        AudioManager am = ac == null ? null : (AudioManager) ac.getSystemService(Context.AUDIO_SERVICE);
        if (am != null) {
            vol = am.getStreamVolume(AudioManager.STREAM_MUSIC);
            max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
        }
        if (controller == null && am != null) {
            // No notification access: Android still says whether something plays, which is enough for the
            // watch to show its music screen and send its buttons (they reach the player as media keys).
            // while LunaLink plays its own silence or answer, that is what Android hears; not the music
            boolean active = !Speech.holding() && am.isMusicActive();
            everPlayed |= active;
            if (active || everPlayed) {
                state = active ? 1 : 2;
                title = ac.getString(R.string.music_on_phone);
            }
        }
        MediaController c = controller;
        if (c != null) {
            app = c.getPackageName();
            PlaybackState s = c.getPlaybackState();
            if (s != null) {
                int st = s.getState();
                // a player between tracks, or refusing a skip (Spotify Free going back), is still there:
                // only "stopped" / "none" mean the music is gone
                state = st == PlaybackState.STATE_PLAYING || st == PlaybackState.STATE_BUFFERING
                        || st == PlaybackState.STATE_CONNECTING || st == PlaybackState.STATE_SKIPPING_TO_NEXT
                        || st == PlaybackState.STATE_SKIPPING_TO_PREVIOUS
                        || st == PlaybackState.STATE_SKIPPING_TO_QUEUE_ITEM ? 1
                      : st == PlaybackState.STATE_PAUSED || st == PlaybackState.STATE_ERROR ? 2 : 3;
                long p = s.getPosition();
                if (state == 1 && s.getLastPositionUpdateTime() > 0)
                    p += (long) ((SystemClock.elapsedRealtime() - s.getLastPositionUpdateTime()) * s.getPlaybackSpeed());
                pos = (int) Math.max(0, p / 1000);
            }
            MediaMetadata m = c.getMetadata();
            if (m != null) {
                CharSequence t = m.getText(MediaMetadata.METADATA_KEY_TITLE);
                CharSequence a = m.getText(MediaMetadata.METADATA_KEY_ARTIST);
                if (a == null) a = m.getText(MediaMetadata.METADATA_KEY_ALBUM_ARTIST);
                title = t == null ? "" : t.toString();
                artist = a == null ? "" : a.toString();
                dur = (int) Math.max(0, m.getLong(MediaMetadata.METADATA_KEY_DURATION) / 1000);
            }
        }
        if (dur > 0) pos = Math.min(pos, dur);
        nativeOnMedia(state, pos, dur, title, artist, vol, max, app);
    }

    // ---------------------------------------------------------------- called from native code (any thread)

    /** false in the standard build, which leaves notification access out (see app/build.gradle). */
    static boolean supported() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return false;
        try {
            a.getPackageManager().getServiceInfo(new ComponentName(a, MediaListener.class), 0);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    static boolean hasAccess() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return false;
        String list = Settings.Secure.getString(a.getContentResolver(), "enabled_notification_listeners");
        return list != null && list.contains(a.getPackageName());
    }

    static void askAccess() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        a.runOnUiThread(() -> {
            try {
                a.startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
            } catch (Exception ignored) {
            }
        });
    }

    static void refresh() {
        main.post(Media::push);
    }

    /** key: 1 play, 2 pause, 3 stop, 4 previous, 5 next, 15 volume (value = percent). */
    static void command(int key, int value) {
        main.post(() -> {
            if (key == 15) {
                Context c = ctx != null ? ctx : LunaLinkActivity.instance();
                if (c == null) return;
                AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
                int max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
                am.setStreamVolume(AudioManager.STREAM_MUSIC, Math.round(value * max / 100f), 0);
                push();
                return;
            }
            MediaController c = controller;
            if (c != null) {
                MediaController.TransportControls t = c.getTransportControls();
                // like realme Link: a skip the player does not offer (Spotify Free cannot go back) is not sent;
                // the player would refuse it and drop its session for a moment
                PlaybackState ps = c.getPlaybackState();
                long actions = ps == null ? 0 : ps.getActions();
                long need = key == 4 ? PlaybackState.ACTION_SKIP_TO_PREVIOUS : key == 5 ? PlaybackState.ACTION_SKIP_TO_NEXT : 0;
                if (need != 0 && actions != 0 && (actions & need) == 0) {
                    Ble.nativeOnLog(key == 4 ? "the player does not allow going back" : "the player does not allow skipping");
                    return;
                }
                switch (key) {
                    case 1: t.play(); break;
                    case 2: t.pause(); break;
                    case 3: t.stop(); break;
                    case 4: t.skipToPrevious(); break;
                    case 5: t.skipToNext(); break;
                }
                return;
            }
            // no session seen (no access yet): a media key still reaches the last player
            int code = key == 1 ? KeyEvent.KEYCODE_MEDIA_PLAY : key == 2 ? KeyEvent.KEYCODE_MEDIA_PAUSE
                     : key == 3 ? KeyEvent.KEYCODE_MEDIA_STOP : key == 4 ? KeyEvent.KEYCODE_MEDIA_PREVIOUS
                     : key == 5 ? KeyEvent.KEYCODE_MEDIA_NEXT : 0;
            Context ac = LunaLinkActivity.instance();
            if (code == 0 || ac == null) return;
            if (Speech.holding()) return;  // the key would only reach LunaLink's own assistant session
            AudioManager am = (AudioManager) ac.getSystemService(Context.AUDIO_SERVICE);
            am.dispatchMediaKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, code));
            am.dispatchMediaKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, code));
            main.postDelayed(Media::push, 700);  // the player has reacted by then
        });
    }
}
