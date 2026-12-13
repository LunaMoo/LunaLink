#include "d1.h"

#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace ll {
namespace d1 {

static Bytes Head(uint8_t op) { return Bytes{kTag, op}; }

Bytes FileInfo(uint32_t originalSize, Comp comp, const std::string& name) {
    Bytes b = Head(kFileInfo);
    b.push_back(0xFF);
    PutU32LE(b, originalSize);
    b.push_back(uint8_t(comp));
    Append(b, name);
    return b;
}

Bytes Start(uint32_t sendSize, Comp comp, const std::string& name) {
    Bytes b = Head(kStart);
    b.push_back(0xFF);
    PutU32LE(b, sendSize);
    b.push_back(uint8_t(comp));
    Append(b, name);
    return b;
}

Bytes Batch(uint8_t packets) {
    Bytes b = Head(kBatch);
    b.push_back(packets);
    return b;
}

Bytes Data(const uint8_t* p, size_t n) {
    Bytes b = Head(kData);
    b.push_back(0x00);
    b.insert(b.end(), p, p + n);
    return b;
}

Bytes End(uint32_t sum) {
    Bytes b = Head(kEnd);
    PutU32LE(b, sum);
    return b;
}

bool IsReply(const Bytes& raw, uint8_t op) { return raw.size() >= 2 && raw[0] == kTag && raw[1] == op; }
bool Ok(const Bytes& raw, uint8_t op) { return raw.size() >= 3 && IsReply(raw, op) && raw[2] == 0; }

uint32_t Sum32(const Bytes& data) {
    uint32_t s = 0;
    for (uint8_t b : data) s += b;
    return s;
}

}  // namespace d1

// ------------------------------------------------------------------ FastLZ level 2
namespace {
constexpr size_t kBlock = 4096;
constexpr int kMinMatch = 3, kMaxMatch = 263, kMaxLiterals = 32, kLenEscape = 6;

uint32_t Key3(const uint8_t* p) { return uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2]; }

void PackBlock(const uint8_t* src, size_t len, Bytes& out) {
    size_t start = out.size();
    std::unordered_map<uint32_t, size_t> recent;
    size_t anchor = 0, pos = 0;
    auto literals = [&](size_t from, size_t count) {
        while (count) {
            size_t run = std::min<size_t>(kMaxLiterals, count);
            out.push_back(uint8_t(run - 1));
            out.insert(out.end(), src + from, src + from + run);
            from += run;
            count -= run;
        }
    };
    while (pos + kMinMatch <= len) {
        uint32_t k = Key3(src + pos);
        auto it = recent.find(k);
        long cand = it == recent.end() ? -1 : long(it->second);
        recent[k] = pos;
        size_t match = 0;
        if (cand >= 0) {
            size_t limit = std::min<size_t>(len - pos, kMaxMatch);
            while (match < limit && src[cand + match] == src[pos + match]) match++;
        }
        if (match < size_t(kMinMatch)) {
            pos++;
            continue;
        }
        literals(anchor, pos - anchor);
        size_t offset = pos - size_t(cand) - 1;
        size_t length = match - kMinMatch;
        if (length < size_t(kLenEscape)) {
            out.push_back(uint8_t(((length + 1) << 5) | (offset >> 8)));
        } else {
            out.push_back(uint8_t((7 << 5) | (offset >> 8)));
            out.push_back(uint8_t(length - kLenEscape));
        }
        out.push_back(uint8_t(offset & 0xFF));
        for (size_t i = pos + 1; i < pos + match; i++)
            if (i + kMinMatch <= len) recent[Key3(src + i)] = i;
        pos += match;
        anchor = pos;
    }
    literals(anchor, len - anchor);
    if (out.size() > start) out[start] |= 0x20;  // level-2 marker on the first byte
}

void UnpackBlock(const uint8_t* src, size_t n, Bytes& out) {
    size_t ip = 0;
    if (!n) return;
    uint32_t control = src[ip++] & 0x1F;
    for (;;) {
        if (control >= uint32_t(kMaxLiterals)) {
            uint32_t match = (control >> 5) - 1;
            uint32_t distance = (control & 0x1F) << 8;
            if (match == uint32_t(kLenEscape)) {
                uint8_t e;
                do {
                    if (ip >= n) throw std::runtime_error("fastlz: truncated");
                    e = src[ip++];
                    match += e;
                } while (e == 0xFF);
            }
            if (ip >= n) throw std::runtime_error("fastlz: truncated");
            distance += src[ip++];
            if (distance + 1 > out.size()) throw std::runtime_error("fastlz: bad distance");
            size_t from = out.size() - distance - 1;
            for (uint32_t i = 0; i < match + kMinMatch; i++) out.push_back(out[from + i]);
        } else {
            size_t count = control + 1;
            if (ip + count > n) throw std::runtime_error("fastlz: truncated literals");
            out.insert(out.end(), src + ip, src + ip + count);
            ip += count;
        }
        if (ip >= n) break;
        control = src[ip++];
    }
}
}  // namespace

