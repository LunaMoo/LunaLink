#include "assistant.h"

#include <cstdio>
#include <regex>

namespace ll::assistant {

using nlohmann::json;

const char* Name(Provider p) {
    switch (p) {
        case Provider::Gemini: return "Gemini";
        case Provider::OpenAI: return "OpenAI";
        case Provider::Claude: return "Claude";
        case Provider::Groq: return "Groq";
    }
    return "?";
}

json Config::ToJson() const {
    return {{"speech", int(speech)},           {"answer", int(answer)},          {"geminiKey", geminiKey},
            {"openaiKey", openaiKey},          {"claudeKey", claudeKey},         {"geminiModel", geminiModel},
            {"openaiModel", openaiModel},      {"openaiSpeechModel", openaiSpeechModel},
            {"claudeModel", claudeModel},      {"instructions", instructions},   {"groqKey", groqKey},
            {"groqModel", groqModel},          {"groqSpeechModel", groqSpeechModel},
            {"speechLanguage", speechLanguage}, {"speakAnswers", speakAnswers}};
}

Config Config::FromJson(const json& j) {
    Config c;
    if (!j.is_object()) return c;
    auto prov = [&](const char* k, Provider d) {
        int v = j.value(k, int(d));
        return v >= 0 && v <= 3 ? Provider(v) : d;
    };
    c.speech = prov("speech", c.speech);
    c.answer = prov("answer", c.answer);
    c.geminiKey = j.value("geminiKey", c.geminiKey);
    c.openaiKey = j.value("openaiKey", c.openaiKey);
    c.claudeKey = j.value("claudeKey", c.claudeKey);
    c.geminiModel = j.value("geminiModel", c.geminiModel);
    c.openaiModel = j.value("openaiModel", c.openaiModel);
    c.openaiSpeechModel = j.value("openaiSpeechModel", c.openaiSpeechModel);
    c.claudeModel = j.value("claudeModel", c.claudeModel);
    c.instructions = j.value("instructions", c.instructions);
    c.groqKey = j.value("groqKey", c.groqKey);
    c.groqModel = j.value("groqModel", c.groqModel);
    c.groqSpeechModel = j.value("groqSpeechModel", c.groqSpeechModel);
    c.speechLanguage = j.value("speechLanguage", c.speechLanguage);
    c.speakAnswers = j.value("speakAnswers", c.speakAnswers);
    if (c.groqModel == "llama-3.3-70b-versatile") c.groqModel = Config().groqModel;  // gone from Groq
    return c;
}

std::string Base64(const Bytes& b) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((b.size() + 2) / 3 * 4);
    for (size_t i = 0; i < b.size(); i += 3) {
        uint32_t v = uint32_t(b[i]) << 16;
        if (i + 1 < b.size()) v |= uint32_t(b[i + 1]) << 8;
        if (i + 2 < b.size()) v |= b[i + 2];
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += i + 1 < b.size() ? t[(v >> 6) & 63] : '=';
        out += i + 2 < b.size() ? t[v & 63] : '=';
    }
    return out;
}

static Bytes Body(const json& j) {
    std::string s = j.dump();
    return Bytes(s.begin(), s.end());
}

std::string SystemPrompt(const Config& c, const std::string& now) {
    std::string s =
        "You are the voice assistant on the user's smartwatch. The user spoke to the watch and reads your answer on a "
        "small round screen. Answer in the language the user spoke, in at most three short sentences (under 300 "
        "characters), as plain text without markdown, lists or emoji. If the question is unclear, ask one short question back. "
        "You cannot look anything up and have no live data (news, the user's calendar, alarms or phone; weather only if "
        "given below): never make such information up or offer to do those things; say briefly that you can't.";
    if (!now.empty()) s += " The current local date and time is " + now + ".";
    if (!c.instructions.empty()) s += "\n" + c.instructions;
    return s;
}

static const char* kBoth =
    "Listen to the recording of the user. Reply with JSON only: {\"question\": what the user said, word for word, in "
    "their language, \"answer\": your answer to it}.";
