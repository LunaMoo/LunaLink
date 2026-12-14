#include "glyphix.h"

#include <stdexcept>

namespace ll::glyphix {

using nlohmann::json;

uint16_t Crc(const uint8_t* p, size_t n) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc & 1) ? uint16_t((crc >> 1) ^ 0xA001) : uint16_t(crc >> 1);
    }
    return crc;
}

Bytes Encode(const Frame& f) {
    size_t len = 13 + f.body.size();
    Bytes b = {0xFC, uint8_t(len >> 8), uint8_t(len), f.seq, 0x00, 0x01, uint8_t(f.fromWatch ? 1 : 0),
               uint8_t(f.fromWatch ? 0 : 1), f.id, f.type};
    Append(b, f.body);
    uint16_t c = Crc(b.data() + 1, b.size() - 1);
    b.push_back(uint8_t(c >> 8));
    b.push_back(uint8_t(c));
    b.push_back(0xCF);
    return b;
}

std::vector<Frame> Assembler::Push(const Bytes& chunk) {
    Append(buf_, chunk);
    std::vector<Frame> out;
    for (;;) {
        size_t start = 0;
        while (start < buf_.size() && buf_[start] != 0xFC) ++start;
        if (start) buf_.erase(buf_.begin(), buf_.begin() + start);
        if (buf_.size() < 13) break;
        size_t len = size_t(buf_[1]) << 8 | buf_[2];
        if (len < 13) {
            buf_.erase(buf_.begin());
            continue;
        }
        if (buf_.size() < len) break;
        uint16_t c = Crc(buf_.data() + 1, len - 4);
        if (buf_[len - 1] != 0xCF || (uint16_t(buf_[len - 3]) << 8 | buf_[len - 2]) != c) {
            buf_.erase(buf_.begin());  // not a frame start after all
            continue;
        }
        Frame f;
        f.seq = buf_[3];
        f.fromWatch = buf_[6] == 1;
        f.id = buf_[8];
        f.type = buf_[9];
        f.body.assign(buf_.begin() + 10, buf_.begin() + (len - 3));
        out.push_back(std::move(f));
        buf_.erase(buf_.begin(), buf_.begin() + len);
    }
    return out;
}

Bytes CallBody(const std::string& name, const Bytes& args) {
    Bytes b(name.begin(), name.end());
    b.push_back(0);
    b.push_back(1);
    Append(b, args);
    return b;
}

bool SplitCall(const Bytes& body, std::string& name, Bytes& args) {
    size_t z = 0;
    while (z < body.size() && z < 64 && body[z]) ++z;
    if (z == 0 || z >= body.size() || z >= 64) return false;
    name.assign(body.begin(), body.begin() + z);
    size_t a = z + 1;
    if (a < body.size() && body[a] == 0x01) ++a;
    args.assign(body.begin() + a, body.end());
    return true;
}

