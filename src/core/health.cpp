#include "health.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace ll::health {

namespace fs = std::filesystem;
using nlohmann::json;

const std::vector<Type>& SyncOrder() {
    static const std::vector<Type> order = {SpO2, Stress, Workout, Swim, Activity, Sleep, Noise, Plan, Hrv, HeartRate};
    return order;
}

const char* Key(Type t) {
    switch (t) {
        case SpO2: return "spo2";
        case Stress: return "stress";
        case HeartRate: return "heart";
        case Workout: return "workouts";
        case Swim: return "swimming";
        case Activity: return "activity";
        case Sleep: return "sleep";
        case Noise: return "noise";
        case Plan: return "plan";
        case Hrv: return "hrv";
    }
    return "other";
}

// realme Link asks these types for day 0 only (they hold one record set, not per-day history)
uint8_t FirstDay(Type t) { return (t == Workout || t == Swim || t == Sleep || t == Plan) ? 0 : 1; }

static Bytes Req(uint8_t op, Type t, uint8_t day) { return {op, uint8_t(t), day, 0, 0}; }
Bytes StartRequest(Type t, uint8_t day) { return Req(0, t, day); }
Bytes StopRequest(Type t, uint8_t day) { return Req(1, t, day); }

std::optional<Reply> ParseReply(const Bytes& p) {
    if (p.size() < 14) return std::nullopt;
    Reply r;
    r.operate = p[0];
    r.type = p[1];
    r.day = p[2];
    r.items = uint16_t(GetU16LE(&p[5]));
    size_t hs = GetU16LE(&p[7]);
    size_t ds = GetU32LE(&p[9]);
    r.more = p[13] == 1;
    size_t h0 = 14, d0 = std::min(p.size(), h0 + hs);
    r.head.assign(p.begin() + h0, p.begin() + d0);
    r.data.assign(p.begin() + d0, p.begin() + std::min(p.size(), d0 + ds));
    return r;
}

