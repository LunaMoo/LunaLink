// Screens: Watch (find + connect, music access), Health (synced data per day), Faces (list, show, delete,
// install), Assistant (the watch's voice button: provider, keys, a test question), Log.
#include "app.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include <thread>

#include "companion.h"
#include "watchapps.h"
#include "health.h"
#include "monitor.h"
#include "extras.h"
#include "weather.h"
#include "i18n.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "iwf.h"
#include "miniapp.h"
#include "music.h"
#include "texture.h"
#include "platform.h"
#include "session.h"

namespace ll {

namespace {
using platform::Device;
using platform::LinkState;

enum class Tab { Watch, Health, Faces, Apps, Assistant, Log };

struct State {
    std::mutex m;  // guards the fields filled from other threads
    std::vector<Device> devices;
    LinkState link = LinkState::Off;
    std::string linkNote;
    std::deque<std::string> log;
    std::optional<std::pair<std::string, Bytes>> picked;
    std::map<int, std::string> edited;  // native text dialogs that closed with OK
    int restored = -1;                  // files that came back from the data folder (-1: nothing happened)
    bool freshConnect = false;
    bool libraryChanged = false;
    bool appsChanged = false;   // the app library on the phone changed (rescan, install)
    int appsRescanned = -1;     // files the last data-folder rescan brought in (-1: none finished)

    // UI thread only
    std::unique_ptr<WatchSession> session;
    Tab tab = Tab::Watch;           // the tab on screen
    std::optional<Tab> switchTo;    // set to move to a tab from code
    bool scanning = false;
    std::string lastAddress, lastName;
    std::string confirmDelete;  // face waiting for "Delete?"
    std::string desktopPath;    // desktop: a face file to pack
    std::string desktopResult;

    std::unique_ptr<health::Store> store;
    std::atomic<int> healthVersion{0};  // bumped by the sync job
    int shownVersion = -1;
    std::vector<std::string> days;
    std::string day;  // shown day
    nlohmann::json dayData;

    std::unique_ptr<Companion> companion;
    std::unique_ptr<WatchApps> watchApps;
    bool watchAppsOn = true;  // keep the watch system's own link (its mini apps)
    bool musicControl = true;  // the watch's player screen (03 2A), as realme Link's "music control"
    std::string googleMapsKey;  // the user's own Map Tiles API key; empty: OpenStreetMap / Esri tiles
    std::atomic<bool> healthConnect{false};  // write to Health Connect after every sync
    double hcChecked = -10;
    std::string dataFolder, dataFolderNote;
    double dataFolderChecked = -10;
    bool hcAvailable = false, hcGranted = false;