namespace {
void Len(Bytes& b, size_t n) {
    if (n < 256) {
        b.push_back('U');
        b.push_back(uint8_t(n));
    } else {
        b.push_back('I');
        b.push_back(uint8_t(n >> 8));
        b.push_back(uint8_t(n));
    }
}

template <class J>
void Write(Bytes& b, const J& j) {
    switch (j.type()) {
        case nlohmann::detail::value_t::object:
            b.push_back('{');
            for (auto& [k, v] : j.items()) {
                Len(b, k.size());
                b.insert(b.end(), k.begin(), k.end());
                Write(b, v);
            }
            b.push_back('}');
            break;
        case nlohmann::detail::value_t::string: {
            const std::string& s = j.template get_ref<const std::string&>();
            b.push_back('S');
            Len(b, s.size());
            b.insert(b.end(), s.begin(), s.end());
            break;
        }
        case nlohmann::detail::value_t::binary: {
            const auto& v = j.get_binary();
            b.push_back('[');
            b.push_back('$');
            b.push_back('U');
            b.push_back('#');
            Len(b, v.size());
            b.insert(b.end(), v.begin(), v.end());
            break;
        }
        case nlohmann::detail::value_t::boolean: b.push_back(j.template get<bool>() ? 'T' : 'F'); break;
        case nlohmann::detail::value_t::number_unsigned:
        case nlohmann::detail::value_t::number_integer: {
            int64_t v = j.template get<int64_t>();
            if (v >= 0 && v < 256) {
                b.push_back('U');
                b.push_back(uint8_t(v));
            } else if (v >= -32768 && v < 32768) {
                b.push_back('I');
                b.push_back(uint8_t(v >> 8));
                b.push_back(uint8_t(v));
            } else if (v >= INT32_MIN && v <= INT32_MAX) {
                b.push_back('l');
                for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
            } else {
                b.push_back('L');
                for (int i = 7; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
            }
            break;
        }
        case nlohmann::detail::value_t::array:
            b.push_back('[');
            for (auto& v : j) Write(b, v);
            b.push_back(']');
            break;
        default: b.push_back('Z'); break;
    }
}

struct Reader {
    const Bytes& b;
    size_t o = 0;
    uint8_t Byte() {
        if (o >= b.size()) throw std::runtime_error("ubjson: short");
        return b[o++];
    }
    int64_t Int(uint8_t t) {
        auto be = [&](int n) {
            int64_t v = 0;
            for (int i = 0; i < n; ++i) v = v << 8 | Byte();
            return v;
        };
        switch (t) {
            case 'i': return int8_t(Byte());
            case 'U': return Byte();
            case 'I': return int16_t(be(2));
            case 'l': return int32_t(be(4));
            case 'L': return be(8);
            default: throw std::runtime_error("ubjson: bad number");
        }
    }
    std::string Str() {
        int64_t n = Int(Byte());
        if (n < 0 || o + size_t(n) > b.size()) throw std::runtime_error("ubjson: bad string");
        std::string s(b.begin() + o, b.begin() + o + size_t(n));
        o += size_t(n);
        return s;
    }
    json Value(uint8_t t) {
        switch (t) {
            case '{': {
                json j = json::object();
                while (o < b.size() && b[o] != '}') {
                    std::string k = Str();
                    j[k] = Value(Byte());
                }
                ++o;
                return j;
            }
            case '[': {
                if (o < b.size() && b[o] == '$') {
                    ++o;
                    uint8_t et = Byte();
                    if (Byte() != '#') throw std::runtime_error("ubjson: bad array");
                    int64_t n = Int(Byte());
                    if (et == 'U') {
                        if (o + size_t(n) > b.size()) throw std::runtime_error("ubjson: short");
                        json j = json::binary(std::vector<uint8_t>(b.begin() + o, b.begin() + o + size_t(n)));
                        o += size_t(n);
                        return j;
                    }
                    json j = json::array();
                    for (int64_t i = 0; i < n; ++i) j.push_back(Value(et));
                    return j;
                }
                json j = json::array();
                while (o < b.size() && b[o] != ']') j.push_back(Value(Byte()));
                ++o;
                return j;
            }
            case 'S': return Str();
            case 'T': return true;
            case 'F': return false;
            case 'Z': return nullptr;
            case 'C': return std::string(1, char(Byte()));
            default: return Int(t);
        }
    }
};
}  // namespace

Bytes ToUbjson(const json& j) {
    Bytes b;
    Write(b, j);
    return b;
}

Bytes ToUbjson(const nlohmann::ordered_json& j) {
    Bytes b;
    Write(b, j);
    return b;
}

json FromUbjson(const Bytes& b) {
    Reader r{b};
    return r.Value(r.Byte());
}

Bytes AppMessage(const std::string& from, const std::string& to, const std::string& tag, const std::string& app,
                 const Bytes& msg, int64_t timestamp) {
    // keys in the order the watch sends them (an ordered json keeps them)
    nlohmann::ordered_json content;
    content["app"] = app;
    content["compress"] = false;
    content["msg"] = nlohmann::ordered_json::binary(std::vector<uint8_t>(msg.begin(), msg.end()));
    content["timestamp"] = timestamp;
    content["index"] = msg.size();
    content["total"] = msg.size();
    content["origin_len"] = msg.size();
    nlohmann::ordered_json j;
    j["from"] = from;
    j["to"] = to;
    j["body"] = {{"tag", tag}, {"content", content}};
    return ToUbjson(j);
}

Bytes FetchResult(int status, const std::string& contentType, const std::string& body) {
    nlohmann::ordered_json h;
    h["error"] = 0;
    h["status"] = status;
    h["headers"] = {{"Content-Type", contentType}};
    std::string head = h.dump();
    Bytes b = {uint8_t(head.size() >> 8), uint8_t(head.size())};
    b.insert(b.end(), head.begin(), head.end());
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

FfiArg FfiInt(int32_t v) {
    FfiArg a;
    a.kind = FfiArg::Int;
    a.value = v;
    return a;
}

FfiArg FfiString(const std::string& s) {
    FfiArg a;
    a.kind = FfiArg::Buffer;
    a.bytes.assign(s.begin(), s.end());
    a.bytes.push_back(0);
    return a;
}

FfiArg FfiBytes(const Bytes& b) {
    FfiArg a;
    a.kind = FfiArg::Buffer;
    a.bytes = b;
    return a;
}

FfiArg FfiOut(uint16_t size) {
    FfiArg a;
    a.kind = FfiArg::Out;
    a.value = size;
    return a;
}

Bytes FfiCall(const std::string& function, const std::vector<FfiArg>& args) {
    Bytes b;
    auto buffer = [&](const uint8_t* p, size_t n) {
        b.push_back(0x81);
        b.push_back(uint8_t(n));
        b.push_back(uint8_t(n >> 8));
        b.insert(b.end(), p, p + n);
    };
    buffer(reinterpret_cast<const uint8_t*>(function.data()), function.size());
    for (auto& a : args) {
        if (a.kind == FfiArg::Int) {
            b.push_back(0x04);
            for (int i = 0; i < 4; ++i) b.push_back(uint8_t(uint32_t(a.value) >> (8 * i)));
        } else if (a.kind == FfiArg::Buffer) {
            buffer(a.bytes.data(), a.bytes.size());
        } else {
            b.push_back(0xC1);
            b.push_back(uint8_t(a.value));
            b.push_back(uint8_t(a.value >> 8));
        }
    }
    return CallBody("ffi", b);
}

bool FfiResult(const Bytes& answer, int32_t& result) {
    if (answer.size() < 5 || answer[0] != 0x04) return false;
    result = int32_t(uint32_t(answer[1]) | uint32_t(answer[2]) << 8 | uint32_t(answer[3]) << 16 | uint32_t(answer[4]) << 24);
    return true;
}

}  // namespace ll::glyphix