static const char* kTranscribe = "Write down exactly what is said in the recording, in its language. Output only those words.";

HttpRequest GeminiRequest(const Config& c, const Bytes* wav, const std::string& text, const std::vector<Turn>& history,
                          const std::string& system, bool transcribeOnly) {
    json contents = json::array();
    if (!transcribeOnly)
        for (auto& t : history) {
            contents.push_back({{"role", "user"}, {"parts", {{{"text", t.question}}}}});
            contents.push_back({{"role", "model"}, {"parts", {{{"text", t.answer}}}}});
        }
    json parts = json::array();
    if (wav) parts.push_back({{"inline_data", {{"mime_type", "audio/wav"}, {"data", Base64(*wav)}}}});
    parts.push_back({{"text", wav ? (transcribeOnly ? kTranscribe : kBoth) : text}});
    contents.push_back({{"role", "user"}, {"parts", parts}});
    json body = {{"contents", contents}};
    if (!transcribeOnly) body["systemInstruction"] = {{"parts", {{{"text", system}}}}};
    if (wav && !transcribeOnly) body["generationConfig"] = {{"responseMimeType", "application/json"}};
    HttpRequest r;
    r.url = "https://generativelanguage.googleapis.com/v1beta/models/" + c.geminiModel + ":generateContent";
    r.headers = {{"Content-Type", "application/json"}, {"x-goog-api-key", c.geminiKey}};
    r.body = Body(body);
    return r;
}

static std::string CompatBase(Provider p) {
    return p == Provider::Groq ? "https://api.groq.com/openai/v1" : "https://api.openai.com/v1";
}
static const std::string& CompatKey(const Config& c, Provider p) { return p == Provider::Groq ? c.groqKey : c.openaiKey; }

HttpRequest OpenAITranscription(const Config& c, const Bytes& wav, Provider p, const std::string& prompt,
                                const std::string& filename) {
    const std::string b = "----LunaLinkBoundary7d1f";
    std::string model = p == Provider::Groq ? c.groqSpeechModel : c.openaiSpeechModel;
    auto field = [&](const char* name, const std::string& v) {
        return "--" + b + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + v + "\r\n";
    };
    std::string head = field("model", model);
    if (!c.speechLanguage.empty()) head += field("language", c.speechLanguage);
    if (!prompt.empty()) head += field("prompt", prompt.size() > 400 ? prompt.substr(prompt.size() - 400) : prompt);
    head += "--" + b + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" + filename + "\"\r\n" +
            "Content-Type: " + (filename.size() > 4 && filename.substr(filename.size() - 4) == ".mp3" ? "audio/mpeg" : "audio/wav") +
            "\r\n\r\n";
    std::string tail = "\r\n--" + b + "--\r\n";
    HttpRequest r;
    r.url = CompatBase(p) + "/audio/transcriptions";
    r.headers = {{"Content-Type", "multipart/form-data; boundary=" + b}, {"Authorization", "Bearer " + CompatKey(c, p)}};
    r.body.assign(head.begin(), head.end());
    Append(r.body, wav);
    r.body.insert(r.body.end(), tail.begin(), tail.end());
    return r;
}

HttpRequest OpenAIChat(const Config& c, const std::string& question, const std::vector<Turn>& history, const std::string& system,
                       Provider p) {
    json msgs = json::array({{{"role", "system"}, {"content", system}}});
    for (auto& t : history) {
        msgs.push_back({{"role", "user"}, {"content", t.question}});
        msgs.push_back({{"role", "assistant"}, {"content", t.answer}});
    }
    msgs.push_back({{"role", "user"}, {"content", question}});
    HttpRequest r;
    r.url = CompatBase(p) + "/chat/completions";
    r.headers = {{"Content-Type", "application/json"}, {"Authorization", "Bearer " + CompatKey(c, p)}};
    r.body = Body({{"model", p == Provider::Groq ? c.groqModel : c.openaiModel}, {"messages", msgs}});
    return r;
}

