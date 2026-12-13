// What the app needs from the operating system. Android: platform_android.cpp (Java via JNI);
// Linux / Windows: platform_desktop.cpp (Bluetooth arrives in stage 3, see docs/plan).
#pragma once
#include <functional>
#include <string>

#include "session.h"

namespace ll::platform {

struct Device {
    std::string address;
    std::string name;
    int rssi = 0;
    bool bonded = false;
};

enum class LinkState { Off, Connecting, Connected };

struct Callbacks {
    std::function<void(const Device&)> onDevice;                         // scan result (any thread)
    std::function<void(LinkState, const std::string& note)> onState;     // any thread
    std::function<void(int, const Bytes&)> onNotify;  // channel (0 normal, 1 bulk), bytes; any thread
    std::function<void(const std::string& name, Bytes data)> onFile;     // a picked file (any thread)
    std::function<void(const std::string&)> onLog;                       // any thread
};

void Init(const Callbacks& cb);
bool HasBluetooth();          // false: this build cannot reach the watch yet
void StartScan();
void StopScan();
void Connect(const std::string& address);
void Disconnect();
Transport& BleTransport();
void PickFile();              // result through Callbacks::onFile
std::string Language();       // "pl", "en", ...
std::string DataDir();        // where settings live, ends with a separator
bool Mobile();

}  // namespace ll::platform
