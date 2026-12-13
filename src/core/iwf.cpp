#include "iwf.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "d1.h"
#include "miniz.h"
#include "stb_image.h"

namespace ll {

bool IsIwfArchive(const Bytes& b) { return b.size() >= 8 && std::memcmp(b.data(), "iwf\0", 4) == 0; }

Bytes BuildIwfArchive(const std::vector<IwfMember>& members) {
    Bytes out = {'i', 'w', 'f', 0};
    PutU16LE(out, 1);
    PutU16LE(out, uint32_t(members.size()));
    uint32_t offset = uint32_t(8 + members.size() * 40);
    for (auto& m : members) {
        if (m.name.size() >= 32) throw std::runtime_error("member name too long: " + m.name);
        size_t at = out.size();
        out.resize(at + 32, 0);
        std::memcpy(&out[at], m.name.data(), m.name.size());
        PutU32LE(out, offset);
        PutU32LE(out, uint32_t(m.data.size()));
        offset += uint32_t(m.data.size());
    }
    for (auto& m : members) Append(out, m.data);
    return out;
}

std::vector<IwfMember> ReadIwfArchive(const Bytes& a) {
    if (!IsIwfArchive(a)) throw std::runtime_error("not an iwf archive");
    uint32_t count = GetU16LE(&a[6]);
    if (8 + size_t(count) * 40 > a.size()) throw std::runtime_error("iwf: directory past the end");
    std::vector<IwfMember> v;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* e = &a[8 + i * 40];
        IwfMember m;
        m.name.assign(reinterpret_cast<const char*>(e), strnlen(reinterpret_cast<const char*>(e), 32));
        uint32_t off = GetU32LE(e + 32), len = GetU32LE(e + 36);
        if (size_t(off) + len > a.size()) throw std::runtime_error("iwf: member past the end: " + m.name);
        m.data.assign(a.begin() + off, a.begin() + off + len);
        v.push_back(std::move(m));
    }
    return v;
}

FileTree ReadFaceZip(const Bytes& zip) {
    mz_zip_archive za;
    std::memset(&za, 0, sizeof za);
    if (!mz_zip_reader_init_mem(&za, zip.data(), zip.size(), 0)) throw std::runtime_error("not a zip file");
    FileTree raw;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&za); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&za, i, &st) || st.m_is_directory) continue;
        size_t n = 0;
        void* p = mz_zip_reader_extract_to_heap(&za, i, &n, 0);
        if (!p) continue;
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        raw[name] = Bytes(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + n);
        mz_free(p);
    }
    mz_zip_reader_end(&za);
    std::string root;
    bool found = false;
    for (auto& [k, v] : raw) {
        if (k == "iwf.json" || (k.size() > 9 && k.compare(k.size() - 9, 9, "/iwf.json") == 0)) {
            if (!found || k.size() < root.size() + 8) root = k.substr(0, k.size() - 8);
            found = true;
        }
    }
    if (!found) throw std::runtime_error("the zip has no iwf.json");
    FileTree tree;
    for (auto& [k, v] : raw)
        if (k.compare(0, root.size(), root) == 0) tree[k.substr(root.size())] = std::move(v);
    return tree;
}