    // faces kept on the phone (every face LunaLink installs): previews and "save to device"
    std::vector<std::string> library;
    bool libraryRead = false;
    struct Thumb {
        ImTextureID tex = ImTextureID(0);
        int w = 0, h = 0;
        bool tried = false;
    };
    std::map<std::string, Thumb> thumbs;
    struct LibApp {  // a .app kept on the phone (data folder: apps/)
        std::string file;
        miniapp::Info info;
        ImTextureID tex = ImTextureID(0);
    };
    std::vector<LibApp> appLibrary;
    bool appLibraryRead = false;
    std::string confirmUninstall, confirmForgetApp;  // package / file waiting for "Delete?"
    std::string appsNote;
    std::string bigPreview;      // face shown large
    std::string confirmForget;   // library face waiting for "Delete from the phone?"
    assistant::Config aiEdit;  // the Assistant tab edits a copy; Save applies it
    std::string weatherCity;   // empty: no weather (unless weatherHere)
    bool weatherHere = false;  // weather for where the phone is
    // the watch's measuring and alerts. LunaLink cannot read them from the watch, so it sends only the ones
    // changed here (set bits); the others stay as the watch (or realme Link) has them.
    struct Monitor {
        enum : unsigned { kHr = 1, kSpo2 = 2, kStress = 4, kNoise = 8, kMove = 16, kWater = 32, kCycle = 64, kProfile = 128, kGoals = 256, kCycleData = 512, kUnits = 1024 };
        unsigned set = 0;
        monitor::HeartRate hr;
        bool spo2 = true, spo2Alert = false;
        monitor::Stress stress;
        monitor::Noise noise;
        monitor::Water water;
        monitor::Move move;
        monitor::CycleReminder cycle;
        monitor::Cycle cycleData;
        monitor::Profile profile;
        monitor::Goals goals;
        monitor::Units units;
        int spo2Low = 85;
    } mon;
    // world clock (sent on every connection and when changed)
    std::vector<extras::City> cities;
    std::string cityNote;                 // result of adding a city (other thread)
    std::atomic<bool> addingCity{false};
    bool citiesChanged = false;
    std::vector<extras::Contact> contacts;
    // realme Link's lists on the S5 until changed here; only sent once changed in LunaLink
    std::vector<std::string> replies[2] = {
        {"OK", "Nie teraz", "Tak", "\xC5\xBB" "aden problem", "Dzi\xC4\x99ki", "Przepraszam, nie mog\xC4\x99 teraz rozmawia\xC4\x87.",
         "Trzymaj si\xC4\x99 ciep\xC5\x82o"},
        {"Na spotkaniu. Odezw\xC4\x99 si\xC4\x99 p\xC3\xB3\xC5\xBAniej.", "W drodze. Zaraz b\xC4\x99" "d\xC4\x99.",
         "Oddzwoni\xC4\x99 p\xC3\xB3\xC5\xBAniej."}};
    bool repliesSet = false;
    bool forwardNotifications = false;
    std::atomic<uint32_t> notificationNumber{1};
    std::vector<extras::Reminder> reminders;
    std::vector<extras::App> apps;
    bool appsRead = false;
    // the watch's sports list and auto-detection, as read from the watch (worker thread fills them)
    std::optional<extras::Sports> sports;
    std::optional<extras::ActivitySwitches> autoDetect;
    std::string aiQuestion;
    bool mediaAccess = false, mediaSupported = false;
    double mediaAccessChecked = -10;
} g;

std::string Now() {
    std::time_t t = std::time(nullptr);
    char b[16];
    std::strftime(b, sizeof b, "%H:%M:%S", std::localtime(&t));
    return b;
}

void Log(const std::string& s) {
    std::lock_guard<std::mutex> l(g.m);
    g.log.push_back(Now() + "  " + s);
    while (g.log.size() > 2000) g.log.pop_front();
}

std::string SettingsPath() { return platform::DataDir() + "settings.json"; }

void LoadSettings() {
    std::ifstream f(SettingsPath());
    if (!f) return;
    auto j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded()) return;
    g.lastAddress = j.value("watch", "");
    g.healthConnect = j.value("healthConnect", false);
    g.lastName = j.value("watchName", "");
    g.weatherCity = j.value("weatherCity", "");
    g.weatherHere = j.value("weatherHere", false);
    g.forwardNotifications = j.value("forwardNotifications", false);
    g.musicControl = j.value("musicControl", true);
    g.watchAppsOn = j.value("watchApps", true);
    g.googleMapsKey = j.value("googleMapsKey", "");
    g.cities.clear();
    for (auto& c : j.value("worldClock", nlohmann::json::array()))
        g.cities.push_back({c.value("name", ""), c.value("offset", 0), c.value("riseH", 7), c.value("riseM", 0),
                            c.value("setH", 16), c.value("setM", 0), c.value("lat", 0.0), c.value("lon", 0.0)});
    if (j.contains("contacts")) {
        g.contacts.clear();
        for (auto& c : j["contacts"]) g.contacts.push_back({c.value("name", ""), c.value("number", "")});
    }
    if (j.contains("replies") && j["replies"].is_array() && j["replies"].size() == 2) {
        for (int k = 0; k < 2; ++k) g.replies[k] = j["replies"][k].get<std::vector<std::string>>();
        g.repliesSet = true;
    }
    if (j.contains("reminders")) {
        g.reminders.clear();
        for (auto& r : j["reminders"]) {
            extras::Reminder x;
            x.id = r.value("id", 1); x.year = r.value("y", 2026); x.month = r.value("mo", 1); x.day = r.value("d", 1);
            x.hour = r.value("h", 9); x.minute = r.value("mi", 0); x.repeat = r.value("rep", 1); x.title = r.value("t", "");
            g.reminders.push_back(x);
        }
    }
    if (auto m = j.value("monitor", nlohmann::json()); m.is_object()) {
        // before 2026-12-15 "managed" sent every setting on each connection, switching off what LunaLink
        // showed off: keep only heart rate (its frame is realme Link's own) from those
        g.mon.set = m.contains("set") ? m.value("set", 0u) : (m.value("managed", false) ? unsigned(State::Monitor::kHr) : 0u);
        g.mon.hr.monitoring = m.value("hr", true);
        g.mon.hr.highAlert = m.value("hrHighAlert", false);
        g.mon.hr.lowAlert = m.value("hrLowAlert", false);
        g.mon.hr.high = m.value("hrHigh", 140);
        g.mon.hr.low = m.value("hrLow", 50);
        g.mon.spo2 = m.value("spo2", true);
        g.mon.spo2Alert = m.value("spo2Alert", false);
        g.mon.spo2Low = m.value("spo2Low", 85);
        // stress / noise were plain switches before 2026-12-15
        auto window = [&](const char* key, auto& x) -> nlohmann::json {
            auto j = m.value(key, nlohmann::json());
            if (j.is_boolean()) x.on = j.get<bool>();
            return j.is_object() ? j : nlohmann::json::object();
        };
        if (auto j = window("stress", g.mon.stress); !j.empty()) {
            auto& x = g.mon.stress;
            x.on = j.value("on", true); x.alert = j.value("alert", false); x.from = j.value("from", 9); x.to = j.value("to", 18);
            x.days = j.value("days", 0xFE); x.every = j.value("every", 15);
        }
        if (auto j = window("noise", g.mon.noise); !j.empty()) {
            auto& x = g.mon.noise;
            x.on = j.value("on", true); x.alert = j.value("alert", false); x.dB = j.value("dB", 84); x.from = j.value("from", 7);
            x.to = j.value("to", 19); x.days = j.value("days", 0xFE); x.every = j.value("every", 15);
        }
        if (auto c = m.value("cycle", nlohmann::json()); c.is_object()) {
            g.mon.cycle.on = c.value("on", true);
            g.mon.cycle.periodDays = c.value("period", 3);
            g.mon.cycle.ovulationDays = c.value("ovulation", 3);
            g.mon.cycle.hour = c.value("h", 20);
            g.mon.cycle.minute = c.value("m", 0);
        }
        if (auto j = m.value("water", nlohmann::json()); j.is_object()) {
            auto& x = g.mon.water;
            x.on = j.value("on", false); x.from = j.value("from", 8); x.to = j.value("to", 21); x.days = j.value("days", 0xFE);
            x.every = j.value("every", 60); x.quiet = j.value("quiet", true); x.quietFrom = j.value("quietFrom", 12);
            x.quietTo = j.value("quietTo", 14);
        }
        if (auto j = m.value("move", nlohmann::json()); j.is_object()) {
            auto& x = g.mon.move;
            x.on = j.value("on", false); x.from = j.value("from", 8); x.to = j.value("to", 21); x.quietAtNoon = j.value("quiet", true);
        }
        if (auto j = m.value("profile", nlohmann::json()); j.is_object()) {
            auto& x = g.mon.profile;
            x.heightCm = j.value("cm", 175); x.weightKg = j.value("kg", 75.0); x.woman = j.value("woman", false);
            x.year = j.value("y", 1990); x.month = j.value("m", 1); x.day = j.value("d", 1);
        }
        if (auto j = m.value("goals", nlohmann::json()); j.is_object()) {
            auto& x = g.mon.goals;
            x.steps = j.value("steps", 8000); x.kcal = j.value("kcal", 300); x.trainingMin = j.value("min", 30); x.stand = j.value("stand", 8);
        }
        if (auto j = m.value("units", nlohmann::json()); j.is_object())
            g.mon.units = {j.value("mi", false), j.value("lb", false), j.value("F", false)};
        if (auto j = m.value("cycleData", nlohmann::json()); j.is_object()) {
            auto& x = g.mon.cycleData;
            x.on = j.value("on", true); x.periodDays = j.value("period", 5); x.cycleDays = j.value("cycle", 28);
            x.year = j.value("y", 2026); x.month = j.value("m", 1); x.day = j.value("d", 1);
        }
        // the water and move switches had their frames swapped before 2026-12-15: ask again
        if (!m.contains("v")) g.mon.set &= ~unsigned(State::Monitor::kMove | State::Monitor::kWater);
    }
    nlohmann::json aj = j.value("assistant", nlohmann::json::object());
    g.aiEdit = assistant::Config::FromJson(aj);
    if (!aj.contains("speechLanguage")) g.aiEdit.speechLanguage = platform::Language();
}

void SaveSettings();
void SaveSettingsFile();

void SaveSettings() {
    SaveSettingsFile();
    platform::SyncDataFolder();
}

void SaveSettingsFile() {
    nlohmann::json j = {{"watch", g.lastAddress}, {"watchName", g.lastName}, {"assistant", g.aiEdit.ToJson()},
                        {"healthConnect", g.healthConnect.load()}, {"weatherCity", g.weatherCity}, {"weatherHere", g.weatherHere}, {"forwardNotifications", g.forwardNotifications}, {"musicControl", g.musicControl}, {"watchApps", g.watchAppsOn}, {"googleMapsKey", g.googleMapsKey},
                        {"monitor", {{"set", g.mon.set}, {"hr", g.mon.hr.monitoring},
                                     {"hrHighAlert", g.mon.hr.highAlert}, {"hrLowAlert", g.mon.hr.lowAlert},
                                     {"hrHigh", g.mon.hr.high}, {"hrLow", g.mon.hr.low}, {"spo2", g.mon.spo2},
                                     {"spo2Alert", g.mon.spo2Alert}, {"spo2Low", g.mon.spo2Low},
                                     {"v", 2},
                                     {"stress", {{"on", g.mon.stress.on}, {"alert", g.mon.stress.alert}, {"from", g.mon.stress.from}, {"to", g.mon.stress.to}, {"days", g.mon.stress.days}, {"every", g.mon.stress.every}}},
                                     {"noise", {{"on", g.mon.noise.on}, {"alert", g.mon.noise.alert}, {"dB", g.mon.noise.dB}, {"from", g.mon.noise.from}, {"to", g.mon.noise.to}, {"days", g.mon.noise.days}, {"every", g.mon.noise.every}}},
                                     {"water", {{"on", g.mon.water.on}, {"from", g.mon.water.from}, {"to", g.mon.water.to}, {"days", g.mon.water.days}, {"every", g.mon.water.every}, {"quiet", g.mon.water.quiet}, {"quietFrom", g.mon.water.quietFrom}, {"quietTo", g.mon.water.quietTo}}},
                                     {"move", {{"on", g.mon.move.on}, {"from", g.mon.move.from}, {"to", g.mon.move.to}, {"quiet", g.mon.move.quietAtNoon}}},
                                     {"profile", {{"cm", g.mon.profile.heightCm}, {"kg", g.mon.profile.weightKg}, {"woman", g.mon.profile.woman}, {"y", g.mon.profile.year}, {"m", g.mon.profile.month}, {"d", g.mon.profile.day}}},
                                     {"units", {{"mi", g.mon.units.miles}, {"lb", g.mon.units.pounds}, {"F", g.mon.units.fahrenheit}}},
                                     {"goals", {{"steps", g.mon.goals.steps}, {"kcal", g.mon.goals.kcal}, {"min", g.mon.goals.trainingMin}, {"stand", g.mon.goals.stand}}},
                                     {"cycleData", {{"on", g.mon.cycleData.on}, {"period", g.mon.cycleData.periodDays}, {"cycle", g.mon.cycleData.cycleDays}, {"y", g.mon.cycleData.year}, {"m", g.mon.cycleData.month}, {"d", g.mon.cycleData.day}}},
                                     {"cycle", {{"on", g.mon.cycle.on}, {"period", g.mon.cycle.periodDays}, {"ovulation", g.mon.cycle.ovulationDays}, {"h", g.mon.cycle.hour}, {"m", g.mon.cycle.minute}}}}}};
    nlohmann::json wc = nlohmann::json::array();
    for (auto& c : g.cities)
        wc.push_back({{"name", c.name}, {"offset", c.offsetMinutes}, {"riseH", c.sunriseH}, {"riseM", c.sunriseM},
                      {"setH", c.sunsetH}, {"setM", c.sunsetM}, {"lat", c.lat}, {"lon", c.lon}});
    j["worldClock"] = wc;
    nlohmann::json cs = nlohmann::json::array();
    for (auto& c : g.contacts) cs.push_back({{"name", c.name}, {"number", c.number}});
    j["contacts"] = cs;
    if (g.repliesSet) j["replies"] = {g.replies[0], g.replies[1]};
    nlohmann::json rs = nlohmann::json::array();
    for (auto& r : g.reminders)
        rs.push_back({{"id", r.id}, {"y", r.year}, {"mo", r.month}, {"d", r.day}, {"h", r.hour}, {"mi", r.minute},
                      {"rep", r.repeat}, {"t", r.title}});
    j["reminders"] = rs;
    std::ofstream(SettingsPath()) << j.dump(2);
}

float Em() { return ImGui::GetFontSize(); }
bool WideButton(const char* label) { return ImGui::Button(label, ImVec2(-1, Em() * 2.6f)); }

void Connect(const Device& d) {
    g.lastAddress = d.address;
    g.lastName = d.name;
    SaveSettings();
    platform::StopScan();
    g.scanning = false;
    platform::Connect(d.address);
}

// ---------------------------------------------------------------- face library (on the phone)
std::string LibraryDir() { return platform::DataDir() + "faces/"; }

Bytes ReadAll(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void ReadLibrary() {
    namespace fs = std::filesystem;
    g.library.clear();
    std::error_code ec;
    for (auto& e : fs::directory_iterator(LibraryDir(), ec))
        if (e.path().extension() == ".iwf") g.library.push_back(e.path().filename().string());
    std::sort(g.library.begin(), g.library.end());
    g.libraryRead = true;
}

bool InLibrary(const std::string& face) {
    if (!g.libraryRead) ReadLibrary();
    return std::find(g.library.begin(), g.library.end(), face) != g.library.end();
}

void DropThumb(const std::string& face) {
    auto it = g.thumbs.find(face);
    if (it == g.thumbs.end()) return;
    if (it->second.tex) FreeTexture(it->second.tex);
    g.thumbs.erase(it);
}

// The preview texture of a face in the library (decoded once).
const State::Thumb* Thumbnail(const std::string& face) {
    if (!InLibrary(face)) return nullptr;
    State::Thumb& t = g.thumbs[face];
    if (!t.tried) {
        t.tried = true;
        Picture p;
        if (FacePreview(ReadAll(LibraryDir() + face), p)) {
            t.tex = MakeTexture(p.rgba.data(), p.w, p.h);
            t.w = p.w;
            t.h = p.h;
        }
    }
    return t.tex ? &t : nullptr;
}

// ---------------------------------------------------------------- app library (on the phone)
// .app files in the data folder's apps/: the ones installed with LunaLink, and any copied there by hand.
std::string AppsDir() { return platform::DataDir() + "apps/"; }

void ReadAppLibrary() {
    namespace fs = std::filesystem;
    for (auto& a : g.appLibrary)
        if (a.tex) FreeTexture(a.tex);
    g.appLibrary.clear();
    std::error_code ec;
    for (auto& e : fs::directory_iterator(AppsDir(), ec)) {
        if (e.path().extension() != ".app") continue;
        State::LibApp a;
        a.file = e.path().filename().string();
        if (!miniapp::ReadInfo(ReadAll(e.path().string()), a.info, platform::Language())) continue;
        if (!a.info.icon.empty()) a.tex = MakeTexture(a.info.icon.data(), a.info.iconW, a.info.iconH);
        g.appLibrary.push_back(std::move(a));
    }
    std::sort(g.appLibrary.begin(), g.appLibrary.end(), [](auto& a, auto& b) { return a.info.name < b.info.name; });
    g.appLibraryRead = true;
}

const State::LibApp* LibraryApp(const std::string& package) {
    if (!g.appLibraryRead) ReadAppLibrary();
    for (auto& a : g.appLibrary)
        if (a.info.package == package) return &a;
    return nullptr;
}

void ReadWatchApps(WatchSession& s) {
    auto f = s.Request(extras::kCmdApps, extras::ListApps());
    auto list = extras::ParseApps(f.payload);
    std::lock_guard<std::mutex> l(g.m);
    g.apps = list;
    g.appsRead = true;
}

void InstallFile(const std::string& name, Bytes data) {
    std::string package = extras::AppPackageName(data);
    if (!package.empty()) {  // a mini app package (.app): keep a copy in the library, then install
        g.switchTo = Tab::Apps;
        std::error_code ec;
        std::filesystem::create_directories(AppsDir(), ec);
        std::string file = AppsDir() + package + ".app";
        if (name.rfind(AppsDir(), 0) != 0) {  // not already in the library
            std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            platform::SyncDataFolder();
            g.appLibraryRead = false;
        }
        auto shared = std::make_shared<Bytes>(std::move(data));
        g.session->Post(std::string(T("Installing")) + " " + package, [package, shared](WatchSession& s) {
            s.InstallApp(package, *shared);
            ReadWatchApps(s);
        });
        return;
    }
    g.switchTo = Tab::Faces;
    auto shared = std::make_shared<Bytes>(std::move(data));
    g.session->Post(std::string(T("Installing")) + " " + FaceNameFromFile(name), [name, shared](WatchSession& s) {
        FaceUpload u = PrepareFace(name, *shared);
        for (auto& l : u.log) Log(l);
        s.InstallFace(u.name, u.lz, u.originalSize);
        std::error_code ec;  // keep a copy: previews, saving, installing again later
        std::filesystem::create_directories(LibraryDir(), ec);
        std::ofstream(LibraryDir() + u.name, std::ios::binary)
            .write(reinterpret_cast<const char*>(u.archive.data()), std::streamsize(u.archive.size()));
        platform::SyncDataFolder();
        std::lock_guard<std::mutex> l(g.m);
        g.libraryChanged = true;
    });
}


// One stored day to Health Connect (Fit and other health apps read it there).
void WriteHealthConnect(const std::string& date) {
    nlohmann::json day = g.store->Load(date);
    day.erase("raw");
    day["date"] = date;
    platform::HealthConnectWrite(day.dump());
}

// Everything a fresh connection needs: battery and firmware, the clock, faces, health data.
void ApplyMonitor(WatchSession& s, const decltype(g.mon)& m);

void SendMusicControl(WatchSession& s, bool on) {
    try {
        Bytes r = s.RequestV2(music::Control(on));
        if (r.size() >= 3 && r[2] != 0) Log("music control: the watch refused (" + Hex(r, 4) + ")");
    } catch (const std::exception& e) {
        Log(std::string("music control: ") + e.what());
    }
}

void PostSync() {
    g.session->Post(T("Syncing with the watch"), [](WatchSession& s) {
        try {
            s.ReadDeviceInfo();
        } catch (const std::exception& e) {
            Log(std::string("device info: ") + e.what());
        }
        try {
            s.SetTime();
        } catch (const std::exception& e) {
            Log(std::string("time: ") + e.what());
        }
        if (g.mon.set) ApplyMonitor(s, g.mon);
        SendMusicControl(s, g.musicControl);
        try {
            if (!g.contacts.empty()) s.Request(extras::kCmdContacts, extras::Contacts(g.contacts));
            if (g.repliesSet) {
                s.RequestV2(extras::QuickRepliesOn(true));
                s.Request(extras::kCmdQuickReplies, extras::QuickReplies(0, g.replies[0]));
                s.Request(extras::kCmdQuickReplies, extras::QuickReplies(1, g.replies[1]));
            }
        } catch (const std::exception& e) {
            Log(std::string("contacts / quick replies: ") + e.what());
        }
        if (!g.cities.empty()) {
            try {
                s.Request(extras::kCmdWorldClock, extras::WorldClock(g.cities));
            } catch (const std::exception& e) {
                Log(std::string("world clock: ") + e.what());
            }
        }
        s.ListFaces();
        auto days = std::make_shared<std::vector<std::string>>();
        s.SyncHealth([days](const health::Reply& r) {
            g.store->Put(r);
            g.healthVersion++;
            std::string d = health::DateOf(r);
            if (!d.empty() && std::find(days->begin(), days->end(), d) == days->end()) days->push_back(d);
        });
        g.healthVersion++;
        if (g.healthConnect && platform::HealthConnectGranted())
            for (auto& d : *days) WriteHealthConnect(d);
        platform::SyncDataFolder();
    });
}

void Hint(const char* text);

// ---------------------------------------------------------------- touch scrolling
// Dear ImGui scrolls with a wheel or the scrollbar; on a phone the content follows the finger instead, and keeps
// gliding after a flick. Once a press moves far enough it becomes a scroll and no longer clicks what it started on.
struct TouchScroll {
    ImGuiWindow* hovered = nullptr;  // where the press started
    ImGuiWindow* target = nullptr;   // what it scrolls, once it is a drag
    int axis = 1;                    // 0 sideways (the tab strip), 1 up and down
    bool dragging = false;
    float velocity = 0;  // pixels per second, after release
    bool Moving() const { return dragging || std::fabs(velocity) > 1; }
} g_touch;

void UpdateTouchScroll() {
    ImGuiContext& c = *GImGui;
    ImGuiIO& io = c.IO;
    TouchScroll& t = g_touch;
    float dt = std::max(io.DeltaTime, 1.0f / 240);
    if (ImGui::IsMouseClicked(0)) {
        t.hovered = c.HoveredWindow;
        t.target = nullptr;
        t.dragging = false;
        t.velocity = 0;
    }
    if (ImGui::IsMouseDown(0)) {
        bool typing = c.ActiveId != 0 && c.ActiveId == c.InputTextState.ID;
        ImVec2 d = ImGui::GetMouseDragDelta(0);
        if (!t.dragging && !typing && t.hovered && std::max(std::fabs(d.x), std::fabs(d.y)) > Em() * 0.6f) {
            // the direction the finger moves picks what scrolls: the nearest window that scrolls that way
            t.axis = std::fabs(d.x) > std::fabs(d.y) ? 0 : 1;
            for (ImGuiWindow* w = t.hovered; w; w = w->ParentWindow)
                if (w->ScrollMax[t.axis] > 0) {
                    t.target = w;
                    break;
                }
            if (t.target) {
                t.dragging = true;
                ImGui::ClearActiveID();  // the button under the finger must not fire on release
            }
        }
        if (t.dragging) {
            float move = t.axis ? io.MouseDelta.y : io.MouseDelta.x;
            if (t.axis) ImGui::SetScrollY(t.target, t.target->Scroll.y - move);
            else ImGui::SetScrollX(t.target, t.target->Scroll.x - move);
            float v = -move / dt;
            t.velocity = t.velocity * 0.6f + v * 0.4f;  // smoothed, for the flick
        }
        return;
    }
    if (t.dragging) t.dragging = false;  // released: glide on with t.velocity
    if (t.target && std::fabs(t.velocity) > 1) {
        if (t.axis) ImGui::SetScrollY(t.target, t.target->Scroll.y + t.velocity * dt);
        else ImGui::SetScrollX(t.target, t.target->Scroll.x + t.velocity * dt);
        t.velocity *= std::exp(-4.0f * dt);
        if (std::fabs(t.velocity) < 20) t.velocity = 0;
    }
}

// ---------------------------------------------------------------- tabs
// A strip of tabs: they share the width when they fit, else the strip scrolls sideways under the finger
// (Dear ImGui's tab bar only scrolls with arrow buttons, which also cover the last tab).
void DrawTabStrip() {
    struct Item {
        const char* name;
        Tab tab;
    };
    const Item items[] = {{T("Watch"), Tab::Watch}, {T("Health"), Tab::Health}, {T("Faces"), Tab::Faces},
                          {T("Apps"), Tab::Apps},   {T("Assistant"), Tab::Assistant}, {T("Log"), Tab::Log}};
    static Tab shown = Tab::Watch;
    bool jumped = false;
    if (g.switchTo) {
        jumped = *g.switchTo != g.tab;
        g.tab = *g.switchTo;
    }
    ImGuiStyle& st = ImGui::GetStyle();
    float pad = Em() * 0.9f, total = 0, h = ImGui::GetFrameHeight() + Em() * 0.3f;
    float widths[6];
    for (int i = 0; i < 6; ++i) total += widths[i] = ImGui::CalcTextSize(items[i].name).x + 2 * pad;
    float avail = ImGui::GetContentRegionAvail().x;
    float gaps = st.ItemSpacing.x * 0.5f * 5;
    if (total + gaps < avail)  // they fit: stretch them to the full width
        for (float& w : widths) w *= (avail - gaps) / total;
    ImGui::BeginChild("##tabstrip", ImVec2(0, h), 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x * 0.5f, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Em() * 0.35f);
    for (int i = 0; i < 6; ++i) {
        bool on = g.tab == items[i].tab;
        ImGui::PushStyleColor(ImGuiCol_Button, on ? st.Colors[ImGuiCol_TabSelected] : st.Colors[ImGuiCol_Tab]);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, st.Colors[ImGuiCol_TabHovered]);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, st.Colors[ImGuiCol_TabSelected]);
        if (i) ImGui::SameLine();
        if (ImGui::Button(items[i].name, ImVec2(widths[i], h)) && !g_touch.Moving()) g.tab = items[i].tab;
        ImGui::PopStyleColor(3);
        if (on && (jumped || shown != g.tab)) ImGui::SetScrollHereX(0.5f);  // keep the chosen tab in view
    }
    ImGui::PopStyleVar(2);
    // with a mouse: the wheel scrolls the strip sideways
    if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0)
        ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * Em() * 3);
    ImGui::EndChild();
    if (shown != g.tab) ImGui::SetNextWindowScroll(ImVec2(0, 0));  // a new page starts at its top
    shown = g.tab;
}