HttpRequest ClaudeMessages(const Config& c, const std::string& question, const std::vector<Turn>& history, const std::string& system) {
    json msgs = json::array();
    for (auto& t : history) {
        msgs.push_back({{"role", "user"}, {"content", t.question}});
        msgs.push_back({{"role", "assistant"}, {"content", t.answer}});
    }
    msgs.push_back({{"role", "user"}, {"content", question}});
    HttpRequest r;
    r.url = "https://api.anthropic.com/v1/messages";
    r.headers = {{"Content-Type", "application/json"}, {"x-api-key", c.claudeKey}, {"anthropic-version", "2023-06-01"}};
    r.body = Body({{"model", c.claudeModel}, {"max_tokens", 400}, {"system", system}, {"messages", msgs}});
    return r;
}

std::string ReplyText(Provider p, const HttpResponse& r, std::string& error) {
    if (r.status == 0) {
        error = r.error.empty() ? "no connection" : r.error;
        return {};
    }
    json j = json::parse(r.body.begin(), r.body.end(), nullptr, false);
    if (r.status < 200 || r.status >= 300) {
        std::string msg;
        if (j.is_object() && j.contains("error")) {
            const json& e = j["error"];
            msg = e.is_object() ? e.value("message", e.dump()) : e.dump();
        }
        error = "HTTP " + std::to_string(r.status) + (msg.empty() ? "" : ": " + msg);
        return {};
    }
    if (j.is_discarded()) {
        error = "unreadable reply";
        return {};
    }
    std::string out;
    try {
        if (j.contains("text") && j["text"].is_string()) return j["text"];  // OpenAI transcription
        switch (p) {
            case Provider::Gemini:
                for (auto& part : j.at("candidates").at(0).at("content").at("parts"))
                    if (part.contains("text") && !part.value("thought", false)) out += part["text"].get<std::string>();
                break;
            case Provider::OpenAI:
            case Provider::Groq: out = j.at("choices").at(0).at("message").at("content").get<std::string>(); break;
            case Provider::Claude:
                for (auto& part : j.at("content"))
                    if (part.value("type", "") == "text") out += part.value("text", "");
                break;
        }
    } catch (const std::exception&) {
        error = "the reply has no text";
        return {};
    }
    if (out.empty()) error = "empty reply";
    return out;
}

