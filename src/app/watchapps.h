// The phone's side of the watch's mini apps (Glyphix link): answers their calls, forwards WhatsApp messages
// to the watch's reply app and sends its replies, and does their internet requests; voice replies are
// transcribed with the assistant's speech-to-text instead of the Google key the app carries.
#pragma once
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "assistant.h"
#include "glyphix.h"
#include "maps.h"

namespace ll {

class WatchApps {
public:
    using LogFn = std::function<void(const std::string&)>;
    explicit WatchApps(LogFn log);
    ~WatchApps();

    void SetAssistant(const assistant::Config& c);
    // Map tiles: empty key = OpenStreetMap / Esri; a Google Maps Platform key (Map Tiles API) = Google's.
    void SetGoogleMapsKey(const std::string& key);
    void OnState(bool up);           // the link came up / went down (any thread)
    void OnData(const Bytes& data);  // from the link (any thread)
    // A forwarded notification; WhatsApp ones also go to the watch's reply app.
    void OnNotification(const std::string& key, const std::string& pkg, const std::string& title,
                        const std::string& text);
    bool Up() const { return up_; }

private:
    void Handle(const glyphix::Frame& f);
    void Send(uint8_t id, uint8_t type, const Bytes& body);
    void Call(const std::string& name, const std::string& jsonArgs);
    void Message(const std::string& from, const std::string& to, const std::string& tag, const std::string& app,
                 const std::string& msg);
    void Work(std::function<void()> job);
    void Fetch(const nlohmann::json& p);
    // Calls an ffi function on the watch and waits for its result (false: no answer).
    bool Ffi(const std::string& function, const std::vector<glyphix::FfiArg>& args, int32_t& result);
    void MissTiles(const maps::Request& r);
    bool SendTile(const maps::Request& r, const maps::Tile& t);

    LogFn log_;
    std::mutex m_, wm_;
    glyphix::Assembler asm_;
    uint8_t seq_ = 0, nextId_ = 0;
    bool up_ = false;
    assistant::Config config_;
    std::set<std::string> repliesSeen_;
    std::map<uint8_t, std::promise<Bytes>> pending_;
    std::set<std::pair<int, maps::Tile>> tilesDone_;  // this link session
    std::string googleKey_, googleSession_[2];
    std::deque<std::function<void()>> jobs_;
    std::condition_variable cv_;
    bool quit_ = false;
    std::thread worker_;
};

}  // namespace ll
