#include "companion.h"

#include <chrono>
#include <ctime>

#include "i18n.h"
#include "music.h"

namespace ll {

namespace {
std::string LocalTime(const char* fmt) {
    std::time_t t = std::time(nullptr);
    char b[64];
    std::strftime(b, sizeof b, fmt, std::localtime(&t));
    return b;
}
}  // namespace

Companion::Companion(WatchSession& s, Transport& t, LogFn log) : s_(s), t_(t), log_(std::move(log)) {
    loop_ = std::thread([this] { Loop(); });
    ai_ = std::thread([this] { AiLoop(); });
}

Companion::~Companion() {
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    cv_.notify_all();
    aiCv_.notify_all();
    if (loop_.joinable()) loop_.join();
    if (ai_.joinable()) ai_.join();
}

void Companion::OnWatchEvent(const Incoming& in) {
    {
        std::lock_guard<std::mutex> l(m_);
        items_.emplace_back(in);
    }
    cv_.notify_one();
}

void Companion::OnMedia(const platform::Media& m) {
    {
        std::lock_guard<std::mutex> l(m_);
        media_ = m;
        items_.emplace_back(m);
    }
    cv_.notify_one();
}

void Companion::OnConnected() {
    {
        std::lock_guard<std::mutex> l(m_);
        items_.emplace_back(Connected{});
    }
    cv_.notify_one();
}

void Companion::OnCamera(bool open) {
    {
        std::lock_guard<std::mutex> l(m_);
        items_.emplace_back(Camera{open});
    }
    cv_.notify_one();
}

void Companion::SetAssistant(const assistant::Config& c) {
    std::lock_guard<std::mutex> l(m_);
    config_ = c;
}

assistant::Config Companion::AssistantConfig() const {
    std::lock_guard<std::mutex> l(m_);
    return config_;
}

std::vector<ConversationLine> Companion::Conversation() const {
    std::lock_guard<std::mutex> l(m_);
    return conversation_;
}

bool Companion::Thinking() const {
    std::lock_guard<std::mutex> l(m_);
    return thinking_;
}

platform::Media Companion::NowPlaying() const {
    std::lock_guard<std::mutex> l(m_);
    return media_;
}

void Companion::AskText(const std::string& question) {
    {
        std::lock_guard<std::mutex> l(m_);
        jobs_.push_back({{}, question, false});
    }
    aiCv_.notify_one();
}

// ---------------------------------------------------------------- event thread

void Companion::Loop() {
    auto lastRefresh = std::chrono::steady_clock::now();
    for (;;) {
        Item item;
        bool have = false;
        {
            std::unique_lock<std::mutex> l(m_);
            cv_.wait_for(l, std::chrono::seconds(1), [&] { return quit_ || !items_.empty(); });
            if (quit_) return;
            if (!items_.empty()) {
                item = std::move(items_.front());
                items_.pop_front();
                have = true;
            }
        }
        if (have) {
            if (auto* in = std::get_if<Incoming>(&item)) Handle(*in);
            else if (auto* m = std::get_if<platform::Media>(&item)) SendMusic(*m);
            else if (auto* c = std::get_if<Camera>(&item)) {
                cameraOpen_ = c->open;
                s_.Send(music::CameraReady(c->open));  // the watch shows (or drops) its shutter
                log_(c->open ? "camera ready" : "camera closed");
            } else {  // a fresh connection: the watch knows nothing yet
                musicOn_ = false;
                lastMusic_.clear();
                platform::MediaRefresh();
                if (cameraOpen_) s_.Send(music::CameraReady(true));
            }
        }
        // like realme Link: the position again every 5 s while something plays; also notices playback
        // starting when this build cannot follow other apps' sessions
        auto now = std::chrono::steady_clock::now();
        if (now - lastRefresh >= std::chrono::seconds(5)) {
            lastRefresh = now;
            if (t_.Connected()) platform::MediaRefresh();
        }
    }
}

void Companion::SendMusic(const platform::Media& m) {
    if (!t_.Connected()) return;
    bool active = m.state == music::Playing || m.state == music::Paused;
    if (active && !musicOn_) {
        s_.Send(music::Switch(true));
        musicOn_ = true;
    }
    music::NowPlaying n;
    if (active) {
        n.state = music::State(m.state);
        n.positionS = m.positionS;
        n.durationS = m.durationS;
        n.title = m.title;
        n.artist = m.artist;
    }
    n.maxVolume = m.maxVolume;
    n.volume = m.volume;
    Bytes p = music::InfoPayload(n);
    if (p != lastMusic_) {
        lastMusic_ = p;
        s_.SendV3(music::kCmdInfo, p);
    }
    if (!active && musicOn_) {
        s_.Send(music::Switch(false));
        musicOn_ = false;
    }
}

void Companion::Handle(const Incoming& in) {
    if (in.v3) {
        if (in.frame.cmd == music::kCmdInfo || in.frame.cmd == ai::kCmdText) return;  // acks of our sends
        log_("watch: cmd " + std::to_string(in.frame.cmd) + " " + Hex(in.frame.payload, 24));
        return;
    }
    const Bytes& r = in.raw;
    if (auto e = music::ParseEvent(r)) {
        using K = music::Key;
        switch (e->key) {
            case K::Play: log_("watch: play"); platform::MediaCommand(1, 0); break;
            case K::Pause: log_("watch: pause"); platform::MediaCommand(2, 0); break;
            case K::Stop: log_("watch: stop"); platform::MediaCommand(3, 0); break;
            case K::Previous: log_("watch: previous"); platform::MediaCommand(4, 0); break;
            case K::Next: log_("watch: next"); platform::MediaCommand(5, 0); break;
            case K::Volume:
                log_("watch: volume " + std::to_string(e->volumePercent) + "%");
                platform::MediaCommand(15, e->volumePercent);
                break;
            case K::OpenCamera:
                log_("watch: open the camera");
                platform::CameraOpen();
                break;
            case K::CloseCamera:
                log_("watch: close the camera");
                platform::CameraClose();
                break;
            case K::Shutter:
                log_("watch: shutter");
                if (!cameraOpen_) platform::CameraOpen();  // first press opens it, the next one shoots
                else platform::CameraShoot(1);
                break;
            case K::Burst:
                if (cameraOpen_) platform::CameraShoot(3);
                break;
            default: log_("watch: " + Hex(r, 4)); break;  // volume keys, calls: not handled yet
        }
        return;
    }
    if (r.size() >= 2 && (r[0] == 0x11 || (r[0] == 0x07 && (r[1] == 0x70 || r[1] == 0x71)))) {
        std::vector<Bytes> replies;
        auto ev = voice_.OnMessage(r, replies);
        for (auto& b : replies) s_.Send(b);
        if (ev == ai::Voice::Event::Opened) {
            std::lock_guard<std::mutex> l(m_);
            history_.clear();  // a new conversation on the watch
        } else if (ev == ai::Voice::Event::Ended) {
            char b[96];
            std::snprintf(b, sizeof b, "assistant: %.1f s of speech, %d packets lost", voice_.Pcm().size() / 16000.0,
                          voice_.LostPackets());
            log_(b);
            {
                std::lock_guard<std::mutex> l(m_);
                jobs_.push_back({ai::Wav(voice_.Pcm()), {}, true});
            }
            aiCv_.notify_one();
        }
        return;
    }
    if (r.size() >= 2 && r[0] == 0x07 && r[1] == 0x40) return;  // "data changed": the next sync reads it
    if (!r.empty() && r[0] == 0x06) return;                     // the watch's acks of 06 01 / 06 02
    log_("watch: " + Hex(r, 24));
}

// ---------------------------------------------------------------- assistant thread

void Companion::AiLoop() {
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> l(m_);
            aiCv_.wait(l, [&] { return quit_ || !jobs_.empty(); });
            if (quit_) return;
            j = std::move(jobs_.front());
            jobs_.pop_front();
            thinking_ = true;
        }
        Answer(j);
        std::lock_guard<std::mutex> l(m_);
        thinking_ = false;
    }
}

