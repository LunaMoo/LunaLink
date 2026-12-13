package org.lunamoo.lunalink;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;

import java.util.Locale;

/**
 * Reads the assistant's answers aloud with the phone's text-to-speech, on the watch's speaker. The watch is a
 * Bluetooth call device (hands-free), so the answer goes out as a call-audio stream routed to it, which is the
 * way a headset assistant speaks; without that route the phone's speaker is used.
 */
final class Speech {
    private Speech() {}

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static TextToSpeech tts;
    private static boolean ready, routed;
    private static int oldMode = AudioManager.MODE_NORMAL;
    private static String pendingText, pendingLang;

    /** Called from native code. lang: "pl", "en", ... (empty: the phone's language). */
    static void speak(String text, String lang) {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        main.post(() -> {
            if (tts == null) {
                pendingText = text;
                pendingLang = lang;
                tts = new TextToSpeech(a.getApplicationContext(), status -> {
                    ready = status == TextToSpeech.SUCCESS;
                    if (!ready) {
                        Ble.nativeOnLog("text to speech is not available");
                        return;
                    }
                    tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                        @Override public void onStart(String id) {}
                        @Override public void onDone(String id) { main.postDelayed(Speech::unroute, 300); }
                        @Override public void onError(String id) { main.post(Speech::unroute); }
                    });
                    if (pendingText != null) say(a.getApplicationContext(), pendingText, pendingLang);
                    pendingText = null;
                });
                return;
            }
            if (ready) say(a.getApplicationContext(), text, lang);
        });
    }

    private static void say(Context c, String text, String lang) {
        Locale l = lang == null || lang.isEmpty() ? Locale.getDefault() : new Locale(lang);
        if (tts.isLanguageAvailable(l) >= TextToSpeech.LANG_AVAILABLE) tts.setLanguage(l);
        // The watch plays phone music on its speaker (Bluetooth media audio); when that link is up the answer
        // goes the same way. Otherwise try its call audio link, and the phone's speaker as the last resort.
        AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
        StringBuilder outs = new StringBuilder();
        boolean media = false;
        for (AudioDeviceInfo d : am.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if (outs.length() > 0) outs.append(", ");
            outs.append(typeName(d.getType())).append(' ').append(d.getProductName());
            int ty = d.getType();
            if (ty == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || ty == 26 || ty == 27) media = true;
        }
        boolean call = !media && route(c);
        Ble.nativeOnLog("speaking the answer via " + (media ? "Bluetooth media audio" : call ? "Bluetooth call audio"
            : "the phone's speaker (no Bluetooth audio link to the watch)") + "; outputs: " + outs);
        tts.setAudioAttributes(new AudioAttributes.Builder()
            .setUsage(media ? AudioAttributes.USAGE_MEDIA
                : call ? AudioAttributes.USAGE_VOICE_COMMUNICATION : AudioAttributes.USAGE_ASSISTANT)
            .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build());
        // a Bluetooth link needs a moment to wake, or the first words are lost
        main.postDelayed(() -> tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "lunalink-answer"),
            media || call ? 700 : 0);
    }

    private static String typeName(int t) {
        switch (t) {
            case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP: return "bt-media";
            case AudioDeviceInfo.TYPE_BLUETOOTH_SCO: return "bt-call";
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return "speaker";
            case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE: return "earpiece";
            case 26: return "ble-headset";
            case 27: return "ble-speaker";
            default: return "type" + t;
        }
    }

    // Sends call audio to the Bluetooth hands-free device (the watch). false when there is none.
    @SuppressWarnings("deprecation")
    private static boolean route(Context c) {
        AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
        if (routed) return true;
        try {
            if (Build.VERSION.SDK_INT >= 31) {
                for (AudioDeviceInfo d : am.getAvailableCommunicationDevices())
                    if (d.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO) {
                        oldMode = am.getMode();
                        am.setMode(AudioManager.MODE_IN_COMMUNICATION);
                        routed = am.setCommunicationDevice(d);
                        if (!routed) am.setMode(oldMode);
                        return routed;
                    }
                return false;
            }
            if (!am.isBluetoothScoAvailableOffCall()) return false;
            oldMode = am.getMode();
            am.setMode(AudioManager.MODE_IN_COMMUNICATION);
            am.startBluetoothSco();
            am.setBluetoothScoOn(true);
            routed = true;
            return true;
        } catch (Throwable t) {
            Ble.nativeOnLog("watch speaker: " + t);
            return false;
        }
    }

    @SuppressWarnings("deprecation")
    private static void unroute() {
        if (!routed) return;
        routed = false;
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        AudioManager am = (AudioManager) a.getSystemService(Context.AUDIO_SERVICE);
        try {
            if (Build.VERSION.SDK_INT >= 31) am.clearCommunicationDevice();
            else {
                am.setBluetoothScoOn(false);
                am.stopBluetoothSco();
            }
            am.setMode(oldMode);
        } catch (Throwable ignored) {
        }
    }
}