// ---------------------------------------------------------------- top bar
void DrawStatus() {
    LinkState link;
    std::string note;
    {
        std::lock_guard<std::mutex> l(g.m);
        link = g.link;
        note = g.linkNote;
    }
    const char* what = link == LinkState::Connected ? T("Connected") : link == LinkState::Connecting ? T("Connecting...") : T("Not connected");
    ImVec4 col = link == LinkState::Connected ? ImVec4(0.45f, 0.85f, 0.55f, 1) : link == LinkState::Connecting ? ImVec4(0.95f, 0.8f, 0.35f, 1) : ImVec4(0.7f, 0.7f, 0.75f, 1);
    ImGui::TextColored(col, "%s", what);
    if (!g.lastName.empty() || !g.lastAddress.empty()) {
        ImGui::SameLine();
        Hint((g.lastName.empty() ? g.lastAddress : g.lastName).c_str());
    }
    SessionStatus st = g.session->Status();
    if (link == LinkState::Connected && st.battery >= 0) {
        ImGui::SameLine();
        const char* state = st.batteryState == 1 ? T("charging") : st.batteryState == 2 ? T("full") : "";
        ImGui::TextDisabled("·  %s %d%% %s", T("Battery"), st.battery, state);
    }
    if (!note.empty() && link != LinkState::Connected) Hint(note.c_str());

    if (st.busy) {
        ImGui::TextUnformatted(st.task.c_str());
        if (st.progress >= 0) {
            char b[16];
            std::snprintf(b, sizeof b, "%d%%", int(st.progress * 100));
            ImGui::ProgressBar(st.progress, ImVec2(-1, 0), b);
        }
    } else if (!st.lastError.empty()) {
        ImGui::TextColored(ImVec4(1, 0.5f, 0.45f, 1), "%s", st.lastError.c_str());
    }
}

// ---------------------------------------------------------------- Watch tab
bool TextField(const char* id, const char* title, std::string& value, int kind = 0, float height = 0);

// A section that opens and closes; rarely used settings start closed so the page stays short.
bool Fold(const char* title, bool open = false) {
    ImGui::Spacing();
    return ImGui::CollapsingHeader(title, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}

// Grey help text that wraps at the screen's edge (TextDisabled would run off a phone's screen).
void Hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void DrawWeather() {
    ImGui::TextWrapped("%s", T("Your city's forecast (Open-Meteo, free) goes to the watch's weather screen and to the assistant."));
    if (platform::LocationSupported()) {
        bool here = g.weatherHere;
        if (ImGui::Checkbox(T("Use the phone's location"), &here)) {
            g.weatherHere = here;
            SaveSettings();
            if (here && !platform::LocationGranted()) platform::AskLocation();
            g.companion->SetWeatherHere(here && platform::LocationGranted());
        }
        if (g.weatherHere) {
            static double checked = -10;
            static bool granted = false;
            if (ImGui::GetTime() - checked > 2) {
                checked = ImGui::GetTime();
                bool now = platform::LocationGranted();
                if (now && !granted) g.companion->SetWeatherHere(true);  // allowed in the meantime
                granted = now;
            }
            if (!granted) {
                Hint(T("LunaLink needs permission to use the location."));
                if (WideButton(T("Allow location"))) platform::AskLocation();
            }
        }
        Hint(g.weatherHere ? T("City (when the location is unknown):") : T("City:"));
    }
    std::string city = g.weatherCity;
    bool changed = TextField("##city", T("City"), city) && city != g.weatherCity;
    if (changed) g.weatherCity = city;
    // on a phone the text comes back from a dialog in one piece; on a desktop, apply when typing ends
    if ((changed && platform::Mobile()) || (!platform::Mobile() && ImGui::IsItemDeactivatedAfterEdit())) {
        SaveSettings();
        g.companion->SetWeatherCity(g.weatherCity, platform::Language());
    }
    if (g.weatherCity.empty() && !g.weatherHere) Hint(T("Type a city to turn weather on."));
    else {
        std::string st = g.companion->WeatherStatus();
        Hint(st.empty() ? T("Fetching...") : st.c_str());
        if (WideButton(T("Refresh the weather"))) g.companion->RefreshWeather();
    }
}

// ---------------------------------------------------------------- find, world clock, sports
void SendWorldClock() {
    auto cities = g.cities;
    g.session->Post(T("World clock"), [cities](WatchSession& s) {
        s.Request(extras::kCmdWorldClock, extras::WorldClock(cities));
        Log("world clock sent: " + std::to_string(cities.size()) + " cities");
    });
}

void AddCity(const std::string& name) {
    if (name.empty() || g.addingCity) return;
    g.addingCity = true;
    std::thread([name] {
        std::string note;
        double lat, lon;
        std::string place;
        auto r = platform::Http(weather::GeocodeRequest(name, platform::Language()));
        if (r.status != 200 || !weather::ParseGeocode(r.body, lat, lon, place)) {
            note = r.status == 200 ? T("City not found.") : T("No connection to the weather service.");
        } else {
            auto f = platform::Http(weather::ForecastRequest(lat, lon));
            weather::Weather w;
            std::string err;
            int offset = 0;
            if (f.status != 200 || !weather::ParseForecast(f.body, w, err) || !weather::ParseOffset(f.body, offset)) {
                note = T("No connection to the weather service.");
            } else {
                extras::City c{place, offset, w.sunriseH, w.sunriseM, w.sunsetH, w.sunsetM, lat, lon};
                std::lock_guard<std::mutex> l(g.m);
                g.cities.push_back(c);
                g.citiesChanged = true;
            }
        }
        std::lock_guard<std::mutex> l(g.m);
        g.cityNote = note;
        g.addingCity = false;
    }).detach();
}

void ReadSportsAndSwitches() {
    g.session->Post(T("Reading the sports list"), [](WatchSession& s) {
        auto f = s.Request(extras::kCmdSports, extras::ReadSports());
        auto sp = extras::ParseSports(f.payload);
        auto sw = extras::ParseActivitySwitches(s.RequestV2(extras::ReadActivitySwitches()));
        std::lock_guard<std::mutex> l(g.m);
        g.sports = sp;
        g.autoDetect = sw;
        if (!sp) Log("sports list: unexpected reply " + Hex(f.payload, 8));
    });
}

std::string SportLabel(int t) {
    const char* n = extras::SportName(t);
    char b[16];
    std::snprintf(b, sizeof b, "#%d", t);
    return n ? T(n) : b;
}

void DrawFind(bool connected) {
    ImGui::BeginDisabled(!connected);
    if (WideButton(T("Find the watch"))) {
        g.session->Send(extras::FindWatch(true));
        Log("find the watch: sent");
    }
    ImGui::EndDisabled();
    Hint(T("Looking for the phone from the watch makes it ring loudly, even when silenced."));

}

void DrawWorldClock(bool connected) {
    int remove = -1;
    for (size_t i = 0; i < g.cities.size(); ++i) {
        auto& c = g.cities[i];
        ImGui::PushID(int(i));
        ImGui::Text("%s  (UTC%+d:%02d)", c.name.c_str(), c.offsetMinutes / 60, std::abs(c.offsetMinutes) % 60);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - Em() * 3);
        if (ImGui::SmallButton(T("Remove"))) remove = int(i);
        ImGui::PopID();
    }
    bool changed = false;
    if (remove >= 0) {
        g.cities.erase(g.cities.begin() + remove);
        changed = true;
    }
    {
        std::lock_guard<std::mutex> l(g.m);
        if (g.citiesChanged) {
            g.citiesChanged = false;
            changed = true;
        }
    }
    if (changed) {
        SaveSettings();
        if (connected) SendWorldClock();
    }
    static std::string newCity;
    bool typed = TextField("##newcity", T("Add a city"), newCity);
    if (g.addingCity) Hint(T("Looking up..."));
    else if (WideButton(T("Add a city")) || (typed && platform::Mobile() && !newCity.empty())) {
        AddCity(newCity);
        newCity.clear();
    }
    {
        std::lock_guard<std::mutex> l(g.m);
        if (!g.cityNote.empty()) Hint(g.cityNote.c_str());
    }

}

