package org.lunamoo.lunalink;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.MediaPlayer;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.view.KeyEvent;
import android.content.Intent;

import java.io.File;
import java.util.Locale;

/**
 * The assistant's voice side on the phone.
 *
 * While the watch's assistant is open, LunaLink is the phone's media player (a media session playing silence),
 * so the watch's Bluetooth "play" lands here instead of starting the music app. Answers are rendered to a file
 * with text-to-speech and played on the watch: over its Bluetooth media audio when that is up, else over its
 * call audio (the watch is a hands-free device), else on the phone's speaker.
 */
final class Speech {
    private Speech() {}

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static TextToSpeech tts;
    private static boolean ready, routed;
    private static int oldMode = AudioManager.MODE_NORMAL;
    private static String pendingText, pendingLang;
    private static MediaSession session;
    private static AudioTrack silence;
    private static MediaPlayer player;

    private static void log(String s) { Ble.nativeOnLog(s); }
    private static long lastKeyLog;

    /** LunaLink is the phone's media player right now (its own silence or answer is what plays). */
    static boolean holding() { return silence != null || player != null; }

    /** Called from native code: true when the watch's assistant opens, false when it is over. */
    static void hold(boolean on) {
        main.post(() -> {
            main.removeCallbacks(Speech::stopHoldIfIdle);
            if (on) {
                warmUp();
                startHold();
                main.postDelayed(Speech::stopHoldIfIdle, 90000);  // in case the conversation never finishes
            } else stopHoldIfIdle();
        });
    }

    private static android.media.AudioDeviceCallback devWatch;

