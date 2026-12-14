// What the app needs from the operating system. Android: platform_android.cpp (Java via JNI);
// Linux / Windows: platform_desktop.cpp (Bluetooth arrives in stage 3, see docs/plan).
#pragma once
#include <functional>
#include <string>

#include "assistant.h"
#include "session.h"

namespace ll::platform {

struct Device {
    std::string address;
    std::string name;
    int rssi = 0;
    bool bonded = false;
};

enum class LinkState { Off, Connecting, Connected };

// What the phone plays (another app's media session), seen through notification access.
struct Media {
    int state = 3;  // 1 playing, 2 paused, 3 nothing
    int positionS = 0, durationS = 0;
    std::string title, artist, app;
    int volume = 0, maxVolume = 0;
};

struct Callbacks {
    std::function<void(const Device&)> onDevice;                         // scan result (any thread)
    std::function<void(LinkState, const std::string& note)> onState;     // any thread
    std::function<void(int, const Bytes&)> onNotify;  // channel (0 normal, 1 bulk), bytes; any thread
    std::function<void(const std::string& name, Bytes data)> onFile;     // a picked file (any thread)
    std::function<void(const std::string&)> onLog;                       // any thread
    std::function<void(const Media&)> onMedia;                           // any thread
    std::function<void(int id, const std::string& text)> onText;
    // another app posted a notification (full build, with notification access, while forwarding is on)
    std::function<void(const std::string& key, const std::string& pkg, const std::string& app,
                       const std::string& title, const std::string& text)> onNotification;
    // the watch system's own link (Glyphix, Bluetooth Classic): data and up / down
    std::function<void(const Bytes& data)> onGlyphixData;
    std::function<void(bool up)> onGlyphixState;        // a native text dialog closed with OK
    std::function<void(int files)> onRestored;
    std::function<void(int files)> onRescanned;  // RescanDataFolder finished                           // data came back from the data folder
};

void Init(const Callbacks& cb);
bool HasBluetooth();          // false: this build cannot reach the watch yet
void StartScan();
void StopScan();
void Connect(const std::string& address);
void Disconnect();
Transport& BleTransport();
void PickFile();              // result through Callbacks::onFile
void SaveFile(const std::string& name, const Bytes& data);
// Android: edits text in a native dialog (kind: 0 line, 1 key/secret, 2 several lines); the result comes through
// Callbacks::onText with the same id. Desktop: unused (ImGui's own fields work there).
void EditText(int id, const std::string& title, const std::string& value, int kind, const std::string& ok,
              const std::string& cancel);  // Android: "save as" screen; desktop: next to the data dir
std::string Language();       // "pl", "en", ...
std::string DataDir();        // where settings live, ends with a separator
bool Mobile();

// Music of other apps. Needs notification access, which only the user can grant in system settings.
bool MediaSupported();  // false: this build leaves notification access out
bool HasMediaAccess();
void AskMediaAccess();  // opens the system screen
void MediaRefresh();    // a fresh Callbacks::onMedia soon
void MediaCommand(int key, int value);  // 1 play, 2 pause, 3 stop, 4 previous, 5 next, 15 volume (value: percent)

// Health Connect (Android 14+): where Fit and other health apps read the watch's data.
bool HealthConnectAvailable();
bool HealthConnectGranted();
void HealthConnectAsk();
void HealthConnectWrite(const std::string& dayJson);  // one day of the health store plus "date"

// A copy of the app's data (settings, health, faces) in a folder the user picks, which outlives an uninstall.
// Picking it again after a reinstall brings the data back (Callbacks::onRestored).
std::string DataFolder();                   // its name, "" when none is set
void PickDataFolder();
void SyncDataFolder();                      // after the app changed its files
void RemoveFromDataFolder(const std::string& rel);  // after the app deleted one (path inside DataDir)
// Copies in files added to <data folder>/LunaLink/<sub> (newer or missing ones); Callbacks::onRescanned after.
void RescanDataFolder(const std::string& sub);

// Reads text aloud (the assistant's answers); lang "pl", "en"... or "" for the phone's language.
void Speak(const std::string& text, const std::string& lang);
// While the watch's assistant runs, take the phone's media keys so the watch cannot start the music app.
void HoldMedia(bool on);

// The phone's rough location, for the weather. CurrentLocation blocks (up to ~15 s); place may be empty.
bool LocationSupported();
bool LocationGranted();
void AskLocation();
bool CurrentLocation(double& lat, double& lon, std::string& place);

// "Find my phone": ring loudly (even on silent) and vibrate, until stopped (at most a minute).
void RingPhone(bool on);
// The system contact picker; Callbacks::onText(id, "name\nnumber"). Desktop: nothing.
void PickContact(int id);
void ForwardNotifications(bool on);
// Answers a forwarded notification through its own reply action; false when it has none (anymore).
bool ReplyToNotification(const std::string& key, const std::string& text);
// Keeps a Bluetooth Classic link to the watch's Glyphix service (reconnecting), or drops it.
void GlyphixOpen(const std::string& address);
void GlyphixClose();
bool GlyphixWrite(const Bytes& data);
bool PhoneRinging();

// Blocking HTTPS for the assistant, from any thread but the UI's.
assistant::HttpResponse Http(const assistant::HttpRequest& r);

}  // namespace ll::platform
