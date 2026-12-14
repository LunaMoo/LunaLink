// Linux / Windows: no Bluetooth backend yet (BlueZ / WinRT come in stage 3). Files are opened by path.
#if !defined(__ANDROID__)
#include <SDL.h>

#include <fstream>

#include "platform.h"

namespace ll::platform {

namespace {
Callbacks g_cb;

class NoTransport : public Transport {
public:
    bool Write(const Bytes&, bool) override { return false; }
    int Mtu() const override { return 23; }
    bool Connected() const override { return false; }
} g_none;
}  // namespace

void Init(const Callbacks& cb) { g_cb = cb; }
bool HasBluetooth() { return false; }
void StartScan() {}
void StopScan() {}
void Connect(const std::string&) {}
void Disconnect() {}
Transport& BleTransport() { return g_none; }
void PickFile() {}  // desktop UI asks for a path instead (app.cpp)
void SaveFile(const std::string& name, const Bytes& data) {
    std::string path = DataDir() + name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (g_cb.onLog) g_cb.onLog("saved " + path);
}
bool Mobile() { return false; }
bool MediaSupported() { return false; }
bool HasMediaAccess() { return false; }
void AskMediaAccess() {}
void MediaRefresh() {}
void MediaCommand(int, int) {}
void EditText(int, const std::string&, const std::string&, int, const std::string&, const std::string&) {}
void Speak(const std::string&, const std::string&) {}
void HoldMedia(bool) {}
bool LocationSupported() { return false; }
bool LocationGranted() { return false; }
void AskLocation() {}
bool CurrentLocation(double&, double&, std::string&) { return false; }
void RingPhone(bool) {}
void PickContact(int) {}
void ForwardNotifications(bool) {}
bool ReplyToNotification(const std::string&, const std::string&) { return false; }
void GlyphixOpen(const std::string&) {}
void GlyphixClose() {}
bool GlyphixWrite(const Bytes&) { return false; }
bool PhoneRinging() { return false; }
std::string DataFolder() { return ""; }
void PickDataFolder() {}
void SyncDataFolder() {}
void RemoveFromDataFolder(const std::string&) {}
void RescanDataFolder(const std::string&) {
    if (g_cb.onRescanned) g_cb.onRescanned(0);  // the data folder is the app's own: nothing to copy
}
bool HealthConnectAvailable() { return false; }
bool HealthConnectGranted() { return false; }
void HealthConnectAsk() {}
void HealthConnectWrite(const std::string&) {}


assistant::HttpResponse Http(const assistant::HttpRequest&) {
    assistant::HttpResponse r;
    r.error = "the assistant needs the Android app for now";
    return r;
}

std::string Language() {
    std::string s = "en";
    if (SDL_Locale* l = SDL_GetPreferredLocales()) {
        if (l[0].language) s = std::string(l[0].language).substr(0, 2);
        SDL_free(l);
    }
    return s;
}

std::string DataDir() {
    char* p = SDL_GetPrefPath("LunaMoo", "LunaLink");
    std::string s = p ? p : "./";
    SDL_free(p);
    return s;
}

}  // namespace ll::platform
#endif
