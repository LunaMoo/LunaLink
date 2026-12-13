#include "frame.h"

#include <algorithm>
#include <cstdio>

namespace ll {

std::string Hex(const uint8_t* p, size_t n, size_t max) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n && i < max; i++) {
        snprintf(b, sizeof b, i ? " %02x" : "%02x", p[i]);
        s += b;
    }
    if (n > max) s += " ...";
    return s;
}

uint16_t Crc16CcittFalse(const uint8_t* p, size_t n) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= uint16_t(p[i]) << 8;
        for (int k = 0; k < 8; k++) crc = (crc & 0x8000) ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
    }
    return crc;
}

static const uint8_t kMagic[] = {0x33, 0xDA, 0xAD, 0xDA, 0xAD, 0x01};

Bytes EncodeV3(uint16_t cmd, uint16_t nseq, const Bytes& payload) {
    Bytes out(kMagic, kMagic + 6);
    size_t total = kV3Header + payload.size() + 2;
    PutU16LE(out, uint32_t(total - 3));
    PutU16LE(out, cmd);
    PutU16LE(out, nseq);
    Append(out, payload);
    PutU16LE(out, Crc16CcittFalse(out.data() + 1, out.size() - 1));
    return out;
}

std::vector<Bytes> SplitV3(const Bytes& frame, size_t packet) {
    std::vector<Bytes> out;
    if (packet < 8) packet = 8;
    size_t off = std::min(packet, frame.size());
    out.emplace_back(frame.begin(), frame.begin() + off);
    while (off < frame.size()) {
        size_t n = std::min(packet - 1, frame.size() - off);
        Bytes p = {kV3Prefix};
        p.insert(p.end(), frame.begin() + off, frame.begin() + off + n);
        out.push_back(std::move(p));
        off += n;
    }
    return out;
}

// whole magic present, or (partial = true) the bytes so far could still become it
static bool StartsV3(const uint8_t* p, size_t n, bool partial = false) {
    if (n < 6 && !partial) return false;
    for (size_t i = 0; i < 6 && i < n; i++)
        if (p[i] != kMagic[i]) return false;
    return n > 0;
}

static void Emit(const Bytes& f, const std::function<void(Incoming&&)>& out) {
    Incoming in;
    in.v3 = true;
    in.raw = f;
    in.frame.cmd = uint16_t(GetU16LE(&f[8]));
    in.frame.nseq = uint16_t(GetU16LE(&f[10]));
    in.frame.payload.assign(f.begin() + kV3Header, f.end() - 2);
    uint16_t want = uint16_t(GetU16LE(&f[f.size() - 2]));
    in.crcOk = Crc16CcittFalse(f.data() + 1, f.size() - 3) == want;
    out(std::move(in));
}

void FrameAssembler::Feed(const Bytes& chunk, const std::function<void(Incoming&&)>& out) {
    if (pending_.empty() && !StartsV3(chunk.data(), chunk.size(), true)) {
        Incoming in;
        in.raw = chunk;
        out(std::move(in));
        return;
    }
    if (pending_.size() >= 6 && !chunk.empty() && chunk[0] == kV3Prefix)  // continuation piece
        pending_.insert(pending_.end(), chunk.begin() + 1, chunk.end());
    else
        Append(pending_, chunk);
    while (!pending_.empty()) {
        if (!StartsV3(pending_.data(), pending_.size(), true)) {  // lost sync: hand the bytes over as they are
            Incoming in;
            in.raw = std::move(pending_);
            pending_.clear();
            out(std::move(in));
            return;
        }
        if (pending_.size() < 8) return;  // the length field is still on its way
        size_t need = GetU16LE(&pending_[6]) + 3;
        if (need < kV3Header + 2) {  // nonsense length
            pending_.clear();
            return;
        }
        if (pending_.size() < need) return;  // wait for the next piece
        Bytes f(pending_.begin(), pending_.begin() + need);
        pending_.erase(pending_.begin(), pending_.begin() + need);
        Emit(f, out);
    }
}

}  // namespace ll