Bytes FastLzPack(const Bytes& data) {
    Bytes out;
    out.reserve(data.size() / 2 + 64);
    for (size_t off = 0; off < data.size(); off += kBlock) {
        size_t len = std::min(kBlock, data.size() - off);
        size_t lenAt = out.size();
        PutU32BE(out, 0);
        PackBlock(data.data() + off, len, out);
        uint32_t blen = uint32_t(out.size() - lenAt - 4);
        for (int i = 0; i < 4; i++) out[lenAt + i] = uint8_t(blen >> (24 - 8 * i));
    }
    return out;
}

Bytes FastLzUnpack(const Bytes& packed) {
    Bytes out;
    size_t off = 0;
    while (off + 4 <= packed.size()) {
        uint32_t l = GetU32BE(&packed[off]);
        off += 4;
        if (!l || off + l > packed.size()) throw std::runtime_error("fastlz: truncated block");
        UnpackBlock(&packed[off], l, out);
        off += l;
    }
    if (off != packed.size()) throw std::runtime_error("fastlz: trailing bytes");
    return out;
}

// ------------------------------------------------------------------ LZ4 block
Bytes Lz4Compress(const Bytes& d) {
    Bytes out;
    const size_t n = d.size(), lastLiterals = 5, matchLimit = 12;
    size_t anchor = 0, pos = 0;
    std::unordered_map<uint32_t, size_t> seen;
    auto ext = [&](size_t count) {
        size_t r = count - 15;
        while (r >= 255) {
            out.push_back(255);
            r -= 255;
        }
        out.push_back(uint8_t(r));
    };
    while (pos + 4 <= n && n >= matchLimit && pos <= n - matchLimit) {
        uint32_t k = GetU32LE(&d[pos]);
        auto it = seen.find(k);
        long cand = it == seen.end() ? -1 : long(it->second);
        seen[k] = pos;
        size_t match = 0;
        if (cand >= 0 && pos - size_t(cand) <= 0xFFFF) {
            size_t limit = std::min<size_t>(n - lastLiterals - pos, 0xFFFF);
            while (match < limit && d[cand + match] == d[pos + match]) match++;
        }
        if (match < 4) {
            pos++;
            continue;
        }
        size_t lit = pos - anchor;
        size_t litCode = std::min<size_t>(lit, 15), mCode = std::min<size_t>(match - 4, 15);
        out.push_back(uint8_t(litCode << 4 | mCode));
        if (litCode == 15) ext(lit);
        out.insert(out.end(), d.begin() + anchor, d.begin() + pos);
        size_t off = pos - size_t(cand);
        out.push_back(uint8_t(off));
        out.push_back(uint8_t(off >> 8));
        if (mCode == 15) ext(match - 4);
        pos += match;
        anchor = pos;
    }
    size_t lit = n - anchor;
    size_t litCode = std::min<size_t>(lit, 15);
    out.push_back(uint8_t(litCode << 4));
    if (litCode == 15) ext(lit);
    out.insert(out.end(), d.begin() + anchor, d.end());
    return out;
}

Bytes Lz4Decompress(const Bytes& s, size_t outSize) {
    Bytes out;
    out.reserve(outSize);
    size_t ip = 0;
    auto len = [&](size_t base) {
        size_t v = base;
        if (base == 15) {
            uint8_t e;
            do {
                if (ip >= s.size()) throw std::runtime_error("lz4: truncated");
                e = s[ip++];
                v += e;
            } while (e == 255);
        }
        return v;
    };
    while (ip < s.size()) {
        uint8_t tok = s[ip++];
        size_t lit = len(tok >> 4);
        if (ip + lit > s.size()) throw std::runtime_error("lz4: truncated literals");
        out.insert(out.end(), s.begin() + ip, s.begin() + ip + lit);
        ip += lit;
        if (ip >= s.size()) break;
        if (ip + 2 > s.size()) throw std::runtime_error("lz4: truncated offset");
        size_t off = s[ip] | size_t(s[ip + 1]) << 8;
        ip += 2;
        size_t m = len(tok & 15) + 4;
        if (!off || off > out.size()) throw std::runtime_error("lz4: bad offset");
        size_t from = out.size() - off;
        for (size_t i = 0; i < m; i++) out.push_back(out[from + i]);
    }
    if (out.size() != outSize) throw std::runtime_error("lz4: size mismatch");
    return out;
}

}  // namespace ll