static std::string Ymd(const Bytes& h, size_t o) {
    if (h.size() < o + 4) return {};
    int y = int(GetU16LE(&h[o])), m = h[o + 2], d = h[o + 3];
    if (y < 2018 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return {};
    char b[16];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d", y, m, d);
    return b;
}

static size_t DateOffset(uint8_t type) {
    switch (type) {
        case Activity:
        case Noise: return 1;
        case Sleep: return 8;  // wake-up date
        default: return 0;
    }
}

std::string DateOf(const Reply& r) {
    if (r.items == 0 || r.head.empty()) return {};
    return Ymd(r.head, DateOffset(r.type));
}

static int U16(const Bytes& b, size_t o) { return o + 2 <= b.size() ? int(GetU16LE(&b[o])) : 0; }
static long U32(const Bytes& b, size_t o) { return o + 4 <= b.size() ? long(GetU32LE(&b[o])) : 0; }

// Pairs of (time step, value). A step of 255 with value 0 only moves the clock (a gap longer than one step).
static json Series(const Bytes& d, int start, int count) {
    json out = json::array();
    int t = start;
    for (size_t i = 0; i + 1 < d.size() && int(i / 2) < count; i += 2) {
        t += d[i];
        if (d[i + 1] != 0) out.push_back({t, d[i + 1]});
    }
    return out;
}

json Decode(const Reply& r) {
    const Bytes& h = r.head;
    if (r.items == 0 || h.empty()) return nullptr;
    switch (r.type) {
        case HeartRate:  // start and steps in seconds since midnight
            return {{"start", U16(h, 4)}, {"resting", h.size() > 9 ? h[9] : 0}, {"unit", "s"},
                    {"samples", Series(r.data, U16(h, 4), r.items)}};
        case SpO2:
        case Stress:
        case Hrv:  // minutes
            return {{"start", U16(h, 4)}, {"unit", "min"}, {"samples", Series(r.data, U16(h, 4), r.items)}};
        case Noise: {  // the start is in seconds (realme Link's log: "start time:29518" = 08:11:58), steps in minutes
            int start = U16(h, 8) / 60;
            return {{"start", start}, {"unit", "min"}, {"v", 2}, {"samples", Series(r.data, start, r.items)}};
        }
        case Activity: {
            if (h.size() < 28) return nullptr;
            int start = U16(h, 5), step = h[7];
            json items = json::array();
            for (size_t i = 0; i < r.items && (i + 1) * 10 <= r.data.size(); i++) {
                const uint8_t* it = &r.data[i * 10];
                int steps = int(GetU16LE(it + 1)), kcal = int(GetU16LE(it + 4)), dist = int(GetU16LE(it + 6));
                items.push_back({start + int(i) * step, steps, kcal, dist});
            }
            return {{"steps", U32(h, 8)}, {"distance", U32(h, 16)}, {"kcal", U16(h, 26)},
                    {"interval", step}, {"start", start}, {"items", items}};
        }
        case Sleep: {
            if (h.size() < 24) return nullptr;
            char a[8], b[8];
            std::snprintf(a, sizeof a, "%02d:%02d", h[6], h[7]);
            std::snprintf(b, sizeof b, "%02d:%02d", h[12], h[13]);
            // stages: 1 awake, 2 light, 3 deep, 4 REM (IDO numbering)
            json stages = json::array();
            int total[5] = {};
            for (size_t i = 0; i + 1 < r.data.size() && int(i / 2) < r.items; i += 2) {
                stages.push_back({r.data[i], r.data[i + 1]});
                if (r.data[i] >= 1 && r.data[i] <= 4) total[r.data[i]] += r.data[i + 1];
            }
            return {{"fellAsleep", a}, {"fellAsleepDate", Ymd(h, 2)}, {"wokeUp", b}, {"total", U16(h, 14)},
                    {"awake", total[1]}, {"light", total[2]}, {"deep", total[3]}, {"rem", total[4]}, {"stages", stages}};
        }
        default: return nullptr;
    }
}

Store::Store(std::string dir) : dir_(std::move(dir)) {
    std::error_code ec;
    fs::create_directories(dir_, ec);
}

json Store::Load(const std::string& date) const {
    std::ifstream f(fs::path(dir_) / (date + ".json"));
    if (!f) return json::object();
    json j = json::parse(f, nullptr, false);
    if (!j.is_object()) return json::object();
    // noise saved before 2026-12-15 took its start (seconds) for minutes: decode it again from the raw reply
    if (auto raw = j.value("raw", json::object()); raw.contains("0b") && j.contains("noise") && !j["noise"].contains("v")) {
        auto& x = raw["0b"];
        std::string hex = x.value("hex", "");
        Bytes all;
        for (size_t i = 0; i + 1 < hex.size();) {
            while (i < hex.size() && hex[i] == ' ') ++i;
            if (i + 1 >= hex.size()) break;
            all.push_back(uint8_t(std::stoi(hex.substr(i, 2), nullptr, 16)));
            i += 2;
        }
        size_t head = std::min<size_t>(x.value("head", 0), all.size());
        Reply r;
        r.type = Noise;
        r.items = uint16_t(x.value("items", 0));
        r.head.assign(all.begin(), all.begin() + head);
        r.data.assign(all.begin() + head, all.end());
        json d = Decode(r);
        if (!d.is_null()) j["noise"] = d;
    }
    return j;
}

void Store::Put(const Reply& r) {
    std::string date = DateOf(r);
    if (date.empty()) return;
    json j = Load(date);
    char k[4];
    std::snprintf(k, sizeof k, "%02x", r.type);
    Bytes all = r.head;
    Append(all, r.data);
    j["raw"][k] = {{"items", r.items}, {"head", int(r.head.size())}, {"hex", Hex(all.data(), all.size(), all.size())}};
    json d = Decode(r);
    if (!d.is_null()) j[Key(Type(r.type))] = d;
    fs::path tmp = fs::path(dir_) / (date + ".json.tmp");
    {
        std::ofstream o(tmp);
        o << j.dump();
    }
    std::error_code ec;
    fs::rename(tmp, fs::path(dir_) / (date + ".json"), ec);
}

std::vector<std::string> Store::Days() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir_, ec)) {
        auto n = e.path().filename().string();
        if (n.size() == 15 && n.compare(10, 5, ".json") == 0) out.push_back(n.substr(0, 10));
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace ll::health
