# Realme Watch S5 protocol notes

What LunaLink knows about the watch's protocol, from realme Link logs (clib traces) of a Realme Watch S5
on Glyphix OS 2.6.8. "Confirmed" means LunaLink's code builds or parses it and a test checks it
against a captured frame. Everything else is a reading of captures that still needs a test on the watch.

## Framing

- **v3 frame**: `33 DA AD DA AD 01 | len u16 LE (frame size - 3) | cmd u16 | nseq u16 | payload | CRC16/CCITT-FALSE LE`
  over everything after the first byte. Confirmed.
- **Long frames**: every packet after the first starts with an extra `0x33` that is not part of the frame.
  Seen directly in the 2026-12-13 log, where continuation packets of heart rate replies were traced on
  their own (`33 00 51 47 FF 00 ...`). Confirmed (both directions).
- **v2 commands**: `cmd key ...`, no framing; the reply is 20 bytes starting with the same two bytes.
- **D1**: file transfer (faces, mini apps, AGPS). Packets reach 973 bytes of data at a high MTU.

## Connection

| Command | Meaning | Status |
| --- | --- | --- |
| `02 01` | device info: id u16, firmware, mode, battery state (0 normal, 1 charging, 2 full, 3 low), battery % | confirmed |
| `02 05` | battery: type, voltage u16, state, % | seen |
| `03 01` | set time: year u16, month, day, hour, min, sec, weekday (Mon = 0), 4 × 0, UTC offset as int16 h*100+m | confirmed |

## Health (v3 `0x04`)

See `src/core/health.h`. Request `operate type day offset u16`; day 1 is the newest, then 0 while the stop
reply's last common byte is 1. Order: 01 SpO₂, 02 stress, 05 workouts, 06 swimming, 08 daily activity,
09 sleep, 0B noise, 0E plan, 11 HRV, 03 heart rate. Confirmed for activity, sleep, heart rate, SpO₂,
stress and HRV (values match what realme Link printed).

