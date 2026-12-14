// What runs while the watch is connected, apart from the screens: the phone's music on the watch,
// the watch's music buttons, and the voice assistant. Has its own threads; any thread may call in.
#pragma once
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "ai.h"
#include "assistant.h"
#include "weather.h"
#include "platform.h"
#include "session.h"

namespace ll {

struct ConversationLine {
    std::string time, question, answer, error;
};

class Companion {
public:
    using LogFn = std::function<void(const std::string&)>;
    Companion(WatchSession& s, Transport& t, LogFn log);
    ~Companion();

    void OnWatchEvent(const Incoming& in);
    void OnMedia(const platform::Media& m);
    void OnConnected();

    void SetAssistant(const assistant::Config& c);
    assistant::Config AssistantConfig() const;
    void AskText(const std::string& question);  // typed in the app: answer shows in Conversation()
    std::vector<ConversationLine> Conversation() const;
    bool Thinking() const;
    // The assistant replaced a retired model: the settings to keep (once).
    std::optional<assistant::Config> TakeConfigUpdate();
    platform::Media NowPlaying() const;

    // Weather for the watch and the assistant; empty city turns it off. Fetched now and every 30 minutes.
    void SetWeatherCity(const std::string& city, const std::string& language);
    void RefreshWeather();
    // Weather for where the phone is (falls back to the city when the location is unknown).
    void SetWeatherHere(bool here);
    std::optional<weather::Weather> CurrentWeather() const;
    std::string WeatherStatus() const;

private:
    struct Connected {};
    using Item = std::variant<Incoming, platform::Media, Connected>;
    struct Job {
        Bytes wav;          // spoken question...
        std::string text;   // ...or typed
        bool fromWatch = false;
        bool questionShown = false;  // the live text already ended with what was heard
        bool voiced = true;          // the recording holds a voice (silence makes speech-to-text invent words)
    };

    void Loop();
    void AiLoop();
    void PartialLoop();  // live text while the watch listens
    void WeatherLoop();
    void Handle(const Incoming& in);
    void SendMusic(const platform::Media& m);
    void Answer(const Job& j);

    WatchSession& s_;
    Transport& t_;
    LogFn log_;

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Item> items_;
    bool quit_ = false;

    // event thread only
    ai::Voice voice_;
    bool musicOn_ = false;
    std::chrono::steady_clock::time_point quietSince_{};  // when the music stopped (0: it plays)
    size_t partialAt_ = 0;
    std::chrono::steady_clock::time_point listenStart_{};  // samples of speech when live text was last asked for
    Bytes lastMusic_;

    // shared, under m_
    platform::Media media_;
    assistant::Config config_;
    std::vector<assistant::Turn> history_;
    std::vector<ConversationLine> conversation_;
    std::deque<Job> jobs_;
    bool thinking_ = false;
    bool configUpdated_ = false;
    // The watch resumes the phone's player when its assistant closes (as with realme Link). When nothing played
    // before the assistant opened, playback that starts in this window is paused again.
    bool playingBeforeAi_ = false;
    std::chrono::steady_clock::time_point guardUntil_{};
    std::condition_variable aiCv_;
    // live text: the speech so far, waiting to be transcribed; what came back last; the listening round
    std::vector<int16_t> partialPcm_;
    bool partialWanted_ = false, partialBusy_ = false, questionDone_ = false;
    bool finalWanted_ = false;  // the speaker stopped: transcribe once more and end the question
    std::string lastPartial_;
    int round_ = 0;
    bool partialFailed_ = false;

    // weather, under m_
    std::string city_, cityLang_, placeFor_, place_;
    double lat_ = 0, lon_ = 0;
    std::optional<weather::Weather> weather_;
    std::string weatherStatus_;
    bool weatherWanted_ = false, weatherHere_ = false;
    std::condition_variable weatherCv_;

    std::thread loop_, ai_, partial_, weatherThread_;
};

}  // namespace ll
