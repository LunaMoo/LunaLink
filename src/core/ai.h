// The watch's voice assistant: the watch records, the phone answers.
//
//   watch -> phone  07 70 02            assistant opened         phone: 07 70 00 00 00 00 00
//   watch -> phone  11 01 01            recording starts         phone: 11 01 01
//   watch -> phone  11 02 seq len u16   mSBC frames (57 bytes each, 16 kHz mono, 120 samples)
//   watch -> phone  07 71 02            the user stopped talking phone: 07 71
//   watch -> phone  11 03 n u16         recording ends (repeated) phone: 11 03 01, then 11 03 04 for repeats
//   phone -> watch  v3 0x0020           text: what was heard (type 1), then the answer (type 2)
//
// v3 0x0020 payload: 0 | error | type | packets | packet index (1..) | text len u16 | 4 × 0 | status | 9 × 0 | text
// status for type 1: 1 partial, 2 final, 3 done; 0 for answers. error 2 with empty text: no answer.
// The watch acknowledges each with 00 00 01.
//
// From realme Link logs of a Realme Watch S5 (2026-12-13) and libVeryFitMulti's voice_file_tran.
#pragma once
#include <string>
#include <vector>

#include "bytes.h"

struct msbc;

namespace ll::ai {

constexpr uint16_t kCmdText = 0x0020;

enum TextType : uint8_t { Question = 1, Answer = 2 };
enum TextStatus : uint8_t { None = 0, Partial = 1, Final = 2, Done = 3 };
constexpr uint8_t kErrorNoAnswer = 2;

// One payload per packet; long text is split on character boundaries.
std::vector<Bytes> TextPayloads(TextType type, TextStatus status, const std::string& text, uint8_t error = 0,
                                size_t maxText = 180);

class Voice {
public:
    enum class Event { None, Opened, Started, Ended };

    Voice();
    ~Voice();
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;

    // A raw (non-v3) message from the watch. Appends the replies to send; reports what happened.
    Event OnMessage(const Bytes& raw, std::vector<Bytes>& replies);
    bool Recording() const { return recording_; }
    const std::vector<int16_t>& Pcm() const { return pcm_; }  // 16 kHz mono
    int LostPackets() const { return lost_; }

private:
    void Decode(const uint8_t* p, size_t n);
    void Conceal(int frames);

    msbc* sbc_;
    bool recording_ = false;
    int nextSeq_ = -1, framesPerPacket_ = 1, lost_ = 0;
    std::vector<int16_t> pcm_;
};

// "06 70 00 <seconds> 00": sent after an answer, with roughly how long reading it aloud takes (realme Link's
// values match its answers' length at about 12 characters a second).
Bytes AnswerAudio(const std::string& answer);

// 16-bit mono WAV file bytes.
Bytes Wav(const std::vector<int16_t>& pcm, int rate = 16000);

}  // namespace ll::ai
