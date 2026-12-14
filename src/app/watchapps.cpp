#include "watchapps.h"

#include <chrono>
#include <ctime>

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
    if (!up) {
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
    if (f.type == glyphix::Answer) return;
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
        type = "text/plain";
    }
    Message("gx.fetch", task, "fetch.topic", task, [&] {
        Bytes b = glyphix::FetchResult(status, type, body);
        return std::string(b.begin(), b.end());
    }());
}

void WatchApps::OnNotification(const std::string& key, const std::string& pkg, const std::string& title,
                               const std::string& text) {
    if (!up_ || pkg != "com.whatsapp") return;
    json inner = {{"id", key}, {"user", title}, {"content", text}};
    json outer = {{"code", 200}, {"msg", inner.dump()}};
    Message(kControl, kWhatsAppReply, "", kWhatsAppReply, outer.dump());
}

}  // namespace ll
