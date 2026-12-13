#include "ai.h"

#include <algorithm>
#include <cstring>

#include "music.h"
#include "msbc.h"

namespace ll::ai {

std::vector<Bytes> TextPayloads(TextType type, TextStatus status, const std::string& text, uint8_t error, size_t maxText) {
    std::vector<std::string> parts;
    std::string rest = text;
    do {
        std::string part = music::Utf8Cut(rest, maxText);
        if (part.empty() && !rest.empty()) part = rest.substr(0, 1);  // never loop on a broken byte
        parts.push_back(part);
        rest.erase(0, part.size());
    } while (!rest.empty());
    std::vector<Bytes> out;
    for (size_t i = 0; i < parts.size(); i++) {
        Bytes b = {0, error, uint8_t(type), uint8_t(parts.size()), uint8_t(i + 1)};
        PutU16LE(b, uint32_t(parts[i].size()));
        Append(b, Bytes(4, 0));
        b.push_back(uint8_t(status));
        Append(b, Bytes(9, 0));
        b.insert(b.end(), parts[i].begin(), parts[i].end());
        out.push_back(std::move(b));
    }
    return out;
}

Voice::Voice() : sbc_(msbc_new()) {}
Voice::~Voice() { msbc_free(sbc_); }

void Voice::Decode(const uint8_t* p, size_t n) {
    for (size_t o = 0; o + MSBC_FRAME_SIZE <= n; o += MSBC_FRAME_SIZE) {
        int16_t out[MSBC_SAMPLES];
        int k = msbc_decode(sbc_, p + o, out);
        if (k > 0) pcm_.insert(pcm_.end(), out, out + k);
        else Conceal(1);
    }
}

void Voice::Conceal(int frames) {
    for (int i = 0; i < frames; i++) {
        int16_t out[MSBC_SAMPLES];
        int k = msbc_decode(sbc_, nullptr, out);
        if (k > 0) pcm_.insert(pcm_.end(), out, out + k);
        else pcm_.insert(pcm_.end(), MSBC_SAMPLES, int16_t(0));  // keep the timing even without a frame to extend
    }
}

Voice::Event Voice::OnMessage(const Bytes& r, std::vector<Bytes>& replies) {
    if (r.size() < 2) return Event::None;
    if (r[0] == 0x07 && r[1] == 0x70) {
        replies.push_back({0x07, 0x70, 0, 0, 0, 0, 0});
        return Event::Opened;
    }
    if (r[0] == 0x07 && r[1] == 0x71) {
        replies.push_back({0x07, 0x71});
        return Event::None;
    }
    if (r[0] != 0x11) return Event::None;
    switch (r[1]) {
        case 0x01:
            replies.push_back({0x11, 0x01, 0x01});
            msbc_reset(sbc_);
            pcm_.clear();
            recording_ = true;
            nextSeq_ = -1;
            lost_ = 0;
            return Event::Started;
        case 0x02: {
            if (!recording_ || r.size() < 5) return Event::None;
            int seq = r[2];
            size_t len = std::min<size_t>(GetU16LE(&r[3]), r.size() - 5);
            if (nextSeq_ >= 0 && seq != nextSeq_) {
                int missing = (seq - nextSeq_ + 256) % 256;
                if (missing < 64) {  // a big jump is a restart, not a loss
                    lost_ += missing;
                    Conceal(missing * framesPerPacket_);
                }
            }
            nextSeq_ = (seq + 1) % 256;
            if (len >= MSBC_FRAME_SIZE) framesPerPacket_ = int(len / MSBC_FRAME_SIZE);
            Decode(&r[5], len);
            return Event::None;
        }
        case 0x03:
            replies.push_back({0x11, 0x03, uint8_t(recording_ ? 0x01 : 0x04)});
            if (!recording_) return Event::None;
            recording_ = false;
            return Event::Ended;
        default: return Event::None;
    }
}

Bytes AnswerAudio(const std::string& answer) {
    size_t chars = 0;
    for (unsigned char ch : answer)
        if ((ch & 0xC0) != 0x80) chars++;
    int s = int((chars + 6) / 12);
    return {0x06, 0x70, 0x00, uint8_t(std::clamp(s, 1, 255)), 0x00};
}

Bytes Wav(const std::vector<int16_t>& pcm, int rate) {
    Bytes b;
    auto tag = [&](const char* s) { b.insert(b.end(), s, s + 4); };
    uint32_t data = uint32_t(pcm.size() * 2);
    tag("RIFF");
    PutU32LE(b, 36 + data);
    tag("WAVE");
    tag("fmt ");
    PutU32LE(b, 16);
    PutU16LE(b, 1);  // PCM
    PutU16LE(b, 1);  // mono
    PutU32LE(b, uint32_t(rate));
    PutU32LE(b, uint32_t(rate * 2));
    PutU16LE(b, 2);
    PutU16LE(b, 16);
    tag("data");
    PutU32LE(b, data);
    for (int16_t s : pcm) PutU16LE(b, uint16_t(s));
    return b;
}

}  // namespace ll::ai