void DrawWorkouts(bool connected) {
    ImGui::BeginDisabled(!connected);
    if (WideButton(T("Read from the watch"))) ReadSportsAndSwitches();
    ImGui::EndDisabled();
    std::optional<extras::Sports> sp;
    std::optional<extras::ActivitySwitches> sw;
    {
        std::lock_guard<std::mutex> l(g.m);
        sp = g.sports;
        sw = g.autoDetect;
    }
    if (sw) {
        ImGui::TextUnformatted(T("Detect automatically:"));
        bool any = false;
        // what realme Link offers for the S5 (cycling, swimming and rope keep the watch's values)
        for (int i : {1, 0, 6, 5, 3, 4}) any |= ImGui::Checkbox(T(extras::kActivityNames[i]), &(*sw)[i]);
        if (any) {
            {
                std::lock_guard<std::mutex> l(g.m);
                g.autoDetect = sw;
            }
            Bytes cmd = extras::SetActivitySwitches(*sw);
            g.session->Post(T("Workouts"), [cmd](WatchSession& s) { s.RequestV2(cmd); });
        }
    }
    if (sp) {
        ImGui::Text(T("On the watch (%d of at most %d):"), int(sp->shown.size()), sp->maxShown);
        bool edit = false;
        int up = -1, down = -1, hide = -1, show = -1;
        for (size_t i = 0; i < sp->shown.size(); ++i) {
            ImGui::PushID(int(i));
            if (ImGui::ArrowButton("##up", ImGuiDir_Up)) up = int(i);
            ImGui::SameLine();
            if (ImGui::ArrowButton("##down", ImGuiDir_Down)) down = int(i);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) hide = int(i);
            ImGui::SameLine();
            ImGui::TextUnformatted(SportLabel(sp->shown[i]).c_str());
            ImGui::PopID();
        }
        if (ImGui::TreeNode(T("More workouts"))) {
            for (size_t i = 0; i < sp->hidden.size(); ++i) {
                ImGui::PushID(int(1000 + i));
                ImGui::BeginDisabled(int(sp->shown.size()) >= sp->maxShown);
                if (ImGui::SmallButton("+")) show = int(i);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextUnformatted(SportLabel(sp->hidden[i]).c_str());
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        auto& v = sp->shown;
        if (up > 0) std::swap(v[up], v[up - 1]), edit = true;
        if (down >= 0 && down + 1 < int(v.size())) std::swap(v[down], v[down + 1]), edit = true;
        if (hide >= 0 && v.size() > 1) sp->hidden.insert(sp->hidden.begin(), v[hide]), v.erase(v.begin() + hide), edit = true;
        if (show >= 0) v.push_back(sp->hidden[show]), sp->hidden.erase(sp->hidden.begin() + show), edit = true;
        if (edit) {
            {
                std::lock_guard<std::mutex> l(g.m);
                g.sports = sp;
            }
            Bytes p = extras::WriteSports(*sp);
            g.session->Post(T("Workouts"), [p](WatchSession& s) {
                s.Request(extras::kCmdSports, p);
                Log("sports list saved on the watch");
            });
        }
    }
}

// ---------------------------------------------------------------- contacts, quick replies, reminders, apps
template <class F>
void PostV3(const char* label, uint16_t cmd, Bytes payload, F after) {
    g.session->Post(label, [cmd, payload, after](WatchSession& s) {
        auto f = s.Request(cmd, payload);
        after(f.payload);
    });
}

void DrawNotifications() {
    if (!g.mediaSupported) {
        ImGui::TextWrapped("%s", T("Forwarding notifications needs the full build of LunaLink (notification access, which Play Protect blocks for apps installed from a file)."));
        return;
    }
    if (!g.mediaAccess) {
        ImGui::TextWrapped("%s", T("LunaLink needs notification access to forward notifications."));
        if (WideButton(T("Allow access##notify"))) platform::AskMediaAccess();
        return;
    }
    if (ImGui::Checkbox(T("Forward notifications to the watch"), &g.forwardNotifications)) {
        platform::ForwardNotifications(g.forwardNotifications);
        SaveSettings();
    }
    ImGui::TextDisabled("%s", T("Apps whose icon realme Link already sent (WhatsApp, Messenger, Gmail and others) show it; other apps show without one."));
    if (ImGui::Checkbox(T("Link to the watch's apps (WhatsApp replies, network, location)"), &g.watchAppsOn)) {
        SaveSettings();
        if (g.watchAppsOn && !g.lastAddress.empty()) platform::GlyphixOpen(g.lastAddress);
        if (!g.watchAppsOn) platform::GlyphixClose();
    }
    if (g.watchAppsOn) {
        Hint(g.watchApps && g.watchApps->Up() ? T("Watch apps: connected") : T("Watch apps: connecting..."));
        ImGui::Spacing();
        ImGui::TextUnformatted(T("Map app tiles"));
        Hint(T("Without a key the watch's map shows OpenStreetMap (map) and Esri World Imagery (satellite). "
                                    "With your own Google Maps Platform key (Map Tiles API enabled) it shows Google's maps."));
        std::string key = g.googleMapsKey;
        if (TextField("##gmapskey", T("Google Maps key (optional)"), key, 1) && key != g.googleMapsKey) {
            g.googleMapsKey = key;
            if (g.watchApps) g.watchApps->SetGoogleMapsKey(key);
            SaveSettings();
        }
    }
}

const int kContactPick = 0x7C0A;

void DrawContacts(bool connected) {
    bool sendContacts = false;
    {
        std::lock_guard<std::mutex> l(g.m);
        if (auto it = g.edited.find(kContactPick); it != g.edited.end()) {
            auto nl = it->second.find('\n');
            if (nl != std::string::npos && g.contacts.size() < 40) {
                g.contacts.push_back({it->second.substr(0, nl), it->second.substr(nl + 1)});
                sendContacts = true;
            }
            g.edited.erase(it);
        }
    }
    for (size_t i = 0; i < g.contacts.size(); ++i) {
        ImGui::PushID(int(2000 + i));
        ImGui::Text("%s  %s", g.contacts[i].name.c_str(), g.contacts[i].number.c_str());
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - Em() * 3);
        if (ImGui::SmallButton(T("Remove"))) {
            g.contacts.erase(g.contacts.begin() + i);
            sendContacts = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    if (platform::Mobile() && g.contacts.size() < 40 && WideButton(T("Add a contact"))) platform::PickContact(kContactPick);
    if (sendContacts) {
        SaveSettings();
        if (connected)
            PostV3(T("Favourite contacts"), extras::kCmdContacts, extras::Contacts(g.contacts),
                   [](const Bytes&) { Log("contacts sent"); });
    }

}

void DrawReplies(bool connected) {
    for (int k = 0; k < 2; ++k) {
        ImGui::TextUnformatted(k == 0 ? T("To messages:") : T("To calls:"));
        auto& v = g.replies[k];
        bool changed = false;
        for (size_t i = 0; i < v.size(); ++i) {
            ImGui::PushID(int(3000 + k * 100 + i));
            std::string text = v[i];
            if (TextField("##reply", T("Quick reply"), text) && text != v[i]) {
                v[i] = text;
                changed = !platform::Mobile() ? false : true;
            }
            if (!platform::Mobile() && ImGui::IsItemDeactivatedAfterEdit()) changed = true;
            if (ImGui::SmallButton(T("Remove"))) {
                v.erase(v.begin() + i);
                changed = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        ImGui::PushID(k);
        if (v.size() < 8 && ImGui::Button(T("Add a reply"))) {
            v.push_back(T("OK"));
            changed = true;
        }
        ImGui::PopID();
        if (changed) {
            g.repliesSet = true;
            SaveSettings();
            if (connected)
                PostV3(T("Quick replies"), extras::kCmdQuickReplies, extras::QuickReplies(k, v),
                       [](const Bytes&) { Log("quick replies sent"); });
        }
    }

}

void DrawReminders(bool connected) {
    static const char* repeats[] = {"Once", "Daily", "Weekly", "Monthly", "Yearly"};
    for (size_t i = 0; i < g.reminders.size(); ++i) {
        auto& r = g.reminders[i];
        ImGui::PushID(int(4000 + i));
        ImGui::Text("%s  %04d-%02d-%02d %02d:%02d  (%s)", r.title.c_str(), r.year, r.month, r.day, r.hour, r.minute,
                    T(repeats[std::clamp(r.repeat, 1, 5) - 1]));
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - Em() * 3);
        ImGui::BeginDisabled(!connected);
        if (ImGui::SmallButton(T("Remove"))) {
            auto cmd = extras::ReminderCmd(r, true);
            PostV3(T("Event reminders"), extras::kCmdReminder, cmd, [](const Bytes&) { Log("reminder removed"); });
            g.reminders.erase(g.reminders.begin() + i);
            SaveSettings();
            ImGui::EndDisabled();
            ImGui::PopID();
            break;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    static extras::Reminder draft = [] {
        extras::Reminder r;
        std::time_t t = std::time(nullptr) + 3600;
        std::tm tm = *std::localtime(&t);
        r.year = tm.tm_year + 1900; r.month = tm.tm_mon + 1; r.day = tm.tm_mday; r.hour = tm.tm_hour; r.minute = 0;
        return r;
    }();
    TextField("##remtitle", T("Title"), draft.title);
    ImGui::SetNextItemWidth(-1);
    int date[3] = {draft.year, draft.month, draft.day};
    if (ImGui::InputInt3("##date", date)) draft.year = date[0], draft.month = std::clamp(date[1], 1, 12), draft.day = std::clamp(date[2], 1, 31);
    int tm2[2] = {draft.hour, draft.minute};
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputInt2("##time", tm2)) draft.hour = std::clamp(tm2[0], 0, 23), draft.minute = std::clamp(tm2[1], 0, 59);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##repeat", T(repeats[std::clamp(draft.repeat, 1, 5) - 1]))) {
        for (int i = 0; i < 5; ++i)
            if (ImGui::Selectable(T(repeats[i]), draft.repeat == i + 1)) draft.repeat = i + 1;
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(!connected || draft.title.empty() || g.reminders.size() >= 10);
    if (WideButton(T("Add a reminder"))) {
        int id = 1;
        for (bool used = true; used; ) {
            used = false;
            for (auto& r : g.reminders) if (r.id == id) { used = true; ++id; }
        }
        draft.id = id;
        g.reminders.push_back(draft);
        SaveSettings();
        PostV3(T("Event reminders"), extras::kCmdReminder, extras::ReminderCmd(draft, false),
               [](const Bytes& r) { Log("reminder added (" + Hex(r, 3) + ")"); });
        draft.title.clear();
    }
    ImGui::EndDisabled();
}

void DrawWatch() {
    if (!platform::HasBluetooth()) {
        ImGui::TextWrapped("%s", T("Bluetooth on this system comes in a later version. You can still pack faces on the Faces tab."));
        return;
    }
    LinkState link;
    {
        std::lock_guard<std::mutex> l(g.m);
        link = g.link;
    }
    if (link != LinkState::Off) {
        if (WideButton(T("Disconnect"))) platform::Disconnect();
    } else if (!g.lastAddress.empty()) {
        if (WideButton(T("Connect to the last watch"))) platform::Connect(g.lastAddress);
    }
    // finding watches: up front until one is connected, then folded away
    bool connected = link == LinkState::Connected;
    if (!connected || g.scanning ? true : Fold(T("Other watches"))) {
        if (WideButton(g.scanning ? T("Stop searching") : T("Find watches"))) {
            g.scanning = !g.scanning;
            if (g.scanning) {
                std::lock_guard<std::mutex> l(g.m);
                g.devices.clear();
            }
            g.scanning ? platform::StartScan() : platform::StopScan();
        }
        Hint(T("A watch already paired with this phone is listed first. Close realme Link before connecting: the watch talks to one app at a time."));
        std::vector<Device> devs;
        {
            std::lock_guard<std::mutex> l(g.m);
            devs = g.devices;
        }
        std::stable_sort(devs.begin(), devs.end(), [](const Device& a, const Device& b) { return a.bonded > b.bonded; });
        for (auto& d : devs) {
            ImGui::PushID(d.address.c_str());
            std::string label = (d.name.empty() ? std::string(T("(no name)")) : d.name) + "\n" + d.address +
                                (d.bonded ? std::string("  ·  ") + T("paired") : "");
            if (ImGui::Selectable(label.c_str(), d.address == g.lastAddress, 0, ImVec2(0, Em() * 2.6f))) Connect(d);
            ImGui::PopID();
        }
    }
    if (!platform::Mobile()) return;
    double t = ImGui::GetTime();
    if (t - g.mediaAccessChecked > 2) {
        g.mediaSupported = platform::MediaSupported();
        g.mediaAccess = g.mediaSupported && platform::HasMediaAccess();
        g.mediaAccessChecked = t;
    }
    // used often: open
    if (Fold(T("Music"), true)) {
        platform::Media m = g.companion->NowPlaying();
        if (!g.mediaSupported) {
            Hint(T("The watch's music buttons control the phone's player. Showing the song on the watch needs the full build of LunaLink (notification access, which Play Protect blocks for apps installed from a file)."));
        } else if (!g.mediaAccess) {
            ImGui::TextWrapped("%s", T("To show what the phone plays on the watch and use the watch's music buttons, LunaLink needs notification access."));
            if (WideButton(T("Allow access"))) platform::AskMediaAccess();
        } else if (m.state == 1 || m.state == 2) {
            ImGui::TextWrapped("%s %s%s%s", m.state == 1 ? T("Playing:") : T("Paused:"), m.title.c_str(),
                               m.artist.empty() ? "" : " - ", m.artist.c_str());
        } else {
            Hint(T("Nothing plays right now."));
        }
        if (ImGui::Checkbox(T("Music control on the watch"), &g.musicControl)) {
            SaveSettings();
            bool on = g.musicControl;
            g.session->Post(T("Music"), [on](WatchSession& s) { SendMusicControl(s, on); });
        }
    }
    if (Fold(T("Find"), true)) DrawFind(true);
    // set once, then rarely: closed
    if (Fold(T("Weather"))) DrawWeather();
    if (Fold(T("Notifications"))) DrawNotifications();
    if (Fold(T("World clock"))) DrawWorldClock(true);
    if (Fold(T("Workouts"))) DrawWorkouts(true);
    if (Fold(T("Favourite contacts"))) DrawContacts(true);
    if (Fold(T("Quick replies"))) DrawReplies(true);
    if (Fold(T("Event reminders"))) DrawReminders(true);
    if (Fold(T("Data folder"))) {
        double now = ImGui::GetTime();
        if (now - g.dataFolderChecked > 2) {
            g.dataFolderChecked = now;
            g.dataFolder = platform::DataFolder();
        }
        ImGui::TextWrapped("%s", T("Settings, health data and faces are also copied to a folder you pick. It stays when LunaLink is uninstalled: pick it again after reinstalling and everything comes back."));
        if (!g.dataFolder.empty()) Hint((std::string(T("Folder:")) + " " + g.dataFolder + "/LunaLink").c_str());
        if (WideButton(g.dataFolder.empty() ? T("Pick a folder") : T("Change the folder"))) platform::PickDataFolder();
        if (!g.dataFolderNote.empty()) Hint(g.dataFolderNote.c_str());
    }
}

// ---------------------------------------------------------------- Health tab
using nlohmann::json;

struct Point {
    float t;  // seconds since midnight
    float v;
};

std::vector<Point> Samples(const json& j) {
    std::vector<Point> out;
    if (!j.is_object() || !j.contains("samples")) return out;
    float unit = j.value("unit", "min") == "s" ? 1.f : 60.f;
    for (auto& s : j["samples"])
        if (s.is_array() && s.size() == 2) out.push_back({s[0].get<float>() * unit, s[1].get<float>()});
    return out;
}

// A 24-hour chart: line (gaps over maxGap seconds break it) or bars of barSec width.

void DayChart(const char* id, const std::vector<Point>& pts, ImU32 col, bool bars = false, float barSec = 900, float maxGap = 1800) {
    ImGui::PushID(id);
    float w = ImGui::GetContentRegionAvail().x, h = Em() * 6;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float labelW = ImGui::CalcTextSize("000").x + Em() * 0.3f;
    ImVec2 a(p0.x + labelW, p0.y), b(p0.x + w, p0.y + h);
    ImGui::Dummy(ImVec2(w, h + ImGui::GetTextLineHeightWithSpacing()));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 grid = ImGui::GetColorU32(ImGuiCol_Separator, 0.6f), text = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    dl->AddRect(a, b, grid);
    for (int hr = 0; hr <= 24; hr += 6) {
        float x = a.x + (b.x - a.x) * hr / 24.f;
        if (hr && hr < 24) dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), grid);
        char l[8];
        std::snprintf(l, sizeof l, "%d", hr);
        float tw = ImGui::CalcTextSize(l).x;
        dl->AddText(ImVec2(std::clamp(x - tw / 2, a.x, b.x - tw), b.y + 2), text, l);
    }
    if (pts.empty()) {
        ImGui::PopID();
        return;
    }
    float lo = pts[0].v, hi = pts[0].v;
    for (auto& p : pts) lo = std::min(lo, p.v), hi = std::max(hi, p.v);
    if (bars) lo = 0;
    if (hi - lo < 1) hi = lo + 1;
    float pad = bars ? 0 : (hi - lo) * 0.1f;
    lo -= pad, hi += pad;
    auto X = [&](float t) { return a.x + (b.x - a.x) * std::clamp(t / 86400.f, 0.f, 1.f); };
    auto Y = [&](float v) { return b.y - (b.y - a.y) * (v - lo) / (hi - lo); };
    char l[16];
    std::snprintf(l, sizeof l, "%.0f", hi);
    dl->AddText(ImVec2(p0.x, a.y), text, l);
    std::snprintf(l, sizeof l, "%.0f", lo);
    dl->AddText(ImVec2(p0.x, b.y - ImGui::GetTextLineHeight()), text, l);
    float thick = std::max(1.5f, Em() * 0.1f);
    for (size_t i = 0; i < pts.size(); i++) {
        if (bars) {
            float x0 = X(pts[i].t), x1 = std::max(x0 + 1, X(pts[i].t + barSec) - 1);
            if (pts[i].v > 0) dl->AddRectFilled(ImVec2(x0, Y(pts[i].v)), ImVec2(x1, b.y), col);
        } else if (i && pts[i].t - pts[i - 1].t <= maxGap) {
            dl->AddLine(ImVec2(X(pts[i - 1].t), Y(pts[i - 1].v)), ImVec2(X(pts[i].t), Y(pts[i].v)), col, thick);
        } else {
            dl->AddCircleFilled(ImVec2(X(pts[i].t), Y(pts[i].v)), thick * 1.2f, col);
        }
    }
    ImGui::PopID();
}

void Big(const char* value, const char* label) {
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
    ImGui::TextUnformatted(value);
    ImGui::PopFont();
    Hint(label);
    ImGui::EndGroup();
}

std::string Hm(int minutes) {
    char b[16];
    std::snprintf(b, sizeof b, "%d:%02d", minutes / 60, minutes % 60);
    return b;
}

void Stats(const std::vector<Point>& pts, const char* unit) {
    if (pts.empty()) return;
    float lo = pts[0].v, hi = lo, sum = 0;
    for (auto& p : pts) lo = std::min(lo, p.v), hi = std::max(hi, p.v), sum += p.v;
    ImGui::TextDisabled("%s %.0f%s   %s %.0f%s   %s %.0f%s   (%d)", T("min"), lo, unit, T("avg"), sum / pts.size(), unit, T("max"), hi, unit,
                        int(pts.size()));
}

bool Section(const char* title) {
    ImGui::Spacing();
    return ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
}

// Sends the measuring and alert settings chosen in LunaLink (on connecting and when they change).
void ApplyMonitor(WatchSession& s, const decltype(g.mon)& m) {
    auto send = [&](const std::string& what, const Bytes& cmd) {
        Bytes r;
        try {
            r = s.RequestV2(cmd);
        } catch (const std::exception& e) {
            Log(what + ": " + e.what());
            return;
        }
        if (!monitor::Accepted(cmd, r)) Log(what + ": the watch refused (" + Hex(r, 4) + ")");
    };
    // only what was changed in LunaLink: the rest stays as the watch has it
    if (m.set & m.kHr) send("heart rate settings", monitor::HeartRateCmd(m.hr));
    if (m.set & m.kSpo2) send("SpO2 settings", monitor::Spo2(m.spo2, m.spo2Alert, m.spo2Low));
    if (m.set & m.kStress) send("stress settings", monitor::StressCmd(m.stress));
    if (m.set & m.kNoise) send("noise settings", monitor::NoiseCmd(m.noise));
    if (m.set & m.kMove) send("move reminder", monitor::MoveCmd(m.move));
    if (m.set & m.kWater) send("water reminder", monitor::WaterCmd(m.water));
    if (m.set & m.kCycle) send("cycle reminders", monitor::CycleReminderCmd(m.cycle));
    if (m.set & m.kCycleData) send("cycle", monitor::CycleCmd(m.cycleData));
    if (m.set & m.kProfile) {
        std::time_t t = std::time(nullptr);
        std::tm tm = *std::localtime(&t);
        send("profile", monitor::UserInfoCmd(m.profile, uint32_t(t)));
        send("heart rate zones", monitor::HeartZonesCmd(monitor::Age(m.profile, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday)));
    }
    if (m.set & m.kUnits) send("units", monitor::UnitsCmd(m.units));
    if (m.set & m.kGoals) {
        send("calorie and training goals", monitor::CalorieGoalCmd(m.goals));
        send("step goal", monitor::StepGoalCmd(m.goals));
    }
    Log("measuring settings sent");
}

void PostMonitor() {
    auto m = g.mon;
    g.session->Post(T("Measuring settings"), [m](WatchSession& s) { ApplyMonitor(s, m); });
}

// A switch for one watch setting: shown with a dot until it is changed here (LunaLink cannot read the watch's own).
bool MonitorBox(const char* label, bool& value, unsigned bit) {
    bool known = g.mon.set & bit;
    if (!known) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    bool v = known ? value : false;
    bool changed = ImGui::Checkbox(label, &v);
    if (!known) ImGui::PopItemFlag();
    if (changed) {
        value = known ? v : true;  // the first tap on the dot switches it on
        g.mon.set |= bit;
    }
    return changed;
}

// A date as three numbers, with "Today".
bool DateInput(const char* label, int& year, int& month, int& day) {
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    int v[3] = {day, month, year};
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.65f);
    bool changed = ImGui::InputInt3("##date", v);
    ImGui::SameLine();
    if (ImGui::Button(T("Today"))) {
        std::time_t t = std::time(nullptr);
        std::tm tm = *std::localtime(&t);
        v[0] = tm.tm_mday, v[1] = tm.tm_mon + 1, v[2] = tm.tm_year + 1900;
        changed = true;
    }
    ImGui::PopID();
    if (changed) {
        year = std::clamp(v[2], 1900, 2100);
        month = std::clamp(v[1], 1, 12);
        day = std::clamp(v[0], 1, 31);
    }
    return changed;
}

// Sliders send when let go, switches at once.
void SendWhenLetGo(bool changed, bool& pending) {
    bool sliding = ImGui::IsAnyItemActive();
    if (changed) pending = true;
    if (pending && !sliding) {
        pending = false;
        SaveSettings();
        PostMonitor();
    }
}

void DrawProfile(bool connected) {
    Hint(T("The watch works out calories, distance and heart rate zones from these."));
    bool changed = false;
    ImGui::BeginDisabled(!connected);
    bool profile = g.mon.set & g.mon.kProfile;
    if (ImGui::Checkbox(T("Send my profile to the watch"), &profile)) {
        g.mon.set = profile ? g.mon.set | g.mon.kProfile : g.mon.set & ~unsigned(g.mon.kProfile);
        changed = true;
    }
    if (profile) {
        auto& p = g.mon.profile;
        ImGui::Indent();
        int woman = p.woman ? 1 : 0;
        changed |= ImGui::RadioButton(T("Man"), &woman, 0);
        ImGui::SameLine();
        changed |= ImGui::RadioButton(T("Woman"), &woman, 1);
        p.woman = woman == 1;
        changed |= DateInput(T("Birthday"), p.year, p.month, p.day);
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##cm", &p.heightCm, 100, 230, T("height %d cm"));
        float kg = float(p.weightKg);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##kg", &kg, 30, 250, T("weight %.1f kg"))) p.weightKg = kg, changed = true;
        ImGui::Unindent();
    }
    bool goals = g.mon.set & g.mon.kGoals;
    if (ImGui::Checkbox(T("Send my daily goals to the watch"), &goals)) {
        g.mon.set = goals ? g.mon.set | g.mon.kGoals : g.mon.set & ~unsigned(g.mon.kGoals);
        changed = true;
    }
    if (goals) {
        auto& o = g.mon.goals;
        ImGui::Indent();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##steps", &o.steps, 1000, 30000, T("%d steps"))) o.steps = o.steps / 500 * 500, changed = true;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##kcal", &o.kcal, 50, 1500, T("%d kcal"))) o.kcal = o.kcal / 10 * 10, changed = true;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt("##min", &o.trainingMin, 5, 180, T("training %d min"))) o.trainingMin = o.trainingMin / 5 * 5, changed = true;
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##stand", &o.stand, 1, 16, T("stand up %d times"));
        ImGui::Unindent();
    }
    bool units = g.mon.set & g.mon.kUnits;
    if (ImGui::Checkbox(T("Set the units on the watch"), &units)) {
        g.mon.set = units ? g.mon.set | g.mon.kUnits : g.mon.set & ~unsigned(g.mon.kUnits);
        changed = true;
    }
    if (units) {
        auto& u = g.mon.units;
        auto pick = [&](const char* id, bool& second, const char* a, const char* b) {
            int v = second ? 1 : 0;
            ImGui::PushID(id);
            changed |= ImGui::RadioButton(a, &v, 0);
            ImGui::SameLine();
            changed |= ImGui::RadioButton(b, &v, 1);
            ImGui::PopID();
            second = v == 1;
        };
        ImGui::Indent();
        pick("len", u.miles, "km", T("miles"));
        pick("kg", u.pounds, "kg", "lb");
        pick("temp", u.fahrenheit, "°C", "°F");
        ImGui::Unindent();
    }
    ImGui::EndDisabled();
    static bool pending = false;
    SendWhenLetGo(changed, pending);
}

void DrawMonitor(bool connected) {
    Hint(T("A switch showing a dot is left as the watch has it (LunaLink cannot read it). Once changed here, LunaLink sends it on every connection."));
    bool changed = false;
    bool hr = g.mon.set & g.mon.kHr, spo2 = g.mon.set & g.mon.kSpo2;
    ImGui::BeginDisabled(!connected);
    changed |= MonitorBox(T("Monitor heart rate all day"), g.mon.hr.monitoring, g.mon.kHr);
    if (hr) {
        changed |= ImGui::Checkbox(T("Alert on a high heart rate"), &g.mon.hr.highAlert);
        if (g.mon.hr.highAlert) {
            ImGui::SetNextItemWidth(-1);
            changed |= ImGui::SliderInt("##high", &g.mon.hr.high, 100, 200, T("above %d bpm"));
        }
        changed |= ImGui::Checkbox(T("Alert on a low heart rate"), &g.mon.hr.lowAlert);
        if (g.mon.hr.lowAlert) {
            ImGui::SetNextItemWidth(-1);
            changed |= ImGui::SliderInt("##low", &g.mon.hr.low, 30, 70, T("below %d bpm"));
        }
    }
    changed |= MonitorBox(T("Measure SpO2 all day"), g.mon.spo2, g.mon.kSpo2);
    if (spo2 && g.mon.spo2) {
        changed |= ImGui::Checkbox(T("Alert on low SpO2"), &g.mon.spo2Alert);
        if (g.mon.spo2Alert) {
            ImGui::SetNextItemWidth(-1);
            changed |= ImGui::SliderInt("##spo2", &g.mon.spo2Low, 80, 95, T("below %d %%"));
        }
    }
    // helpers for the alerts' hours, days and repeat
    auto hours = [&](const char* id, int& from, int& to) {
        int span[2] = {from, to};
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderInt2(id, span, 0, 23, T("%d:00"))) {
            from = std::min(span[0], span[1]);
            to = std::max(span[0], span[1]);
            changed = true;
        }
    };
    auto days = [&](uint8_t& mask) {
        static const char* names[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        for (int d = 0; d < 7; ++d) {
            if (d) ImGui::SameLine();
            bool on = mask & monitor::DayBit(d);
            ImGui::PushID(d);
            if (ImGui::Checkbox(T(names[d]), &on)) {
                mask = on ? uint8_t(mask | monitor::DayBit(d)) : uint8_t(mask & ~monitor::DayBit(d));
                changed = true;
            }
            ImGui::PopID();
        }
    };
    auto every = [&](const char* id, int& minutes) {
        static const int choices[] = {15, 30, 60, 90, 120, 150};
        ImGui::SetNextItemWidth(-1);
        std::string now = std::to_string(minutes) + " min";
        if (ImGui::BeginCombo(id, (std::string(T("every")) + " " + now).c_str())) {
            for (int c : choices)
                if (ImGui::Selectable((std::to_string(c) + " min").c_str(), c == minutes)) minutes = c, changed = true;
            ImGui::EndCombo();
        }
    };
    auto section = [&](unsigned bit, bool on, const char* id) {
        return (g.mon.set & bit) && on ? (ImGui::PushID(id), ImGui::Indent(), true) : false;
    };
    auto end = [] { ImGui::Unindent(); ImGui::PopID(); };

    changed |= MonitorBox(T("Measure stress all day"), g.mon.stress.on, g.mon.kStress);
    if (section(g.mon.kStress, g.mon.stress.on, "stress")) {
        changed |= ImGui::Checkbox(T("Remind me when stress is high (80 or more)"), &g.mon.stress.alert);
        if (g.mon.stress.alert) {
            hours("##h", g.mon.stress.from, g.mon.stress.to);
            every("##e", g.mon.stress.every);
            days(g.mon.stress.days);
        }
        end();
    }
    changed |= MonitorBox(T("Measure noise"), g.mon.noise.on, g.mon.kNoise);
    if (section(g.mon.kNoise, g.mon.noise.on, "noise")) {
        changed |= ImGui::Checkbox(T("Alert on loud surroundings"), &g.mon.noise.alert);
        if (g.mon.noise.alert) {
            ImGui::SetNextItemWidth(-1);
            changed |= ImGui::SliderInt("##db", &g.mon.noise.dB, 70, 100, T("above %d dB"));
            hours("##h", g.mon.noise.from, g.mon.noise.to);
            every("##e", g.mon.noise.every);
            days(g.mon.noise.days);
        }
        end();
    }
    changed |= MonitorBox(T("Remind me to drink water"), g.mon.water.on, g.mon.kWater);
    if (section(g.mon.kWater, g.mon.water.on, "water")) {
        hours("##h", g.mon.water.from, g.mon.water.to);
        every("##e", g.mon.water.every);
        days(g.mon.water.days);
        changed |= ImGui::Checkbox(T("Do not disturb"), &g.mon.water.quiet);
        if (g.mon.water.quiet) hours("##q", g.mon.water.quietFrom, g.mon.water.quietTo);
        end();
    }
    changed |= MonitorBox(T("Remind me to move"), g.mon.move.on, g.mon.kMove);
    if (section(g.mon.kMove, g.mon.move.on, "move")) {
        hours("##h", g.mon.move.from, g.mon.move.to);
        changed |= ImGui::Checkbox(T("Quiet from 12:00 to 14:00"), &g.mon.move.quietAtNoon);
        end();
    }
    changed |= MonitorBox(T("Cycle reminders"), g.mon.cycle.on, g.mon.kCycle);
    if (section(g.mon.kCycle, g.mon.cycle.on, "cycle")) {
        auto& c = g.mon.cycle;
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##period", &c.periodDays, 0, 7, T("period: %d day(s) before"));
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##ovulation", &c.ovulationDays, 0, 7, T("ovulation: %d day(s) before"));
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##hour", &c.hour, 0, 23, T("at %02d h"));
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##minute", &c.minute, 0, 59, T("and %02d min"));
        end();
    }
    changed |= MonitorBox(T("Cycle tracking"), g.mon.cycleData.on, g.mon.kCycleData);
    if (section(g.mon.kCycleData, g.mon.cycleData.on, "cycleData")) {
        auto& c = g.mon.cycleData;
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##len", &c.periodDays, 1, 15, T("the period lasts %d day(s)"));
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::SliderInt("##cycle", &c.cycleDays, 15, 60, T("%d days between periods"));
        changed |= DateInput(T("First day of the last period"), c.year, c.month, c.day);
        end();
    }
    ImGui::EndDisabled();
    if (g.mon.set && ImGui::SmallButton(T("Leave all to the watch"))) {
        g.mon.set = 0;
        SaveSettings();
    }
    // sliders send when let go, switches at once
    bool sliding = ImGui::IsAnyItemActive() && ImGui::IsMouseDown(0);
    static bool pending = false;
    if (changed) pending = true;
    if (pending && !sliding) {
        pending = false;
        SaveSettings();
        PostMonitor();
    }
}

// Rarely changed: below the charts, closed.
void DrawHealthSettings(bool connected) {
    ImGui::Spacing();
    if (Fold(T("You and your goals"))) DrawProfile(connected);
    if (Fold(T("Measuring on the watch"))) DrawMonitor(connected);
    if (platform::Mobile() && Fold("Health Connect")) {
        double t = ImGui::GetTime();
        if (t - g.hcChecked > 2) {
            g.hcChecked = t;
            g.hcAvailable = platform::HealthConnectAvailable();
            g.hcGranted = g.hcAvailable && platform::HealthConnectGranted();
        }
        if (!g.hcAvailable) {
            Hint(T("Health Connect (for Fit and other health apps) needs Android 14 or newer."));
        } else if (!g.hcGranted) {
            if (ImGui::Button(T("Connect to Health Connect"))) {
                platform::HealthConnectAsk();
                g.healthConnect = true;
                SaveSettings();
            }
        } else {
            bool on = g.healthConnect;
            if (ImGui::Checkbox(T("Send to Health Connect after each sync"), &on)) {
                g.healthConnect = on;
                SaveSettings();
            }
            if (ImGui::Button(T("Send all days")))
                for (auto& d : g.store->Days()) WriteHealthConnect(d);
        }
    }
}

void DrawHealth() {
    int v = g.healthVersion.load();
    if (v != g.shownVersion) {
        g.shownVersion = v;
        g.days = g.store->Days();
        if (!g.days.empty() && std::find(g.days.begin(), g.days.end(), g.day) == g.days.end()) g.day = g.days.back();
        g.dayData = g.day.empty() ? json::object() : g.store->Load(g.day);
    }
    SessionStatus st = g.session->Status();
    bool connected = platform::BleTransport().Connected();
    ImGui::BeginDisabled(!connected || st.busy);
    if (ImGui::Button(T("Sync now"))) PostSync();
    ImGui::EndDisabled();
    if (!st.lastSync.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s %s", T("Last sync:"), st.lastSync.c_str());
    }
    if (g.days.empty()) {
        ImGui::TextWrapped("%s", T("No health data yet. Connect the watch: it syncs on every connection."));
        DrawHealthSettings(connected);
        return;
    }
    // day picker
    auto it = std::find(g.days.begin(), g.days.end(), g.day);
    size_t idx = it == g.days.end() ? g.days.size() - 1 : size_t(it - g.days.begin());
    float bw = Em() * 2.5f;
    ImGui::BeginDisabled(idx == 0);
    if (ImGui::Button("<", ImVec2(bw, 0))) idx--;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(g.days[idx].c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(idx + 1 >= g.days.size());
    if (ImGui::Button(">", ImVec2(bw, 0))) idx++;
    ImGui::EndDisabled();
    if (g.days[idx] != g.day) {
        g.day = g.days[idx];
        g.dayData = g.store->Load(g.day);
    }
    const json& d = g.dayData;

    if (d.contains("activity") && Section(T("Activity"))) {
        const json& a = d["activity"];
        char b[32];
        std::snprintf(b, sizeof b, "%d", a.value("steps", 0));
        Big(b, T("steps"));
        ImGui::SameLine(0, Em() * 2);
        std::snprintf(b, sizeof b, "%.2f km", a.value("distance", 0) / 1000.0);
        Big(b, T("distance"));
        ImGui::SameLine(0, Em() * 2);
        std::snprintf(b, sizeof b, "%d", a.value("kcal", 0));
        Big(b, T("kcal"));
        std::vector<Point> steps;
        for (auto& i : a["items"]) steps.push_back({i[0].get<float>() * 60, i[1].get<float>()});
        DayChart("steps", steps, IM_COL32(90, 200, 130, 255), true, a.value("interval", 15) * 60.f);
    }
    if (d.contains("heart") && Section(T("Heart rate"))) {
        auto pts = Samples(d["heart"]);
        Stats(pts, "");
        int rest = d["heart"].value("resting", 0);
        if (rest) ImGui::TextDisabled("%s %d", T("resting"), rest);
        DayChart("hr", pts, IM_COL32(235, 90, 90, 255), false, 0, 900);
    }
    if (d.contains("sleep") && Section(T("Sleep"))) {
        const json& sl = d["sleep"];
        Big(Hm(sl.value("total", 0)).c_str(), T("asleep"));
        ImGui::SameLine(0, Em() * 2);
        Big((sl.value("fellAsleep", std::string()) + " - " + sl.value("wokeUp", std::string())).c_str(), "");
        static const ImU32 col[5] = {0, IM_COL32(240, 160, 70, 255), IM_COL32(120, 180, 240, 255), IM_COL32(50, 90, 200, 255),
                                     IM_COL32(170, 110, 230, 255)};
        int total = 0;
        for (auto& s : sl["stages"]) total += s[1].get<int>();
        float w = ImGui::GetContentRegionAvail().x, h = Em() * 2;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(w, h));
        float x = p.x;
        for (auto& s : sl["stages"]) {
            int stage = s[0].get<int>(), m = s[1].get<int>();
            float x1 = x + w * m / std::max(1, total);
            float top = p.y + h * (stage == 1 ? 0.f : stage == 4 ? 0.2f : stage == 2 ? 0.4f : 0.6f);
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, top), ImVec2(x1, p.y + h), col[stage >= 1 && stage <= 4 ? stage : 2]);
            x = x1;
        }
        const char* names[5] = {"", T("awake"), T("light"), T("deep"), T("REM")};
        const char* keys[5] = {"", "awake", "light", "deep", "rem"};
        for (int i = 1; i <= 4; i++) {
            if (i > 1) ImGui::SameLine(0, Em());
            ImVec2 q = ImGui::GetCursorScreenPos();
            float e = Em() * 0.7f, dy = (ImGui::GetTextLineHeight() - e) / 2;
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(q.x, q.y + dy), ImVec2(q.x + e, q.y + dy + e), col[i]);
            ImGui::Dummy(ImVec2(e, ImGui::GetTextLineHeight()));
            ImGui::SameLine(0, Em() * 0.3f);
            ImGui::Text("%s %s", names[i], Hm(sl.value(keys[i], 0)).c_str());
        }
    }
    struct Small {
        const char* key;
        const char* title;
        const char* unit;
        ImU32 col;
    };
    const Small smalls[] = {{"spo2", T("Blood oxygen"), "%", IM_COL32(80, 190, 230, 255)},
                            {"stress", T("Stress"), "", IM_COL32(230, 180, 60, 255)},
                            {"hrv", T("Heart rate variability"), " ms", IM_COL32(200, 120, 200, 255)},
                            {"noise", T("Noise"), " dB", IM_COL32(160, 160, 170, 255)}};
    for (auto& s : smalls) {
        if (!d.contains(s.key) || !Section(s.title)) continue;
        auto pts = Samples(d[s.key]);
        Stats(pts, s.unit);
        DayChart(s.key, pts, s.col, false, 0, 4 * 3600);
    }
    DrawHealthSettings(connected);
}

