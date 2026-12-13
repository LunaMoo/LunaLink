#include "session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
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

void WatchSession::OnNotify(const Bytes& chunk) {
    std::vector<Incoming> got;
    {
        std::lock_guard<std::mutex> l(m_);
        asm_.Feed(chunk, [&](Incoming&& in) { got.push_back(std::move(in)); });
    }
    for (auto& in : got) {
        EventFn ev;
        {
            std::lock_guard<std::mutex> l(m_);
            if (waiting_) {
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
        asm_.Reset();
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
    if (!t_.Write(b, noResponse)) throw std::runtime_error("write to the watch failed");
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

V3Frame WatchSession::Request(uint16_t command, const Bytes& payload, int timeoutMs) {
    uint16_t seq;
    {
        std::lock_guard<std::mutex> l(m_);
        seq = nseq_++;
        waiting_ = true;
    }
    WriteOrThrow(EncodeV3(command, seq, payload));
    auto in = Wait([&](const Incoming& i) { return i.v3 && i.frame.cmd == command; }, timeoutMs);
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

}  // namespace ll
