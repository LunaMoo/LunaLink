// Protocol tests: known frames captured from realme Link, codec round trips, and the whole
// face install flow against a simulated watch. Run without arguments; `--face DIR` packs a face folder.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <map>
#include <random>
#include <thread>

#include "d1.h"
#include "frame.h"
#include "ai.h"
#include "assistant.h"
#include "health.h"
#include "weather.h"
#include "monitor.h"
#include "extras.h"
#include "glyphix.h"
#include "pgf.h"
#include "maps.h"
#include "miniapp.h"
#include "music.h"
#include "msbc.h"
#include "iwf.h"
#include "session.h"

using namespace ll;

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        if (c) g_pass++;                                               \
        else {                                                         \
            g_fail++;                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);   \
        }                                                              \
    } while (0)

static Bytes FromHex(const char* s) {
    Bytes b;
    unsigned v;
    int n;
    while (std::sscanf(s, " %2x%n", &v, &n) == 1) {
        b.push_back(uint8_t(v));
        s += n;
    }
    return b;
}

static Bytes FaceField(uint8_t op, const char* name) {
    Bytes p = {op};
    Bytes f(30, 0);
    std::memcpy(f.data(), name, std::strlen(name));
    Append(p, f);
    return p;
}

// ---- 1. the delete frame realme Link sent for cw11.iwf (log 20261210, 11:35:34)
static void TestKnownFrame() {
    Bytes want = FromHex(
        "33 DA AD DA AD 01 2A 00 08 00 2D 00 02 63 77 31 31 2E 69 77 66 00 00 00 00 00 00 00 00 00 00 00 "
        "00 00 00 00 00 00 00 00 00 00 00 A6 DD");
    Bytes got = EncodeV3(0x0008, 0x2D, FaceField(2, "cw11.iwf"));
    CHECK(got == want);

    // the same frame arriving in three notifications
    FrameAssembler a;
    std::vector<Incoming> out;
    auto sink = [&](Incoming&& i) { out.push_back(std::move(i)); };
    a.Feed(Bytes(want.begin(), want.begin() + 5), sink);
    a.Feed(Bytes(want.begin() + 5, want.begin() + 30), sink);
    CHECK(out.empty());
    a.Feed(Bytes(want.begin() + 30, want.end()), sink);
    CHECK(out.size() == 1);
    if (out.size() == 1) {
        CHECK(out[0].v3 && out[0].crcOk);
        CHECK(out[0].frame.cmd == 8 && out[0].frame.nseq == 0x2D);
        CHECK(out[0].frame.payload.size() == 31 && out[0].frame.payload[0] == 2);
    }
    // two frames in one notification, then a raw D1 reply
    out.clear();
    Bytes two = want;
    Append(two, EncodeV3(6, 7, {0, 1}));
    a.Feed(two, sink);
    CHECK(out.size() == 2 && out[1].frame.cmd == 6);
    out.clear();
    a.Feed({0xD1, 0x03, 0x00}, sink);
    CHECK(out.size() == 1 && !out[0].v3 && d1::Ok(out[0].raw, d1::kEnd));
    // a damaged byte is reported, not hidden
    out.clear();
    Bytes bad = want;
    bad[20] ^= 0x40;
    a.Feed(bad, sink);
    CHECK(out.size() == 1 && !out[0].crcOk);
}

static Bytes Sample(size_t n, unsigned seed) {
    std::mt19937 r(seed);
    Bytes b(n);
    for (size_t i = 0; i < n; i++) b[i] = (i % 97 < 60) ? uint8_t(i / 7) : uint8_t(r());  // mixed runs + noise
    return b;
}

static void TestCodecs() {
    for (size_t n : {0u, 1u, 3u, 4095u, 4096u, 4097u, 20000u}) {
        Bytes d = Sample(n, unsigned(n));
        Bytes p = FastLzPack(d);
        CHECK(FastLzUnpack(p) == d);
        Bytes z = Lz4Compress(d);
        CHECK(Lz4Decompress(z, d.size()) == d);
    }
    Bytes zeros(50000, 0);
    CHECK(FastLzPack(zeros).size() < 2000);
    CHECK(d1::Sum32({1, 2, 255}) == 258);
    CHECK(d1::Ok({0xD1, 0x08, 0x00}, d1::kFileInfo) && !d1::Ok({0xD1, 0x08, 0x01}, d1::kFileInfo));
    Bytes fi = d1::FileInfo(0x01020304, Comp::FastLZ, "a.iwf.lz");
    CHECK(fi == FromHex("D1 08 FF 04 03 02 01 02 61 2E 69 77 66 2E 6C 7A"));
}

static void TestArchive() {
    std::vector<IwfMember> m = {{"iwf.json", {'{', '}'}}, {"time_0_24bit", {1, 2, 3}}};
    Bytes a = BuildIwfArchive(m);
    CHECK(IsIwfArchive(a));
    CHECK(GetU16LE(&a[6]) == 2 && GetU32LE(&a[8 + 32]) == 8 + 80);
    auto back = ReadIwfArchive(a);
    CHECK(back.size() == 2 && back[1].name == "time_0_24bit" && back[1].data == m[1].data);
    CHECK(FaceNameFromFile("/x/IceGrid_slim (1).zip") == "IceGrid_slim_1.iwf");
    CHECK(FaceNameFromFile("Noir.iwf.lz") == "Noir.iwf");
    auto u = PrepareFace("t.iwf", a);
    CHECK(u.originalSize == a.size() && FastLzUnpack(u.lz) == a);
    CHECK(ParseFaceList({0, 2, 'c', 'w', '1', '.', 'i', 'w', 'f', 0, 0, 'I', 'c', 'e', '.', 'i', 'w', 'f', 0}) ==
          std::vector<std::string>({"cw1.iwf", "Ice.iwf"}));
}

// ---- simulated watch: answers like the S5 does, in small notification pieces
class FakeWatch : public Transport {
public:
    WatchSession* s = nullptr;
    std::vector<std::string> faces = {"cw1.iwf", "IceGrid.iwf"};
    std::string active;
    Bytes rx;
    uint32_t expect = 0;
    std::string wire;
    int writes = 0;

    std::map<uint8_t, std::vector<Bytes>> health;  // type -> start-reply payloads, newest first
    std::map<uint8_t, size_t> served;
    Bytes timeCmd;

    bool Write(const Bytes& b, bool) override {
        writes++;
        if (b.size() >= 2 && b[0] == 0x02 && b[1] == 0x01) {
            Send(FromHex("02 01 D3 1F 01 01 00 51 01 00 01 00 5A 01 02 03 06 00 00 01"));
            return true;
        }
        if (b.size() >= 2 && b[0] == 0x03 && b[1] == 0x01) {
            timeCmd = b;
            Send({0x03, 0x01, 0x00});
            return true;
        }
        if (b.size() >= 12 && b[0] == 0x33) {
            uint16_t c = uint16_t(GetU16LE(&b[8])), seq = uint16_t(GetU16LE(&b[10]));
            Bytes pl(b.begin() + 12, b.end() - 2);
            if (c == health::kCmd) {
                auto& list = health[pl[1]];
                size_t& i = served[pl[1]];
                if (pl[0] == 0) {
                    Bytes r = i < list.size() ? list[i] : Bytes{0, pl[1], pl[2], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
                    r[0] = 0;
                    r[2] = pl[2];
                    Send(EncodeV3(c, seq, r));
                } else {
                    i++;
                    Bytes r = {1, pl[1], pl[2], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, uint8_t(i < list.size() ? 1 : 0)};
                    Send(EncodeV3(c, seq, r));
                }
            } else if (c == cmd::kFaceList) {
                Bytes r = {0, uint8_t(faces.size())};
                for (auto& f : faces) {
                    Bytes e(30, 0);
                    std::memcpy(e.data(), f.data(), f.size());
                    Append(r, e);
                }
                Send(EncodeV3(c, seq, r));
            } else if (c == cmd::kFace) {
                std::string name(reinterpret_cast<const char*>(&pl[1]), strnlen(reinterpret_cast<const char*>(&pl[1]), 30));
                auto it = std::find(faces.begin(), faces.end(), name);
                uint8_t err = it == faces.end() ? 1 : 0;
                if (!err && pl[0] == cmd::kFaceDelete) faces.erase(it);
                if (!err && pl[0] == cmd::kFaceSet) active = name;
                Bytes r = {err, pl[0]};
                Append(r, Bytes(pl.begin() + 1, pl.end()));
                Send(EncodeV3(c, seq, r));
            }
            return true;
        }
        if (b.size() >= 2 && b[0] == 0xD1) {
            switch (b[1]) {
                case d1::kFileInfo: Send({0xD1, d1::kFileInfo, 0}); break;
                case d1::kStart:
                    expect = GetU32LE(&b[3]);
                    wire.assign(b.begin() + 8, b.end());
                    rx.clear();
                    Send({0xD1, d1::kStart, 0});
                    break;
                case d1::kBatch: Send({0xD1, d1::kBatch, 0}); break;
                case d1::kData: rx.insert(rx.end(), b.begin() + 3, b.end()); break;
                case d1::kEnd: {
                    bool ok = rx.size() == expect && GetU32LE(&b[2]) == d1::Sum32(rx);
                    if (ok) faces.push_back(wire.substr(0, wire.size() - 3));  // "X.iwf.lz" -> "X.iwf"
                    Send({0xD1, d1::kEnd, uint8_t(ok ? 0 : 1)});
                    break;
                }
            }
        }
        return true;
    }
    int Mtu() const override { return 185; }
    bool Connected() const override { return true; }
    void Send(const Bytes& f) {  // 20-byte notifications, like a small-MTU link
        if (f[0] == 0x33)
            for (auto& p : SplitV3(f, 20)) s->OnNotify(p);
        else
            s->OnNotify(f);
    }
};

static void WaitIdle(WatchSession& s) {
    for (int i = 0; i < 500; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!s.Status().busy) return;
    }
}

