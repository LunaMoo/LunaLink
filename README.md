# LunaLink

An open source companion app for the **Realme Watch S5** (Glyphix OS), meant to replace realme Link:
watch faces, health data, notifications, music and more, without the restrictions. C++ with a
[Dear ImGui](https://github.com/ocornut/imgui) interface, for Android, Linux and Windows. MIT licensed.

The watch speaks the VeryFit / IDO "protocol v3" with encryption turned off, so everything here is
built from captures of realme Link's own traffic and confirmed on a real watch before it ships.

## What works now (0.1, in progress)

- Find and connect to the watch (Android), reconnecting on its own when the link drops
- On every connection: battery and firmware, the phone's time and time zone, faces, health sync
- Health, kept on the phone per day: steps, distance and kcal (15-minute bars), heart rate through the day,
  sleep (stages, fell asleep / woke up), blood oxygen, stress, HRV, noise
- Health Connect (Android 14+): steps, distance, calories, sleep stages, heart rate, SpO₂ and HRV go where Fit and
  other health apps read them
- Music: what the phone plays shows on the watch; the watch's previous / next / play / pause / volume control the phone
  (needs notification access)
- Camera: the watch's camera shutter works with the phone's own camera app (the watch only sends it once the phone says
  its camera is ready, which realme Link never does)
- Voice assistant: the watch's voice button asks Gemini, OpenAI or Claude with your own API key; it hears with
  Gemini or OpenAI and answers in the language you spoke
- Watch faces: list the 10 slots, show one, delete one, install from a `.zip` face folder, `.iwf` or `.iwf.lz`
  (a face with the same name is replaced instead of filling another slot)
- Desktop: pack a face folder into the `.iwf.lz` the watch takes (Bluetooth on desktop comes later)
- English and Polish

## Plan

1. Fundament: protocol core in C++, Android Bluetooth, faces — **this version**
2. Daily use: time, notifications, calls, weather, music control, health sync
3. Fixes and AI: camera shutter, your own assistant (Claude, ChatGPT, Gemini), AGPS, alarms, contacts
4. Linux and Windows Bluetooth
5. Music files on the watch, custom Glyphix mini apps

## Building

```
cmake -S . -B build && cmake --build build && ctest --test-dir build   # Linux / Windows
cd android && gradle assembleRelease                                     # Android (NDK 27.2, CMake 3.22)
```

Android builds are signed with a fixed key when the CI secrets `ANDROID_KEYSTORE_B64`,
`ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS` and `ANDROID_KEY_PASSWORD` are set, so a new version
installs over the old one.

## Layout

| Path | What |
| --- | --- |
| `src/core` | protocol: v3 frames, D1 file transfer, FastLZ/LZ4, face archives, health records, music, voice (mSBC via Google's libsbc), assistant backends, the watch session |
| `src/app` | Dear ImGui screens and the platform layer (Android through JNI) |
| `android` | Gradle project, `Ble.java` (BluetoothGatt) and the activity |
| `tests` | protocol tests: frames captured from realme Link, codecs, a simulated watch |

## Third-party code

Fetched at build time: [Dear ImGui](https://github.com/ocornut/imgui) (MIT), [SDL2](https://github.com/libsdl-org/SDL) (zlib),
[nlohmann/json](https://github.com/nlohmann/json) (MIT), [miniz](https://github.com/richgel999/miniz) (MIT),
[stb_image](https://github.com/nothings/stb) (MIT / public domain), [Google libsbc](https://github.com/google/libsbc) (Apache-2.0).
