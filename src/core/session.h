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
};

class WatchSession {
public:
    using LogFn = std::function<void(const std::string&)>;
    using EventFn = std::function<void(const Incoming&)>;  // messages nobody waited for (watch-initiated)

    WatchSession(Transport& t, LogFn log);
    ~WatchSession();

    void OnNotify(const Bytes& chunk);  // any thread
    void OnDisconnected();              // any thread: fails whatever waits
    void SetEventHandler(EventFn f);

    // Queues work for the worker thread; label shows in the status while it runs.
    void Post(const std::string& label, std::function<void(WatchSession&)> job);
    SessionStatus Status() const;

    // ---- blocking commands: only from Post()ed jobs; throw std::runtime_error on failure
    V3Frame Request(uint16_t command, const Bytes& payload, int timeoutMs = 8000);
    std::vector<std::string> ListFaces();
    void FaceCommand(uint8_t operate, const std::string& name);
    // D1 transfer; progress gets 0..1
    void SendFile(const std::string& wireName, const Bytes& data, uint32_t originalSize, Comp comp);
    // Upload + switch to it. A face with the same name is deleted first (the watch would keep both).
    void InstallFace(const std::string& name, const Bytes& lz, uint32_t originalSize);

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
    FrameAssembler asm_;
    uint16_t nseq_ = 1;

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Incoming> inbox_;
    bool waiting_ = false;
    bool dropped_ = false;  // disconnected while waiting
    SessionStatus status_;

    std::mutex jm_;
    std::condition_variable jcv_;
    std::deque<std::pair<std::string, std::function<void(WatchSession&)>>> jobs_;
    std::atomic<bool> quit_{false};
    std::thread worker_;
};

// Face names out of a 0x06 reply payload: the watch lists them as zero-padded ASCII.
std::vector<std::string> ParseFaceList(const Bytes& payload);

}  // namespace ll
