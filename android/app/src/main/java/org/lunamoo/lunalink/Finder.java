package org.lunamoo.lunalink;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationEffect;
import android.os.Vibrator;

/** "Find my phone" from the watch: rings loudly (as an alarm, so even on silent) and vibrates. */
final class Finder {
    private Finder() {}

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static Ringtone ring;
    private static Vibrator vib;
    private static int oldVolume = -1;
    private static volatile boolean ringing;

    static boolean ringing() { return ringing; }

    /** Called from native code. */
    static void ring(boolean on) {
        main.post(() -> {
            if (on) start();
            else stop();
        });
    }

    @SuppressWarnings("deprecation")
    private static void start() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null || ringing) return;
        Context c = a.getApplicationContext();
        try {
            AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
            oldVolume = am.getStreamVolume(AudioManager.STREAM_ALARM);
            am.setStreamVolume(AudioManager.STREAM_ALARM, am.getStreamMaxVolume(AudioManager.STREAM_ALARM), 0);
            Uri u = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE);
            if (u == null) u = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM);
            ring = RingtoneManager.getRingtone(c, u);
            if (ring != null) {
                ring.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
                if (Build.VERSION.SDK_INT >= 28) ring.setLooping(true);
                ring.play();
            }
            vib = (Vibrator) c.getSystemService(Context.VIBRATOR_SERVICE);
            if (vib != null) vib.vibrate(VibrationEffect.createWaveform(new long[] {0, 600, 400}, 0));
            ringing = true;
            main.postDelayed(Finder::stop, 60000);  // the watch's own search ends sooner
        } catch (Throwable t) {
            Ble.nativeOnLog("find phone: " + t);
        }
    }

    private static void stop() {
        main.removeCallbacks(Finder::stop);
        if (!ringing) return;
        ringing = false;
        try {
            if (ring != null) ring.stop();
            if (vib != null) vib.cancel();
            LunaLinkActivity a = LunaLinkActivity.instance();
            if (a != null && oldVolume >= 0) {
                AudioManager am = (AudioManager) a.getSystemService(Context.AUDIO_SERVICE);
                am.setStreamVolume(AudioManager.STREAM_ALARM, oldVolume, 0);
            }
        } catch (Throwable ignored) {
        }
        ring = null;
        vib = null;
    }
}
