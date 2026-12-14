#include "watchapps.h"

#include <chrono>
#include <ctime>

#include "pgf.h"
#include "platform.h"

namespace ll {

using nlohmann::json;

namespace {
const char* kControl = "com.control.app";
const char* kWhatsAppReply = "com.github.whatsappreply";

std::string Text(const json& v) {
    if (v.is_binary()) return std::string(v.get_binary().begin(), v.get_binary().end());
    if (v.is_string()) return v.get<std::string>();
    return {};
}

Bytes Unbase64(const std::string& s) {
    static const std::string a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    Bytes out;
    int val = 0, bits = -8;
    for (char c : s) {
        size_t p = a.find(c);
        if (p == std::string::npos) continue;
        val = (val << 6) + int(p);
        bits += 6;
        if (bits >= 0) {
            out.push_back(uint8_t((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

int64_t Stamp() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
               .count() & 0x7FFFFFFF;
}
}  // namespace

WatchApps::WatchApps(LogFn log) : log_(std::move(log)) {
    worker_ = std::thread([this] {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [&] { return quit_ || !jobs_.empty(); });
                if (quit_) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            try {
                job();
            } catch (const std::exception& e) {
                log_(std::string("watch apps: ") + e.what());
            }
        }
    });
}

WatchApps::~WatchApps() {
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void WatchApps::SetAssistant(const assistant::Config& c) {
    std::lock_guard<std::mutex> l(m_);
    config_ = c;
}

void WatchApps::SetGoogleMapsKey(const std::string& key) {
    std::lock_guard<std::mutex> l(m_);
    if (key == googleKey_) return;
    googleKey_ = key;
    googleSession_[0].clear();
    googleSession_[1].clear();
    tilesDone_.clear();
}

void WatchApps::Work(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> l(m_);
        jobs_.push_back(std::move(job));
    }
    cv_.notify_all();
}

void WatchApps::Send(uint8_t id, uint8_t type, const Bytes& body) {
    std::lock_guard<std::mutex> l(wm_);
    glyphix::Frame f{seq_++, false, id, type, body};
    platform::GlyphixWrite(glyphix::Encode(f));
}

void WatchApps::Call(const std::string& name, const std::string& jsonArgs) {
    uint8_t id;
    {
        std::lock_guard<std::mutex> l(wm_);
        id = nextId_++;
    }
    Send(id, glyphix::Call, glyphix::CallBody(name, Bytes(jsonArgs.begin(), jsonArgs.end())));
}

void WatchApps::Message(const std::string& from, const std::string& to, const std::string& tag,
                        const std::string& app, const std::string& msg) {
    uint8_t id;
    {
        std::lock_guard<std::mutex> l(wm_);
        id = nextId_++;
    }
    Send(id, glyphix::Message,
         glyphix::CallBody("exec_recv_message", glyphix::AppMessage(from, to, tag, app, Bytes(msg.begin(), msg.end()), Stamp())));
}

void WatchApps::OnState(bool up) {
    up_ = up;
    {
        std::lock_guard<std::mutex> l(m_);
        tilesDone_.clear();
    }
    if (!up) {
        std::lock_guard<std::mutex> l(wm_);
        pending_.clear();  // waiting calls see a broken promise
        log_("watch apps link down");
        return;
    }
    log_("watch apps link up");
    // as realme Link starts it
    Call("_link_up2", R"({"version":2006008,"max_pkg":20000,"net_status":1})");
    Call("_dev_info", "");
    std::time_t t = std::time(nullptr);
    std::tm local = *std::localtime(&t), utc = *std::gmtime(&t);
    int offMin = int(std::difftime(std::mktime(&local), std::mktime(&utc)) / 60);
    char b[120];
    std::snprintf(b, sizeof b, R"({"timestamp":%lld,"timezone":%d,"minute_offset":%d})", (long long)t, offMin / 60,
                  offMin % 60);
    Call("time_sync_svc", b);
}

void WatchApps::OnData(const Bytes& data) {
    std::vector<glyphix::Frame> frames;
    {
        std::lock_guard<std::mutex> l(wm_);
        frames = asm_.Push(data);
    }
    for (auto& f : frames) Handle(f);
}

void WatchApps::Handle(const glyphix::Frame& f) {
    if (f.type == glyphix::Answer) {
        std::lock_guard<std::mutex> l(wm_);
        auto it = pending_.find(f.id);
        if (it != pending_.end()) {
            it->second.set_value(f.body);
            pending_.erase(it);
        }
        return;
    }
    std::string name;
    Bytes args;
    if (!glyphix::SplitCall(f.body, name, args)) return;
    json a;
    try {
        a = glyphix::FromUbjson(args);
    } catch (...) {
    }
    if (name == "exec_recv_message") {
        Send(f.id, glyphix::Answer, {0xEC, 0xCD});  // delivered
        auto& body = a["body"];
        if (body.value("tag", "") == "gx.notification.reply") {
            json r = json::parse(Text(body["content"]["msg"]), nullptr, false);
            std::string key = r.value("id", ""), text = r.value("msg", "");
            if (key.empty() || text.empty()) return;
            // the watch repeats a message until it is answered: send each reply once
            std::string once = std::to_string(f.id) + "|" + key + "|" + text;
            {
                std::lock_guard<std::mutex> l(m_);
                if (!repliesSeen_.insert(once).second) return;
                if (repliesSeen_.size() > 200) repliesSeen_.clear();
            }
            bool ok = platform::ReplyToNotification(key, text);
            log_(ok ? "replied from the watch: " + text : "could not reply (the message's notification is gone)");
        }
        return;
    }
    if (name == "exec_rpc_native") {
        json p = json::parse(Text(a["params"]), nullptr, false);
        std::string module = p.is_object() ? p.value("module", "") : "";
        uint8_t id = f.id;
        if (module == "queryNetwork") {
            std::string ans = R"({"code":200,"msg":"","data":"{\"netStatus\":true}"})";
            Send(id, glyphix::Answer, Bytes(ans.begin(), ans.end()));
        } else if (module == "location") {
            Work([this, id] {
                double lat = 0, lon = 0;
                std::string place;
                std::string ans;
                if (platform::CurrentLocation(lat, lon, place)) {
                    char b[200];
                    std::snprintf(b, sizeof b,
                                  R"({"code":200,"msg":"success","data":"{\"longitude\":%.6f,\"latitude\":%.6f,\"coordType\":\"\"}"})",
                                  lon, lat);
                    ans = b;
                } else {
                    ans = R"({"code":500,"msg":"location unavailable","data":""})";
                }
                Send(id, glyphix::Answer, Bytes(ans.begin(), ans.end()));
            });
        } else {
            std::string ans = R"({"code":404,"msg":"not supported","data":""})";
            Send(id, glyphix::Answer, Bytes(ans.begin(), ans.end()));
            log_("watch app asked for " + module + " (not supported)");
        }
        return;
    }
    if (name == "start_js_plugin") {  // the map app's phone half: done natively here
        std::string ans = R"({"code":200})";
        Send(f.id, glyphix::Answer, Bytes(ans.begin(), ans.end()));
        return;
    }
    if (name == "exec_plugin_route_v2") {
        maps::Request r;
        if (maps::ParseMissTile(a, r)) {
            Message("aa", "local.control", "topic", r.taskId, maps::TaskAnswer());
            Work([this, r] { MissTiles(r); });
        } else {
            std::string route, task;
            json args;
            maps::ParseRoute(a, route, task, args);
            log_("watch app route " + route + " (not supported)");
        }
        return;
    }
    if (name == "mas_http_fetch") {
        json p = json::parse(Text(a["params"]), nullptr, false);
        if (p.is_object()) Work([this, p] { Fetch(p); });
        return;
    }
    if (f.type == glyphix::Call) {  // anything else that waits for an answer
        std::string ans = R"({"code":404,"msg":"not supported","data":""})";
        Send(f.id, glyphix::Answer, Bytes(ans.begin(), ans.end()));
    }
    log_("watch app call " + name + " (not supported)");
}

void WatchApps::Fetch(const json& p) {
    std::string url = p.value("url", ""), task = p.value("taskId", "");
    std::string payload = p.value("payload", "");
    int status = 0;
    std::string type = "application/json; charset=UTF-8", body;
    if (url.find("speech.googleapis.com") != std::string::npos) {
        // the reply app's voice input: transcribe here and answer in Google's form
        json req = json::parse(payload, nullptr, false);
        std::string b64 = req.is_object() ? req["audio"].value("content", "") : "";
        std::string lang = req.is_object() ? req["config"].value("languageCode", "") : "";
        assistant::Config c;
        {
            std::lock_guard<std::mutex> l(m_);
            c = config_;
        }
        if (lang.size() >= 2) c.speechLanguage = lang.substr(0, 2);
        std::string error;
        std::string text = assistant::Assistant().Transcribe(c, Unbase64(b64), platform::Http, error, {}, "voice.mp3");
        json out = json::object();
        if (!text.empty()) out["results"] = json::array({{{"alternatives", json::array({{{"transcript", text}, {"confidence", 0.9}}})}}});
        body = out.dump();
        status = 200;
        log_(text.empty() ? "voice reply: nothing heard " + error : "voice reply heard: " + text);
    } else {
        assistant::HttpRequest r;
        r.url = url;
        r.get = p.value("method", 0) == 0;
        if (!r.get) r.body.assign(payload.begin(), payload.end());
        if (p.contains("headers") && p["headers"].is_object())
            for (auto& [k, v] : p["headers"].items())
                if (v.is_string() && k != "headers" && k != "Accept-Encoding") r.headers.push_back({k, v.get<std::string>()});
        auto res = platform::Http(r);
        status = res.status;
        body.assign(res.body.begin(), res.body.end());
        size_t b = body.find_first_not_of(" \r\n\t");
        type = b != std::string::npos && (body[b] == '{' || body[b] == '[') ? "application/json; charset=UTF-8" : "text/plain";
        // the address without its query (keys travel there), what came back, and how big it is
        std::string where = url.substr(0, url.find('?'));
        log_("watch app fetch: " + std::string(r.get ? "GET " : "POST ") + where + " -> " + std::to_string(status) + ", " +
             std::to_string(body.size()) + " bytes" +
             (body.size() > 19000 ? " (more than the watch takes in one message: it may not arrive)" : ""));
    }
    Message("gx.fetch", task, "fetch.topic", task, [&] {
        Bytes b = glyphix::FetchResult(status, type, body);
        return std::string(b.begin(), b.end());
    }());
}

bool WatchApps::Ffi(const std::string& function, const std::vector<glyphix::FfiArg>& args, int32_t& result) {
    uint8_t id;
    std::future<Bytes> answer;
    {
        std::lock_guard<std::mutex> l(wm_);
        id = nextId_++;
        auto& p = pending_[id];
        p = std::promise<Bytes>();
        answer = p.get_future();
    }
    Send(id, glyphix::Call, glyphix::FfiCall(function, args));
    if (answer.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
        std::lock_guard<std::mutex> l(wm_);
        pending_.erase(id);
        return false;
    }
    try {
        return glyphix::FfiResult(answer.get(), result);
    } catch (...) {
        return false;  // the link went down
    }
}

void WatchApps::MissTiles(const maps::Request& r) {
    int sent = 0;
    for (auto& t : r.tiles) {
        if (!up_) return;
        {
            std::lock_guard<std::mutex> l(m_);
            if (tilesDone_.count({r.tileType, t})) continue;  // the watch asks for the same tiles many times
        }
        if (!SendTile(r, t)) continue;
        {
            std::lock_guard<std::mutex> l(m_);
            tilesDone_.insert({r.tileType, t});
        }
        ++sent;
        Message(maps::kServer, maps::kApp, "", maps::kApp, "");  // redraw
    }
    if (sent) log_("map: sent " + std::to_string(sent) + " tile(s)");
}

bool WatchApps::SendTile(const maps::Request& r, const maps::Tile& t) {
    std::string path = maps::TilePath(r, t), cache = path + ".cache";
    int32_t res = -1;
    if (Ffi("access", {glyphix::FfiString(path)}, res) && res == 0) return true;  // already on the watch
    std::string key, session;
    {
        std::lock_guard<std::mutex> l(m_);
        key = googleKey_;
        session = googleSession_[r.tileType == 1];
    }
    if (!key.empty() && session.empty()) {
        assistant::HttpRequest q;
        q.url = maps::GoogleSessionUrl(key);
        q.headers.push_back({"Content-Type", "application/json"});
        std::string b = maps::GoogleSessionBody(r.tileType, r.language);
        q.body.assign(b.begin(), b.end());
        auto res2 = platform::Http(q);
        session = maps::ParseGoogleSession(std::string(res2.body.begin(), res2.body.end()));
        if (session.empty()) {
            log_("map: Google refused the key (" + std::to_string(res2.status) + "), using OpenStreetMap");
            std::lock_guard<std::mutex> l(m_);
            googleKey_.clear();
            key.clear();
        } else {
            std::lock_guard<std::mutex> l(m_);
            googleSession_[r.tileType == 1] = session;
        }
    }
    assistant::HttpRequest q;
    q.get = true;
    q.url = maps::TileUrl(r.tileType, t, key, session);
    q.headers.push_back({"User-Agent", "LunaLink/1.0 (+https://github.com/LunaMoo/LunaLink)"});
    auto img = platform::Http(q);
    Bytes file = img.status == 200 ? pgf::FromImage(img.body) : Bytes();
    if (file.empty()) {
        log_("map: no tile " + std::to_string(t.z) + "/" + std::to_string(t.x) + "/" + std::to_string(t.y) + " (" +
             std::to_string(img.status) + ")");
        return false;
    }
    int32_t handle = -1;
    if (!Ffi("prefix_open", {glyphix::FfiString(maps::TileDir(r, t)), glyphix::FfiString(cache), glyphix::FfiInt(0x242)},
             handle) ||
        handle < 0) {
        log_("map: the watch did not open the tile file");
        return false;
    }
    for (size_t off = 0; off < file.size(); off += maps::kChunk) {
        size_t len = std::min(maps::kChunk, file.size() - off);
        int32_t wrote = -1;
        Bytes part(file.begin() + off, file.begin() + off + len);
        if (!Ffi("write_by_offset", {glyphix::FfiInt(handle), glyphix::FfiInt(int32_t(off)), glyphix::FfiBytes(part)}, wrote) ||
            wrote != int32_t(len)) {
            log_("map: writing a tile failed");
            Ffi("suffix_close", {glyphix::FfiInt(handle), glyphix::FfiString(cache), glyphix::FfiString(cache)}, res);
            return false;
        }
    }
    return Ffi("suffix_close", {glyphix::FfiInt(handle), glyphix::FfiString(cache), glyphix::FfiString(path)}, res) &&
           res == 0;
}

void WatchApps::OnNotification(const std::string& key, const std::string& pkg, const std::string& title,
                               const std::string& text) {
    if (!up_ || pkg != "com.whatsapp") return;
    json inner = {{"id", key}, {"user", title}, {"content", text}};
    json outer = {{"code", 200}, {"msg", inner.dump()}};
    Message(kControl, kWhatsAppReply, "", kWhatsAppReply, outer.dump());
}

}  // namespace ll