    private static void startHold() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        if (devWatch == null) {
            devWatch = new android.media.AudioDeviceCallback() {
                @Override public void onAudioDevicesAdded(AudioDeviceInfo[] ds) {
                    for (AudioDeviceInfo d : ds) if (d.isSink()) log("audio output up: " + typeName(d.getType()) + " " + d.getProductName());
                }
                @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] ds) {
                    for (AudioDeviceInfo d : ds) if (d.isSink()) log("audio output gone: " + typeName(d.getType()) + " " + d.getProductName());
                }
            };
            ((AudioManager) a.getSystemService(Context.AUDIO_SERVICE)).registerAudioDeviceCallback(devWatch, main);
        }
        try {
            if (session == null) {
                session = new MediaSession(a.getApplicationContext(), "LunaLink assistant");
                session.setCallback(new MediaSession.Callback() {
                    @Override public boolean onMediaButtonEvent(Intent i) {
                        KeyEvent k = i.getParcelableExtra(Intent.EXTRA_KEY_EVENT);
                        long now = android.os.SystemClock.elapsedRealtime();
                        if (k != null && k.getAction() == KeyEvent.ACTION_DOWN) {
                            int kc = k.getKeyCode();
                            if (kc == KeyEvent.KEYCODE_MEDIA_PAUSE || kc == KeyEvent.KEYCODE_MEDIA_STOP) setSilence(false);
                            else if (kc == KeyEvent.KEYCODE_MEDIA_PLAY) setSilence(true);
                        }
                        if (k != null && k.getAction() == KeyEvent.ACTION_DOWN && now - lastKeyLog > 2000) {
                            lastKeyLog = now;
                            log("assistant: media key " + KeyEvent.keyCodeToString(k.getKeyCode())
                                + " (held back)");
                        }
                        return true;
                    }
                    @Override public void onPlay() { setSilence(true); }
                    @Override public void onPause() { setSilence(false); }
                });
            }
            session.setPlaybackState(new PlaybackState.Builder()
                .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE)
                .setState(PlaybackState.STATE_PLAYING, 0, 1f).build());
            session.setActive(true);
            if (silence == null) {
                int rate = 16000, frames = rate / 2;
                silence = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
                    .setTransferMode(AudioTrack.MODE_STATIC).setBufferSizeInBytes(frames * 2).build();
                silence.write(new short[frames], 0, frames);
                silence.setLoopPoints(0, frames, -1);
                silence.play();
            }
        } catch (Throwable t) {
            log("assistant: could not hold the media keys: " + t);
        }
    }

    // Behaves like a player to the watch: its pause pauses LunaLink's silence, its play resumes it.
    private static void setSilence(boolean play) {
        try {
            if (silence != null) {
                if (play) silence.play();
                else silence.pause();
            }
            if (session != null)
                session.setPlaybackState(new PlaybackState.Builder()
                    .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE)
                    .setState(play ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED, 0, play ? 1f : 0f).build());
        } catch (Throwable ignored) {
        }
    }

    private static void stopHoldIfIdle() {
        if (player == null) stopHold();
    }

    private static void stopHold() {
        try {
            if (silence != null) { silence.stop(); silence.release(); }
        } catch (Throwable ignored) {}
        silence = null;
        if (session != null) {
            session.setPlaybackState(new PlaybackState.Builder().setState(PlaybackState.STATE_STOPPED, 0, 0f).build());
            session.setActive(false);
        }
    }

    // Starts the text-to-speech engine early, so the answer is not held up by it.
    private static void warmUp() {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a != null && tts == null) speakNow(a, null, null);
    }

    /** Called from native code. lang: "pl", "en", ... (empty: the phone's language). */
    static void speak(String text, String lang) {
        LunaLinkActivity a = LunaLinkActivity.instance();
        if (a == null) return;
        main.post(() -> speakNow(a, text, lang));
    }

    private static void speakNow(LunaLinkActivity a, String text, String lang) {
        {
            if (tts == null) {
                pendingText = text;
                pendingLang = lang;
                tts = new TextToSpeech(a.getApplicationContext(), status -> {
                    ready = status == TextToSpeech.SUCCESS;
                    if (!ready) {
                        log("text to speech is not available");
                        return;
                    }
                    tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                        @Override public void onStart(String id) {}
                        @Override public void onDone(String id) { main.post(() -> play(a.getApplicationContext())); }
                        @Override public void onError(String id) { log("text to speech failed"); }
                    });
                    if (pendingText != null) say(a.getApplicationContext(), pendingText, pendingLang);
                    pendingText = null;
                });
                return;
            }
            if (ready && text != null) say(a.getApplicationContext(), text, lang);
        }
    }

    private static File file(Context c) { return new File(c.getCacheDir(), "answer.wav"); }

    private static void say(Context c, String text, String lang) {
        Locale l = lang == null || lang.isEmpty() ? Locale.getDefault() : new Locale(lang);
        if (tts.isLanguageAvailable(l) >= TextToSpeech.LANG_AVAILABLE) tts.setLanguage(l);
        tts.synthesizeToFile(text, new Bundle(), file(c), "lunalink-answer");  // play() follows in onDone
    }

    private static void play(Context c) { play(c, 0); }

    private static boolean hasMediaOut(AudioManager am) {
        for (AudioDeviceInfo d : am.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            int ty = d.getType();
            if (ty == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || ty == 26 || ty == 27) return true;
        }
        return false;
    }

    private static void play(Context c, int waited) {
        AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
        // the watch brings its media audio link up on its own when it wants sound; give it up to 3 s
        if (!hasMediaOut(am) && waited < 12) {
            main.postDelayed(() -> play(c, waited + 1), 250);
            return;
        }
        AudioDeviceInfo media = null, call = null;
        StringBuilder outs = new StringBuilder();
        for (AudioDeviceInfo d : am.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            int ty = d.getType();
            if (outs.length() > 0) outs.append(", ");
            outs.append(typeName(ty)).append(' ').append(d.getProductName());
            if (ty == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || ty == 26 || ty == 27) media = d;
            if (ty == AudioDeviceInfo.TYPE_BLUETOOTH_SCO) call = d;
        }
        // the watch's call link only ever reached the phone's earpiece; its media link is the one it speaks on
        boolean viaCall = false;
        log("speaking the answer via " + (media != null ? "Bluetooth media audio" : viaCall ? "Bluetooth call audio"
            : "the phone's speaker") + "; outputs: " + outs);
        AudioDeviceInfo target = media != null ? media : viaCall ? call : null;
        // the call link takes a moment to open; wait for it (up to 2.5 s) so the first words are not lost
        waitThenPlay(c, am, target, viaCall, 0);
    }

    private static void waitThenPlay(Context c, AudioManager am, AudioDeviceInfo target, boolean viaCall, int tries) {
        if (viaCall && tries == 5 && !scoUp(am)) {
            // the call link did not come up the new way; ask for it the old way too
            try {
                am.startBluetoothSco();
                am.setBluetoothScoOn(true);
                log("call audio: asking again (classic Bluetooth SCO)");
            } catch (Throwable t) {
                log("call audio: " + t);
            }
        }
        if (viaCall && tries < 16 && !scoUp(am)) {
            main.postDelayed(() -> waitThenPlay(c, am, target, true, tries + 1), 250);
            return;
        }
        if (viaCall) {
            String cur = "";
            if (Build.VERSION.SDK_INT >= 31) {
                AudioDeviceInfo d = am.getCommunicationDevice();
                cur = "; call audio device: " + (d == null ? "none" : typeName(d.getType()) + " " + d.getProductName());
            }
            log("call audio " + (scoUp(am) ? "open" : "did not open") + " after " + tries * 250 + " ms" + cur
                + "; mode " + am.getMode());
        }
        if (silence != null) { try { silence.stop(); silence.release(); } catch (Throwable ignored) {} silence = null; }
        try {
            if (player != null) player.release();
            player = new MediaPlayer();
            player.setAudioAttributes(new AudioAttributes.Builder()
                .setUsage(viaCall ? AudioAttributes.USAGE_VOICE_COMMUNICATION : AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build());
            player.setDataSource(file(c).getAbsolutePath());
            if (target != null) player.setPreferredDevice(target);
            player.setOnCompletionListener(p -> main.postDelayed(Speech::finish, 300));
            player.setOnErrorListener((p, w, e) -> { log("playing the answer failed: " + w + "/" + e); finish(); return true; });
            player.prepare();
            player.start();
            AudioDeviceInfo now = player.getRoutedDevice();
            if (now != null) log("answer playing on " + typeName(now.getType()) + " " + now.getProductName());
        } catch (Throwable t) {
            log("playing the answer failed: " + t);
            finish();
        }
    }

    private static void finish() {
        if (player != null) { player.release(); player = null; }
        unroute();
        stopHold();
    }

    @SuppressWarnings("deprecation")
    private static boolean scoUp(AudioManager am) {
        if (Build.VERSION.SDK_INT >= 31) {
            AudioDeviceInfo d = am.getCommunicationDevice();
            if (d != null && d.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO) return true;
        }
        return am.isBluetoothScoOn();
    }

    // Sends call audio to the watch's hands-free link.
    @SuppressWarnings("deprecation")
    private static boolean route(AudioManager am, AudioDeviceInfo sco) {
        if (routed) return true;
        try {
            oldMode = am.getMode();
            am.setMode(AudioManager.MODE_IN_COMMUNICATION);
            if (Build.VERSION.SDK_INT >= 31) routed = am.setCommunicationDevice(sco);
            else {
                am.startBluetoothSco();
                am.setBluetoothScoOn(true);
                routed = true;
            }
            if (!routed) {
                am.setMode(oldMode);
                log("the phone refused to send call audio to the watch");
            }
            return routed;
        } catch (Throwable t) {
            log("watch speaker: " + t);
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
            am.setBluetoothScoOn(false);
            am.stopBluetoothSco();
            am.setMode(oldMode);
        } catch (Throwable ignored) {
        }
    }

    private static String typeName(int t) {
        switch (t) {
            case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP: return "bt-media";
            case AudioDeviceInfo.TYPE_BLUETOOTH_SCO: return "bt-call";
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return "speaker";
            case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE: return "earpiece";
            case AudioDeviceInfo.TYPE_TELEPHONY: return "telephony";
            case 26: return "ble-headset";
            case 27: return "ble-speaker";
            default: return "type" + t;
        }
    }
}
