#include "music.h"

#include <algorithm>

namespace ll::music {

std::string Utf8Cut(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t end = n;
    while (end > 0 && (uint8_t(s[end]) & 0xC0) == 0x80) end--;  // s[end] starts the first character left out
    return s.substr(0, end);
}

static void Field(Bytes& b, const std::string& text, size_t size) {
    std::string t = Utf8Cut(text, size);
    PutU16LE(b, uint32_t(t.size()));
    b.insert(b.end(), t.begin(), t.end());
    b.insert(b.end(), size - t.size(), 0);
}

Bytes InfoPayload(const NowPlaying& n) {
    Bytes b = {uint8_t(n.state)};
    PutU16LE(b, uint32_t(std::clamp(n.positionS, 0, 0xFFFF)));
    PutU16LE(b, uint32_t(std::clamp(n.durationS, 0, 0xFFFF)));
    Field(b, n.title, 64);
    b.push_back(uint8_t(std::clamp(n.maxVolume, 0, 255)));
    b.push_back(uint8_t(std::clamp(n.volume, 0, 255)));
    Field(b, n.artist, 64);
    return b;
}

Bytes Switch(bool on) { return {0x06, 0x01, uint8_t(on ? 0 : 1), 0, 0, 0}; }
Bytes Control(bool on) { return {0x03, 0x2A, uint8_t(on ? 0xAA : 0x55), 0x55}; }
Bytes CameraReady(bool open) { return {0x06, 0x02, uint8_t(open ? 0 : 1), 0, 0, 0}; }

std::optional<Event> ParseEvent(const Bytes& r) {
    if (r.size() < 3 || r[0] != 0x07 || r[1] != 0x01) return std::nullopt;
    switch (r[2]) {
        case 0x01: return Event{Key::Play};
        case 0x02: return Event{Key::Pause};
        case 0x03: return Event{Key::Stop};
        case 0x04: return Event{Key::Previous};
        case 0x05: return Event{Key::Next};
        case 0x06: return Event{Key::Shutter};
        case 0x07: return Event{Key::Burst};
        case 0x08: return Event{Key::VolumeUp};
        case 0x09: return Event{Key::VolumeDown};
        case 0x0A: return Event{Key::OpenCamera};
        case 0x0B: return Event{Key::CloseCamera};
        case 0x0C: return Event{Key::AnswerCall};
        case 0x0D: return Event{Key::RejectCall};
        case 0x0F:
            if (r.size() < 4) return std::nullopt;
            return Event{Key::Volume, std::min<int>(r[3], 100)};
        default: return std::nullopt;
    }
}

}  // namespace ll::music