// ------------------------------------------------------------------ pictures
namespace {
constexpr uint8_t kFmt = 0x85, kAlpha = 0x66;

Bytes PicHeader(int w, int h, bool alpha, uint32_t trailer) {
    Bytes b = {'R', 'A', 'W', 0};
    PutU16LE(b, uint32_t(w));
    PutU16LE(b, uint32_t(h));
    b.push_back(kFmt);
    b.push_back(alpha ? kAlpha : 0);
    b.push_back(0);
    b.push_back(0);
    PutU32LE(b, trailer);
    return b;
}

uint16_t Rgb565(const uint8_t* px) { return uint16_t((px[0] >> 3) << 11 | (px[1] >> 2) << 5 | (px[2] >> 3)); }

// rgba = w*h*4; hasAlpha = the PNG has an alpha channel
Bytes EncodePicture(const std::string& name, const uint8_t* rgba, int w, int h, bool hasAlpha) {
    size_t n = size_t(w) * h;
    if (name.find("_24bit") != std::string::npos || name.find("_lz4") != std::string::npos) {
        int step = hasAlpha ? 3 : 2;
        Bytes plane(n * step);
        for (size_t i = 0; i < n; i++) {
            uint16_t v = Rgb565(rgba + i * 4);
            plane[i * step] = uint8_t(v);
            plane[i * step + 1] = uint8_t(v >> 8);
            if (hasAlpha) plane[i * step + 2] = rgba[i * 4 + 3];
        }
        Bytes out = PicHeader(w, h, hasAlpha, 0);
        Append(out, Lz4Compress(plane));
        return out;
    }
    Bytes body(n * 2);
    for (size_t i = 0; i < n; i++) {
        uint16_t v = Rgb565(rgba + i * 4);
        body[i * 2] = uint8_t(v >> 8);
        body[i * 2 + 1] = uint8_t(v);
    }
    if (!hasAlpha || w < 2) {
        Bytes out = PicHeader(w, h, false, 0);
        Append(out, body);
        return out;
    }
    int half = w / 2;
    Bytes nib(size_t(half) * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < half * 2; x += 2) {
            uint8_t a0 = rgba[(size_t(y) * w + x) * 4 + 3], a1 = rgba[(size_t(y) * w + x + 1) * 4 + 3];
            nib[size_t(y) * half + (x >> 1)] = uint8_t((a0 & 0xF0) | (a1 >> 4));
        }
    Bytes out = PicHeader(w, h, true, uint32_t(n * 2));
    Append(out, body);
    Append(out, nib);
    return out;
}

bool EndsWith(const std::string& s, const char* suf) {
    size_t n = std::strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

std::vector<std::string> DeriveOrder(const FileTree& tree, const nlohmann::json& iwf,
                                     const std::vector<std::string>& fonts) {
    std::vector<std::string> names;
    for (const char* n : {"iwf.json", "iwf1.json", "font.json"})
        if (tree.count(n)) names.push_back(n);
    for (const char* field : {"preview", "bkground"})
        if (iwf.contains(field) && iwf[field].is_string() && !iwf[field].get<std::string>().empty())
            names.push_back(iwf[field].get<std::string>());
    for (auto& font : fonts) {
        std::string prefix = font + "/";
        std::vector<std::string> files;
        for (auto& [k, v] : tree)
            if (k.compare(0, prefix.size(), prefix) == 0 && k.find('/', prefix.size()) == std::string::npos)
                files.push_back(k);
        std::sort(files.begin(), files.end());
        for (auto& f : files) {
            std::string stem = f.substr(prefix.size());
            if (EndsWith(stem, ".png") || EndsWith(stem, ".bmp")) stem.resize(stem.size() - 4);
            names.push_back(font + "_" + stem);
        }
    }
    return names;
}

// tree path candidates for a member: a top-level file wins, else the longest font prefix
std::pair<std::string, std::string> MemberFiles(const std::string& name, const std::vector<std::string>& fonts,
                                                const FileTree& tree) {
    std::string pngTop = EndsWith(name, ".png") ? name : name + ".png";
    if (tree.count(name) || tree.count(pngTop)) return {pngTop, name};
    const std::string* best = nullptr;
    for (auto& f : fonts)
        if (name.compare(0, f.size() + 1, f + "_") == 0 && (!best || f.size() > best->size())) best = &f;
    if (best) {
        std::string rest = name.substr(best->size() + 1);
        return {*best + "/" + rest + ".png", *best + "/" + rest};
    }
    return {pngTop, name};
}
}  // namespace

PackResult PackFaceTree(const FileTree& tree) {
    PackResult r;
    auto it = tree.find("iwf.json");
    if (it == tree.end()) throw std::runtime_error("no iwf.json");
    nlohmann::json iwf = nlohmann::json::parse(it->second.begin(), it->second.end(), nullptr, false);
    if (iwf.is_discarded()) throw std::runtime_error("iwf.json is not valid JSON");
    std::vector<std::string> fonts;
    if (auto f = tree.find("font.json"); f != tree.end()) {
        auto fj = nlohmann::json::parse(f->second.begin(), f->second.end(), nullptr, false);
        if (!fj.is_discarded() && fj.contains("item") && fj["item"].is_array())
            for (auto& item : fj["item"])
                if (item.contains("name") && item["name"].is_string() && !item["name"].get<std::string>().empty())
                    fonts.push_back(item["name"].get<std::string>());
    }
    std::vector<IwfMember> members;
    for (auto& name : DeriveOrder(tree, iwf, fonts)) {
        auto [png, blob] = MemberFiles(name, fonts, tree);
        const Bytes* data = nullptr;
        std::string used;
        for (auto& c : {png, blob})
            if (auto t = tree.find(c); t != tree.end()) {
                data = &t->second;
                used = c;
                break;
            }
        if (!data) {
            r.log.push_back("skipped " + name + ": file missing");
            continue;
        }
        bool encoded = data->size() >= 4 && std::memcmp(data->data(), "RAW\0", 4) == 0;
        if (encoded || !EndsWith(used, ".png")) {
            members.push_back({name, *data});
            continue;
        }
        int w = 0, h = 0, ch = 0;
        if (!stbi_info_from_memory(data->data(), int(data->size()), &w, &h, &ch)) {
            r.log.push_back("skipped " + name + ": not a readable PNG");
            continue;
        }
        unsigned char* px = stbi_load_from_memory(data->data(), int(data->size()), &w, &h, &ch, 4);
        if (!px) {
            r.log.push_back("skipped " + name + ": PNG decode failed");
            continue;
        }
        bool hasAlpha = ch == 2 || ch == 4;
        members.push_back({name, EncodePicture(name, px, w, h, hasAlpha)});
        stbi_image_free(px);
    }
    r.archive = BuildIwfArchive(members);
    r.lz = FastLzPack(r.archive);
    r.log.push_back("archive: " + std::to_string(members.size()) + " members, " + std::to_string(r.archive.size()) +
                    " bytes, packed " + std::to_string(r.lz.size()));
    return r;
}

std::string FaceNameFromFile(const std::string& fileName) {
    std::string base = fileName.substr(fileName.find_last_of("/\\") + 1);
    for (const char* ext : {".iwf.lz", ".lz", ".zip", ".iwf"}) {
        if (EndsWith(base, ext)) {
            base.resize(base.size() - std::strlen(ext));
            break;
        }
    }
    std::string out;
    for (char c : base) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '_' || c == '-') out += c;
        else if ((c == ' ' || c == '(' || c == '.') && !out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "face";
    if (out.size() > 20) out.resize(20);  // the watch's name field is 30 bytes, with ".iwf" and room to spare
    return out + ".iwf";
}

FaceUpload PrepareFace(const std::string& fileName, const Bytes& contents) {
    FaceUpload u;
    u.name = FaceNameFromFile(fileName);
    if (contents.size() >= 4 && contents[0] == 'P' && contents[1] == 'K') {
        PackResult r = PackFaceTree(ReadFaceZip(contents));
        u.lz = std::move(r.lz);
        u.originalSize = uint32_t(r.archive.size());
        u.archive = std::move(r.archive);
        u.log = std::move(r.log);
    } else if (IsIwfArchive(contents)) {
        u.lz = FastLzPack(contents);
        u.originalSize = uint32_t(contents.size());
        u.archive = contents;
    } else {
        Bytes archive = FastLzUnpack(contents);  // throws when it isn't a packed face either
        if (!IsIwfArchive(archive)) throw std::runtime_error("unpacked data is not a face archive");
        u.lz = contents;
        u.originalSize = uint32_t(archive.size());
        u.archive = std::move(archive);
    }
    return u;
}

Bytes EncodePictureForTest(const std::string& name, const uint8_t* rgba, int w, int h, bool hasAlpha) {
    return EncodePicture(name, rgba, w, h, hasAlpha);
}

bool DecodePicture(const Bytes& m, Picture& out) {
    if (m.size() < 16 || std::memcmp(m.data(), "RAW\0", 4) != 0) return false;
    int w = int(GetU16LE(&m[4])), h = int(GetU16LE(&m[6]));
    bool alpha = m[9] == kAlpha;
    uint32_t trailer = GetU32LE(&m[12]);
    size_t n = size_t(w) * h;
    if (!n || n > 4096u * 4096u) return false;
    out.w = w;
    out.h = h;
    out.rgba.assign(n * 4, 255);
    auto put = [&](size_t i, uint16_t v) {
        out.rgba[i * 4] = uint8_t(((v >> 11) & 31) * 255 / 31);
        out.rgba[i * 4 + 1] = uint8_t(((v >> 5) & 63) * 255 / 63);
        out.rgba[i * 4 + 2] = uint8_t((v & 31) * 255 / 31);
    };
    Bytes body(m.begin() + 16, m.end());
    if (trailer == 0 && body.size() == n * 2) {  // plain BE565
        for (size_t i = 0; i < n; i++) put(i, uint16_t(body[i * 2] << 8 | body[i * 2 + 1]));
        return true;
    }
    if (trailer == 0) {  // LZ4 of LE565 (+ A8)
        int step = alpha ? 3 : 2;
        Bytes plane;
        try {
            plane = Lz4Decompress(body, n * step);
        } catch (const std::exception&) {
            return false;
        }
        if (plane.size() < n * step) return false;
        for (size_t i = 0; i < n; i++) {
            put(i, uint16_t(plane[i * step] | plane[i * step + 1] << 8));
            if (alpha) out.rgba[i * 4 + 3] = plane[i * step + 2];
        }
        return true;
    }
    if (body.size() < n * 2) return false;  // BE565 + 4-bit alpha after it
    for (size_t i = 0; i < n; i++) put(i, uint16_t(body[i * 2] << 8 | body[i * 2 + 1]));
    int half = w / 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < half * 2; x++) {
            size_t k = n * 2 + size_t(y) * half + (x >> 1);
            if (k >= body.size()) return true;
            uint8_t a = (x & 1) ? uint8_t(body[k] << 4) : uint8_t(body[k] & 0xF0);
            out.rgba[(size_t(y) * w + x) * 4 + 3] = uint8_t(a | a >> 4);
        }
    return true;
}

bool FacePreview(const Bytes& archive, Picture& out) {
    std::vector<IwfMember> members;
    try {
        members = ReadIwfArchive(archive);
    } catch (const std::exception&) {
        return false;
    }
    std::string want = "preview";
    for (auto& m : members)
        if (m.name == "iwf.json") {
            auto j = nlohmann::json::parse(m.data.begin(), m.data.end(), nullptr, false);
            if (j.is_object() && j.contains("preview") && j["preview"].is_string()) want = j["preview"];
        }
    for (auto& m : members)
        if (m.name == want && DecodePicture(m.data, out)) return true;
    for (auto& m : members)
        if (m.name.compare(0, 7, "preview") == 0 && DecodePicture(m.data, out)) return true;
    return false;
}

}  // namespace ll
