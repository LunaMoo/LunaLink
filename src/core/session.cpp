#include "session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <stdexcept>

namespace ll {

std::vector<std::string> ParseFaceList(const Bytes& payload) {
    std::vector<std::string> names;
    std::string cur;
    auto flush = [&] {
        if (cur.size() >= 3) names.push_back(cur);
        cur.clear();
    };
    for (uint8_t c : payload) {
        if (c >= 0x20 && c <= 0x7E) cur += char(c);
        else flush();
    }
    flush();
    return names;
}

std::optional<DeviceInfo> ParseDeviceInfo(const Bytes& r) {
    if (r.size() < 8 || r[0] != 0x02 || r[1] != 0x01) return std::nullopt;
    DeviceInfo d;
    d.id = int(GetU16LE(&r[2]));
    d.firmware = r[4];
    d.mode = r[5];
    d.batteryState = r[6];
    d.battery = r[7];
    return d;
}

Bytes SetTimeCommand(int year, int month, int day, int hour, int min, int sec, int weekdayMon0, int utcOffsetMin) {
    Bytes b = {0x03, 0x01};
    PutU16LE(b, uint32_t(year));
    for (int v : {month, day, hour, min, sec, weekdayMon0}) b.push_back(uint8_t(v));
    Append(b, Bytes(4, 0));
    int a = utcOffsetMin < 0 ? -utcOffsetMin : utcOffsetMin;
    int hhmm = (a / 60) * 100 + a % 60;  // +01:00 -> 100, -05:30 -> -530
    PutU16LE(b, uint32_t(uint16_t(int16_t(utcOffsetMin < 0 ? -hhmm : hhmm))));
    return b;
}

// Messages no command waits for: the watch's own events and the acks of fire-and-forget sends.
static bool Unsolicited(const Incoming& in) {
    if (in.v3) return in.frame.cmd == 0x000A || in.frame.cmd == 0x0020;
    return !in.raw.empty() && (in.raw[0] == 0x07 || in.raw[0] == 0x11);
}

WatchSession::WatchSession(Transport& t, LogFn log) : t_(t), log_(std::move(log)) {
    worker_ = std::thread([this] { Worker(); });
}

WatchSession::~WatchSession() {
    quit_ = true;
    {
        std::lock_guard<std::mutex> l(m_);
        dropped_ = true;
    }
    cv_.notify_all();
    jcv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void WatchSession::SetEventHandler(EventFn f) {
    std::lock_guard<std::mutex> l(m_);
    event_ = std::move(f);
}

void WatchSession::OnNotify(const Bytes& chunk, int channel) {
    std::vector<Incoming> got;
    {
        std::lock_guard<std::mutex> l(m_);
        asm_[channel == 1 ? 1 : 0].Feed(chunk, [&](Incoming&& in) { got.push_back(std::move(in)); });
    }
    for (auto& in : got) {
        EventFn ev;
        {
            std::lock_guard<std::mutex> l(m_);
            if (waiting_ && !Unsolicited(in)) {
                inbox_.push_back(std::move(in));
                continue;
            }
            ev = event_;
        }
        if (ev) ev(in);
    }
    cv_.notify_all();
}

void WatchSession::OnDisconnected() {
    {
        std::lock_guard<std::mutex> l(m_);
        dropped_ = true;
        asm_[0].Reset();
        asm_[1].Reset();
    }
    cv_.notify_all();
}

void WatchSession::Post(const std::string& label, std::function<void(WatchSession&)> job) {
    {
        std::lock_guard<std::mutex> l(jm_);
        jobs_.emplace_back(label, std::move(job));
    }
    jcv_.notify_one();
}

SessionStatus WatchSession::Status() const {
    std::lock_guard<std::mutex> l(m_);
    return status_;
}

void WatchSession::SetProgress(float p) {
    std::lock_guard<std::mutex> l(m_);
    status_.progress = p;
}

void WatchSession::SetFaces(std::vector<std::string> f) {
    std::lock_guard<std::mutex> l(m_);
    status_.faces = std::move(f);
    status_.facesKnown = true;
}

void WatchSession::Worker() {
    for (;;) {
        std::pair<std::string, std::function<void(WatchSession&)>> job;
        {
            std::unique_lock<std::mutex> l(jm_);
            jcv_.wait(l, [&] { return quit_ || !jobs_.empty(); });
            if (quit_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        {
            std::lock_guard<std::mutex> l(m_);
            status_.busy = true;
            status_.task = job.first;
            status_.progress = -1;
            status_.lastError.clear();
            dropped_ = !t_.Connected();
        }
        try {
            if (!t_.Connected()) throw std::runtime_error("the watch is not connected");
            job.second(*this);
        } catch (const std::exception& e) {
            log_(job.first + " failed: " + e.what());
            std::lock_guard<std::mutex> l(m_);
            status_.lastError = job.first + ": " + e.what();
        }
        std::lock_guard<std::mutex> l(m_);
        status_.busy = false;
        status_.task.clear();
        status_.progress = -1;
        waiting_ = false;
        inbox_.clear();
    }
}

bool WatchSession::WriteOrThrow(const Bytes& b, bool noResponse) {
    std::lock_guard<std::mutex> l(wm_);
    if (!t_.Write(b, noResponse)) throw std::runtime_error("write to the watch failed");
    return true;
}

bool WatchSession::Send(const Bytes& raw) {
    std::lock_guard<std::mutex> l(wm_);
    return t_.Connected() && t_.Write(raw, false);
}

bool WatchSession::SendV3(uint16_t command, const Bytes& payload) {
    uint16_t seq;
    {
        std::lock_guard<std::mutex> l(m_);
        seq = nseq_++;
    }
    std::lock_guard<std::mutex> l(wm_);
    if (!t_.Connected()) return false;
    for (auto& piece : SplitV3(EncodeV3(command, seq, payload), size_t(std::max(20, t_.Mtu() - 3))))
        if (!t_.Write(piece, false)) return false;
    return true;
}

std::optional<Incoming> WatchSession::Wait(const std::function<bool(const Incoming&)>& match, int timeoutMs) {
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::unique_lock<std::mutex> l(m_);
    for (;;) {
        for (auto it = inbox_.begin(); it != inbox_.end(); ++it)
            if (match(*it)) {
                Incoming in = std::move(*it);
                inbox_.erase(it);
                return in;
            }
        if (dropped_) throw std::runtime_error("the watch disconnected");
        if (cv_.wait_until(l, until) == std::cv_status::timeout) {
            for (auto it = inbox_.begin(); it != inbox_.end(); ++it)
                if (match(*it)) {
                    Incoming in = std::move(*it);
                    inbox_.erase(it);
                    return in;
                }
            return std::nullopt;
        }
    }
}

V3Frame WatchSession::Request(uint16_t command, const Bytes& payload, int timeoutMs,
                              const std::function<bool(const V3Frame&)>& match) {
    uint16_t seq;
    {
        std::lock_guard<std::mutex> l(m_);
        seq = nseq_++;
        waiting_ = true;
    }
    {
        std::lock_guard<std::mutex> l(wm_);
        for (auto& piece : SplitV3(EncodeV3(command, seq, payload), size_t(std::max(20, t_.Mtu() - 3))))
            if (!t_.Write(piece, false)) throw std::runtime_error("write to the watch failed");
    }
    auto in = Wait([&](const Incoming& i) { return i.v3 && i.frame.cmd == command && (!match || match(i.frame)); }, timeoutMs);
    if (!in) {
        char b[48];
        snprintf(b, sizeof b, "no reply to command 0x%04X", command);
        throw std::runtime_error(b);
    }
    if (!in->crcOk) log_("warning: reply CRC mismatch for cmd " + std::to_string(command));
    return std::move(in->frame);
}

std::vector<std::string> WatchSession::ListFaces() {
    V3Frame f = Request(cmd::kFaceList, {});
    auto names = ParseFaceList(f.payload);
    log_("faces on the watch: " + std::to_string(names.size()) + "/" + std::to_string(cmd::kFaceSlots));
    SetFaces(names);
    return names;
}

void WatchSession::FaceCommand(uint8_t operate, const std::string& name) {
    Bytes p = {operate};
    Bytes field(cmd::kFaceNameField, 0);
    std::copy_n(name.begin(), std::min(name.size(), cmd::kFaceNameField), field.begin());
    Append(p, field);
    V3Frame r = Request(cmd::kFace, p);
    log_(std::string(operate == cmd::kFaceSet ? "show " : "delete ") + name + ": watch replied " + Hex(r.payload, 8));
    if (r.payload.empty() || r.payload[0] != 0)
        throw std::runtime_error("the watch refused (code " + std::to_string(r.payload.empty() ? -1 : r.payload[0]) + ")");
}

Incoming WatchSession::WaitD1(uint8_t op, int timeoutMs) {
    auto in = Wait([&](const Incoming& i) { return !i.v3 && d1::IsReply(i.raw, op); }, timeoutMs);
    if (!in) throw std::runtime_error("no reply to file transfer step " + std::to_string(op));
    if (!d1::Ok(in->raw, op)) throw std::runtime_error("file transfer step " + std::to_string(op) + " refused: " + Hex(in->raw));
    return std::move(*in);
}

void WatchSession::SendFile(const std::string& wireName, const Bytes& data, uint32_t originalSize, Comp comp) {
    {
        std::lock_guard<std::mutex> l(m_);
        waiting_ = true;
    }
    log_("sending " + wireName + " (" + std::to_string(data.size()) + " bytes)");
    WriteOrThrow(d1::FileInfo(originalSize, comp, wireName));
    WaitD1(d1::kFileInfo, 5000);
    WriteOrThrow(d1::Start(uint32_t(data.size()), comp, wireName));
    WaitD1(d1::kStart, 5000);
    const uint8_t batch = 30;
    WriteOrThrow(d1::Batch(batch));
    WaitD1(d1::kBatch, 5000);

    size_t chunk = size_t(std::max(20, t_.Mtu() - 3 - int(d1::kDataHeader)));
    int inBatch = 0;
    for (size_t off = 0; off < data.size();) {
        size_t n = std::min(chunk, data.size() - off);
        WriteOrThrow(d1::Data(data.data() + off, n), true);
        off += n;
        SetProgress(float(off) / float(data.size()));
        if (++inBatch >= batch) {  // let the watch empty its buffer; its batch note is optional
            inBatch = 0;
            Wait([](const Incoming& i) { return !i.v3 && d1::IsReply(i.raw, d1::kData); }, 700);
        }
    }
    uint32_t sum = d1::Sum32(data);
    WriteOrThrow(d1::End(sum));
    WaitD1(d1::kEnd, 30000);
    log_("transfer verified by the watch");
}

void WatchSession::InstallApp(const std::string& package, const Bytes& data) {
    std::string wireName = package + ".app";
    {
        std::lock_guard<std::mutex> l(m_);
        waiting_ = true;
    }
    log_("sending " + wireName + " (" + std::to_string(data.size()) + " bytes)");
    WriteOrThrow(d1::Start(uint32_t(data.size()), Comp::None, wireName));
    WaitD1(d1::kStart, 5000);
    const uint8_t batch = 30;
    WriteOrThrow(d1::Batch(batch));
    WaitD1(d1::kBatch, 5000);
    size_t chunk = size_t(std::max(20, t_.Mtu() - 3 - int(d1::kDataHeader)));
    int inBatch = 0;
    for (size_t off = 0; off < data.size();) {
        size_t n = std::min(chunk, data.size() - off);
        WriteOrThrow(d1::Data(data.data() + off, n), true);
        off += n;
        SetProgress(float(off) / float(data.size()));
        if (++inBatch >= batch) {
            inBatch = 0;
            Wait([](const Incoming& i) { return !i.v3 && d1::IsReply(i.raw, d1::kData); }, 700);
        }
    }
    WriteOrThrow(d1::End(d1::Sum32(data), d1::Md5Hex(data)));
    WaitD1(d1::kEnd, 60000);
    log_("installed " + package);
}

void WatchSession::InstallFace(const std::string& name, const Bytes& lz, uint32_t originalSize) {
    auto faces = ListFaces();
    if (std::find(faces.begin(), faces.end(), name) != faces.end()) {
        log_("replacing " + name);
        FaceCommand(cmd::kFaceDelete, name);
        faces = ListFaces();
    }
    if (int(faces.size()) >= cmd::kFaceSlots)
        throw std::runtime_error("all " + std::to_string(cmd::kFaceSlots) + " face slots are used: delete one first");
    SendFile(name + ".lz", lz, originalSize, Comp::FastLZ);
    FaceCommand(cmd::kFaceSet, name);
    log_("now showing " + name);
    ListFaces();
}

Bytes WatchSession::RequestV2(const Bytes& command, int timeoutMs) {
    {
        std::lock_guard<std::mutex> l(m_);
        waiting_ = true;
    }
    WriteOrThrow(command);
    auto in = Wait([&](const Incoming& i) { return !i.v3 && i.raw.size() >= 2 && i.raw[0] == command[0] && i.raw[1] == command[1]; },
                   timeoutMs);
    if (!in) throw std::runtime_error("no reply to " + Hex(command, 2));
    return std::move(in->raw);
}

DeviceInfo WatchSession::ReadDeviceInfo() {
    auto d = ParseDeviceInfo(RequestV2({0x02, 0x01}));
    if (!d) throw std::runtime_error("odd device info reply");
    std::lock_guard<std::mutex> l(m_);
    status_.battery = d->battery;
    status_.batteryState = d->batteryState;
    status_.firmware = d->firmware;
    status_.deviceId = d->id;
    return *d;
}

void WatchSession::SetTime() {
    std::time_t now = std::time(nullptr);
    std::tm loc{}, utc{};
#ifdef _WIN32
    localtime_s(&loc, &now);
    gmtime_s(&utc, &now);
#else
    localtime_r(&now, &loc);
    gmtime_r(&now, &utc);
#endif
    std::tm u = utc;
    u.tm_isdst = loc.tm_isdst;  // compare like with like
    int offsetMin = int(std::difftime(std::mktime(&loc), std::mktime(&u)) / 60);
    int wd = (loc.tm_wday + 6) % 7;  // watch: Monday = 0
    Bytes c = SetTimeCommand(loc.tm_year + 1900, loc.tm_mon + 1, loc.tm_mday, loc.tm_hour, loc.tm_min, loc.tm_sec, wd, offsetMin);
    Bytes r = RequestV2(c);
    if (r.size() >= 3 && r[2] != 0) throw std::runtime_error("the watch refused the time (code " + std::to_string(r[2]) + ")");
    char b[64];
    std::snprintf(b, sizeof b, "time set: %02d:%02d:%02d, UTC%+d min", loc.tm_hour, loc.tm_min, loc.tm_sec, offsetMin);
    log_(b);
}

void WatchSession::SyncHealth(const std::function<void(const health::Reply&)>& got) {
    const auto& order = health::SyncOrder();
    int records = 0;
    for (size_t ti = 0; ti < order.size(); ti++) {
        health::Type t = order[ti];
        SetProgress(float(ti) / float(order.size()));
        uint8_t day = health::FirstDay(t);
        for (int round = 0; round < 8; round++) {
            auto isReply = [&](uint8_t op) {
                return [=](const V3Frame& f) { return f.payload.size() >= 2 && f.payload[0] == op && f.payload[1] == t; };
            };
            V3Frame f = Request(health::kCmd, health::StartRequest(t, day), 30000, isReply(0));
            auto r = health::ParseReply(f.payload);
            if (r && r->items) {
                records++;
                got(*r);
            }
            V3Frame s = Request(health::kCmd, health::StopRequest(t, day), 8000, isReply(1));
            auto st = health::ParseReply(s.payload);
            if (!st || !st->more) break;
            day = 0;  // the next older day
        }
    }
    SetProgress(1);
    char b[32];
    std::time_t now = std::time(nullptr);
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", std::localtime(&now));
    {
        std::lock_guard<std::mutex> l(m_);
        status_.lastSync = b;
    }
    log_("health sync: " + std::to_string(records) + " records");
}

}  // namespace ll
