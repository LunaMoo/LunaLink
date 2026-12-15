#include <cctype>
#include "extras.h"

#include <algorithm>
#include <cmath>

namespace ll::extras {

Bytes FindWatch(bool start) { return {0x06, 0x04, uint8_t(start ? 0 : 1), 0, 0, 0}; }

std::optional<bool> FindPhone(const Bytes& r) {
    if (r.size() < 3 || r[0] != 0x07 || r[1] != 0x02) return std::nullopt;
    return r[2] == 0;
}

const char* const kActivityNames[kActivitySwitches] = {
    "Walking", "Running", "Cycling", "Auto-pause", "End reminder", "Elliptical", "Rowing machine", "Swimming",
    "Smart rope"};

Bytes ReadActivitySwitches() { return {0x02, 0xEA}; }

std::optional<ActivitySwitches> ParseActivitySwitches(const Bytes& r) {
    if (r.size() < 3 + kActivitySwitches || r[0] != 0x02 || r[1] != 0xEA) return std::nullopt;
    ActivitySwitches s{};
    // AA on, 55 off, as the watch's other switches (read the other way round before 2026-12-15)
    for (int i = 0; i < kActivitySwitches; ++i) s[i] = r[3 + i] == 0xAA;
    return s;
}

Bytes SetActivitySwitches(const ActivitySwitches& s) {
    Bytes b = {0x03, 0x49};
    for (bool on : s) b.push_back(on ? 0xAA : 0x55);
    return b;
}

Bytes WorldClock(const std::vector<City>& cities) {
    Bytes p = {0x00, uint8_t(cities.size())};
    int id = 1;
    for (auto& c : cities) {
        p.push_back(uint8_t(id++));
        uint32_t off = uint32_t(int32_t(c.offsetMinutes));
        for (int i = 0; i < 4; ++i) p.push_back(uint8_t(off >> (8 * i)));
        size_t cut = std::min<size_t>(c.name.size(), 59);
        while (cut > 0 && cut < c.name.size() && (uint8_t(c.name[cut]) & 0xC0) == 0x80) --cut;
        p.push_back(uint8_t(cut));
        p.insert(p.end(), c.name.begin(), c.name.begin() + cut);
        p.insert(p.end(), 60 - cut, 0);
        Bytes sun = {uint8_t(c.sunriseH), uint8_t(c.sunriseM), uint8_t(c.sunsetH), uint8_t(c.sunsetM)};
        Append(p, sun);
        auto coord = [&](double v, uint8_t pos, uint8_t neg) {
            uint16_t x = uint16_t(std::lround(std::fabs(v) * 100));
            p.push_back(v < 0 ? neg : pos);
            p.push_back(uint8_t(x));
            p.push_back(uint8_t(x >> 8));
        };
        coord(c.lon, 1, 2);
        coord(c.lat, 1, 2);
        p.insert(p.end(), 6, 0);
    }
    return p;
}

Bytes ReadSports() { return {0x00, 0x01, 0x00, 0x00}; }

std::optional<Sports> ParseSports(const Bytes& r) {
    if (r.size() < 7 || r[2] != 0x01) return std::nullopt;
    Sports s;
    s.maxShown = r[4];
    int shown = r[5], total = r[6];
    for (int i = 0; i < total && 7 + 2 * i < int(r.size()); ++i) {
        int t = r[7 + 2 * i];
        (i < shown ? s.shown : s.hidden).push_back(t);
    }
    return s;
}

Bytes WriteSports(const Sports& s) {
    Bytes b = {0x00, 0x02, uint8_t(s.shown.size()), uint8_t(s.shown.size() + s.hidden.size())};
    for (int t : s.shown) b.push_back(uint8_t(t));
    for (int t : s.hidden) b.push_back(uint8_t(t));
    return b;
}

const char* SportName(int t) {
    switch (t) {
        case 0x01: return "Walking"; case 0x02: return "Running"; case 0x03: return "Cycling";
        case 0x04: return "Hiking"; case 0x05: return "Swimming"; case 0x06: return "Climbing";
        case 0x07: return "Badminton"; case 0x08: return "Other"; case 0x09: return "Fitness";
        case 0x0A: return "Spinning"; case 0x0B: return "Rugby"; case 0x0C: return "Treadmill";
        case 0x0D: return "Sit-ups"; case 0x0E: return "Push-ups"; case 0x0F: return "Dumbbell";
        case 0x10: return "Weightlifting"; case 0x11: return "Aerobics"; case 0x12: return "Yoga";
        case 0x13: return "Rope skipping"; case 0x14: return "Table tennis"; case 0x15: return "Basketball";
        case 0x16: return "Football"; case 0x17: return "Volleyball"; case 0x18: return "Tennis";
        case 0x19: return "Golf"; case 0x1A: return "Baseball"; case 0x1B: return "Ice skating";
        case 0x1C: return "Roller skating"; case 0x1D: return "Dancing"; case 0x1E: return "Padel";
        case 0x1F: return "Roller trainer"; case 0x20: return "Pilates"; case 0x21: return "Cross training";
        case 0x22: return "Aerobics"; case 0x23: return "Zumba"; case 0x24: return "Square dance";
        case 0x25: return "Plank"; case 0x26: return "Gym"; case 0x27: return "Aerobics";
        case 0x30: return "Outdoor running"; case 0x31: return "Indoor running"; case 0x32: return "Outdoor cycling";
        case 0x33: return "Indoor cycling"; case 0x34: return "Outdoor walking"; case 0x35: return "Indoor walking";
        case 0x36: return "Pool swimming"; case 0x37: return "Open water swimming"; case 0x38: return "Elliptical";
        case 0x39: return "Rowing machine"; case 0x3A: return "HIIT"; case 0x4B: return "Cricket";
        case 0x63: return "Activity"; case 0x64: return "Free training"; case 0x65: return "Functional strength";
        case 0x66: return "Core training"; case 0x67: return "Stepper"; case 0x68: return "Relaxation";
        case 0x6E: return "Strength training"; case 0x70: return "Pull-ups"; case 0x72: return "Jumping jacks";
        case 0x73: return "Squats"; case 0x74: return "High knees"; case 0x75: return "Boxing";
        case 0x76: return "Barbell"; case 0x77: return "Martial arts"; case 0x78: return "Tai chi";
        case 0x79: return "Taekwondo"; case 0x7A: return "Karate"; case 0x7B: return "Kickboxing";
        case 0x7C: return "Fencing"; case 0x7D: return "Archery"; case 0x7E: return "Gymnastics";
        case 0x7F: return "Horizontal bar"; case 0x80: return "Parallel bars"; case 0x81: return "Stroller";
        case 0x82: return "Stair machine"; case 0x83: return "Bowling"; case 0x84: return "Billiards";
        case 0x85: return "Hockey"; case 0x86: return "Football"; case 0x87: return "Squash";
        case 0x88: return "Softball"; case 0x89: return "Handball"; case 0x8A: return "Shuttlecock";
        case 0x8B: return "Beach soccer"; case 0x8C: return "Sepak takraw"; case 0x8D: return "Dodgeball";
        case 0x8E: return "Netball"; case 0x95: return "Lunge"; case 0x96: return "Lunge step";
        case 0x97: return "Stretching"; case 0x98: return "Street dance"; case 0x99: return "Ballet";
        case 0x9A: return "Social dance"; case 0x9B: return "Frisbee"; case 0x9C: return "Darts";
        case 0x9D: return "Horse riding"; case 0x9E: return "Stair climbing"; case 0x9F: return "Kite flying";
        case 0xA0: return "Fishing"; case 0xA1: return "Sledding"; case 0xA2: return "Bobsleigh";
        case 0xA3: return "Snowboarding"; case 0xA4: return "Snow sports"; case 0xA5: return "Alpine skiing";
        case 0xA6: return "Cross-country skiing"; case 0xA7: return "Curling"; case 0xA8: return "Ice hockey";
        case 0xA9: return "Biathlon"; case 0xAA: return "Surfing"; case 0xAB: return "Sailing";
        case 0xAC: return "Windsurfing"; case 0xAD: return "Kayak"; case 0xAE: return "Motorboat";
        case 0xAF: return "Rowing"; case 0xB0: return "Rowing"; case 0xB1: return "Dragon boat";
        case 0xB2: return "Water polo"; case 0xB3: return "Rafting"; case 0xB4: return "Skateboarding";
        case 0xB5: return "Rock climbing"; case 0xB6: return "Bungee jumping"; case 0xB7: return "Parkour";
        case 0xB8: return "BMX"; case 0xBD: return "Trail running"; case 0xBE: return "Crunches";
        case 0xBF: return "Burpees"; case 0xC0: return "Kabaddi"; case 0xC3: return "Trampoline";
        case 0xC4: return "Hula hoop"; case 0xC5: return "Racing"; case 0xC7: return "Skydiving";
        case 0xC8: return "Orienteering"; case 0xC9: return "Mountain biking"; case 0xD0: return "Group gymnastics";
        case 0xE0: return "Other dance"; case 0xE4: return "Lacrosse"; case 0xFF: return "American football";
        default: return nullptr;
    }
}

namespace {
// whole UTF-8 characters, at most n bytes
std::string Cut(const std::string& s, size_t n) {
    size_t cut = std::min(s.size(), n);
    while (cut > 0 && cut < s.size() && (uint8_t(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut);
}
void Field(Bytes& p, const std::string& s, size_t width) {
    p.insert(p.end(), s.begin(), s.end());
    p.insert(p.end(), width - s.size(), 0);
}
}  // namespace

Bytes Contacts(const std::vector<Contact>& list) {
    size_t n = std::min<size_t>(list.size(), 40);
    Bytes p = {0x10, 0x01, uint8_t(n), 0x00, uint8_t(n)};
    for (size_t i = 0; i < n; ++i) {
        std::string num = Cut(list[i].number, 15), name = Cut(list[i].name, 32);
        p.push_back(uint8_t(num.size()));
        Field(p, num, 15);
        p.push_back(uint8_t(name.size()));
        Field(p, name, 32);
    }
    return p;
}

Bytes QuickRepliesOn(bool on) { return {0x05, 0x07, uint8_t(on ? 0xAA : 0x55)}; }

Bytes QuickReplies(int kind, const std::vector<std::string>& texts) {
    Bytes p = {uint8_t(kind), uint8_t(texts.size())};
    uint16_t id = 1;
    for (auto& t : texts) {
        std::string s = Cut(t, 67);
        p.push_back(uint8_t(id));
        p.push_back(uint8_t(id >> 8));
        ++id;
        p.push_back(uint8_t(s.size()));
        Field(p, s, 68);
    }
    return p;
}

Bytes ReminderCmd(const Reminder& r, bool remove) {
    std::string t = Cut(r.title, 74);
    Bytes p = {0x00, uint8_t(remove ? 2 : 1), 0x01, uint8_t(r.id), 0, 0, 0, uint8_t(r.year), uint8_t(r.year >> 8),
               uint8_t(r.month), uint8_t(r.day), uint8_t(r.hour), uint8_t(r.minute), 0x00, uint8_t(r.repeat),
               0x01, 0x02, uint8_t(t.size()), uint8_t(t.size())};
    Field(p, t, 75);
    Field(p, t, 150);
    return p;
}

Bytes ListApps() { return {0x02, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00}; }

std::vector<App> ParseApps(const Bytes& r) {
    std::vector<App> apps;
    auto printable = [](uint8_t c) { return c >= 0x21 && c < 0x7F; };
    for (size_t i = 4; i + 18 < r.size(); ++i) {
        size_t n = r[i], v = r[i + 1];
        if (n < 3 || n > 60 || v < 1 || v > 20 || i + 18 + n + v > r.size()) continue;
        bool zeros = true;
        for (size_t k = 0; k < 16 && zeros; ++k) zeros = r[i + 2 + k] == 0;
        if (!zeros) continue;
        size_t a = i + 18;
        bool ok = true;
        for (size_t k = 0; k < n + v && ok; ++k) ok = printable(r[a + k]);
        if (!ok || std::string(r.begin() + a, r.begin() + a + 4) != "com.") continue;
        App app;
        app.package.assign(r.begin() + a, r.begin() + a + n);
        app.version.assign(r.begin() + a + n, r.begin() + a + n + v);
        app.size = uint32_t(r[i - 4]) | uint32_t(r[i - 3]) << 8 | uint32_t(r[i - 2]) << 16 | uint32_t(r[i - 1]) << 24;
        apps.push_back(app);
        i = a + n + v - 1;
    }
    return apps;
}

Bytes Notification(uint16_t appId, uint32_t number, const std::string& app, const std::string& title,
                   const std::string& text) {
    std::string a = Cut(app, 32), t = Cut(title, 64), x = Cut(text, 400);
    Bytes p = {0x01, 0x01, 0x00, 0x01, uint8_t(appId), uint8_t(appId >> 8)};
    for (int i = 0; i < 4; ++i) p.push_back(uint8_t(number >> (8 * i)));
    for (int i = 0; i < 4; ++i) p.push_back(uint8_t(t.size() >> (8 * i)));
    p.push_back(uint8_t(x.size()));
    p.push_back(uint8_t(x.size() >> 8));
    p.push_back(0x01);
    p.push_back(uint8_t(a.size()));
    p.push_back(uint8_t(a.size()));
    p.insert(p.end(), a.begin(), a.end());
    p.insert(p.end(), t.begin(), t.end());
    p.insert(p.end(), x.begin(), x.end());
    return p;
}

uint16_t AppId(const std::string& pkg) {
    static const std::pair<const char*, uint16_t> ids[] = {
        {"com.whatsapp", 1980}, {"com.facebook.orca", 14624}, {"com.facebook.katana", 3590},
        {"com.instagram.android", 10352}, {"com.google.android.gm", 7077}, {"com.google.android.calendar", 19374},
        {"com.microsoft.office.outlook", 15679}, {"com.shazam.android", 15050}, {"com.snapchat.android", 5612},
        {"com.tinder", 16863}};
    for (auto& [p, id] : ids)
        if (pkg == p) return id;
    return 0;
}

Bytes UninstallApp(const std::string& package) {
    Bytes p = {0x02, 0x02, uint8_t(package.size() + 1), 0x01, 0x00, 0x00, 0x00};
    p.insert(p.end(), package.begin(), package.end());
    p.push_back(0);
    return p;
}

std::string AppPackageName(const Bytes& app) {
    if (app.size() < 40 || app[0] != 0xD9 || app[1] != 0xC8 || app[2] != 0xB2 || app[3] != 0xA1) return {};
    size_t p = 0;
    while (p < app.size() && p < 4096 && app[p] != '/') ++p;
    if (p >= app.size() || p >= 4096) return {};
    std::string name;
    for (size_t i = p + 1; i < app.size() && app[i] != '/' && app[i] != 0 && name.size() < 128; ++i) name += char(app[i]);
    for (char c : name)
        if (!(std::isalnum(uint8_t(c)) || c == '.' || c == '-' || c == '_')) return {};
    return name;
}

}  // namespace ll::extras
