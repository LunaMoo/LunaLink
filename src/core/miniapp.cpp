#include "miniapp.h"

#include <algorithm>
#include <stdexcept>

namespace ll::miniapp {

namespace {
void U16(Bytes& b, uint32_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
void U32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
uint32_t Get16(const Bytes& b, size_t o) {
    if (o + 2 > b.size()) throw std::runtime_error("mini app: truncated");
    return b[o] | uint32_t(b[o + 1]) << 8;
}
uint32_t Get32(const Bytes& b, size_t o) {
    if (o + 4 > b.size()) throw std::runtime_error("mini app: truncated");
    return b[o] | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}
Bytes Slice(const Bytes& b, size_t o, size_t n) {
    if (o > b.size() || n > b.size() - o) throw std::runtime_error("mini app: entry outside the file");
    return Bytes(b.begin() + o, b.begin() + o + n);
}
}  // namespace

uint16_t Crc16(const Bytes& b) {
    uint16_t crc = 0xFFFF;
    for (uint8_t x : b) {
        crc ^= x;
        for (int i = 0; i < 8; ++i) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    return crc;
}

uint32_t Fnv1a(const std::string& s) {
    uint32_t h = 0x811C9DC5;
    for (unsigned char c : s) h = (h ^ c) * 0x01000193;
    return h;
}

Bytes Pack(const std::string& package, const std::vector<File>& files) {
    Bytes names, table, blob;
    uint32_t n = uint32_t(files.size());
    for (auto& f : files) {
        uint32_t nameOff = uint32_t(names.size());
        std::string full = "/" + package + "/" + f.name;
        names.insert(names.end(), full.begin(), full.end());
        names.push_back(0);
        U32(table, nameOff);
        U32(table, uint32_t(f.data.size()));
        U32(table, Crc16(f.data));
        U32(table, 16 * (n - 1) + uint32_t(blob.size()));
        Append(blob, f.data);
    }
    Bytes body = names;
    Append(body, table);
    Append(body, blob);
    Bytes b;
    U32(b, 0xA1B2C8D9);
    U16(b, 0x20);
    U16(b, 0x0C);
    U16(b, n);
    U16(b, Crc16(body));
    U32(b, uint32_t(body.size()));
    U32(b, uint32_t(names.size()));
    b.resize(32, 0);
    Append(b, body);
    return b;
}

std::vector<File> Unpack(const Bytes& app, std::string& package) {
    if (app.size() < 32 || Get32(app, 0) != 0xA1B2C8D9) throw std::runtime_error("not a mini app package");
    uint32_t n = Get16(app, 8), namesSize = Get32(app, 16);
    size_t table = 32 + size_t(namesSize);
    std::vector<File> out;
    package.clear();
    for (uint32_t i = 0; i < n; ++i) {
        size_t e = table + 16 * size_t(i);
        uint32_t nameOff = Get32(app, e), size = Get32(app, e + 4), off = Get32(app, e + 12);
        size_t p = 32 + size_t(nameOff);
        std::string full;
        while (p < table && app[p]) full += char(app[p++]);
        // "/<package>/<file>"
        size_t slash = full.find('/', 1);
        if (full.empty() || full[0] != '/' || slash == std::string::npos) throw std::runtime_error("mini app: bad file name");
        if (package.empty()) package = full.substr(1, slash - 1);
        out.push_back({full.substr(slash + 1), Slice(app, table + 16 + size_t(off), size)});
    }
    return out;
}

Bytes PackBundle(const std::vector<File>& files) {
    std::vector<const File*> order;
    for (auto& f : files) order.push_back(&f);
    std::stable_sort(order.begin(), order.end(), [](const File* a, const File* b) { return Fnv1a(a->name) < Fnv1a(b->name); });
    size_t namesSize = 0;
    for (auto* f : order) namesSize += f->name.size();
    uint32_t off = uint32_t(32 + 16 * order.size() + namesSize);
    Bytes b = {'C', 'R', 0, 0};
    U32(b, uint32_t(order.size()));
    b.resize(32, 0);
    for (auto* f : order) {
        U32(b, Fnv1a(f->name));
        U32(b, off);
        U32(b, uint32_t(f->data.size()));
        U32(b, uint32_t(f->name.size()));
        off += uint32_t(f->data.size());
    }
    for (auto* f : order) b.insert(b.end(), f->name.begin(), f->name.end());
    for (auto* f : order) Append(b, f->data);
    return b;
}

std::vector<File> UnpackBundle(const Bytes& d) {
    if (d.size() < 32 || d[0] != 'C' || d[1] != 'R') throw std::runtime_error("not a mini app bundle");
    uint32_t n = Get32(d, 4);
    size_t names = 32 + 16 * size_t(n);
    std::vector<File> out;
    for (uint32_t i = 0; i < n; ++i) {
        size_t e = 32 + 16 * size_t(i);
        uint32_t off = Get32(d, e + 4), size = Get32(d, e + 8), len = Get32(d, e + 12);
        Bytes name = Slice(d, names, len);
        names += len;
        out.push_back({std::string(name.begin(), name.end()), Slice(d, off, size)});
    }
    return out;
}

Bytes WriteI18n(const Texts& texts) {
    Texts sorted = texts;
    std::stable_sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.first < b.first; });
    Bytes b;
    U16(b, uint32_t(sorted.size()));
    for (auto& [k, v] : sorted) {
        U16(b, uint32_t(k.size()));
        b.insert(b.end(), k.begin(), k.end());
        U16(b, uint32_t(v.size()));
        b.insert(b.end(), v.begin(), v.end());
    }
    return b;
}

Texts ReadI18n(const Bytes& d) {
    Texts out;
    uint32_t n = Get16(d, 0);
    size_t o = 2;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t kl = Get16(d, o);
        Bytes k = Slice(d, o + 2, kl);
        o += 2 + kl;
        uint32_t vl = Get16(d, o);
        Bytes v = Slice(d, o + 2, vl);
        o += 2 + vl;
        out.push_back({std::string(k.begin(), k.end()), std::string(v.begin(), v.end())});
    }
    return out;
}

}  // namespace ll::miniapp