std::string ForWatch(const std::string& s) {
    std::string t = std::regex_replace(s, std::regex(R"(\*\*|__|`|^#+\s*)", std::regex::multiline), "");
    t = std::regex_replace(t, std::regex(R"(\n{3,})"), "\n\n");
    size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

std::string PickChatModel(const Bytes& reply) {
    json j = json::parse(reply.begin(), reply.end(), nullptr, false);
    if (!j.is_object() || !j.contains("data") || !j["data"].is_array()) return {};
    std::vector<std::string> ids;
    for (auto& m : j["data"])
        if (m.is_object() && m.contains("id") && m["id"].is_string() && m.value("active", true)) ids.push_back(m["id"]);
    auto bad = [](const std::string& id) {
        for (const char* w : {"whisper", "tts", "guard", "embed", "playai", "orpheus", "moderation", "transcribe", "audio",
                              "image", "vision", "dall", "realtime", "search", "compound", "safeguard"})
            if (id.find(w) != std::string::npos) return true;
        return false;
    };
    for (const char* want : {"gpt-oss-120b", "gpt-5", "llama-4-maverick", "70b", "llama-4", "qwen", "gpt-oss", "mini"})
        for (auto& id : ids)
            if (!bad(id) && id.find(want) != std::string::npos) return id;
    for (auto& id : ids)
        if (!bad(id)) return id;
    return {};
}

static Result Answer(const Config& c0, Result res, std::vector<Turn>& history, const Http& http, const std::string& system) {
    Config c = c0;
    HttpResponse r;
    switch (c.answer) {
        case Provider::Gemini: r = http(GeminiRequest(c, nullptr, res.question, history, system, false)); break;
        case Provider::OpenAI: r = http(OpenAIChat(c, res.question, history, system)); break;
        case Provider::Claude: r = http(ClaudeMessages(c, res.question, history, system)); break;
        case Provider::Groq: r = http(OpenAIChat(c, res.question, history, system, Provider::Groq)); break;
    }
    res.answer = ForWatch(ReplyText(c.answer, r, res.error));
    bool compat = c.answer == Provider::Groq || c.answer == Provider::OpenAI;
    if (res.answer.empty() && compat && r.status == 404 && res.error.find("model") != std::string::npos) {
        // the model was retired: ask the provider which ones it has and try again with a fitting one
        HttpRequest q;
        q.get = true;
        q.url = CompatBase(c.answer) + "/models";
        q.headers = {{"Authorization", "Bearer " + CompatKey(c, c.answer)}};
        HttpResponse list = http(q);
        std::string pick = list.status == 200 ? PickChatModel(list.body) : std::string();
        if (!pick.empty()) {
            (c.answer == Provider::Groq ? c.groqModel : c.openaiModel) = pick;
            res.error.clear();
            r = http(OpenAIChat(c, res.question, history, system, c.answer));
            res.answer = ForWatch(ReplyText(c.answer, r, res.error));
            if (!res.answer.empty()) res.newModel = pick;
        }
    }
    if (!res.answer.empty()) {
        history.push_back({res.question, res.answer});
        if (history.size() > 10) history.erase(history.begin());
    }
    return res;
}

Result Assistant::AskText(const Config& c, const std::string& question, std::vector<Turn>& history, const Http& http,
                          const std::string& now) const {
    Result res;
    res.question = question;
    return Answer(c, res, history, http, SystemPrompt(c, now));
}

Result Assistant::Ask(const Config& c, const Bytes& wav, std::vector<Turn>& history, const Http& http, const std::string& now) const {
    Result res;
    std::string system = SystemPrompt(c, now);
    Provider speech = c.speech == Provider::Claude ? Provider::Gemini : c.speech;
    if (speech == Provider::Gemini && c.answer == Provider::Gemini) {  // one call does both
        HttpResponse r = http(GeminiRequest(c, &wav, {}, history, system, false));
        std::string text = ReplyText(Provider::Gemini, r, res.error);
        if (text.empty()) return res;
        json j = json::parse(text, nullptr, false);
        if (j.is_object()) {
            res.question = j.value("question", "");
            res.answer = ForWatch(j.value("answer", ""));
        } else {
            res.answer = ForWatch(text);
        }
        if (res.answer.empty()) res.error = "empty reply";
        else {
            history.push_back({res.question, res.answer});
            if (history.size() > 10) history.erase(history.begin());
        }
        return res;
    }
    std::string context = history.empty() ? std::string() : history.back().question + " " + history.back().answer;
    HttpResponse r = speech == Provider::Gemini ? http(GeminiRequest(c, &wav, {}, {}, system, true))
                                                : http(OpenAITranscription(c, wav, speech, context));
    res.question = ForWatch(ReplyText(speech, r, res.error));
    if (res.question.empty()) {
        if (res.error.empty() || res.error == "empty reply") res.error = "nothing was heard";
        return res;
    }
    return Answer(c, res, history, http, system);
}

std::string Assistant::Transcribe(const Config& c, const Bytes& wav, const Http& http, std::string& error,
                                  const std::string& prompt, const std::string& filename) const {
    Provider speech = c.speech == Provider::Claude ? Provider::Gemini : c.speech;
    HttpResponse r = speech == Provider::Gemini ? http(GeminiRequest(c, &wav, {}, {}, SystemPrompt(c, ""), true))
                                                : http(OpenAITranscription(c, wav, speech, prompt, filename));
    return ForWatch(ReplyText(speech, r, error));
}

bool LiveTranscription(const Config& c) {
    return c.speech == Provider::Groq || c.speech == Provider::OpenAI;
}

}  // namespace ll::assistant
