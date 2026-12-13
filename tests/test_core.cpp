// Protocol tests: known frames captured from realme Link, codec round trips, and the whole
// face install flow against a simulated watch. Run without arguments; `--face DIR` packs a face folder.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include "d1.h"
#include "frame.h"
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

    bool Write(const Bytes& b, bool) override {
        writes++;
        if (b.size() >= 12 && b[0] == 0x33) {
            uint16_t c = uint16_t(GetU16LE(&b[8])), seq = uint16_t(GetU16LE(&b[10]));
            Bytes pl(b.begin() + 12, b.end() - 2);
            if (c == cmd::kFaceList) {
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
        for (size_t o = 0; o < f.size(); o += 20) s->OnNotify(Bytes(f.begin() + o, f.begin() + std::min(f.size(), o + 20)));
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

static Bytes ReadFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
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
    TestKnownFrame();
    TestCodecs();
    TestArchive();
    TestSession();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