// ---------------------------------------------------------------- Faces tab
void DrawApps() {
    SessionStatus st = g.session->Status();
    bool connected = platform::BleTransport().Connected();
    bool can = connected && !st.busy;
    if (!g.appLibraryRead) ReadAppLibrary();
    std::vector<extras::App> onWatch;
    bool read;
    {
        std::lock_guard<std::mutex> l(g.m);
        onWatch = g.apps;
        read = g.appsRead;
    }
    if (connected && !read && !st.busy) {  // read the list once a connection is there
        {
            std::lock_guard<std::mutex> l(g.m);
            g.appsRead = true;
        }
        g.session->Post(T("Apps on the watch"), [](WatchSession& s) { ReadWatchApps(s); });
    }

    ImGui::BeginDisabled(!can);
    if (WideButton(T("Install an app from a file (.app)"))) platform::PickFile();
    if (ImGui::Button(T("Refresh##apps"))) g.session->Post(T("Apps on the watch"), [](WatchSession& s) { ReadWatchApps(s); });
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("Look in the folder"))) {
        g.appsNote = T("Looking...");
        platform::RescanDataFolder("apps");
    }
    if (!g.appsNote.empty()) {
        ImGui::SameLine();
        Hint(g.appsNote.c_str());
    }
    Hint(T("Apps installed from a file are kept on the phone, in the data folder's LunaLink/apps. .app files copied there show up after \"Look in the folder\"."));

    float icon = Em() * 3;
    auto row = [&](const State::LibApp* lib, const std::string& package, const std::string& version, uint32_t size) {
        ImGui::BeginGroup();
        if (lib && lib->tex) ImGui::Image(ImTextureRef(lib->tex), ImVec2(icon, icon));
        else ImGui::Dummy(ImVec2(icon, icon));
        ImGui::EndGroup();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(lib ? lib->info.name.c_str() : package.c_str());
        if (size) ImGui::TextDisabled("%s  %s  %u KB", package.c_str(), version.c_str(), size / 1024);
        else ImGui::TextDisabled("%s  %s", package.c_str(), version.c_str());
    };

    ImGui::SeparatorText(T("On the watch"));
    if (!connected) Hint(T("Connect to the watch to see its apps."));
    else if (read && onWatch.empty() && !st.busy) Hint(T("No apps."));
    for (auto& a : onWatch) {
        const State::LibApp* lib = LibraryApp(a.package);
        ImGui::PushID(("w" + a.package).c_str());
        row(lib, a.package, a.version, a.size);
        ImGui::BeginDisabled(!can);
        if (lib && lib->info.versionName != a.version && !lib->info.versionName.empty()) {
            std::string label = std::string(T("Install")) + " " + lib->info.versionName;
            if (ImGui::Button(label.c_str())) InstallFile(AppsDir() + lib->file, ReadAll(AppsDir() + lib->file));
            ImGui::SameLine();
        }
        if (ImGui::Button(T("Uninstall"))) g.confirmUninstall = a.package;
        ImGui::EndDisabled();
        if (lib) {
            ImGui::SameLine();
            if (ImGui::Button(T("Save"))) platform::SaveFile(lib->file, ReadAll(AppsDir() + lib->file));
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }

    bool any = false;
    for (auto& lib : g.appLibrary) {
        bool there = std::any_of(onWatch.begin(), onWatch.end(), [&](auto& a) { return a.package == lib.info.package; });
        if (there) continue;
        if (!any) {
            ImGui::SeparatorText(T("On the phone"));
            any = true;
        }
        ImGui::PushID(("l" + lib.file).c_str());
        row(&lib, lib.info.package, lib.info.versionName, 0);
        ImGui::BeginDisabled(!can);
        if (ImGui::Button(T("Install"))) InstallFile(AppsDir() + lib.file, ReadAll(AppsDir() + lib.file));
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("Save"))) platform::SaveFile(lib.file, ReadAll(AppsDir() + lib.file));
        ImGui::SameLine();
        if (ImGui::Button(T("Delete"))) g.confirmForgetApp = lib.file;
        ImGui::EndGroup();
        ImGui::PopID();
    }

    if (!g.confirmUninstall.empty()) ImGui::OpenPopup("##uninstall");
    if (ImGui::BeginPopupModal("##uninstall", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        const State::LibApp* lib = LibraryApp(g.confirmUninstall);
        ImGui::Text("%s %s?", T("Uninstall"), lib ? lib->info.name.c_str() : g.confirmUninstall.c_str());
        if (!lib) Hint(T("It is not kept on the phone: installing it again needs its .app file."));
        if (ImGui::Button(T("Uninstall"), ImVec2(Em() * 6, 0))) {
            std::string pkg = g.confirmUninstall;
            g.session->Post(std::string(T("Uninstalling")) + " " + pkg, [pkg](WatchSession& s) {
                s.Request(extras::kCmdApps, extras::UninstallApp(pkg));
                ReadWatchApps(s);
                Log("uninstalled " + pkg);
            });
            g.confirmUninstall.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel"), ImVec2(Em() * 6, 0))) {
            g.confirmUninstall.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!g.confirmForgetApp.empty()) ImGui::OpenPopup("##forgetapp");
    if (ImGui::BeginPopupModal("##forgetapp", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("%s %s?", T("Delete from the phone"), g.confirmForgetApp.c_str());
        if (ImGui::Button(T("Delete"), ImVec2(Em() * 6, 0))) {
            std::error_code ec;
            std::filesystem::remove(AppsDir() + g.confirmForgetApp, ec);
            platform::RemoveFromDataFolder("apps/" + g.confirmForgetApp);
            ReadAppLibrary();
            g.confirmForgetApp.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel"), ImVec2(Em() * 6, 0))) {
            g.confirmForgetApp.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DrawFaces() {
    SessionStatus st = g.session->Status();
    bool connected = platform::BleTransport().Connected();
    if (platform::HasBluetooth()) {
        ImGui::BeginDisabled(!connected || st.busy);
        if (WideButton(T("Install a face from a file"))) platform::PickFile();
        Hint(T("A .zip face folder, a .iwf or a .iwf.lz. A face with the same name is replaced."));
        if (ImGui::Button(T("Refresh"))) g.session->Post(T("Reading faces"), [](WatchSession& s) { s.ListFaces(); });
        ImGui::EndDisabled();
        if (st.facesKnown) {
            ImGui::SameLine();
            ImGui::Text("%s %d / %d", T("Slots used:"), int(st.faces.size()), cmd::kFaceSlots);
        }
        ImGui::Separator();
        float thumb = Em() * 4;
        auto preview = [&](const std::string& f) {
            const State::Thumb* t = Thumbnail(f);
            if (t) {
                float sc = std::min(thumb / t->w, thumb / t->h);
                ImGui::Image(ImTextureRef(t->tex), ImVec2(t->w * sc, t->h * sc));
                if (ImGui::IsItemClicked()) g.bigPreview = f;
            } else {
                ImGui::Dummy(ImVec2(thumb, thumb));  // installed elsewhere: the watch cannot send pictures back
            }
        };
        for (auto& f : st.faces) {
            ImGui::PushID(f.c_str());
            ImGui::BeginGroup();
            preview(f);
            ImGui::EndGroup();
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(f.c_str());
            ImGui::BeginDisabled(!connected || st.busy);
            if (ImGui::Button(T("Show")))
                g.session->Post(std::string(T("Switching to")) + " " + f, [f](WatchSession& s) {
                    s.FaceCommand(cmd::kFaceSet, f);
                    Log("now showing " + f);
                });
            ImGui::SameLine();
            if (ImGui::Button(T("Delete"))) g.confirmDelete = f;
            ImGui::EndDisabled();
            if (InLibrary(f)) {
                ImGui::SameLine();
                if (ImGui::Button(T("Save"))) platform::SaveFile(f, ReadAll(LibraryDir() + f));
            }
            ImGui::EndGroup();
            ImGui::PopID();
        }
        // faces kept on the phone but not on the watch
        if (!g.libraryRead) ReadLibrary();
        bool any = false;
        for (auto& f : g.library) {
            if (std::find(st.faces.begin(), st.faces.end(), f) != st.faces.end()) continue;
            if (!any) {
                ImGui::SeparatorText(T("On the phone"));
                any = true;
            }
            ImGui::PushID(("lib" + f).c_str());
            ImGui::BeginGroup();
            preview(f);
            ImGui::EndGroup();
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(f.c_str());
            ImGui::BeginDisabled(!connected || st.busy);
            if (ImGui::Button(T("Install"))) InstallFile(f, ReadAll(LibraryDir() + f));
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(T("Save"))) platform::SaveFile(f, ReadAll(LibraryDir() + f));
            ImGui::SameLine();
            if (ImGui::Button(T("Delete"))) g.confirmForget = f;
            ImGui::EndGroup();
            ImGui::PopID();
        }
        Hint(T("Previews and saving work for faces installed with LunaLink: the watch cannot send a face back."));
        if (connected && !st.facesKnown && !st.busy) Hint(T("Tap Refresh to read the faces from the watch."));
    } else {
        ImGui::TextWrapped("%s", T("Pack a face folder (.zip) into the .iwf.lz the watch takes. Path:"));
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##path", &g.desktopPath);
        if (WideButton(T("Pack"))) {
            std::ifstream f(g.desktopPath, std::ios::binary);
            Bytes b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            try {
                if (b.empty()) throw std::runtime_error(T("cannot read the file"));
                FaceUpload u = PrepareFace(g.desktopPath, b);
                std::string out = g.desktopPath.substr(0, g.desktopPath.find_last_of("/\\") + 1) + u.name + ".lz";
                std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(u.lz.data()), std::streamsize(u.lz.size()));
                g.desktopResult = out;
                for (auto& l : u.log) Log(l);
            } catch (const std::exception& e) {
                g.desktopResult = e.what();
            }
        }
        ImGui::TextWrapped("%s", g.desktopResult.c_str());
    }

    if (!g.confirmDelete.empty()) ImGui::OpenPopup("##del");
    if (ImGui::BeginPopupModal("##del", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("%s %s?", T("Delete"), g.confirmDelete.c_str());
        if (ImGui::Button(T("Delete"), ImVec2(Em() * 6, 0))) {
            std::string f = g.confirmDelete;
            g.session->Post(std::string(T("Deleting")) + " " + f, [f](WatchSession& s) {
                s.FaceCommand(cmd::kFaceDelete, f);
                s.ListFaces();
            });
            g.confirmDelete.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel"), ImVec2(Em() * 6, 0))) {
            g.confirmDelete.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!g.confirmForget.empty()) ImGui::OpenPopup("##forget");
    if (ImGui::BeginPopupModal("##forget", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("%s %s?", T("Delete from the phone"), g.confirmForget.c_str());
        if (ImGui::Button(T("Delete"), ImVec2(Em() * 6, 0))) {
            std::error_code ec;
            std::filesystem::remove(LibraryDir() + g.confirmForget, ec);
            platform::RemoveFromDataFolder("faces/" + g.confirmForget);
            DropThumb(g.confirmForget);
            ReadLibrary();
            g.confirmForget.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Cancel"), ImVec2(Em() * 6, 0))) {
            g.confirmForget.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (!g.bigPreview.empty()) ImGui::OpenPopup("##preview");
    if (ImGui::BeginPopupModal("##preview", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        if (const State::Thumb* t = Thumbnail(g.bigPreview)) {
            float side = std::min(ImGui::GetMainViewport()->WorkSize.x, ImGui::GetMainViewport()->WorkSize.y) * 0.75f;
            float sc = std::min(side / t->w, side / t->h);
            ImGui::Image(ImTextureRef(t->tex), ImVec2(t->w * sc, t->h * sc));
        }
        ImGui::TextUnformatted(g.bigPreview.c_str());
        if (ImGui::Button(T("Close"), ImVec2(-1, 0)) || (ImGui::IsMouseReleased(0) && !ImGui::IsWindowHovered())) {
            g.bigPreview.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------- Assistant tab
// A text field. On a phone it is a box that opens Android's own text dialog (paste works there); ImGui's field
// elsewhere. kind: 0 one line, 1 a key (shown masked), 2 several lines.
bool TextField(const char* id, const char* title, std::string& value, int kind, float height) {
    if (!platform::Mobile()) {
        ImGui::SetNextItemWidth(-1);
        if (kind == 2) return ImGui::InputTextMultiline(id, &value, ImVec2(-1, height > 0 ? height : Em() * 5));
        return ImGui::InputText(id, &value, kind == 1 ? ImGuiInputTextFlags_Password : 0);
    }
    int key = int(ImGui::GetID(id));
    bool changed = false;
    {
        std::lock_guard<std::mutex> l(g.m);
        if (auto it = g.edited.find(key); it != g.edited.end()) {
            changed = it->second != value;
            value = it->second;
            g.edited.erase(it);
        }
    }
    std::string shown = value;
    if (kind == 1 && shown.size() > 8) shown = shown.substr(0, 4) + std::string(8, '*') + shown.substr(shown.size() - 4);
    else if (kind == 1) shown = std::string(shown.size(), '*');
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, kind == 2 ? 0.0f : 0.5f));
    float h = kind == 2 ? (height > 0 ? height : Em() * 5) : 0;
    std::string label = (shown.empty() ? std::string(" ") : shown) + "##box";
    if (kind == 2) ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    if (ImGui::Button(label.c_str(), ImVec2(-1, h)))
        platform::EditText(key, title, value, kind, T("OK"), T("Cancel"));
    if (kind == 2) ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    ImGui::PopID();
    return changed;
}

void KeyField(const char* label, std::string& key) {
    ImGui::TextUnformatted(label);
    TextField((std::string("##") + label).c_str(), label, key, 1);
}

void DrawAssistant() {
    using assistant::Provider;
    assistant::Config& c = g.aiEdit;
    ImGui::TextWrapped("%s", T("The watch's voice button asks the assistant you choose here, with your own API key. Groq is free."));
    // menus list Groq first: a free key, no card
    static const Provider speechList[] = {Provider::Groq, Provider::Gemini, Provider::OpenAI};
    static const Provider answerList[] = {Provider::Groq, Provider::Gemini, Provider::OpenAI, Provider::Claude};
    auto combo = [](const char* id, Provider& p, const Provider* list, int n) {
        int cur = 0;
        for (int i = 0; i < n; i++)
            if (list[i] == p) cur = i;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo(id, assistant::Name(list[cur]))) {
            for (int i = 0; i < n; i++)
                if (ImGui::Selectable(assistant::Name(list[i]), i == cur)) p = list[i];
            ImGui::EndCombo();
        }
    };
    if (c.speech == Provider::Claude) c.speech = Provider::Groq;
    ImGui::TextUnformatted(T("Listens (speech to text)"));
    combo("##speech", c.speech, speechList, 3);
    ImGui::TextUnformatted(T("Answers"));
    combo("##answer", c.answer, answerList, 4);
    auto uses = [&](Provider p) { return c.speech == p || c.answer == p; };
    if (uses(Provider::Groq)) {
        KeyField(T("Groq API key"), c.groqKey);
        Hint(T("Free, no card: console.groq.com, then API Keys."));
    }
    if (uses(Provider::Gemini)) KeyField(T("Gemini API key"), c.geminiKey);
    if (uses(Provider::OpenAI)) KeyField(T("OpenAI API key"), c.openaiKey);
    if (uses(Provider::Claude)) KeyField(T("Claude API key"), c.claudeKey);
    if (ImGui::CollapsingHeader(T("Models and instructions"))) {
        auto field = [](const char* label, std::string& v) {
            ImGui::TextUnformatted(label);
            TextField((std::string("##") + label).c_str(), label, v);
        };
        field("Gemini", c.geminiModel);
        field("OpenAI", c.openaiModel);
        field(T("OpenAI speech to text"), c.openaiSpeechModel);
        field("Claude", c.claudeModel);
        field("Groq", c.groqModel);
        field(T("Groq speech to text"), c.groqSpeechModel);
        field(T("Spoken language (pl, en...; empty: detect)"), c.speechLanguage);
        ImGui::Checkbox(T("Read answers aloud"), &c.speakAnswers);
        ImGui::TextUnformatted(T("Extra instructions for the assistant"));
        TextField("##instr", T("Extra instructions for the assistant"), c.instructions, 2);
    }
    if (auto u = g.companion->TakeConfigUpdate()) {  // a retired model was replaced
        c.groqModel = u->groqModel;
        c.openaiModel = u->openaiModel;
    }
    {  // changes apply at once; written to disk when no field is being edited
        static std::string applied = g.aiEdit.ToJson().dump();
        std::string now = c.ToJson().dump();
        if (now != applied && !ImGui::IsAnyItemActive()) {
            applied = now;
            g.companion->SetAssistant(c);
            if (g.watchApps) g.watchApps->SetAssistant(c);
            SaveSettings();
        }
    }
    ImGui::SeparatorText(T("Try it"));
    TextField("##q", T("Try it"), g.aiQuestion);
    bool thinking = g.companion->Thinking();
    ImGui::BeginDisabled(thinking || g.aiQuestion.empty());
    if (ImGui::Button(T("Ask"), ImVec2(-1, 0))) {
        g.companion->SetAssistant(c);
        if (g.watchApps) g.watchApps->SetAssistant(c);
        g.companion->AskText(g.aiQuestion);
        g.aiQuestion.clear();
    }
    ImGui::EndDisabled();
    if (thinking) Hint(T("Thinking..."));
    auto conv = g.companion->Conversation();
    for (auto it = conv.rbegin(); it != conv.rend(); ++it) {
        ImGui::Separator();
        Hint(it->time.c_str());
        if (!it->question.empty()) ImGui::TextWrapped("> %s", it->question.c_str());
        if (!it->answer.empty()) ImGui::TextWrapped("%s", it->answer.c_str());
        else ImGui::TextColored(ImVec4(1, 0.5f, 0.45f, 1), "%s", it->error.c_str());
    }
}

// ---------------------------------------------------------------- Log tab
void DrawLog() {
    if (ImGui::Button(T("Copy"))) {
        std::string all;
        std::lock_guard<std::mutex> l(g.m);
        for (auto& s : g.log) all += s + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(T("Save to file"))) {  // the whole log, however long (the clipboard may cut it)
        std::string all;
        {
            std::lock_guard<std::mutex> l(g.m);
            for (auto& s : g.log) all += s + "\n";
        }
        platform::SaveFile("lunalink-log.txt", Bytes(all.begin(), all.end()));
    }
    ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_Borders);
    {
        std::lock_guard<std::mutex> l(g.m);
        for (auto& s : g.log) ImGui::TextWrapped("%s", s.c_str());
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - Em()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}
}  // namespace

void AppInit() {
    SetLanguage(platform::Language());
    LoadSettings();
    platform::Callbacks cb;
    cb.onDevice = [](const Device& d) {
        std::lock_guard<std::mutex> l(g.m);
        for (auto& x : g.devices)
            if (x.address == d.address) {
                if (!d.name.empty()) x.name = d.name;
                x.rssi = d.rssi;
                x.bonded |= d.bonded;
                return;
            }
        g.devices.push_back(d);
    };
    cb.onState = [](LinkState s, const std::string& note) {
        {
            std::lock_guard<std::mutex> l(g.m);
            if (s == LinkState::Connected && g.link != LinkState::Connected) g.freshConnect = true;
            g.link = s;
            g.linkNote = note;
        }
        if (!note.empty()) Log(note);
        if (s == LinkState::Off && g.session) g.session->OnDisconnected();
    };
    cb.onNotify = [](int channel, const Bytes& b) {
        if (g.session) g.session->OnNotify(b, channel);
    };
    cb.onFile = [](const std::string& name, Bytes data) {
        std::lock_guard<std::mutex> l(g.m);
        g.picked = std::make_pair(name, std::move(data));
    };
    cb.onLog = [](const std::string& s) { Log(s); };
    cb.onRescanned = [](int files) {
        std::lock_guard<std::mutex> l(g.m);
        g.appsRescanned = files;
    };
    cb.onRestored = [](int files) {
        std::lock_guard<std::mutex> l(g.m);
        g.restored = files;
    };
    cb.onGlyphixData = [](const Bytes& d) {
        if (g.watchApps) g.watchApps->OnData(d);
    };
    cb.onGlyphixState = [](bool up) {
        if (g.watchApps) g.watchApps->OnState(up);
    };
    cb.onNotification = [](const std::string& key, const std::string& pkg, const std::string& app,
                           const std::string& title, const std::string& text) {
        if (!g.forwardNotifications || !g.session || !platform::BleTransport().Connected()) return;
        if (g.watchApps) g.watchApps->OnNotification(key, pkg, title, text);
        uint16_t id = extras::AppId(pkg);
        g.session->SendV3(extras::kCmdNotification, extras::Notification(id, g.notificationNumber++, app, title, text));
        Log("notification sent: " + app + (id ? "" : " (no icon on the watch)"));
    };
    cb.onText = [](int id, const std::string& text) {
        std::lock_guard<std::mutex> l(g.m);
        g.edited[id] = text;
    };
    cb.onMedia = [](const platform::Media& m) {
        if (g.companion) g.companion->OnMedia(m);
    };
    g.session = std::make_unique<WatchSession>(platform::BleTransport(), [](const std::string& s) { Log(s); });
    g.companion = std::make_unique<Companion>(*g.session, platform::BleTransport(), [](const std::string& s) { Log(s); });
    g.watchApps = std::make_unique<WatchApps>([](const std::string& s) { Log(s); });
    g.companion->SetAssistant(g.aiEdit);
    if (g.watchApps) g.watchApps->SetAssistant(g.aiEdit);
    if (g.watchApps) g.watchApps->SetGoogleMapsKey(g.googleMapsKey);
    g.companion->SetWeatherCity(g.weatherCity, platform::Language());
    g.companion->SetWeatherHere(g.weatherHere && platform::LocationGranted());
    platform::ForwardNotifications(g.forwardNotifications);
    g.session->SetEventHandler([](const Incoming& in) {
        if (g.companion) g.companion->OnWatchEvent(in);
    });
    g.store = std::make_unique<health::Store>(platform::DataDir() + "health");
    platform::Init(cb);
    Log(std::string("LunaLink ") + LUNALINK_VERSION);
    if (platform::HasBluetooth() && !g.lastAddress.empty()) platform::Connect(g.lastAddress);
}

bool AppBusy() {
    std::lock_guard<std::mutex> l(g.m);
    return g.scanning || g.link == LinkState::Connecting || (g.session && g.session->Status().busy) ||
           (g.companion && g.companion->Thinking()) || g_touch.Moving();
}

bool AppBack() {
    if (!g.bigPreview.empty() || !g.confirmForget.empty()) {
        g.bigPreview.clear();
        g.confirmForget.clear();
        return true;
    }
    if (!g.confirmDelete.empty()) {
        g.confirmDelete.clear();
        return true;
    }
    if (g.tab != Tab::Watch) {
        g.switchTo = Tab::Watch;
        return true;
    }
    return false;
}

void AppShutdown() {
    platform::StopScan();
    platform::GlyphixClose();
    g.watchApps.reset();
    g.companion.reset();
    g.session.reset();
}

void AppFrame() {
    {  // things other threads asked for
        std::optional<std::pair<std::string, Bytes>> picked;
        bool fresh = false;
        {
            std::lock_guard<std::mutex> l(g.m);
            picked.swap(g.picked);
            fresh = g.freshConnect;
            g.freshConnect = false;
            if (g.restored >= 0) {
                if (g.restored > 0) {  // settings, faces and health days from an earlier install
                    LoadSettings();
                    g.companion->SetAssistant(g.aiEdit);
                    if (g.watchApps) g.watchApps->SetAssistant(g.aiEdit);
                    g.libraryChanged = true;
                    g.healthVersion++;
                }
                g.dataFolderNote = g.restored > 0 ? std::to_string(g.restored) + " " + T("files restored from the folder.") : "";
                g.restored = -1;
            }
            if (g.appsRescanned >= 0) {
                g.appsNote = std::to_string(g.appsRescanned) + " " + T("new files");
                g.appsRescanned = -1;
                g.appsChanged = true;
            }
            if (g.appsChanged) {
                g.appsChanged = false;
                g.appLibraryRead = false;
            }
            if (g.libraryChanged) {
                g.appLibraryRead = false;  // a restore also brings apps back
                g.libraryChanged = false;
                for (auto& [k, t] : g.thumbs)
                    if (t.tex) FreeTexture(t.tex);
                g.thumbs.clear();
                ReadLibrary();
            }
        }
        if (fresh) {
            {
                std::lock_guard<std::mutex> l(g.m);
                g.appsRead = false;  // the Apps tab reads the list again
            }
            if (g.tab == Tab::Watch) g.switchTo = Tab::Health;
            g.companion->OnConnected();
            if (g.watchAppsOn && !g.lastAddress.empty()) platform::GlyphixOpen(g.lastAddress);
            PostSync();
        }
        if (picked) InstallFile(picked->first, std::move(picked->second));
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    DrawStatus();
    if (platform::PhoneRinging()) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.2f, 0.2f, 1));
        if (WideButton(T("The watch is looking for the phone: stop"))) platform::RingPhone(false);
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    DrawTabStrip();
    // everything under the tabs scrolls as one page
    ImGui::BeginChild("##page", ImVec2(0, 0), 0, ImGuiWindowFlags_NoBackground);
    switch (g.tab) {
        case Tab::Watch: DrawWatch(); break;
        case Tab::Health: DrawHealth(); break;
        case Tab::Faces: DrawFaces(); break;
        case Tab::Apps: DrawApps(); break;
        case Tab::Assistant: DrawAssistant(); break;
        case Tab::Log: DrawLog(); break;
    }
    ImGui::EndChild();
    g.switchTo.reset();
    ImGui::End();
    if (platform::Mobile()) UpdateTouchScroll();
}

}  // namespace ll
