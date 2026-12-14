// A connection to the watch: sends commands over a Transport and waits for the matching replies.
//
// Commands run one at a time on the session's own worker thread (Post), so the UI never blocks;
// the platform's BLE code feeds every notification into OnNotify from whatever thread it has.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "d1.h"
#include "frame.h"
#include "health.h"

namespace ll {

// What the platform layer provides (Android: Java BluetoothGatt; Linux: BlueZ; Windows: WinRT).
class Transport {
public:
    virtual ~Transport() = default;
    // Blocks until the stack has taken the bytes (with response: until the watch acknowledged). false = failed.
    virtual bool Write(const Bytes& data, bool noResponse) = 0;
    virtual int Mtu() const = 0;
    virtual bool Connected() const = 0;
};

namespace cmd {
constexpr uint16_t kFaceList = 0x0006;
constexpr uint16_t kFace = 0x0008;  // payload: operate + name[30]
constexpr uint8_t kFaceSet = 1, kFaceDelete = 2;
constexpr size_t kFaceNameField = 30;
constexpr int kFaceSlots = 10;
}  // namespace cmd

struct SessionStatus {
    bool busy = false;
    std::string task;      // what runs now ("Uploading IceGrid.iwf")
    float progress = -1;   // 0..1 during transfers, -1 otherwise
    bool facesKnown = false;
    std::vector<std::string> faces;
    std::string lastError;
    // from the watch's device info / battery replies; -1 until read
    int battery = -1;       // %
    int batteryState = -1;  // 0 normal, 1 charging, 2 full, 3 low
    int firmware = -1;
    int deviceId = -1;
    std::string lastSync;  // local time of the last finished health sync
};

struct DeviceInfo {
    int id = 0, firmware = 0, mode = 0, batteryState = 0, battery = 0;
};
std::optional<DeviceInfo> ParseDeviceInfo(const Bytes& reply);  // "02 01 ..." reply
// "03 01" set-time command for a local time; utcOffsetMin = local - UTC in minutes
Bytes SetTimeCommand(int year, int month, int day, int hour, int min, int sec, int weekdayMon0, int utcOffsetMin);

class WatchSession {
public:
    using LogFn = std::function<void(const std::string&)>;
    using EventFn = std::function<void(const Incoming&)>;  // messages nobody waited for (watch-initiated)

    WatchSession(Transport& t, LogFn log);
    ~WatchSession();

    void OnNotify(const Bytes& chunk, int channel = 0);  // any thread; each channel joins its own pieces
    void OnDisconnected();              // any thread: fails whatever waits
    // Watch-initiated messages (07 .., 11 .. voice) and replies to Send* always go here, even while a
    // command waits; the handler runs on the BLE thread, so it should only queue work.
    void SetEventHandler(EventFn f);

    // Fire-and-forget writes, from any thread (they do not wait for a reply).
    bool Send(const Bytes& raw);
    bool SendV3(uint16_t command, const Bytes& payload);

    // Queues work for the worker thread; label shows in the status while it runs.
    void Post(const std::string& label, std::function<void(WatchSession&)> job);
    SessionStatus Status() const;

    // ---- blocking commands: only from Post()ed jobs; throw std::runtime_error on failure
    V3Frame Request(uint16_t command, const Bytes& payload, int timeoutMs = 8000,
                    const std::function<bool(const V3Frame&)>& match = nullptr);
    // Old-style command "cmd key ..." (no framing); the reply starts with the same two bytes.
    Bytes RequestV2(const Bytes& command, int timeoutMs = 5000);
    DeviceInfo ReadDeviceInfo();  // also updates battery/firmware in Status()
    void SetTime();               // the phone's local time and time zone
    // Reads every health type, newest day first, then each older day the watch still holds.
    void SyncHealth(const std::function<void(const health::Reply&)>& got);
    std::vector<std::string> ListFaces();
    void FaceCommand(uint8_t operate, const std::string& name);
    // D1 transfer; progress gets 0..1
    void SendFile(const std::string& wireName, const Bytes& data, uint32_t originalSize, Comp comp);
    // Upload + switch to it. A face with the same name is deleted first (the watch would keep both).
    void InstallFace(const std::string& name, const Bytes& lz, uint32_t originalSize);
    // A mini app package (.app), sent as realme Link sends store apps: as <package>.app.
    void InstallApp(const std::string& package, const Bytes& app);

private:
    bool WriteOrThrow(const Bytes& b, bool noResponse = false);
    std::optional<Incoming> Wait(const std::function<bool(const Incoming&)>& match, int timeoutMs);
    Incoming WaitD1(uint8_t op, int timeoutMs);
    void SetProgress(float p);
    void SetFaces(std::vector<std::string> f);
    void Worker();

    Transport& t_;
    LogFn log_;
    EventFn event_;
    FrameAssembler asm_[2];
    uint16_t nseq_ = 1;

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Incoming> inbox_;
    bool waiting_ = false;
    bool dropped_ = false;  // disconnected while waiting
    SessionStatus status_;

    std::mutex wm_;  // one whole message at a time on the link
    std::mutex jm_;
    std::condition_variable jcv_;
    std::deque<std::pair<std::string, std::function<void(WatchSession&)>>> jobs_;
    std::atomic<bool> quit_{false};
    std::thread worker_;
};

// Face names out of a 0x06 reply payload: the watch lists them as zero-padded ASCII.
std::vector<std::string> ParseFaceList(const Bytes& payload);

}  // namespace ll
