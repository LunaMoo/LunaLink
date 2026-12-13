package org.lunamoo.lunalink;

import android.media.AudioAttributes;
import android.speech.tts.TextToSpeech;

import java.util.Locale;

/**
 * Reads the assistant's answers aloud with the phone's text-to-speech, as realme Link does. The audio goes where
 * the phone's sound goes; with the watch connected over Bluetooth audio, that is the watch's speaker.
 */
final class Speech {
    private Speech() {}

    private static TextToSpeech tts;
    private static boolean ready;
    private static String pendingText, pendingLang;

    /** Called from native code. lang: "pl", "en", ... (empty: the phone's language). */
    static void speak(String text, String lang) {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (tts == null) {
                pendingText = text;
                pendingLang = lang;
                tts = new TextToSpeech(a.getApplicationContext(), status -> {
                    ready = status == TextToSpeech.SUCCESS;
                    if (!ready) {
                        Ble.nativeOnLog("text to speech is not available");
                        return;
                    }
                    tts.setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_ASSISTANT)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build());
                    if (pendingText != null) say(pendingText, pendingLang);
                    pendingText = null;
                });
                return;
            }
            if (ready) say(text, lang);
        });
    }

    static void stop() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a != null) a.runOnUiThread(() -> {
            if (tts != null) tts.stop();
        });
    }

    private static void say(String text, String lang) {
        Locale l = lang == null || lang.isEmpty() ? Locale.getDefault() : new Locale(lang);
        if (tts.isLanguageAvailable(l) >= TextToSpeech.LANG_AVAILABLE) tts.setLanguage(l);
        tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "lunalink-answer");
    }
}
