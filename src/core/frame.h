// VeryFit / IDO "protocol v3" framing as used by the Realme Watch S5 (Glyphix OS), AES off.
//
//   v3 frame : 33 | DA AD DA AD | 01 | len u16 LE (= frame size - 3) | cmd u16 LE | nseq u16 LE | payload | crc16 LE
//              crc = CRC16/CCITT-FALSE over everything after the 0x33 byte up to the crc
//   D1 frame : D1 <op> ...      file transfer, not wrapped (see d1.h)
//
// A v3 frame longer than one packet is cut into pieces; every piece after the first starts with
// an extra 0x33 that is not part of the frame (realme Link's native code drops it, and adds it when
// it sends). FrameAssembler joins incoming pieces, SplitV3 cuts outgoing frames.
#pragma once
#include <cstdint>
#include <functional>

#include "bytes.h"

namespace ll {

uint16_t Crc16CcittFalse(const uint8_t* p, size_t n);

constexpr uint8_t kV3Prefix = 0x33;
constexpr size_t kV3Header = 12;  // prefix, magic(4), version, len(2), cmd(2), nseq(2)

struct V3Frame {
    uint16_t cmd = 0;
    uint16_t nseq = 0;
    Bytes payload;
};

Bytes EncodeV3(uint16_t cmd, uint16_t nseq, const Bytes& payload);
// Packets of at most `packet` bytes (MTU - 3) for one encoded frame.
std::vector<Bytes> SplitV3(const Bytes& frame, size_t packet);

// One complete message from the watch: either a v3 frame or a raw (D1 ...) notification.
struct Incoming {
    bool v3 = false;
    bool crcOk = true;
    V3Frame frame;  // when v3
    Bytes raw;      // whole bytes as received (v3: the full frame)
};

class FrameAssembler {
public:
    // Feeds one notification; calls out for every complete message.
    void Feed(const Bytes& chunk, const std::function<void(Incoming&&)>& out);
    void Reset() { pending_.clear(); }

private:
    Bytes pending_;  // a v3 frame still missing bytes
};

}  // namespace ll