static void TestSession() {
    FakeWatch w;
    std::vector<std::string> log;
    WatchSession s(w, [&](const std::string& m) { log.push_back(m); });
    w.s = &s;

    s.Post("list", [](WatchSession& x) { x.ListFaces(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WaitIdle(s);
    auto st = s.Status();
    CHECK(st.facesKnown && st.faces.size() == 2 && st.lastError.empty());

    Bytes archive = BuildIwfArchive({{"iwf.json", Sample(30000, 3)}});
    auto up = PrepareFace("IceGrid.zip.iwf", archive);  // a name already on the watch: must be replaced
    up.name = "IceGrid.iwf";
    s.Post("install", [&](WatchSession& x) { x.InstallFace(up.name, up.lz, up.originalSize); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WaitIdle(s);
    st = s.Status();
    CHECK(st.lastError.empty());
    CHECK(w.active == "IceGrid.iwf");
    CHECK(std::count(w.faces.begin(), w.faces.end(), "IceGrid.iwf") == 1);  // replaced, not duplicated
    CHECK(w.rx == up.lz);
    if (!st.lastError.empty()) std::printf("  session error: %s\n", st.lastError.c_str());

    s.Post("delete", [](WatchSession& x) { x.FaceCommand(cmd::kFaceDelete, "nope.iwf"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WaitIdle(s);
    CHECK(!s.Status().lastError.empty());  // the watch's refusal surfaces
}

// ---- framing of long frames: continuation pieces carry an extra 0x33
static void TestSplit() {
    Bytes pl(300);
    for (size_t i = 0; i < pl.size(); i++) pl[i] = uint8_t(i % 3 ? 0x33 : i);  // lots of 0x33 inside
    Bytes f = EncodeV3(4, 9, pl);
    auto parts = SplitV3(f, 20);
    CHECK(parts.size() > 10 && parts[0].size() == 20 && parts[1][0] == 0x33 && parts[1].size() == 20);
    size_t sum = 0;
    for (auto& p : parts) sum += p.size();
    CHECK(sum == f.size() + parts.size() - 1);
    FrameAssembler a;
    std::vector<Incoming> out;
    for (auto& p : parts) a.Feed(p, [&](Incoming&& i) { out.push_back(std::move(i)); });
    CHECK(out.size() == 1 && out[0].crcOk && out[0].frame.payload == pl);
    CHECK(SplitV3(EncodeV3(6, 1, {}), 244).size() == 1);
}

static health::Reply ReplyOf(const char* frameHex) {
    Bytes f = FromHex(frameHex);
    FrameAssembler a;
    std::vector<Incoming> out;
    a.Feed(f, [&](Incoming&& i) { out.push_back(std::move(i)); });
    CHECK(out.size() == 1 && out[0].crcOk);
    auto r = out.empty() ? std::nullopt : health::ParseReply(out[0].frame.payload);
    CHECK(r.has_value());
    return r ? *r : health::Reply{};
}

// Sleep 2026-12-11 as realme Link parsed it: 474 min, 32 stages (the log cut the frame, so the
// data part is rebuilt from realme Link's own stage list).
static Bytes SleepPayload() {
    Bytes p = FromHex("00 09 00 00 00 20 00 2B 00 40 00 00 00 00");
    Append(p, FromHex("00 01 EA 07 0C 0B 03 1B EA 07 0C 0B 0B 15 DA 01 17 00 E6 00 69 00 74 00 04 0D 0B 04 64 5A 20 00 00 41 00 00 01 1E 78 00 78 56 34"));
    const int st[32][2] = {{2, 11}, {3, 22}, {4, 9},  {2, 16}, {3, 3},  {1, 5},  {3, 47}, {4, 10}, {2, 26}, {3, 44}, {4, 10},
                           {2, 21}, {4, 18}, {2, 28}, {4, 9},  {2, 21}, {4, 10}, {2, 9},  {4, 14}, {2, 26}, {4, 9},  {2, 21},
                           {4, 6},  {2, 23}, {4, 3},  {1, 3},  {4, 7},  {2, 9},  {1, 5},  {2, 15}, {1, 10}, {2, 4}};
    for (auto& s : st) {
        p.push_back(uint8_t(s[0]));
        p.push_back(uint8_t(s[1]));
    }
    return p;
}

static void TestHealth() {
    auto sleep = health::ParseReply(SleepPayload());
    CHECK(sleep && sleep->items == 32 && sleep->head.size() == 43 && sleep->data.size() == 64);
    if (sleep) {
        CHECK(health::DateOf(*sleep) == "2026-12-11");
        auto j = health::Decode(*sleep);
        CHECK(j["total"] == 474 && j["fellAsleep"] == "03:27" && j["wokeUp"] == "11:21");
        CHECK(j["stages"].size() == 32 && j["awake"] == 23 && j["light"] == 230);
        CHECK(j["awake"].get<int>() + j["light"].get<int>() + j["deep"].get<int>() + j["rem"].get<int>() == 474);
    }
    // heart rate 2026-12-12 00:27: starts 00:03:08, 255-second gap markers between samples
    auto hr = ReplyOf("33 DA AD DA AD 01 56 00 04 00 BE 00 00 03 01 00 00 09 00 2B 00 12 00 00 00 00 EA 07 0C 0C BC 00 00 00 01 44 59 14 00 6A 00 00 7C 00 00 8E 00 00 A0 00 00 12 00 00 00 00 00 64 5F 00 00 00 00 00 00 00 00 00 00 00 64 FF 00 4F 64 FF 00 52 64 FF 00 47 63 FF 00 60 5F 08 D5");
    CHECK(health::DateOf(hr) == "2026-12-12");
    auto hj = health::Decode(hr);
    CHECK(hj["samples"].size() == 5 && hj["samples"][0] == nlohmann::json({188, 100}) && hj["samples"][4] == nlohmann::json({1536, 95}));
    // daily activity 2026-12-10 05:01: header totals equal the sum of the 15-minute items
    auto act = ReplyOf("33 DA AD DA AD 01 0F 01 04 00 12 00 00 08 01 00 00 15 00 24 00 D2 00 00 00 00 00 EA 07 0C 0A 00 00 0F 11 00 00 00 52 02 00 00 0B 00 00 00 00 00 00 00 15 00 79 00 00 00 00 00 00 00 00 00 00 00 00 00 03 00 00 00 1B 00 00 00 00 00 08 00 00 00 1F 00 00 00 00 00 08 00 00 00 20 00 00 00 00 00 07 00 00 00 1E 00 00 00 00 00 04 00 00 00 1C 00 00 00 00 00 03 00 00 00 1A 00 00 00 00 00 02 00 00 00 1A 00 00 00 00 00 03 00 00 00 1B 00 00 00 00 00 04 00 00 00 1B 00 00 00 00 00 07 00 00 00 1F 00 00 00 00 00 08 00 00 00 1F 00 00 00 00 00 06 00 00 00 1E 00 00 00 00 00 05 00 00 00 1C 00 00 0A 00 00 0A 00 04 00 22 00 00 00 00 00 07 00 00 00 1F 00 00 00 00 00 08 00 00 00 1F 00 00 00 00 00 06 00 00 00 1C 00 00 00 00 00 04 00 00 00 1C 00 00 07 00 00 07 00 07 00 1E 00 00 00 00 00 0A 00 00 00 22 00 00 00 00 00 01 00 00 00 04 00 67 31");
    auto aj = health::Decode(act);
    CHECK(health::DateOf(act) == "2026-12-10" && aj["steps"] == 17 && aj["kcal"] == 121 && aj["distance"] == 11 && aj["interval"] == 15);
    int steps = 0, kcal = 0, dist = 0;
    for (auto& it : aj["items"]) {
        steps += it[1].get<int>();
        kcal += it[2].get<int>();
        dist += it[3].get<int>();
    }
    CHECK(aj["items"].size() == 21 && steps == 17 && kcal == 121 && dist == 11);
    // HRV 2026-12-11: 15 items from 00:52, hourly, two 255-minute gap markers
    auto hrv = ReplyOf("33 DA AD DA AD 01 4D 00 04 00 20 00 00 11 01 00 00 0F 00 16 00 1E 00 00 00 00 EA 07 0C 0B 34 00 00 00 1E 00 00 00 00 00 00 00 00 00 00 00 00 00 00 4A 3D 90 3D 51 3D 47 3D 42 3D 46 3D 43 41 5B 3E 30 3D 2D 3D 62 FF 00 FF 00 1A 3E 3D 43 FE 9B");
    auto vj = health::Decode(hrv);
    CHECK(hrv.items == 15 && vj["start"] == 52 && vj["samples"].size() == 13);
    CHECK(vj["samples"][0] == nlohmann::json({52, 74}) && vj["samples"][1] == nlohmann::json({113, 144}));
    // SpO2 2026-12-11: one reading, 96 %
    auto o2 = ReplyOf("33 DA AD DA AD 01 28 00 04 00 0A 00 00 01 01 00 00 01 00 0D 00 02 00 00 00 00 EA 07 0C 0B B8 00 00 00 01 02 00 00 00 00 60 A3 09");
    auto oj = health::Decode(o2);
    CHECK(oj["samples"].size() == 1 && oj["samples"][0][1] == 96 && oj["start"] == 184);
    // stop reply: "an older day is waiting"
    auto stop = health::ParseReply(FromHex("01 02 01 00 00 01 00 11 00 00 00 00 00 01"));
    CHECK(stop && stop->more && stop->items == 1);

    // store: two types land in the same day file; days list
    auto dir = std::filesystem::temp_directory_path() / "lunalink_health_test";
    std::filesystem::remove_all(dir);
    health::Store store(dir.string());
    store.Put(*sleep);
    store.Put(o2);
    store.Put(act);
    auto day = store.Load("2026-12-11");
    CHECK(day.contains("sleep") && day.contains("spo2") && day["raw"].contains("09"));
    CHECK(store.Days() == std::vector<std::string>({"2026-12-10", "2026-12-11"}));
    std::filesystem::remove_all(dir);
}

static void TestV2() {
    auto d = ParseDeviceInfo(FromHex("02 01 D3 1F 01 01 00 51 01 00 01 00 5A 01 02 03 06 00 00 01"));
    CHECK(d && d->id == 0x1FD3 && d->battery == 81 && d->firmware == 1 && d->batteryState == 0);
    // realme Link, Thursday 2026-12-10 05:01:31, UTC+1
    CHECK(SetTimeCommand(2026, 12, 10, 5, 1, 31, 3, 60) == FromHex("03 01 EA 07 0C 0A 05 01 1F 03 00 00 00 00 64 00"));
    Bytes neg = SetTimeCommand(2026, 1, 1, 0, 0, 0, 3, -330);
    CHECK(int16_t(GetU16LE(&neg[14])) == -530);
}

static void TestSessionHealth() {
    FakeWatch w;
    WatchSession s(w, [](const std::string&) {});
    w.s = &s;
    w.health[health::Sleep] = {SleepPayload()};
    Bytes older = SleepPayload();
    older[14 + 11] = 10;  // woke up a day earlier
    w.health[health::Sleep].push_back(older);
    std::vector<health::Reply> got;
    s.Post("sync", [&](WatchSession& x) {
        x.ReadDeviceInfo();
        x.SetTime();
        x.SyncHealth([&](const health::Reply& r) { got.push_back(r); });
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WaitIdle(s);
    auto st = s.Status();
    if (!st.lastError.empty()) std::printf("  session error: %s\n", st.lastError.c_str());
    CHECK(st.lastError.empty() && st.battery == 81 && !st.lastSync.empty());
    CHECK(w.timeCmd.size() == 16);
    CHECK(got.size() == 2 && health::DateOf(got[0]) == "2026-12-11" && health::DateOf(got[1]) == "2026-12-10");
}

// ---- music: the now-playing frame realme Link sent (2026-12-13 19:10:09) and the watch's buttons
static void TestMusic() {
    music::NowPlaying n;
    n.state = music::Playing;
    n.durationS = 186;
    n.title = "Radioactive";
    n.artist = "Imagine Dragons";
    n.maxVolume = 30;
    n.volume = 2;
    Bytes want = FromHex(
        "33 DA AD DA AD 01 96 00 0A 00 DC 00 01 00 00 BA 00 0B 00 52 61 64 69 6F 61 63 74 69 76 65 00 00 00 00 00 00 00 00 00 "
        "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
        "00 00 00 00 00 1E 02 0F 00 49 6D 61 67 69 6E 65 20 44 72 61 67 6F 6E 73 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
        "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 93 C8");
    CHECK(EncodeV3(music::kCmdInfo, 0xDC, music::InfoPayload(n)) == want);
    CHECK(music::InfoPayload(n).size() == 139);
    n.title = std::string(70, 'a') + "\xC4\x99";  // too long: cut, never inside a character
    CHECK(music::InfoPayload(n)[5] == 64);
    CHECK(music::Utf8Cut("a\xC4\x99", 2) == "a");
    CHECK(music::Switch(true) == FromHex("06 01 00 00 00 00") && music::Switch(false) == FromHex("06 01 01 00 00 00"));
    auto next = music::ParseEvent(FromHex("07 01 05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"));
    CHECK(next && next->key == music::Key::Next);
    auto vol = music::ParseEvent(FromHex("07 01 0F 64 00"));
    CHECK(vol && vol->key == music::Key::Volume && vol->volumePercent == 100);
    CHECK(music::ParseEvent(FromHex("07 01 04"))->key == music::Key::Previous);
    CHECK(!music::ParseEvent(FromHex("07 40 5A")));
    CHECK(music::ParseEvent(FromHex("07 01 06"))->key == music::Key::Shutter);
    CHECK(music::ParseEvent(FromHex("07 01 0A"))->key == music::Key::OpenCamera);
    CHECK(music::ParseEvent(FromHex("07 01 0B"))->key == music::Key::CloseCamera);
    CHECK(!music::ParseEvent(FromHex("07 01 1F")));
    CHECK(music::CameraReady(true) == FromHex("06 02 00 00 00 00"));
}

// ---- assistant: text frames realme Link sent (2026-12-13 19:07) and a voice recording through mSBC
static void TestAssistant() {
    auto q = ai::TextPayloads(ai::Question, ai::Partial, "Ej we\xC5\xBA wyszu");
    CHECK(q.size() == 1 && EncodeV3(ai::kCmdText, 0x94, q[0]) ==
                               FromHex("33 DA AD DA AD 01 2D 00 20 00 94 00 00 00 01 01 01 0D 00 00 00 00 00 01 00 00 00 00 00 00 00 00 00 "
                                       "45 6A 20 77 65 C5 BA 20 77 79 73 7A 75 EB C3"));
    auto a = ai::TextPayloads(ai::Answer, ai::None, "Jasne, czego szukasz? Podaj mi prosz\xC4\x99 wi\xC4\x99" "cej szczeg\xC3\xB3\xC5\x82\xC3\xB3w.");
    CHECK(a.size() == 1 && EncodeV3(ai::kCmdText, 0x9C, a[0]) ==
                               FromHex("33 DA AD DA AD 01 5D 00 20 00 9C 00 00 00 02 01 01 3D 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
                                       "4A 61 73 6E 65 2C 20 63 7A 65 67 6F 20 73 7A 75 6B 61 73 7A 3F 20 50 6F 64 61 6A 20 6D 69 20 70 72 "
                                       "6F 73 7A C4 99 20 77 69 C4 99 63 65 6A 20 73 7A 63 7A 65 67 C3 B3 C5 82 C3 B3 77 2E CE 97"));
    auto longA = ai::TextPayloads(ai::Answer, ai::None, std::string(400, 'x'));
    CHECK(ai::AnswerAudio("Jasne, czego szukasz? Podaj mi prosz\xC4\x99 wi\xC4\x99" "cej szczeg\xC3\xB3\xC5\x82\xC3\xB3w.") ==
          FromHex("06 70 00 05 00"));
    CHECK(longA.size() == 3 && longA[2][3] == 3 && longA[2][4] == 3 && GetU16LE(&longA[2][5]) == 40);

    // a 1 kHz tone, encoded the way the watch does (mSBC), sent 4 frames a packet, one packet lost
    std::vector<int16_t> tone(120 * 40);
    for (size_t i = 0; i < tone.size(); i++) tone[i] = int16_t(8000 * std::sin(2 * 3.14159265 * 1000 * double(i) / 16000));
    msbc* enc = msbc_new();
    std::vector<Bytes> frames;
    for (size_t o = 0; o < tone.size(); o += 120) {
        Bytes f(MSBC_FRAME_SIZE);
        CHECK(msbc_encode(enc, &tone[o], f.data()) == 0);
        frames.push_back(f);
    }
    msbc_free(enc);
    ai::Voice v;
    std::vector<Bytes> replies;
    CHECK(v.OnMessage(FromHex("07 70 02 00"), replies) == ai::Voice::Event::Opened);
    CHECK(v.OnMessage(FromHex("11 01 01 00"), replies) == ai::Voice::Event::Started);
    for (size_t p = 0; p < frames.size() / 4; p++) {
        if (p == 3) continue;  // lost on the air
        Bytes pkt = {0x11, 0x02, uint8_t(p)};
        PutU16LE(pkt, 4 * MSBC_FRAME_SIZE);
        for (size_t k = 0; k < 4; k++) Append(pkt, frames[p * 4 + k]);
        CHECK(v.OnMessage(pkt, replies) == ai::Voice::Event::None);
    }
    CHECK(v.OnMessage(FromHex("07 71 02"), replies) == ai::Voice::Event::None);
    CHECK(v.OnMessage(FromHex("11 03 FD 01"), replies) == ai::Voice::Event::Ended);
    CHECK(v.OnMessage(FromHex("11 03 FD 01"), replies) == ai::Voice::Event::None);
    CHECK(replies == std::vector<Bytes>({FromHex("07 70 00 00 00 00 00"), FromHex("11 01 01"), FromHex("07 71"), FromHex("11 03 01"),
                                         FromHex("11 03 04")}));
    CHECK(v.LostPackets() == 1 && v.Pcm().size() == tone.size());
    // the decoded tone matches the original (after the codec delay), away from the concealed packet
    double err = 0, ref = 0;
    const int delay = 73;  // SBC encoder + decoder delay at 8 subbands, in samples
    for (size_t i = 120 * 20; i < tone.size() - delay; i++) {
        double d = double(v.Pcm()[i + delay]) - tone[i];
        err += d * d;
        ref += double(tone[i]) * tone[i];
    }
    CHECK(err < ref * 0.05);
    if (!(err < ref * 0.05)) std::printf("  tone error ratio %.3f\n", err / ref);
    Bytes wav = ai::Wav(v.Pcm());
    CHECK(wav.size() == 44 + v.Pcm().size() * 2 && GetU32LE(&wav[24]) == 16000);
}

// ---- assistant backends: requests and replies, with a fake network
static Bytes B(const std::string& s) { return Bytes(s.begin(), s.end()); }

static void TestAssistantBackends() {
    using namespace assistant;
    CHECK(Base64(B("Man")) == "TWFu" && Base64(B("Ma")) == "TWE=" && Base64(B("M")) == "TQ==" && Base64({}) == "");
    CHECK(ForWatch("## Hi\n**bold** and `code`\n\n\n\nend  ") == "Hi\nbold and code\n\nend");

    Config c;
    c.speech = c.answer = Provider::Gemini;
    c.geminiKey = "gk";
    c.openaiKey = "ok";
    c.claudeKey = "ck";
    CHECK(Config::FromJson(c.ToJson()).ToJson() == c.ToJson());
    Bytes wav = ai::Wav(std::vector<int16_t>(160, 0));
    std::vector<HttpRequest> sent;
    std::vector<std::string> replies;
    Http fake = [&](const HttpRequest& r) {
        sent.push_back(r);
        HttpResponse out;
        out.status = 200;
        std::string body = replies.empty() ? "{}" : replies.front();
        if (!replies.empty()) replies.erase(replies.begin());
        out.body = B(body);
        return out;
    };
    Assistant a;
    std::vector<Turn> hist;

    // Gemini hears and answers in one call
    replies = {R"({"candidates":[{"content":{"parts":[{"text":"{\"question\":\"Która godzina?\",\"answer\":\"Jest **19:30**.\"}"}]}}]})"};
    Result r = a.Ask(c, wav, hist, fake, "2026-12-13 19:30");
    CHECK(r.error.empty() && r.question == "Która godzina?" && r.answer == "Jest 19:30.");
    CHECK(sent.size() == 1 && sent[0].url.find("models/gemini-3.5-flash:generateContent") != std::string::npos);
    {
        auto j = nlohmann::json::parse(sent[0].body.begin(), sent[0].body.end());
        CHECK(j["contents"][0]["parts"][0]["inline_data"]["data"] == Base64(wav));
        CHECK(j["systemInstruction"]["parts"][0]["text"].get<std::string>().find("2026-12-13 19:30") != std::string::npos);
        CHECK(j["generationConfig"]["responseMimeType"] == "application/json");
        CHECK(sent[0].headers[1].second == "gk");
    }
    CHECK(hist.size() == 1);

    // OpenAI hears, Claude answers, with the earlier turn as context
    c.speech = Provider::OpenAI;
    c.answer = Provider::Claude;
    sent.clear();
    replies = {R"({"text":"A jutro?"})", R"({"content":[{"type":"text","text":"Jutro też."}]})"};
    r = a.Ask(c, wav, hist, fake, "");
    CHECK(r.error.empty() && r.question == "A jutro?" && r.answer == "Jutro też.");
    CHECK(sent.size() == 2 && sent[0].url == "https://api.openai.com/v1/audio/transcriptions" &&
          sent[1].url == "https://api.anthropic.com/v1/messages");
    {
        std::string body(sent[0].body.begin(), sent[0].body.end());
        CHECK(body.find("gpt-4o-mini-transcribe") != std::string::npos && body.find("RIFF") != std::string::npos);
        auto j = nlohmann::json::parse(sent[1].body.begin(), sent[1].body.end());
        CHECK(j["messages"].size() == 3 && j["messages"][0]["content"] == "Która godzina?" && j["messages"][2]["content"] == "A jutro?");
    }
    CHECK(hist.size() == 2);

    // OpenAI answers a typed question; errors come back readable
    c.answer = Provider::OpenAI;
    replies = {R"({"choices":[{"message":{"content":"Tak."}}]})"};
    r = a.AskText(c, "Czy?", hist, fake, "");
    CHECK(r.answer == "Tak.");
    Http failing = [](const HttpRequest&) {
        HttpResponse o;
        o.status = 401;
        std::string b = R"({"error":{"message":"Incorrect API key"}})";
        o.body.assign(b.begin(), b.end());
        return o;
    };
    r = a.AskText(c, "Czy?", hist, failing, "");
    CHECK(r.answer.empty() && r.error == "HTTP 401: Incorrect API key");
    replies = {R"({"text":""})"};
    r = a.Ask(c, wav, hist, fake, "");
    CHECK(r.error == "nothing was heard");

    // Groq: OpenAI's shape at its own address, with its key and models
    c.speech = c.answer = Provider::Groq;
    c.groqKey = "qk";
    sent.clear();
    replies = {R"({"text":"Hej"})", R"({"choices":[{"message":{"content":"Cześć!"}}]})"};
    r = a.Ask(c, wav, hist, fake, "");
    CHECK(r.answer == "Cześć!" && sent.size() == 2 && sent[0].url == "https://api.groq.com/openai/v1/audio/transcriptions" &&
          sent[1].url == "https://api.groq.com/openai/v1/chat/completions" && sent[1].headers[1].second == "Bearer qk");
    {
        std::string body(sent[0].body.begin(), sent[0].body.end());
        auto j = nlohmann::json::parse(sent[1].body.begin(), sent[1].body.end());
        CHECK(body.find("whisper-large-v3-turbo") != std::string::npos && body.find("name=\"language\"\r\n\r\npl") != std::string::npos &&
              j["model"] == "openai/gpt-oss-120b");
    }
    // a retired model: the list of models is read and a fitting one answers instead
    sent.clear();
    Http retiring = [&](const HttpRequest& q) {
        sent.push_back(q);
        HttpResponse o;
        std::string b;
        if (q.get) {
            o.status = 200;
            b = R"({"data":[{"id":"whisper-large-v3"},{"id":"llama-guard-4"},{"id":"meta-llama/llama-4-maverick"},{"id":"qwen/qwen3-32b"}]})";
        } else if (nlohmann::json::parse(q.body.begin(), q.body.end())["model"] == "openai/gpt-oss-120b") {
            o.status = 404;
            b = R"({"error":{"message":"The model `openai/gpt-oss-120b` does not exist"}})";
        } else {
            o.status = 200;
            b = R"({"choices":[{"message":{"content":"Jestem."}}]})";
        }
        o.body.assign(b.begin(), b.end());
        return o;
    };
    r = a.AskText(c, "Jesteś?", hist, retiring, "");
    CHECK(r.answer == "Jestem." && r.newModel == "meta-llama/llama-4-maverick" && sent.size() == 3 && sent[1].get &&
          sent[1].url == "https://api.groq.com/openai/v1/models");
}

// ---- previews: a face archive's preview decodes back to its pixels (all three picture formats)
static void TestPreview() {
    const int w = 6, h = 4;
    std::vector<uint8_t> rgba(w * h * 4);
    for (int i = 0; i < w * h; i++) {
        rgba[i * 4] = uint8_t(i * 10);
        rgba[i * 4 + 1] = uint8_t(255 - i * 8);
        rgba[i * 4 + 2] = uint8_t(i * 3);
        rgba[i * 4 + 3] = uint8_t(i * 11);
    }
    for (const char* name : {"preview_24bit", "bkground", "plain"}) {
        bool alpha = std::string(name) != "plain";
        Bytes enc = EncodePictureForTest(name, rgba.data(), w, h, alpha);
        Picture p;
        CHECK(DecodePicture(enc, p) && p.w == w && p.h == h);
        bool close = true;
        for (int i = 0; i < w * h && close; i++) {
            for (int c = 0; c < 3; c++) close &= std::abs(int(p.rgba[i * 4 + c]) - rgba[i * 4 + c]) <= 8;
            if (alpha) close &= std::abs(int(p.rgba[i * 4 + 3]) - rgba[i * 4 + 3]) <= 17;
        }
        CHECK(close);
        if (!close) std::printf("  picture %s differs\n", name);
    }
    std::string json = R"({"preview":"preview_24bit"})";
    Bytes arch = BuildIwfArchive({{"iwf.json", Bytes(json.begin(), json.end())},
                                  {"preview_24bit", EncodePictureForTest("preview_24bit", rgba.data(), w, h, true)}});
    Picture p;
    CHECK(FacePreview(arch, p) && p.w == w);
    CHECK(PrepareFace("x.iwf", arch).archive == arch);
}

static Bytes ReadFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void TestWeather() {
    // realme Link, 2026-12-13 07:19: its payload (the place renamed), rebuilt from its values
    weather::Weather w;
    w.city = "Miasto";
    w.month = 12; w.day = 13; w.hour = 7; w.minute = 19; w.second = 12; w.weekday = 0;
    w.code = 1; w.now = -2; w.max = -1; w.min = -5; w.humidity = 75; w.uv = 0; w.wind = 8;
    w.sunriseH = 7; w.sunriseM = 54; w.sunsetH = 15; w.sunsetM = 38;
    int days[5][3] = {{2, -1, -5}, {0x12, 4, 3}, {3, 7, 1}, {2, 5, 1}, {2, 5, 2}};
    for (auto& d : days) w.days.push_back({d[0], d[1], d[2]});
    Bytes want = FromHex("03 0C 0D 07 13 0C 00 01 62 63 5F 00 00 00 00 4B 00 02 01 30 07 09 08 00 00 00 00 00 00 00 00 00 07 36 0F 26 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 4B 00 08 07 36 0F 26 02 63 5F 12 68 67 03 6B 65 02 69 65 02 69 66 00 00 00 00 00 00 02 00 00 00 00 00 00 00 00 00 06 4D 69 61 73 74 6F 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 02 63 5F 12 68 67 03 6B 65 02 69 65 02 69 66 00 00 00 00 00 00 4D 69 61 73 74 6F");
    CHECK(weather::Payload(w) == want);

    // Open-Meteo's reply
    std::string reply = R"({"current":{"time":"2026-12-14T00:15","temperature_2m":-0.6,"relative_humidity_2m":91,
        "weather_code":71,"wind_speed_10m":11.2,"is_day":0},
        "daily":{"time":["2026-12-14","2026-12-15","2026-12-16"],"weather_code":[73,3,0],
        "temperature_2m_max":[1.4,2.6,3.1],"temperature_2m_min":[-2.2,-0.5,-3.0],
        "sunrise":["2026-12-14T07:55","2026-12-15T07:56","2026-12-16T07:57"],
        "sunset":["2026-12-14T15:38","2026-12-15T15:38","2026-12-16T15:38"],"uv_index_max":[0.4,0.6,0.5]}})";
    weather::Weather f;
    std::string error;
    CHECK(weather::ParseForecast(Bytes(reply.begin(), reply.end()), f, error));
    CHECK(f.month == 12 && f.day == 14 && f.hour == 0 && f.minute == 15 && f.weekday == 1);
    CHECK(f.now == -1 && f.max == 1 && f.min == -2 && f.humidity == 91 && f.wind == 11 && f.code == 7);
    CHECK(f.sunriseH == 7 && f.sunriseM == 55 && f.sunsetH == 15 && f.sunsetM == 38);
    CHECK(f.days.size() == 2 && f.days[0].code == 3 && f.days[0].max == 3 && f.days[1].code == 1);
    f.city = "Kraków";
    CHECK(weather::Summary(f).find("Tuesday 2026-12-15") != std::string::npos);
    std::string geo = R"({"results":[{"name":"Kraków","latitude":50.06143,"longitude":19.93658}]})";
    double lat = 0, lon = 0;
    std::string name;
    CHECK(weather::ParseGeocode(Bytes(geo.begin(), geo.end()), lat, lon, name) && name == "Kraków" && lat > 50.0);
    CHECK(weather::GeocodeRequest("Kraków", "pl").url.find("name=Krak%C3%B3w") != std::string::npos);
}

static void TestMonitor() {
    // realme Link's frames (logs of 2026-12-14 and 2026-12-15), each from a setting changed there
    monitor::HeartRate h;
    h.monitoring = true; h.highAlert = false; h.lowAlert = false; h.high = 100; h.low = 40;
    CHECK(monitor::HeartRateCmd(h) == FromHex("03 63 AA 01 55 55 64 28 00 00 17 3B"));
    h.highAlert = true; h.lowAlert = true; h.high = 140; h.low = 45;
    CHECK(monitor::HeartRateCmd(h) == FromHex("03 63 AA 01 AA AA 8C 2D 00 00 17 3B"));
    CHECK(monitor::Spo2(true, true, 80) == FromHex("03 44 AA 00 00 17 3B AA 50 01"));
    CHECK(monitor::Spo2(true, false, 80) == FromHex("03 44 AA 00 00 17 3B 55 50 01"));
    monitor::Stress st{true, true, 9, 18, monitor::kEveryDay, 15};
    CHECK(monitor::StressCmd(st) == FromHex("03 45 AA 09 00 12 00 AA FE 0F 00 50 00 01 50"));
    // 11:00-17:00, every 30 min, Monday Tuesday Wednesday Friday Saturday
    st = {true, true, 11, 17, uint8_t(monitor::DayBit(0) | monitor::DayBit(1) | monitor::DayBit(2) | monitor::DayBit(4) | monitor::DayBit(5)), 30};
    CHECK(monitor::StressCmd(st) == FromHex("03 45 AA 0B 00 11 00 AA 6E 1E 00 50 00 01 50"));
    st.alert = false;
    CHECK(monitor::StressCmd(st) == FromHex("03 45 AA 0B 00 11 00 55 6E 1E 00 50 00 01 50"));
    monitor::Noise n{true, true, 84, 7, 19, monitor::kEveryDay, 15};
    CHECK(monitor::NoiseCmd(n) == FromHex("03 E5 AA 07 00 13 00 AA 54 00 FE 0F"));
    // 80 dB, 06:00-20:00, every 30 min, Monday Wednesday Thursday Saturday Sunday
    n = {true, true, 80, 6, 20, uint8_t(monitor::DayBit(0) | monitor::DayBit(2) | monitor::DayBit(3) | monitor::DayBit(5) | monitor::DayBit(6)), 30};
    CHECK(monitor::NoiseCmd(n) == FromHex("03 E5 AA 06 00 14 00 AA 50 00 DA 1E"));
    n.alert = false;
    CHECK(monitor::NoiseCmd(n) == FromHex("03 E5 AA 06 00 14 00 55 50 00 DA 1E"));
    monitor::Water w;  // realme Link's defaults, off
    w.every = 15;
    CHECK(monitor::WaterCmd(w) == FromHex("03 60 00 08 00 15 00 FE 0F 00 01 0C 00 0E 00"));
    // on, 10:00-23:00 every day but Friday, every hour, quiet 08:00-13:00
    w = {true, 10, 23, uint8_t(monitor::kEveryDay & ~monitor::DayBit(4)), 60, true, 8, 13};
    CHECK(monitor::WaterCmd(w) == FromHex("03 60 01 0A 00 17 00 DF 3C 00 01 08 00 0D 00"));
    monitor::Move mv{true, 8, 21, true};
    CHECK(monitor::MoveCmd(mv) == FromHex("03 47 01 64 00 08 00 15 00 FF 00 01 01 0C 00 0E 00"));
    CHECK(monitor::CycleReminderCmd({true, 3, 3, 20, 0}) == FromHex("03 42 03 03 14 00 03 03 03 AA AA"));
    CHECK(monitor::CycleReminderCmd({true, 1, 2, 19, 59}) == FromHex("03 42 01 02 13 3B 03 03 01 AA AA"));
    CHECK(monitor::CycleReminderCmd({false, 1, 2, 19, 59}) == FromHex("03 42 01 02 13 3B 03 03 01 55 55"));
    // profile, goals and cycle: the layout of realme Link's frames, with made-up values
    monitor::Profile pr{170, 70.5, true, 1990, 5, 20};
    CHECK(monitor::UserInfoCmd(pr, 0x6B000000) == FromHex("03 10 AA 8A 1B 01 C6 07 05 14 00 00 00 6B 01"));
    CHECK(monitor::Age(pr, 2026, 5, 19) == 35 && monitor::Age(pr, 2026, 5, 20) == 36);
    // 220 - 36 = 184: 60 % 110, 70 % 128, 90 % 165, 50 % 92, 80 % 147
    CHECK(monitor::HeartZonesCmd(36) == FromHex("03 24 6E 80 A5 B8 5C 6E 80 93 A5 14 01 01 00 00 17 3B"));
    monitor::Goals go{12000, 450, 45, 12};
    CHECK(monitor::StepGoalCmd(go) == FromHex("03 03 00 E0 2E 00 00 00 00 00 00 00 00 0C 01"));
    CHECK(monitor::CalorieGoalCmd(go) == FromHex("03 43 C2 01 00 00 88 13 00 00 8C 0A 00 00 FA 00 0E 06 0C 00"));
    CHECK(monitor::CycleCmd({true, 6, 29, 2026, 3, 2}) == FromHex("03 41 AA 06 1D EA 07 03 02 0E 05 05 01 55"));
    CHECK(monitor::CycleCmd({false, 6, 29, 2026, 3, 2})[2] == 0x55);
    CHECK(monitor::UnitsCmd({}) == FromHex("03 11 01 01 01 4B 08 01 00 00 01 01 00 00 01"));
    CHECK(monitor::UnitsCmd({true, true, true}) == FromHex("03 11 02 02 02 4B 08 01 00 00 01 01 00 00 02"));
    CHECK(monitor::Accepted(FromHex("03 45 55"), FromHex("03 45 00 00 00")));
    CHECK(!monitor::Accepted(FromHex("03 45 55"), FromHex("03 45 01 00 00")));
}

static void TestExtras() {
    CHECK(extras::FindWatch(true) == FromHex("06 04 00 00 00 00"));
    CHECK(extras::FindPhone(FromHex("07 02 00 0F 00")) == std::optional<bool>(true));
    CHECK(extras::FindPhone(FromHex("07 02 01 0F 00")) == std::optional<bool>(false));
    auto sw = extras::ParseActivitySwitches(FromHex("02 EA 00 AA 55 55 AA AA AA AA 55 55 00 00"));
    CHECK(sw && (*sw)[0] && !(*sw)[1]);  // AA on: walking on, running off
    (*sw)[1] = true;
    CHECK(extras::SetActivitySwitches(*sw) == FromHex("03 49 AA AA 55 AA AA AA AA 55 55"));

    // realme Link's world clock with four cities (ids are realme's own; LunaLink numbers them)
    std::vector<extras::City> cities = {{"Warszawa", 60, 7, 39, 15, 23, 52.23, 21.01},
                                        {"Nowy Jork", -300, 7, 13, 16, 29, 40.71, -74.01},
                                        {"Tokio", 540, 6, 43, 16, 29, 35.69, 139.69},
                                        {"Hanoi", 420, 6, 25, 17, 17, 21.03, 105.85}};
    Bytes want = FromHex("00 04 3a 3c 00 00 00 08 57 61 72 73 7a 61 77 61 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 07 27 0f 17 01 35 08 01 67 14 00 00 00 00 00 00 c5 d4 fe ff ff 09 4e 6f 77 79 20 4a 6f 72 6b 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 07 0d 10 1d 02 e9 1c 01 e7 0f 00 00 00 00 00 00 27 1c 02 00 00 05 54 6f 6b 69 6f 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 06 2b 10 1d 01 8d 36 01 f0 0d 00 00 00 00 00 00 70 a4 01 00 00 05 48 61 6e 6f 69 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 06 19 11 11 01 57 29 01 37 08 00 00 00 00 00 00");
    Bytes got = extras::WorldClock(cities);
    CHECK(got.size() == want.size());
    // all but the id bytes (realme: 3A, C5, 27, 70) and the coordinates realme rounds differently
    for (size_t i = 0; i < 4; ++i) {
        size_t e = 2 + i * 82;
        CHECK(std::equal(got.begin() + e + 1, got.begin() + e + 70, want.begin() + e + 1));
    }

    // the sports list: read back, then written in realme Link's form
    auto sports = extras::ParseSports(FromHex("00 00 01 03 14 14 6e 30 03 31 03 bd 03 34 03 35 03 04 03 33 03 36 03 37 03 38 03 39 03 12 03 66 03 65 03 3a 03 68 03 08 03 6e 03 0d 03 0e 03 32 03 67 03 19 03 27 03 20 03 25 03 72 03 70 03 73 03 74 03 0f 03 76 03 7d 03 7e 03 7f 03 80 03 81 03 82 03 be 03 21 03 bf 03 06 03 b5 03 c8 03 c9 03 13 03 9b 03 9c 03 9d 03 9e 03 9f 03 c4 03 d0 03 a0 03 e0 03 c3 03 aa 03 ab 03 ac 03 ad 03 af 03 b0 03 ae 03 b3 03 98 03 99 03 9a 03 23 03 75 03 77 03 79 03 7a 03 7b 03 7c 03 83 03 4b 03 18 03 14 03 16 03 15 03 84 03 07 03 85 03 86 03 87 03 88 03 89 03 8a 03 1a 03 8b 03 8c 03 17 03 ff 03 e4 03 a1 03 a2 03 1b 03 a3 03 a5 03 a6 03 a4 03 a7 03 a8 03 b4 03 b6 03 b7 03 b8 03 c5 03 c0 03 c7 03"));
    CHECK(sports && sports->maxShown == 20 && sports->shown.size() == 20 && sports->shown[0] == 0x30);
    CHECK(sports->shown.size() + sports->hidden.size() == 0x6E);
    CHECK(std::string(extras::SportName(0x30)) == "Outdoor running");
}

static void TestExtras2() {
    // realme Link, 2026-12-14
    // made-up contacts in the captured layout: number length, number[15], name length, name[32]
    std::vector<extras::Contact> c = {{"Ala Kot", "+48123456789"}, {"Jan", "500600700"}};
    Bytes got = extras::Contacts(c);
    CHECK(got.size() == 5 + 2 * 49 && got[0] == 0x10 && got[1] == 0x01 && got[2] == 2 && got[4] == 2);
    CHECK(got[5] == 12 && std::string((const char*)&got[6], 12) == "+48123456789" && got[21] == 7);
    CHECK(std::string((const char*)&got[22], 7) == "Ala Kot" && got[54] == 9);
    Bytes q = FromHex("01 03 01 00 25 4E 61 20 73 70 6F 74 6B 61 6E 69 75 2E 20 4F 64 65 7A 77 C4 99 20 73 69 C4 99 20 70 C3 B3 C5 BA 6E 69 65 6A 2E 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 03 00 15 4F 64 64 7A 77 6F 6E 69 C4 99 20 70 C3 B3 C5 BA 6E 69 65 6A 2E 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 04 00 0F 4E 69 65 20 6D 6F 67 C4 99 20 74 65 72 61 7A 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00");
    std::vector<std::string> calls;
    for (size_t i = 2; i + 71 <= q.size(); i += 71) calls.push_back(std::string((const char*)&q[i + 3], q[i + 2]));
    Bytes qg = extras::QuickReplies(1, calls);
    CHECK(qg.size() == q.size() && qg[0] == 1 && qg[1] == 3);
    for (size_t i = 0; i < 3; ++i) CHECK(std::equal(qg.begin() + 4 + 71 * i, qg.begin() + 2 + 71 * (i + 1), q.begin() + 4 + 71 * i));
    extras::Reminder r;
    r.id = 2; r.year = 2026; r.month = 12; r.day = 18; r.hour = 1; r.minute = 48; r.repeat = 1; r.title = "hejka1";
    CHECK(extras::ReminderCmd(r, false) == FromHex("00 01 01 02 00 00 00 EA 07 0C 12 01 30 00 01 01 02 06 06 68 65 6A 6B 61 31 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 68 65 6A 6B 61 31 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00"));
    auto apps = extras::ParseApps(FromHex("02 03 00 01 00 00 00 00 00 00 00 00 00 00 00 00 A0 00 BE 6B 51 00 0F 60 03 00 03 00 00 00 00 00 00 00 00 00 00 2C 00 00 00 BB 87 08 00 0E 05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 63 6F 6D 2E 78 66 61 69 74 68 2E 6D 61 70 31 2E 31 2E 38 24 04 00 00 F1 70 09 00 17 05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 63 6F 6D 2E 74 69 63 6B 74 69 63 6B 2E 74 61 73 6B 2E 77 61 74 63 68 31 2E 30 2E 36 09 00 00 00 96 9B 3C 00 15 05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 63 6F 6D 2E 78 66 61 69 74 68 2E 77 68 61 63 6B 61 6D 6F 6C 65 31 2E 30 2E 38"));
    CHECK(apps.size() == 3 && apps[0].package == "com.xfaith.map" && apps[0].version == "1.1.8" && apps[0].size == 559035);
    CHECK(apps[2].package == "com.xfaith.whackamole");
    // a notification in realme Link's layout (made-up title and text; the captured header was
    // 01 01 00 01 BC 07 | 03 00 00 00 | 02 00 00 00 | 04 00 | 01 08 08 | "WhatsApp" title text)
    Bytes nb = extras::Notification(extras::AppId("com.whatsapp"), 3, "WhatsApp", "Al", "Hej!");
    CHECK(nb == FromHex("01 01 00 01 BC 07 03 00 00 00 02 00 00 00 04 00 01 08 08 "
                        "57 68 61 74 73 41 70 70 41 6C 48 65 6A 21"));
    CHECK(extras::UninstallApp("com.xfaith.game-2048") == FromHex("02 02 15 01 00 00 00 63 6F 6D 2E 78 66 61 69 74 68 2E 67 61 6D 65 2D 32 30 34 38 00"));
}

static void TestGlyphix() {
    // realme Link <-> Realme Watch S5, HCI snoop 2026-12-14 (frames without personal data)
    Bytes ack = FromHex("FC 00 0F D4 00 01 01 00 94 40 EC CD 71 28 CF");
    glyphix::Assembler a;
    auto fs = a.Push(ack);
    CHECK(fs.size() == 1 && fs[0].fromWatch && fs[0].id == 0x94 && fs[0].type == glyphix::Answer && fs[0].seq == 0xD4);
    CHECK(glyphix::Encode(fs[0]) == ack);

    Bytes q = FromHex("FC 00 5C D9 00 01 01 00 2B 14 65 78 65 63 5F 72 70 63 5F 6E 61 74 69 76 65 00 01 7B 55 05 61 70 70 49 64 "
                      "53 55 0E 63 6F 6D 2E 78 66 61 69 74 68 2E 72 70 63 55 06 70 61 72 61 6D 73 53 55 19 7B 22 6D 6F 64 75 6C 65 "
                      "22 3A 22 71 75 65 72 79 4E 65 74 77 6F 72 6B 22 7D 7D FF AF CF");
    fs = a.Push(Bytes(q.begin(), q.begin() + 40));  // in two pieces
    CHECK(fs.empty());
    fs = a.Push(Bytes(q.begin() + 40, q.end()));
    CHECK(fs.size() == 1 && fs[0].type == glyphix::Call);
    std::string name;
    Bytes args;
    CHECK(glyphix::SplitCall(fs[0].body, name, args) && name == "exec_rpc_native");
    auto j = glyphix::FromUbjson(args);
    CHECK(j["appId"] == "com.xfaith.rpc" && j["params"] == "{\"module\":\"queryNetwork\"}");

    // the phone's answer
    std::string ans = "{\"code\":200,\"msg\":\"\",\"data\":\"{\\\"netStatus\\\":true}\"}";
    glyphix::Frame r{0xB6, false, 0x2B, glyphix::Answer, Bytes(ans.begin(), ans.end())};
    CHECK(glyphix::Encode(r) == FromHex("FC 00 40 B6 00 01 00 01 2B 40 7B 22 63 6F 64 65 22 3A 32 30 30 2C 22 6D 73 67 22 3A 22 22 "
                                        "2C 22 64 61 74 61 22 3A 22 7B 5C 22 6E 65 74 53 74 61 74 75 73 5C 22 3A 74 72 75 65 7D 22 "
                                        "7D 2F AB CF"));

    // a message between apps, byte for byte
    std::string m = "{\"code\":200,\"msg\":\"\",\"data\":\"{\\\"code\\\":200,\\\"data\\\":false}\"}";
    Bytes body = glyphix::CallBody("exec_recv_message",
                                   glyphix::AppMessage("aa", "local.control", "topic", "com.xfaith.map-server-task-1",
                                                       Bytes(m.begin(), m.end()), 0x12229AC9));
    glyphix::Frame mf{0xE7, false, 0xBF, glyphix::Message, body};
    CHECK(glyphix::Encode(mf) == FromHex(
        "FC 01 07 E7 00 01 00 01 BF 10 65 78 65 63 5F 72 65 63 76 5F 6D 65 73 73 61 67 65 00 01 7B 55 04 66 72 6F 6D 53 55 "
        "02 61 61 55 02 74 6F 53 55 0D 6C 6F 63 61 6C 2E 63 6F 6E 74 72 6F 6C 55 04 62 6F 64 79 7B 55 03 74 61 67 53 55 05 "
        "74 6F 70 69 63 55 07 63 6F 6E 74 65 6E 74 7B 55 03 61 70 70 53 55 1C 63 6F 6D 2E 78 66 61 69 74 68 2E 6D 61 70 2D "
        "73 65 72 76 65 72 2D 74 61 73 6B 2D 31 55 08 63 6F 6D 70 72 65 73 73 46 55 03 6D 73 67 5B 24 55 23 55 3C 7B 22 63 "
        "6F 64 65 22 3A 32 30 30 2C 22 6D 73 67 22 3A 22 22 2C 22 64 61 74 61 22 3A 22 7B 5C 22 63 6F 64 65 5C 22 3A 32 30 "
        "30 2C 5C 22 64 61 74 61 5C 22 3A 66 61 6C 73 65 7D 22 7D 55 09 74 69 6D 65 73 74 61 6D 70 6C 12 22 9A C9 55 05 69 "
        "6E 64 65 78 55 3C 55 05 74 6F 74 61 6C 55 3C 55 0A 6F 72 69 67 69 6E 5F 6C 65 6E 55 3C 7D 7D 7D 5B AE CF"));
    auto back = glyphix::FromUbjson(Bytes(body.begin() + 19, body.end()));
    CHECK(back["body"]["content"]["msg"].is_binary() && back["to"] == "local.control");
    Bytes fr = glyphix::FetchResult(200, "application/json", "{}");
    size_t hl = size_t(fr[0]) << 8 | fr[1];
    CHECK(hl + 2 + 2 == fr.size() && fr[2] == '{' && fr[2 + hl - 1] == '}');
}

static void TestPgf() {
    // a made-up 256x256 "map": three colours in stripes
    std::vector<uint8_t> img(256 * 256 * 4);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) {
            uint8_t* p = &img[(y * 256 + x) * 4];
            int c = (x / 16 + y / 32) % 3;
            p[0] = c == 0 ? 0xF5 : c == 1 ? 0xB5 : 0x73;
            p[1] = c == 0 ? 0xF2 : c == 1 ? 0xD3 : 0xA7;
            p[2] = c == 0 ? 0xF0 : c == 1 ? 0x88 : 0x17;
            p[3] = 0xFF;
        }
    Bytes f = pgf::Encode(img.data(), 256, 256);
    // the captured header layout
    CHECK(f.size() > 46 && f[0] == 'P' && f[20] == 1 && f[24] == 0x1C && f[28] == 0x00 && f[29] == 0x01);
    CHECK(f[32] == 0x00 && f[33] == 0x01 && f[34] == 0x06 && f[35] == 0x01 && f[36] == 3 && f[38] == 12 && f[40] == 1);
    CHECK((f[42] | f[43] << 8 | f[44] << 16) == int(f.size() - 46));
    std::vector<uint8_t> back;
    int w = 0, h = 0;
    CHECK(pgf::Decode(f, back, w, h) && w == 256 && h == 256 && back == img);
}

static void TestMonitorFrames() {
    CHECK(extras::QuickRepliesOn(true) == Bytes({0x05, 0x07, 0xAA}));
}

static void TestMonitorAccepted() {
    CHECK(monitor::Accepted(monitor::Spo2(true, false, 90), {0x03, 0x44}));        // zeros cut
    CHECK(monitor::Accepted(monitor::Spo2(true, false, 90), {0x03, 0x44, 0x00, 0x00}));
    CHECK(monitor::Accepted(monitor::NoiseCmd({}), {0x03, 0xE5, 0x01}));
    {  // noise: the start is in seconds since midnight (realme Link logged 29518 for 08:11:58), steps in minutes
        health::Reply r;
        r.type = health::Noise;
        r.items = 2;
        r.head = FromHex("00 EA 07 0C 0F 08 12 3A 4E 73 00 00");
        r.data = FromHex("00 2E 05 35");
        auto d = health::Decode(r);
        CHECK(d["start"] == 491 && d["samples"][0][0] == 491 && d["samples"][1][0] == 496 && d["samples"][1][1] == 0x35);
    }            // as realme Link got
    CHECK(!monitor::Accepted(monitor::StressCmd({}), {0x03, 0x45, 0x01}));
    CHECK(!monitor::Accepted(monitor::StressCmd({}), {0x03, 0x44}));
}

static void TestMusicControl() {
    CHECK(music::Control(true) == Bytes({0x03, 0x2A, 0xAA, 0x55}));   // realme Link, 2026-12-13
    CHECK(music::Control(false) == Bytes({0x03, 0x2A, 0x55, 0x55}));
}

static void TestApps() {
    CHECK(d1::Md5Hex({}) == "d41d8cd98f00b204e9800998ecf8427e");
    std::string abc = "The quick brown fox jumps over the lazy dog";
    CHECK(d1::Md5Hex(Bytes(abc.begin(), abc.end())) == "9e107d9d372bb6826bd81d3542a419d6");
    Bytes end = d1::End(0x686881, "f37e0484faa7d412e27a91f7788fea7d");
    CHECK(end.size() == 134 && end[2] == 0x81 && end[3] == 0x68 && end[4] == 0x68 && end[6] == 'f' && end[38] == 0);
    // a made-up package header: magic, then the file table's paths
    Bytes app = {0xD9, 0xC8, 0xB2, 0xA1, 0x20, 0, 0x0C, 0, 3, 0};
    app.resize(32, 0);
    std::string paths = std::string("/com.example.demo/bundle.pkg") + '\0' + "/com.example.demo/icon.bin";
    app.insert(app.end(), paths.begin(), paths.end());
    app.resize(80, 0);
    CHECK(extras::AppPackageName(app) == "com.example.demo");
    app[0] = 0;
    CHECK(extras::AppPackageName(app).empty());
    Bytes start = d1::Start(60837, Comp::None, "com.example.demo.app");
    Bytes want = {0xD1, 0x01, 0xFF, 0xA5, 0xED, 0x00, 0x00, 0x00, 'c'};
    CHECK(Bytes(start.begin(), start.begin() + 9) == want);
}

static void TestMiniApp() {
    CHECK(miniapp::Fnv1a("app.js") == 0xB4F94375);      // as in the store's packages
    CHECK(miniapp::Fnv1a("i18n/zh-CN") == 0x39B9544E);
    std::string m = "{}";
    CHECK(miniapp::Crc16(Bytes{'1', '2', '3', '4', '5', '6', '7', '8', '9'}) == 0x4B37);
    // a made-up app
    miniapp::Texts texts = {{"title", "Cześć"}, {"app_name", "Demo"}};
    Bytes i18n = miniapp::WriteI18n(texts);
    CHECK(i18n[0] == 2 && i18n[2] == 8 && i18n[4] == 'a');  // sorted: app_name first
    auto back = miniapp::ReadI18n(i18n);
    CHECK(back.size() == 2 && back[1].second == "Cześć");
    Bytes bundle = miniapp::PackBundle({{"app.js", {1, 2, 3}}, {"i18n/default", i18n}, {"manifest.json", {9}}});
    CHECK(bundle[0] == 'C' && bundle[4] == 3);
    auto inner = miniapp::UnpackBundle(bundle);
    CHECK(inner.size() == 3 && inner[0].name == "manifest.json" && inner[1].name == "i18n/default" && inner[2].name == "app.js" && inner[2].data == Bytes({1, 2, 3}));
    Bytes app = miniapp::Pack("com.example.demo", {{"bundle.pkg", bundle}, {"icon.bin", {7, 7}}, {"manifest.json", Bytes(m.begin(), m.end())}});
    CHECK(extras::AppPackageName(app) == "com.example.demo");
    CHECK(app[16] == 88);  // name table: 3 names with their 0s
    Bytes body(app.begin() + 32, app.end());
    CHECK((app[10] | app[11] << 8) == miniapp::Crc16(body));
    std::string pkg;
    auto files = miniapp::Unpack(app, pkg);
    CHECK(pkg == "com.example.demo" && files.size() == 3 && files[0].data == bundle && files[1].data == Bytes({7, 7}));
    CHECK(miniapp::Pack(pkg, files) == app);

    // what the app library shows: the name from the texts when the bundle's manifest has none
    std::string outer = R"({"package":"com.example.demo","versionCode":7,"versionName":"1.2"})";
    Bytes man = {0xAE, 0xB5, 0x68, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 16, 0};
    std::string p = "com.example.demo";
    man.insert(man.end(), p.begin(), p.end());
    man.push_back(0);
    man.push_back(0);  // no name
    Bytes b2 = miniapp::PackBundle({{"manifest.json", man},
                                    {"i18n/default", miniapp::WriteI18n({{"app_name", "Demo"}})},
                                    {"i18n/pl-PL", miniapp::WriteI18n({{"app_name", "Demko"}})}});
    std::vector<uint8_t> rgba(4 * 4 * 4, 200);
    Bytes app2 = miniapp::Pack(p, {{"bundle.pkg", b2}, {"icon.bin", EncodePictureForTest("icon.bin", rgba.data(), 4, 4, true)},
                                   {"manifest.json", Bytes(outer.begin(), outer.end())}});
    miniapp::Info info;
    CHECK(miniapp::ReadInfo(app2, info, "pl-PL") && info.name == "Demko" && info.versionName == "1.2" && info.versionCode == 7);
    CHECK(info.iconW == 4 && info.icon.size() == 64);
    CHECK(miniapp::ReadInfo(app2, info, "de-DE") && info.name == "Demo");
}

static void TestMaps() {
    // ffi calls as realme Link sends them (tile 1/0/0, made up)
    std::string path = "/data/files/com.xfaith.map/tiles/google_map/1/0/0/normal.png";
    Bytes access = glyphix::FfiCall("access", {glyphix::FfiString(path)});
    Bytes want = {'f', 'f', 'i', 0, 1, 0x81, 6, 0, 'a', 'c', 'c', 'e', 's', 's', 0x81, uint8_t(path.size() + 1), 0};
    want.insert(want.end(), path.begin(), path.end());
    want.push_back(0);
    CHECK(access == want);
    Bytes open = glyphix::FfiCall("prefix_open", {glyphix::FfiString("d"), glyphix::FfiString("d/c"), glyphix::FfiInt(0x242)});
    Bytes tail = {0x04, 0x42, 0x02, 0x00, 0x00};
    CHECK(Bytes(open.end() - 5, open.end()) == tail);
    Bytes crc = glyphix::FfiCall("calc_file_crc32", {glyphix::FfiString("p"), glyphix::FfiOut(4)});
    Bytes out = {0xC1, 0x04, 0x00};
    CHECK(Bytes(crc.end() - 3, crc.end()) == out);
    Bytes data(20000, 7);
    Bytes w = glyphix::FfiCall("write_by_offset", {glyphix::FfiInt(1), glyphix::FfiInt(0x4DE6), glyphix::FfiBytes(Bytes(data.begin(), data.begin() + maps::kChunk))});
    Bytes head = {0x04, 1, 0, 0, 0, 0x04, 0xE6, 0x4D, 0, 0, 0x81, 0xE6, 0x4D};
    CHECK(Bytes(w.begin() + 23, w.begin() + 36) == head);
    int32_t r = 0;
    CHECK(glyphix::FfiResult({0x04, 0xFF, 0xFF, 0xFF, 0xFF}, r) && r == -1);
    CHECK(glyphix::FfiResult({0x04, 0xF6, 0xFF, 0xFF, 0xFF, 0xC1, 0x04, 0x00, 1, 2, 3, 4}, r) && r == -10);

    // a missTile request: params and args are UBJSON inside UBJSON
    nlohmann::json args = {{"tiles", nlohmann::json::array({{{"z", 3}, {"x", 4}, {"y", 2}}, {{"z", 3}, {"x", 5}, {"y", 2}}})},
                           {"tileType", 1}, {"provider", "google_map"}, {"language", "pl-PL"}, {"key", "x"}};
    Bytes ab = glyphix::ToUbjson(args);
    nlohmann::json params = {{"pkgName", maps::kServer}, {"route", "missTile"}, {"taskId", "com.xfaith.map-server-task-1"},
                             {"options", R"({"needResponse":true})"}, {"args", nlohmann::json::binary({ab.begin(), ab.end()})}};
    Bytes pb = glyphix::ToUbjson(params);
    nlohmann::json call = {{"appId", maps::kApp}, {"params", nlohmann::json::binary({pb.begin(), pb.end()})}};
    nlohmann::json decoded = glyphix::FromUbjson(glyphix::ToUbjson(call));
    maps::Request req;
    CHECK(maps::ParseMissTile(decoded, req));
    CHECK(req.taskId == "com.xfaith.map-server-task-1" && req.tileType == 1 && req.tiles.size() == 2 && req.tiles[1].x == 5);
    CHECK(maps::TilePath(req, req.tiles[0]) == "/data/files/com.xfaith.map/tiles/google_map/3/4/2/satellite.png");
    CHECK(maps::TileUrl(0, {3, 4, 2}) == "https://tile.openstreetmap.org/3/4/2.png");
    CHECK(maps::TileUrl(1, {3, 4, 2}).find("World_Imagery/MapServer/tile/3/2/4") != std::string::npos);
    CHECK(maps::TileUrl(0, {3, 4, 2}, "K", "S") == "https://tile.googleapis.com/v1/2dtiles/3/4/2?session=S&key=K");
    CHECK(maps::ParseGoogleSession(R"({"session":"abc","expiry":"1"})") == "abc");

    // a photo-like tile stays decodable whether or not it gets compressed
    std::vector<uint8_t> noise(256 * 256 * 4);
    uint32_t seed = 1;
    for (auto& b : noise) b = uint8_t((seed = seed * 1103515245 + 12345) >> 16);
    for (size_t i = 3; i < noise.size(); i += 4) noise[i] = 255;
    Bytes f = pgf::Encode(noise.data(), 256, 256);
    std::vector<uint8_t> back;
    int bw = 0, bh = 0;
    CHECK(pgf::Decode(f, back, bw, bh) && bw == 256 && back.size() == noise.size());
    CHECK(f[35] == 0 && f.size() == 42 + 65536 + 256 * 4);

    // widths that are not a multiple of 16 are stored with padded rows (as the apps' images)
    std::vector<uint8_t> small(108 * 20 * 4);
    for (size_t i = 0; i < small.size(); i += 4) small[i] = uint8_t(i / 4 % 108), small[i + 3] = 255;
    Bytes s = pgf::Encode(small.data(), 108, 20);
    CHECK(s[28] == 108 && s[32] == 112);
    std::vector<uint8_t> sb;
    CHECK(pgf::Decode(s, sb, bw, bh) && bw == 108 && bh == 20 && sb == small);
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--face") == 0) {  // pack a face folder and print what came out
        FileTree tree;
        std::filesystem::path root = argv[2];
        for (auto& e : std::filesystem::recursive_directory_iterator(root))
            if (e.is_regular_file()) tree[std::filesystem::relative(e.path(), root).generic_string()] = ReadFile(e.path());
        auto r = PackFaceTree(tree);
        for (auto& l : r.log) std::printf("%s\n", l.c_str());
        std::ofstream(root.filename().string() + ".iwf", std::ios::binary)
            .write(reinterpret_cast<const char*>(r.archive.data()), std::streamsize(r.archive.size()));
        return 0;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash must not swallow the progress lines
    using Fn = void (*)();
    const std::pair<const char*, Fn> tests[] = {
        {"TestKnownFrame", TestKnownFrame},
        {"TestCodecs", TestCodecs},
        {"TestArchive", TestArchive},
        {"TestSession", TestSession},
        {"TestSplit", TestSplit},
        {"TestHealth", TestHealth},
        {"TestV2", TestV2},
        {"TestSessionHealth", TestSessionHealth},
        {"TestMusic", TestMusic},
        {"TestAssistant", TestAssistant},
        {"TestAssistantBackends", TestAssistantBackends},
        {"TestPreview", TestPreview},
        {"TestWeather", TestWeather},
        {"TestMonitor", TestMonitor},
        {"TestExtras", TestExtras},
        {"TestExtras2", TestExtras2},
        {"TestGlyphix", TestGlyphix},
        {"TestPgf", TestPgf},
        {"TestMaps", TestMaps},
        {"TestApps", TestApps},
        {"TestMusicControl", TestMusicControl},
        {"TestMonitorAccepted", TestMonitorAccepted},
        {"TestMonitorFrames", TestMonitorFrames},
        {"TestMiniApp", TestMiniApp},
    };
    for (auto& t : tests) {
        std::printf("%s\n", t.first);
        t.second();
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
