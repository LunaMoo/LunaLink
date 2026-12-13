// Screens: Watch (find + connect), Faces (list, show, delete, install from a file), Log.
#include "app.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "i18n.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "iwf.h"
#include "platform.h"
#include "session.h"

namespace ll {

namespace {
using platform::Device;
using platform::LinkState;

enum class Tab { Watch, Faces, Log };

struct State {
    std::mutex m;  // guards the fields filled from other threads
    std::vector<Device> devices;
    LinkState link = LinkState::Off;
    std::string linkNote;
    std::deque<std::string> log;
    std::optional<std::pair<std::string, Bytes>> picked;
    bool freshConnect = false;

    // UI thread only
    std::unique_ptr<WatchSession> session;
    Tab tab = Tab::Watch;           // the tab on screen
    std::optional<Tab> switchTo;    // set to move to a tab from code
    bool scanning = false;
    std::string lastAddress, lastName;
    std::string confirmDelete;  // face waiting for "Delete?"
    std::string desktopPath;    // desktop: a face file to pack
    std::string desktopResult;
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
    g.lastName = j.value("watchName", "");
}

void SaveSettings() {
    nlohmann::json j = {{"watch", g.lastAddress}, {"watchName", g.lastName}};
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

void InstallFile(const std::string& name, Bytes data) {
    g.switchTo = Tab::Faces;
    auto shared = std::make_shared<Bytes>(std::move(data));
    g.session->Post(std::string(T("Installing")) + " " + FaceNameFromFile(name), [name, shared](WatchSession& s) {
        FaceUpload u = PrepareFace(name, *shared);
        for (auto& l : u.log) Log(l);
        s.InstallFace(u.name, u.lz, u.originalSize);
    });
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
        ImGui::TextDisabled("%s", (g.lastName.empty() ? g.lastAddress : g.lastName).c_str());
    }
    if (!note.empty() && link != LinkState::Connected) ImGui::TextDisabled("%s", note.c_str());

    SessionStatus st = g.session->Status();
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
    if (WideButton(g.scanning ? T("Stop searching") : T("Find watches"))) {
        g.scanning = !g.scanning;
        if (g.scanning) {
            std::lock_guard<std::mutex> l(g.m);
            g.devices.clear();
        }
        g.scanning ? platform::StartScan() : platform::StopScan();
    }
    ImGui::TextDisabled("%s", T("A watch already paired with this phone is listed first. Close realme Link before connecting: the watch talks to one app at a time."));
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

// ---------------------------------------------------------------- Faces tab
void DrawFaces() {
    SessionStatus st = g.session->Status();
    bool connected = platform::BleTransport().Connected();
    if (platform::HasBluetooth()) {
        ImGui::BeginDisabled(!connected || st.busy);
        if (WideButton(T("Install a face from a file"))) platform::PickFile();
        ImGui::TextDisabled("%s", T("A .zip face folder, a .iwf or a .iwf.lz. A face with the same name is replaced."));
        if (ImGui::Button(T("Refresh"))) g.session->Post(T("Reading faces"), [](WatchSession& s) { s.ListFaces(); });
        ImGui::EndDisabled();
        if (st.facesKnown) {
            ImGui::SameLine();
            ImGui::Text("%s %d / %d", T("Slots used:"), int(st.faces.size()), cmd::kFaceSlots);
        }
        ImGui::Separator();
        for (auto& f : st.faces) {
            ImGui::PushID(f.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(f.c_str());
            float bw = Em() * 5.5f;
            ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - bw * 2 - ImGui::GetStyle().ItemSpacing.x);
            ImGui::BeginDisabled(!connected || st.busy);
            if (ImGui::Button(T("Show"), ImVec2(bw, 0)))
                g.session->Post(std::string(T("Switching to")) + " " + f, [f](WatchSession& s) {
                    s.FaceCommand(cmd::kFaceSet, f);
                });
            ImGui::SameLine();
            if (ImGui::Button(T("Delete"), ImVec2(bw, 0))) g.confirmDelete = f;
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (connected && !st.facesKnown && !st.busy) ImGui::TextDisabled("%s", T("Tap Refresh to read the faces from the watch."));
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
}

// ---------------------------------------------------------------- Log tab
void DrawLog() {
    if (ImGui::Button(T("Copy"))) {
        std::string all;
        std::lock_guard<std::mutex> l(g.m);
        for (auto& s : g.log) all += s + "\n";
        ImGui::SetClipboardText(all.c_str());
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
    cb.onNotify = [](const Bytes& b) {
        if (g.session) g.session->OnNotify(b);
    };
    cb.onFile = [](const std::string& name, Bytes data) {
        std::lock_guard<std::mutex> l(g.m);
        g.picked = std::make_pair(name, std::move(data));
    };
    cb.onLog = [](const std::string& s) { Log(s); };
    g.session = std::make_unique<WatchSession>(platform::BleTransport(), [](const std::string& s) { Log(s); });
    g.session->SetEventHandler([](const Incoming& in) {
        Log(std::string("watch: ") + (in.v3 ? "cmd " + std::to_string(in.frame.cmd) + " " + Hex(in.frame.payload, 24) : Hex(in.raw, 24)));
    });
    platform::Init(cb);
    Log(std::string("LunaLink ") + LUNALINK_VERSION);
    if (platform::HasBluetooth() && !g.lastAddress.empty()) platform::Connect(g.lastAddress);
}

bool AppBusy() {
    std::lock_guard<std::mutex> l(g.m);
    return g.scanning || g.link == LinkState::Connecting || (g.session && g.session->Status().busy);
}

bool AppBack() {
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
        }
        if (fresh) {
            g.switchTo = Tab::Faces;
            g.session->Post(T("Reading faces"), [](WatchSession& s) { s.ListFaces(); });
        }
        if (picked) InstallFile(picked->first, std::move(picked->second));
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    DrawStatus();
    ImGui::Separator();
    if (ImGui::BeginTabBar("##tabs")) {
        auto tab = [](const char* name, Tab t) {
            ImGuiTabItemFlags f = g.switchTo && *g.switchTo == t ? ImGuiTabItemFlags_SetSelected : 0;
            bool open = ImGui::BeginTabItem(name, nullptr, f);
            if (open) g.tab = t;
            return open;
        };
        if (tab(T("Watch"), Tab::Watch)) {
            DrawWatch();
            ImGui::EndTabItem();
        }
        if (tab(T("Faces"), Tab::Faces)) {
            DrawFaces();
            ImGui::EndTabItem();
        }
        if (tab(T("Log"), Tab::Log)) {
            DrawLog();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    g.switchTo.reset();
    ImGui::End();
}

}  // namespace ll
