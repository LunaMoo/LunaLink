// The assistant behind the watch's voice button: speech to text, then an answer, from the provider
// the user picked (Gemini, OpenAI or Claude) with their own API key.
//
// Requests are built and parsed here; the platform only moves bytes over HTTPS.
#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "bytes.h"

namespace ll::assistant {

enum class Provider { Gemini = 0, OpenAI = 1, Claude = 2, Groq = 3 };  // Groq: free key, OpenAI-style API
const char* Name(Provider p);

struct Config {
    Provider speech = Provider::Groq;  // Claude cannot listen: Gemini, OpenAI or Groq
    Provider answer = Provider::Groq;
    std::string geminiKey, openaiKey, claudeKey, groqKey;
    std::string geminiModel = "gemini-3.5-flash";
    std::string openaiModel = "gpt-5.4-mini";
    std::string openaiSpeechModel = "gpt-4o-mini-transcribe";
    std::string claudeModel = "claude-haiku-5-5";
    std::string groqModel = "openai/gpt-oss-120b";
    std::string groqSpeechModel = "whisper-large-v3-turbo";
    std::string instructions;  // the user's own additions to the system prompt
    std::string speechLanguage = "pl";
    bool speakAnswers = true;  // read answers aloud (the watch's speaker over Bluetooth audio)  // ISO 639-1 hint for speech to text; empty: detect
    nlohmann::json ToJson() const;
    static Config FromJson(const nlohmann::json& j);
};

struct HttpRequest {
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    Bytes body;
    bool get = false;  // GET (no body) instead of POST
};
struct HttpResponse {
    int status = 0;  // 0: no connection
    Bytes body;
    std::string error;
};
using Http = std::function<HttpResponse(const HttpRequest&)>;

struct Turn {
    std::string question, answer;
};

struct Result {
    std::string question, answer, error;
    std::string newModel;  // the configured model was gone and this one answered instead: keep it
};

class Assistant {
public:
    // One spoken question (16 kHz WAV). history holds this conversation's earlier turns and grows.
    Result Ask(const Config& c, const Bytes& wav, std::vector<Turn>& history, const Http& http, const std::string& now) const;
    // A typed question (the app's test button).
    Result AskText(const Config& c, const std::string& question, std::vector<Turn>& history, const Http& http,
                   const std::string& now) const;
    // Only what was said (for the live text the watch shows while it listens). Empty with error set on failure.
    // audio: WAV, or another format the service takes, named by filename (voice.mp3)
    std::string Transcribe(const Config& c, const Bytes& wav, const Http& http, std::string& error,
                           const std::string& prompt = {}, const std::string& filename = "voice.wav") const;
};
// Whether Transcribe is quick enough to show live text (a dedicated speech-to-text service).
bool LiveTranscription(const Config& c);

// Pieces, public for tests.
std::string Base64(const Bytes& b);
std::string SystemPrompt(const Config& c, const std::string& now);
HttpRequest GeminiRequest(const Config& c, const Bytes* wav, const std::string& text, const std::vector<Turn>& history,
                          const std::string& system, bool transcribeOnly);
// OpenAI and Groq share these (p picks the address, key and models)
// prompt: earlier words of the conversation, which helps with names and context.
HttpRequest OpenAITranscription(const Config& c, const Bytes& wav, Provider p = Provider::OpenAI,
                                const std::string& prompt = {}, const std::string& filename = "voice.wav");
HttpRequest OpenAIChat(const Config& c, const std::string& question, const std::vector<Turn>& history, const std::string& system,
                       Provider p = Provider::OpenAI);
HttpRequest ClaudeMessages(const Config& c, const std::string& question, const std::vector<Turn>& history, const std::string& system);
// Picks a chat model from an OpenAI-style GET /models reply (for when the configured one was retired).
std::string PickChatModel(const Bytes& modelsReply);
// Text out of a provider's reply; empty with error set when it failed.
std::string ReplyText(Provider p, const HttpResponse& r, std::string& error);
// Plain text for a small screen: no markdown marks, collapsed blank lines.
std::string ForWatch(const std::string& s);

}  // namespace ll::assistant
