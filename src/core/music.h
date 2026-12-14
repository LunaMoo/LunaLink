// Music: what the phone plays, shown on the watch, and the watch's music buttons.
//
//   phone -> watch  06 01 00 00 00 00      music on (sent when playback starts), 06 01 01 ... off
//   phone -> watch  v3 0x000A, 139 bytes:  state | position s u16 | duration s u16 | title len u16 |
//                   title[64] | max volume | volume | artist len u16 | artist[64]
//                   (state 1 playing, 2 paused, 3 nothing); realme Link repeats it every 5 s while playing
//   watch -> phone  07 01 <key>: 01 play, 02 pause, 03 stop, 04 previous, 05 next,
//                   0F <percent>: volume 0..100
//                   (the key is IDO's event number - 550; camera and calls share the message:
//                   06 shutter, 07 burst, 08 / 09 volume up / down, 0A open camera, 0B close camera,
//                   0C answer call, 0D reject call)
//   phone -> watch  03 2A AA 55            music control on (the watch's player screen works; without it the
//                   watch asks to turn music control on in the app), 03 2A 55 55 off; the watch answers 03 2A 00.
//                   realme Link sends it on every connection and from its "music control" switch.
//   phone -> watch  06 02 00 00 00 00      the phone's camera is ready (the watch shows its shutter),
//                   06 02 01 ...           it closed
//
// From realme Link logs of a Realme Watch S5 (2026-12-13).
#pragma once
#include <optional>
#include <string>

#include "bytes.h"

namespace ll::music {

constexpr uint16_t kCmdInfo = 0x000A;

enum State : uint8_t { Playing = 1, Paused = 2, Stopped = 3 };

struct NowPlaying {
    State state = Stopped;
    int positionS = 0, durationS = 0;
    std::string title, artist;
    int maxVolume = 0, volume = 0;
};

Bytes InfoPayload(const NowPlaying& n);
Bytes Switch(bool on);        // 06 01 ...
Bytes Control(bool on);       // 03 2A AA/55 55
Bytes CameraReady(bool open);  // 06 02 ...

enum class Key {
    Play, Pause, Stop, Previous, Next, Volume,
    Shutter, Burst, VolumeUp, VolumeDown, OpenCamera, CloseCamera, AnswerCall, RejectCall,
};
struct Event {
    Key key;
    int volumePercent = 0;
};
std::optional<Event> ParseEvent(const Bytes& raw);  // any 07 01 control the app knows

// Cuts UTF-8 text to at most n bytes without splitting a character.
std::string Utf8Cut(const std::string& s, size_t n);

}  // namespace ll::music
