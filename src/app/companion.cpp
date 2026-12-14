#include "companion.h"
#include <algorithm>

#include <chrono>
#include <ctime>

#include "i18n.h"
#include "music.h"
#include "extras.h"

namespace ll {

namespace {
std::string LocalTime(const char* fmt) {
    std::time_t t = std::time(nullptr);
    char b[64];
    std::strftime(b, sizeof b, fmt, std::localtime(&t));
    return b;
}
// The speaker has stopped: there was a voice, and the last 0.7 s is well below it.
// Enough of the recording is louder than the watch's silent microphone to be someone speaking.
bool Voiced(const std::vector<int16_t>& pcm) {
    const size_t block = 1600;
    int loud = 0;
    for (size_t i = 0; i + block <= pcm.size(); i += block) {
        double e = 0;
        for (size_t k = i; k < i + block; ++k) e += double(pcm[k]) * pcm[k];
        if (e / block > 400.0 * 400.0) ++loud;
    }
    return loud >= 3;
}

bool QuietTail(const std::vector<int16_t>& pcm) {
    const size_t block = 1600, tail = 11200;
    if (pcm.size() < tail + 8 * block) return false;
    double loudest = 0, end = 0;
    for (size_t i = 0; i + block <= pcm.size(); i += block) {
        double e = 0;
        for (size_t k = i; k < i + block; ++k) e += double(pcm[k]) * pcm[k];
        e /= block;
        if (i >= pcm.size() - tail) end = std::max(end, e);
        else loudest = std::max(loudest, e);
    }
    return loudest > 400.0 * 400.0 && end < loudest * 0.1;  // about 10 dB below the voice
}

}  // namespace

Companion::Companion(WatchSession& s, Transport& t, LogFn log) : s_(s), t_(t), log_(std::move(log)) {
    loop_ = std::thread([this] { Loop(); });
    ai_ = std::thread([this] { AiLoop(); });
    partial_ = std::thread([this] { PartialLoop(); });
    weatherThread_ = std::thread([this] { WeatherLoop(); });
}

Companion::~Companion() {
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    cv_.notify_all();
    aiCv_.notify_all();
    weatherCv_.notify_all();
    if (weatherThread_.joinable()) weatherThread_.join();
    if (loop_.joinable()) loop_.join();
    if (ai_.joinable()) ai_.join();
    if (partial_.joinable()) partial_.join();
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

std::optional<assistant::Config> Companion::TakeConfigUpdate() {
    std::lock_guard<std::mutex> l(m_);
    if (!configUpdated_) return std::nullopt;
    configUpdated_ = false;
    return config_;
}

bool Companion::Thinking() const {
    std::lock_guard<std::mutex> l(m_);
    return thinking_;
}

platform::Media Companion::NowPlaying() const {
    std::lock_guard<std::mutex> l(m_);
    return media_;
}

void Companion::SetWeatherCity(const std::string& city, const std::string& language) {
    {
        std::lock_guard<std::mutex> l(m_);
        if (city == city_ && language == cityLang_) return;
        city_ = city;
        cityLang_ = language;
        weather_.reset();
        weatherStatus_.clear();
        weatherWanted_ = true;
    }
    weatherCv_.notify_all();
}

void Companion::SetWeatherHere(bool here) {
    {
        std::lock_guard<std::mutex> l(m_);
        if (here == weatherHere_) return;
        weatherHere_ = here;
        weather_.reset();
        weatherStatus_.clear();
        weatherWanted_ = true;
    }
    weatherCv_.notify_all();
}

void Companion::RefreshWeather() {
    {
        std::lock_guard<std::mutex> l(m_);
        weatherWanted_ = true;
    }
    weatherCv_.notify_all();
}

std::optional<weather::Weather> Companion::CurrentWeather() const {
    std::lock_guard<std::mutex> l(m_);
    return weather_;
}

std::string Companion::WeatherStatus() const {
    std::lock_guard<std::mutex> l(m_);
    return weatherStatus_;
}

void Companion::WeatherLoop() {
    for (;;) {
        std::string city, lang, placeFor;
        double lat, lon;
        bool here;
        {
            std::unique_lock<std::mutex> l(m_);
            weatherCv_.wait_for(l, std::chrono::minutes(30), [&] { return quit_ || weatherWanted_; });
            if (quit_) return;
            weatherWanted_ = false;
            city = city_;
            lang = cityLang_;
            placeFor = placeFor_;
            lat = lat_;
            lon = lon_;
            here = weatherHere_;
        }
        std::string place, error;
        bool located = false;
        if (here) {
            located = platform::CurrentLocation(lat, lon, place);
            if (located) {
                char b[48];
                std::snprintf(b, sizeof b, "%.2f, %.2f", lat, lon);
                std::lock_guard<std::mutex> l(m_);
                place_ = !place.empty() ? place : !city.empty() ? city : b;
                placeFor_.clear();  // the city is looked up again if the location goes away
            } else if (city.empty()) {
                std::lock_guard<std::mutex> l(m_);
                weatherStatus_ = T("The phone's location is unknown (is location turned on?).");
                continue;
            }
        }
        if (!located && city.empty()) continue;
        if (!located && placeFor != city + "|" + lang) {  // look the place up once
            auto r = platform::Http(weather::GeocodeRequest(city, lang));
            if (r.status != 200 || !weather::ParseGeocode(r.body, lat, lon, place)) {
                std::string msg = r.status == 200 ? T("City not found.") : T("No connection to the weather service.");
                std::lock_guard<std::mutex> l(m_);
                weatherStatus_ = msg;
                continue;
            }
            std::lock_guard<std::mutex> l(m_);
            placeFor_ = city + "|" + lang;
            place_ = place;
            lat_ = lat;
            lon_ = lon;
        }
        auto r = platform::Http(weather::ForecastRequest(lat, lon));
        weather::Weather w;
        if (r.status != 200 || !weather::ParseForecast(r.body, w, error)) {
            std::lock_guard<std::mutex> l(m_);
            weatherStatus_ = std::string(T("No connection to the weather service.")) + (error.empty() ? "" : " " + error);
            continue;
        }
        {
            std::lock_guard<std::mutex> l(m_);
            w.city = place_;
            weather_ = w;
            char b[160];
            std::snprintf(b, sizeof b, "%s: %d °C, %d..%d °C (%02d:%02d)", w.city.c_str(), w.now, w.min, w.max, w.hour,
                          w.minute);
            weatherStatus_ = b;
        }
        if (t_.Connected()) {
            s_.SendV3(weather::kCmd, weather::Payload(w));
            log_("weather sent: " + w.city + ", " + std::to_string(w.now) + " °C, " + w.description);
        }
    }
}

void Companion::AskText(const std::string& question) {
    {
        std::lock_guard<std::mutex> l(m_);
        jobs_.push_back({{}, question, false});
    }
    aiCv_.notify_all();
}

// ---------------------------------------------------------------- event thread

void Companion::Loop() {
    auto lastRefresh = std::chrono::steady_clock::now();
    for (;;) {
        Item item;
        bool have = false;
        {
            std::unique_lock<std::mutex> l(m_);
            cv_.wait_for(l, std::chrono::milliseconds(250), [&] { return quit_ || !items_.empty(); });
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
            else {  // a fresh connection: the watch knows nothing yet
                musicOn_ = false;
                quietSince_ = {};
                lastMusic_.clear();
                platform::MediaRefresh();
                // "the phone's camera is ready": only then does the watch's camera shutter press volume-up
                // (as a Bluetooth keyboard), which any camera app takes as its shutter. Never closed again.
                s_.Send(music::CameraReady(true));
                RefreshWeather();  // fresh, and sent to the watch
            }
        }
        // like realme Link: the position again every 5 s while something plays; also notices playback
        // starting when this build cannot follow other apps' sessions
        auto now = std::chrono::steady_clock::now();
        bool guarding;
        {
            std::lock_guard<std::mutex> l(m_);
            guarding = !playingBeforeAi_ && now < guardUntil_;
        }
        // around the assistant, look twice a second, so music the watch starts is stopped at once
        auto every = guarding ? std::chrono::milliseconds(500) : std::chrono::milliseconds(5000);
        if (now - lastRefresh >= every) {
            lastRefresh = now;
            if (t_.Connected()) platform::MediaRefresh();
        }
    }
}

void Companion::SendMusic(const platform::Media& m) {
    bool guard;
    {
        std::lock_guard<std::mutex> l(m_);
        guard = !playingBeforeAi_ && std::chrono::steady_clock::now() < guardUntil_;
    }
    if (guard && m.state == music::Playing) {
        static auto lastLog = std::chrono::steady_clock::time_point{};
        auto now = std::chrono::steady_clock::now();
        if (now - lastLog > std::chrono::seconds(3)) log_("assistant: the watch started the music player; pausing it");
        lastLog = now;
        platform::MediaCommand(2, 0);
    }
    if (!t_.Connected()) return;
    bool active = m.state == music::Playing || m.state == music::Paused;
    // the watch closes its player when told the music stopped: wait 6 s, so a player that drops its session
    // for a moment (a skip it refused, the next track loading) does not take the watch's music screen away
    auto now = std::chrono::steady_clock::now();
    if (active) {
        quietSince_ = {};
    } else if (musicOn_) {
        if (quietSince_ == std::chrono::steady_clock::time_point{}) quietSince_ = now;
        if (now - quietSince_ < std::chrono::seconds(6)) return;  // asked again by the 5 s refresh
    }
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
    if (auto f = extras::FindPhone(r)) {
        log_(*f ? "watch: find my phone" : "watch: stopped looking for the phone");
        platform::RingPhone(*f);
        return;
    }
    if (auto e = music::ParseEvent(r)) {
        using K = music::Key;
        switch (e->key) {
            case K::Play: {
                bool blocked;
                {
                    std::lock_guard<std::mutex> l(m_);
                    blocked = !playingBeforeAi_ && std::chrono::steady_clock::now() < guardUntil_;
                }
                // the watch asks for music back when its assistant closes; hold it until the answer is over
                if (blocked) {
                    log_("watch: play (held back during the assistant)");
                    break;
                }
                log_("watch: play");
                platform::MediaCommand(1, 0);
                break;
            }
            case K::Pause: log_("watch: pause"); platform::MediaCommand(2, 0); break;
            case K::Stop: log_("watch: stop"); platform::MediaCommand(3, 0); break;
            case K::Previous: log_("watch: previous"); platform::MediaCommand(4, 0); break;
            case K::Next: log_("watch: next"); platform::MediaCommand(5, 0); break;
            case K::Volume:
                log_("watch: volume " + std::to_string(e->volumePercent) + "%");
                platform::MediaCommand(15, e->volumePercent);
                break;
            default: log_("watch: " + Hex(r, 4)); break;  // camera keys (the S5 uses Bluetooth volume-up instead), calls
        }
        return;
    }
    if (r.size() >= 2 && (r[0] == 0x11 || (r[0] == 0x07 && (r[1] == 0x70 || r[1] == 0x71)))) {
        std::vector<Bytes> replies;
        auto ev = voice_.OnMessage(r, replies);
        for (auto& b : replies) s_.Send(b);
        if (ev == ai::Voice::Event::Opened) {
            log_("assistant: opened on the watch");
            std::lock_guard<std::mutex> l(m_);
            if (std::chrono::steady_clock::now() > guardUntil_) playingBeforeAi_ = media_.state == music::Playing;
            guardUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(90);
            history_.clear();  // a new conversation on the watch
            if (!playingBeforeAi_) platform::HoldMedia(true);
        } else if (ev == ai::Voice::Event::Started) {
            log_("assistant: listening");
            partialAt_ = 0;
            listenStart_ = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> l(m_);
            ++round_;
            lastPartial_.clear();
            questionDone_ = false;
            finalWanted_ = false;
            partialWanted_ = false;
        } else if (ev == ai::Voice::Event::Ended) {
            char b[96];
            double listened = std::chrono::duration<double>(std::chrono::steady_clock::now() - listenStart_).count();
            std::snprintf(b, sizeof b, "assistant: %.1f s of audio in %.1f s of listening, %d packets lost",
                          voice_.Pcm().size() / 16000.0, listened, voice_.LostPackets());
            log_(b);
            {
                std::lock_guard<std::mutex> l(m_);
                ++round_;  // live text still on its way is stale now
                partialWanted_ = false;
                jobs_.push_back({ai::Wav(voice_.Pcm()), {}, true, questionDone_, Voiced(voice_.Pcm())});
            }
            aiCv_.notify_all();
        } else if (voice_.Recording() && r[0] == 0x11 && r[1] == 0x02 &&
                   voice_.Pcm().size() > 16000) {
            // every second of speech, show the watch what was heard so far (as realme Link does); the watch
            // waits for that text, and its end, before it takes the answer
            const auto& pcm = voice_.Pcm();
            // the speaker stopped, or 8 s passed (the watch gives up not long after): end the question
            bool quiet = QuietTail(pcm), stop = quiet || pcm.size() >= 8 * 16000;
            std::unique_lock<std::mutex> l(m_);
            if (!questionDone_ && !finalWanted_ && assistant::LiveTranscription(config_)) {
                if (stop) {
                    char b[80];
                    std::snprintf(b, sizeof b, "assistant: %s after %.1f s; ending the question",
                                  quiet ? "silence" : "time limit", pcm.size() / 16000.0);
                    std::string msg = b;
                    l.unlock();
                    log_(msg);
                    l.lock();
                    finalWanted_ = true;
                    partialPcm_ = pcm;
                    partialWanted_ = true;
                    aiCv_.notify_all();
                } else if (!partialBusy_ && pcm.size() >= partialAt_ + 16000) {
                    partialAt_ = pcm.size();
                    partialPcm_ = pcm;
                    partialWanted_ = true;
                    aiCv_.notify_all();
                }
            }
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

void Companion::PartialLoop() {
    for (;;) {
        std::vector<int16_t> pcm;
        assistant::Config c;
        int round;
        bool final;
        {
            std::unique_lock<std::mutex> l(m_);
            aiCv_.wait(l, [&] { return quit_ || partialWanted_; });
            if (quit_) return;
            final = finalWanted_;
            pcm = std::move(partialPcm_);
            partialWanted_ = false;
            partialBusy_ = true;
            c = config_;
            round = round_;
        }
        std::string error;
        std::string text = Voiced(pcm) ? assistant::Assistant().Transcribe(c, ai::Wav(pcm), platform::Http, error)
                                       : std::string();
        bool send = false, end = false;
        std::string failure;
        {
            std::lock_guard<std::mutex> l(m_);
            partialBusy_ = false;
            if (round == round_ && !questionDone_) {
                if (text.empty()) text = lastPartial_;  // keep what was shown
                if (final) {
                    end = send = !text.empty();
                    questionDone_ = true;
                    if (text.empty()) finalWanted_ = false;  // nothing heard: let the watch finish by itself
                } else if (!text.empty() && text != lastPartial_) {
                    send = true;
                }
                lastPartial_ = text;
            }
            if (!error.empty() && !partialFailed_) {
                partialFailed_ = true;
                failure = error;
            }
        }
        if (!failure.empty()) log_("assistant: live text failed: " + failure);
        if (!send) continue;
        auto out = [&](ai::TextStatus st) {
            for (auto& p : ai::TextPayloads(ai::Question, st, text)) {
                s_.SendV3(ai::kCmdText, p);
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
        };
        if (end) {
            log_("assistant: heard \"" + text + "\"; ending the question");
            out(ai::Final);
            out(ai::Done);  // the watch stops listening on this
        } else {
            out(ai::Partial);
        }
    }
}

static bool HasKey(const assistant::Config& c, assistant::Provider p) {
    switch (p) {
        case assistant::Provider::Gemini: return !c.geminiKey.empty();
        case assistant::Provider::OpenAI: return !c.openaiKey.empty();
        case assistant::Provider::Claude: return !c.claudeKey.empty();
        case assistant::Provider::Groq: return !c.groqKey.empty();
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
    if (j.fromWatch && !j.voiced) {
        res.error = T("Nothing was heard.");
    } else if (!HasKey(c, c.answer) || (j.fromWatch && !HasKey(c, speech))) {
        res.question = j.text;
        res.error = T("Set an API key in LunaLink, on the Assistant tab.");
    } else {
        assistant::Assistant a;
        std::string now = LocalTime("%Y-%m-%d %H:%M, %A");
        if (auto w = CurrentWeather()) c.instructions += "\n" + weather::Summary(*w);
        res = j.fromWatch ? a.Ask(c, j.wav, history, platform::Http, now) : a.AskText(c, j.text, history, platform::Http, now);
    }
    log_("assistant: \"" + res.question + "\" -> " + (res.answer.empty() ? "error: " + res.error : "\"" + res.answer + "\""));
    if (!res.newModel.empty()) log_("assistant: the model was retired, now using " + res.newModel);
    {
        std::lock_guard<std::mutex> l(m_);
        if (!res.newModel.empty()) {
            (c.answer == assistant::Provider::Groq ? config_.groqModel : config_.openaiModel) = res.newModel;
            configUpdated_ = true;
        }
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
    if (!res.question.empty() && !j.questionShown) {
        send(ai::Question, ai::Final, res.question);
        send(ai::Question, ai::Done, res.question);
    }
    std::string answer = res.answer.empty() ? "LunaLink: " + res.error : res.answer;
    send(ai::Answer, ai::None, answer);
    if (c.speakAnswers && !res.answer.empty()) {
        s_.Send(ai::AnswerAudio(res.answer));
        platform::Speak(res.answer, c.speechLanguage);  // releases the media keys when the answer is over
    } else {
        platform::HoldMedia(false);
    }
    {
        std::lock_guard<std::mutex> l(m_);
        // the watch asks for music right after its assistant closes; keep it off while the answer is read out
        int speech = c.speakAnswers ? static_cast<int>(res.answer.size()) / 12 : 0;
        guardUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(20 + speech);
    }
}

}  // namespace ll
