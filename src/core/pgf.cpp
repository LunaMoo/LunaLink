#include "pgf.h"

#include <algorithm>
#include <unordered_map>

#include "d1.h"
#include "stb_image.h"

namespace ll::pgf {

namespace {
void U16(Bytes& b, unsigned v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
void U32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
uint32_t Key(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
}  // namespace

Bytes Encode(const uint8_t* rgba, int w, int h) {
    size_t n = size_t(w) * size_t(h);
    int stride = (w + 15) & ~15;
    // palette: exact colours when they fit, else the 256 most used of a 5-bit-per-channel histogram
    std::unordered_map<uint32_t, uint32_t> count;
    for (size_t i = 0; i < n; ++i) ++count[Key(rgba + 4 * i)];
    std::vector<uint32_t> pal;
    bool exact = count.size() <= 256;
    if (exact) {
        for (auto& [k, c] : count) pal.push_back(k);
    } else {
        std::unordered_map<uint32_t, std::pair<uint32_t, uint64_t[4]>> bins;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t* p = rgba + 4 * i;
            uint32_t k = uint32_t(p[0] >> 3) << 15 | uint32_t(p[1] >> 3) << 10 | uint32_t(p[2] >> 3) << 5 | (p[3] >> 3);
            auto& bin = bins[k];
            ++bin.first;
            for (int c = 0; c < 4; ++c) bin.second[c] += p[c];
        }
        std::vector<std::pair<uint32_t, uint32_t>> order;
        for (auto& [k, b] : bins) {
            uint32_t col = 0;
            for (int c = 0; c < 4; ++c) col = col << 8 | uint32_t(b.second[c] / b.first);
            order.push_back({b.first, col});
        }
        std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < order.size() && i < 256; ++i) pal.push_back(order[i].second);
    }
    std::unordered_map<uint32_t, uint8_t> index;
    for (size_t i = 0; i < pal.size(); ++i) index[pal[i]] = uint8_t(i);
    size_t rows = size_t(stride) * size_t(h);
    Bytes data(rows + pal.size() * 4, 0);
    for (size_t i = 0; i < n; ++i) {
        uint32_t k = Key(rgba + 4 * i);
        auto it = index.find(k);
        if (it == index.end()) {  // nearest palette colour
            int best = 0;
            long bestD = -1;
            for (size_t j = 0; j < pal.size(); ++j) {
                long d = 0;
                for (int c = 0; c < 4; ++c) {
                    long e = long((k >> (24 - 8 * c)) & 0xFF) - long((pal[j] >> (24 - 8 * c)) & 0xFF);
                    d += e * e;
                }
                if (bestD < 0 || d < bestD) bestD = d, best = int(j);
            }
            it = index.emplace(k, uint8_t(best)).first;
        }
        data[(i / size_t(w)) * size_t(stride) + i % size_t(w)] = it->second;
    }
    for (size_t j = 0; j < pal.size(); ++j)
        for (int c = 0; c < 4; ++c) data[rows + 4 * j + c] = uint8_t(pal[j] >> (24 - 8 * c));
    Bytes lz = Lz4Compress(data);
    bool packed = lz.size() < data.size();
    Bytes b = {'P', 'G', 'F', 0};
    b.insert(b.end(), 16, 0);
    U32(b, 1);
    U32(b, 0x1C);
    U16(b, unsigned(w));
    U16(b, unsigned(h));
    U16(b, unsigned(stride));
    b.push_back(0x06);
    b.push_back(packed ? 0x01 : 0x00);
    U16(b, unsigned(pal.size()));
    U32(b, uint32_t(data.size()));
    if (packed) {
        U32(b, uint32_t(lz.size()));
        Append(b, lz);
    } else {
        Append(b, data);
    }
    return b;
}

Bytes FromImage(const Bytes& img) {
    int w = 0, h = 0, n = 0;
    stbi_uc* px = img.empty() ? nullptr : stbi_load_from_memory(img.data(), int(img.size()), &w, &h, &n, 4);
    if (!px) return {};
    Bytes out = Encode(px, w, h);
    stbi_image_free(px);
    return out;
}

bool Decode(const Bytes& d, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (d.size() < 42 || d[0] != 'P' || d[1] != 'G' || d[2] != 'F' || d[34] != 0x06) return false;
    w = d[28] | d[29] << 8;
    h = d[30] | d[31] << 8;
    size_t stride = d[32] | d[33] << 8;
    if (stride < size_t(w)) stride = size_t(w);
    size_t colours = d[36] | d[37] << 8;
    size_t n = stride * size_t(h);
    Bytes data;
    if (d[35]) {
        if (d.size() < 46) return false;
        try {
            data = Lz4Decompress(Bytes(d.begin() + 46, d.end()), n + colours * 4);
        } catch (...) {
            return false;
        }
    } else {
        data.assign(d.begin() + 42, d.end());
    }
    if (data.size() < n + colours * 4) return false;
    rgba.resize(size_t(w) * size_t(h) * 4);
    for (size_t y = 0; y < size_t(h); ++y)
        for (size_t x = 0; x < size_t(w); ++x) {
            uint8_t v = data[y * stride + x];
            size_t c = v < colours ? v : 0;
            for (int k = 0; k < 4; ++k) rgba[4 * (y * size_t(w) + x) + k] = data[n + 4 * c + k];
        }
    return true;
}

}  // namespace ll::pgf