- Heart rate: start and steps in **seconds** since midnight; pairs `(step, bpm)`; `(FF, 00)` only moves the clock.
- SpO₂, stress, HRV, noise: the same pairs in **minutes**.
- Sleep: stages 1 awake, 2 light, 3 deep, 4 REM (IDO numbering; 3/4 not yet confirmed against the watch's own screen).

## Music (built: `src/core/music.h`)

- `06 01 00 00 00 00` music on / `06 01 01 00 00 00` off (realme Link events MUSIC_START 500 / MUSIC_STOP 501).
- v3 `0x0A`, 139-byte payload, now playing:
  `state | position s u16 | duration s u16 | title len u16 | title[64] | max volume | volume | artist len u16 | artist[64]`.
  State 1 playing, 2 paused, 3 nothing. realme Link sends it on every change and every 5 s while playing.
  Confirmed against a captured frame.
- Watch buttons → phone: `07 01 01` play, `02` pause, `03` stop, `04` previous, `05` next, `07 01 0F <0..100>` volume.
  Previous / next / volume seen in the 2026-12-13 log; play / pause follow the same numbering (realme events 551-555).
- The same `07 01` message carries IDO's other controls (key = event number - 550): `06` shutter, `07` burst,
  `08` / `09` volume up / down, `0A` open the phone camera, `0B` close it, `0C` answer call, `0D` reject call.
  The phone tells the watch its camera is ready with `06 02 00 00 00 00` (`06 02 01` closed).
- **Camera on the S5 (confirmed 2026-12-13):** the shutter does not use this protocol at all. The watch is also paired
  as a classic Bluetooth input device ("realme Watch S5 BT", profile "input device") and presses
  `KEYCODE_VOLUME_UP`, which any camera app in front takes as its shutter. realme Link never sends `06 02` in the
  captured logs, which is why the camera never worked with it: the watch only presses volume-up after `06 02 00`,
  and stops after `06 02 01` (tested: closing LunaLink's camera screen stopped the shutter in the phone's own camera
  app too). LunaLink sends `06 02 00` on every connection and never closes it, and has no camera screen of its own.
- v3 `0x4001`: list of music files stored on the watch (`10 00 00 00` count, `10 02 01 00` items).

## Voice assistant (built: `src/core/ai.h`, `src/core/assistant.h`)

| Direction | Bytes | Meaning |
| --- | --- | --- |
| watch → phone | `07 70 02` | assistant opened; phone answers `07 70 00 00 00 00 00` |
| watch → phone | `11 01 01` | recording starts; phone answers `11 01 01` |
| watch → phone | `11 02 seq len u16 data` | mSBC frames, 57 bytes each (16 kHz mono, bitpool 26); not in realme Link's traces, layout from libVeryFitMulti `voice_file_tran_receive_data` |
| watch → phone | `07 71 02` | the user stopped; phone answers `07 71` |
| watch → phone | `11 03 n u16` | recording ends, repeated; phone answers `11 03 01`, later ones `11 03 04` |
| phone → watch | v3 `0x20` | `0 | error | type | packets | index | len u16 | 4×0 | status | 9×0 | UTF-8 text`; type 1 what was heard (status 1 partial, 2 final, 3 done), type 2 the answer; the watch acks `00 00 01` |
| phone → watch | `06 70 00 nn 00` | right after the answer: about how many seconds reading it aloud takes |

realme Link's order (2026-12-13 trace): while the watch records, the phone streams what it has heard so far
about twice a second (type 1, status 1). When the speaker stops, the phone sends that text with status 2 and
then 3; only then does the watch send `07 71 02` and `11 03`. The answer (type 2) follows within a second, then
`06 70`. Meanwhile the watch brings up its Bluetooth media audio link (A2DP) by itself, pausing what plays, and
the answer is read aloud over it; the link drops when the assistant closes. Without the live text the watch
shows only "Słucham..." and closes on its own.

## Weather (built: `src/core/weather.h`, layout there)

v3 `0x3A`, 208 bytes + the city name: time of the reading, IDO condition, temperatures + 100, humidity, UV,
wind, sunrise/sunset, seven days of (condition, max, min), city name twice. LunaLink rebuilds realme Link's
captured frame byte for byte (test `TestWeather`) and fills it from Open-Meteo.

## Measuring settings (built: `src/core/monitor.h`, frames there)

realme Link sends `03 63` heart rate monitoring and alerts, `03 44` all-day SpO2 and its alert, `03 45` stress,
`03 E5` noise on every connection and when a switch changes (log of 2026-12-14). It never sends a measuring
interval to the S5. Reminders seen in the same log, not built yet: `03 60` drink water, `03 47` sedentary,
`03 42` menstrual cycle.

## Find, world clock, workouts (built: `src/core/extras.h`, layouts there)

From the 2026-12-14 log: `06 04 00 00 00 00` finds the watch; the watch sends `07 02 00 0F` when it looks for
the phone and `07 02 01 0F` when that stops; `03 49` / `02 EA` write and read the nine workout auto-detection
switches; v3 `0x3B` is the world clock (UTC offset in minutes, sunrise/sunset, coordinates); v3 `0x41` reads
and writes the watch's workout list (IDO sport types, the first N shown).

Also in that log, not built: v3 `0x36` a schedule reminder (date, time, title), v3 `0x3C` the list of apps
whose notifications the watch shows, with each app's 60x60 icon sent by D1 as `1.msg` (02 E9 asks about one).
No notification itself was captured.

## Other commands seen 2026-12-13 (not built yet)

| Command | What it carries |
| --- | --- |
| v3 `0x0FFF` | quick replies: list of (index, length, UTF-8 text) |
| v3 `0x39` | contacts: (number, name) entries in packs |
| v3 `0x62` | mini apps: `02 03` list, `02 02` delete by package name |
| `06 04 00 00 00 00` | find watch (it rings) |
| `03 26 AA/55` | find phone on/off; `03 2D AA/55` weather on/off; `03 2A AA 55` / `55 55` music control on / off (built: sent on every connection) |
| `07 40` | watch → phone "data changed"; the phone answers by reading again |

## Watch apps link (Glyphix; built: `src/core/glyphix.h`, `src/app/watchapps.cpp`)

From an HCI snoop log (2026-12-14). Besides BLE, the phone opens Bluetooth Classic RFCOMM channels to the watch
(same address): SPP channel 10 carries the same IDO protocol (framed A5 5A + length), and service
`23121567-6c79-7068-6978-00805f9b34fb` (channel 11) the watch system's own link for its mini apps. Frame layout
in `glyphix.h`. What the phone answers:

- on link up: calls `_link_up2` {"version":2006008,"max_pkg":20000,"net_status":1}, `_dev_info`, `time_sync_svc`
- `exec_recv_message` (app-to-app message, UBJSON): answer EC CD. WhatsApp: the phone sends each message to
  `com.github.whatsappreply` as {"code":200,"msg":"{id,user,content}"} (id = the Android notification key); the
  app answers with tag `gx.notification.reply`, {"app","replier","id","msg"}, repeated until acknowledged.
- `exec_rpc_native`: modules `queryNetwork` ({"netStatus":true}) and `location` (longitude, latitude).
- `mas_http_fetch` (url, method, payload, taskId, headers): the phone does the request and sends the result as a
  message from `gx.fetch` to the task id, tag `fetch.topic`: header length u16 BE, JSON header, body. The reply app
  sends voice as MP3 to Google Speech; LunaLink transcribes it itself and answers in Google's format.
- Not built: `start_js_plugin` / `exec_plugin_route_v2` (map tiles through a JS server on the phone) and `ffi`
  (the phone writing files on the watch).

## Map app (com.xfaith.map)

The map app's phone half (`server.jsc`, started with `start_js_plugin`, answered `{"code":200}`) runs on
the phone. The watch asks it for tiles with `exec_plugin_route_v2` (type 04), route `missTile`; params and
args are UBJSON nested as byte arrays: `{tiles:[{z,x,y}], tileType (0 map, 1 satellite), provider
"google_map", language, key}`. The phone answers the task at once with a message from `aa` to
`local.control`, tag `topic`, app = taskId, msg `{"code":200,"msg":"","data":"{\"code\":200,\"data\":false}"}`,
then for each tile:

| ffi call | arguments | result |
|---|---|---|
| access | path | 0 present, -1 missing |
| prefix_open | dir, path.cache, 0x242 | handle |
| write_by_offset | handle, offset, up to 19942 bytes | bytes written |
| suffix_close | handle, path.cache, path | 0 |

and then an empty message from `com.xfaith.map.@server` to `com.xfaith.map` makes the app redraw. Paths:
`/data/files/com.xfaith.map/tiles/google_map/z/x/y/normal.png` or `satellite.png`.

ffi arguments: `04` int32 LE, `81` u16 LE length + bytes (strings with their 0; the function name without),
`C1` u16 size (a buffer to fill). Answer: `04` int32 result, then filled buffers.

Tiles are "PGF" pictures (not the wavelet format): `"PGF" 0`, 16 × 0, `01 00 00 00`, `1C 00 00 00`, then at 28:
width u16, height u16, `00 01`, `06`, compressed 0/1, colours u16, colours × 4 u16, `01 00`, and when
compressed a u32 size; then 8-bit palette indices followed by the RGBA palette, as one LZ4 block when
compressed.

LunaLink fills the tiles from OpenStreetMap (map) and Esri World Imagery (satellite), or from Google's Map
Tiles API with the user's own key.

## Installing mini apps

realme Link sends a store app over the IDO channel with the D1 file transfer, named `<package>.app`, without
the D1 08 step: `D1 01 FF size u32 00 name`, `D1 05 1E`, data, then `D1 03 sum u32` + the MD5 as hex text,
0-padded to 128 bytes. The package starts `D9 C8 B2 A1`, followed by a file table whose paths are
`/<package>/manifest.json`, `/<package>/bundle.pkg`, `/<package>/icon.bin` and so on. Removing one:
0x62 `02 02 len+1 01 00 00 00 package 0`.

## Mini app packages (.app)

Reversed from the realme store's 2048 and TickTick packages; LunaLink's `miniapp` code repacks both byte for
byte.

- **.app**: `D9 C8 B2 A1`, header size `20 00`, `0C 00`, file count u16, CRC-16/MODBUS of everything after the
  32-byte header u16, size after the header u32, name table size u32, 12 × 0. Then the name table
  (`/<package>/<file>` 0 …), then 16 bytes per file: name offset, size, CRC-16/MODBUS, data offset (u32 each; data
  offsets count from 16 bytes into this table), then the data. Files: `manifest.json` (text, as below),
  `icon.bin` (a RAW picture, 108 × 108, the face picture format), `bundle.pkg`.
- **bundle.pkg**: `"CR" 0 0`, file count u32, 24 × 0, then 16 bytes per file sorted by FNV-1a of the name: hash,
  offset, size, name length; then the names, then the data.
- **i18n/<locale>** (`default`, `zh-CN`, `en-US` …): count u16, then per entry sorted by key: key length u16,
  key, text length u16, text.
- **images** (`.png` names): the PGF pictures described under "Map app", with the row stride at offset 32.
- **.js**: QuickJS 2021-03-27 module bytecode built without BigNum and Atomics (version byte 1, first atom
  0xCF), after an 8-byte header `F2 DA 50 01` plus a 4-byte hash of unknown origin.
- **.uo**: compiled templates (`42 B7 01 00` …): styles, then an element tree with tag names, attributes and
  `{{ }}` expressions kept as JavaScript text (`$t("game_over")`, `this.onSwipe`). Not decoded yet.
- **manifest.json inside the bundle** (binary): `AE B5 68 01`, u32 0, productID u16, vendorID u16,
  versionCode u32, then u16-length strings package, name, versionName, icon, then u16-length sections (app
  names per locale, router entry and pages, permissions). Partly decoded.

Outer manifest.json:

```json
{
  "metadata": { "manifestVersion": 1, "productID": 0, "vendorID": 0 },
  "package": "com.example.app",
  "type": "app",
  "versionCode": 1,
  "versionName": "1.0.0"
}
```

## Writing our own watch apps

The official toolchain is public: `npm i -g glyphix-cli` (gx 0.11, MIT; Linux / Windows / macOS builds). It
creates projects (`gx new`), compiles `.ux` pages (quick-app style `<template>` / `<style>` / `<script>`) and
`manifest.json` into the bundle described above (`gx build -d generic-watch-466x466`), and has an emulator
(`gx emulate`). It needs `pngquant` for images. `gx` writes `bundle.pkg` with file data aligned to 32 bytes;
the store's packages are not aligned; both read the same.

`gx` stops at the bundle; the outer `.app` with `icon.bin` (108 × 108 RAW picture, big-endian RGB565 then
4-bit alpha) is made by `tools/make-app.py`. LunaLink installs the result (Watch > Apps on the watch).
Example: `watch-apps/hello`.

## Measuring switches (corrected 2026-12-15)

AA is on and 55 off in all of them, as in the watch's other switches; LunaLink read them the other way round
before. realme Link's frames when switching each on (log 2026-12-15):

| what | frame |
|---|---|
| heart rate all day, high and low alerts at 140 / 50 | `03 63 AA 01 AA AA 8C 32 00 00 17 3B` |
| SpO2 all day, low alert at 85 % | `03 44 AA 00 00 17 3B AA 55 01` |
| stress (SET_PRESSURE) | `03 45 AA 09 00 12 00 AA FE 0F 00 50 00 01 50` |
| noise (SET_V3_NOISE; answered `03 E5 01`) | `03 E5 AA 07 00 13 00 AA 54 00 FE 0F` |
| walk reminder | `03 60 01 08 00 15 00 FF 0F 00 01 0C 00 0E 00` (08:00-21:00, quiet 12:00-14:00) |
| cycle reminders: period 1 day before, ovulation 2 days before, 19:59 | `03 42 01 02 13 3B 03 03 01 AA AA` |
| water reminder (sent by realme Link on connection) | `03 47 01 64 00 08 00 15 00 FF 00 01 01 0C 00 0E 00` |
| quick replies to calls on | `05 07 AA` |

`02 B6` (GET_ALL_HEALTH_SWITCH_STATE) answered the same bytes in every log, before and after changes, so it does
not tell the switches' state. Workout auto-detection (`02 EA` / `03 49`) is AA on as well.

### Alerts and reminders (realme Link, log of 2026-12-15, each setting changed in turn)

AA is on, 55 off. Days are a mask with bit 1 = Monday ... bit 7 = Sunday (FE = every day).

| Frame | Layout |
|---|---|
| `03 63` heart rate | monitoring, 01, high alert, low alert, high bpm, low bpm, 00 00 17 3B |
| `03 44` SpO2 | on, 00 00 17 3B, low alert, low %, 01 |
| `03 45` stress | on, from h m, to h m, alert, days, every (min), 00 50 00 01 50 |
| `03 E5` noise | on, from h m, to h m, alert, dB, 00, days, every (min) |
| `03 60` drink water (SET_DRINK_WATER_REMINDER) | on 01/00, from h m, to h m, days with bit 0 = on, every (min), 00, quiet 01/00, quiet from h m, quiet to h m |
| `03 47` move (SET_WALK_REMINDER) | on 01/00, 64 00, from h m, to h m, FF 00 01, quiet 01/00, 0C 00 0E 00 |
| `03 42` cycle (SET_MENSTRUATION_REMIND) | period days, ovulation days, h, m, 03 03, period days, AA AA on / 55 55 off |
| `03 41` cycle (SET_MENSTRUATION) | AA on / 55 off, period days, cycle days, first day of the last period (year u16, month, day), 0E 05 05 01 55 |
| `03 10` profile (SET_USER_INFO) | height cm, weight kg x100 u16, 0 man / 1 woman, birthday (year u16, month, day), unix time u32, 01 |
| `03 24` heart rate zones (sent after the profile) | max = 220 - age; 60 70 90 % of it, max, 50 60 70 80 90 % (rounded down), 14 01 01 00 00 17 3B |
| `03 03` step goal (SET_SPORT_GOAL) | 00, steps u32, 6 x 00, stand-up goal, 01 |
| `03 43` other goals (SET_CALORIE_DISTANCE_GOAL) | kcal u32, 5000 u32, training seconds u32, FA 00 0E 06, stand-up goal, 00 |
| `03 11` units (SET_UINT) | length, weight, temperature (1 metric / 2 imperial), 4B 08 01 00 00 01 01 00 00, length again |

Examples: `03 E5 AA 06 00 14 00 AA 50 00 DA 1E` = noise alert above 80 dB, 06:00-20:00, every 30 min,
Mon Wed Thu Sat Sun; `03 60 01 0A 00 17 00 DF 3C 00 01 08 00 0D 00` = drink water 10:00-23:00 every hour,
every day but Friday, quiet 08:00-13:00. A made-up profile, 170 cm, 70.5 kg, woman, born 1990-05-20:
`03 10 AA 8A 1B 01 C6 07 05 14 <time> 01`.