static bool HasKey(const assistant::Config& c, assistant::Provider p) {
    switch (p) {
        case assistant::Provider::Gemini: return !c.geminiKey.empty();
        case assistant::Provider::OpenAI: return !c.openaiKey.empty();
        case assistant::Provider::Claude: return !c.claudeKey.empty();
    }
    return false;
}

void Companion::Answer(const Job& j) {
    assistant::Config c;
    std::vector<assistant::Turn> history;
    {
        std::lock_guard<std::mutex> l(m_);
        c = config_;
        history = history_;
    }
    assistant::Result res;
    assistant::Provider speech = c.speech == assistant::Provider::Claude ? assistant::Provider::Gemini : c.speech;
    if (!HasKey(c, c.answer) || (j.fromWatch && !HasKey(c, speech))) {
        res.question = j.text;
        res.error = T("Set an API key in LunaLink, on the Assistant tab.");
    } else {
        assistant::Assistant a;
        std::string now = LocalTime("%Y-%m-%d %H:%M, %A");
        res = j.fromWatch ? a.Ask(c, j.wav, history, platform::Http, now) : a.AskText(c, j.text, history, platform::Http, now);
    }
    log_("assistant: \"" + res.question + "\" -> " + (res.answer.empty() ? "error: " + res.error : "\"" + res.answer + "\""));
    {
        std::lock_guard<std::mutex> l(m_);
        history_ = history;
        conversation_.push_back({LocalTime("%H:%M"), res.question, res.answer, res.error});
        if (conversation_.size() > 30) conversation_.erase(conversation_.begin());
    }
    if (!j.fromWatch) return;
    auto send = [&](ai::TextType type, ai::TextStatus st, const std::string& text) {
        for (auto& p : ai::TextPayloads(type, st, text)) {
            s_.SendV3(ai::kCmdText, p);
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    };
    if (!res.question.empty()) {
        send(ai::Question, ai::Final, res.question);
        send(ai::Question, ai::Done, res.question);
    }
    send(ai::Answer, ai::None, res.answer.empty() ? "LunaLink: " + res.error : res.answer);
}

}  // namespace ll
