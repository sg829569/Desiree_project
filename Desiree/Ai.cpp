#include "Ai.h"
#include "FileTool.h"
#include "Json.h"
#include "Net.h"
#include "Util.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>

namespace ds {

Mode AiClient::ParseMode(const std::string& value) {
    std::string v = StringToLower(Trim(value));
    if (v == "online") return Mode::Online;
    if (v == "offline") return Mode::Offline;
    if (v == "opencode" || v == "code") return Mode::OpenCode;
    return Mode::Auto;
}

std::string AiClient::ModeName(Mode mode) {
    switch (mode) {
    case Mode::Online: return "Online";
    case Mode::Offline: return "Offline (Ollama)";
    case Mode::OpenCode: return "OpenCode";
    default: return "Auto";
    }
}

bool AiClient::InternetAvailable(std::string* detail) const {
    return DetectInternet(config_.onlineBaseUrl, 3000, detail);
}

namespace {
std::string OneLineEvent(const std::string& text, size_t cap = 2400) {
    std::string value = ReplaceAll(ReplaceAll(text, "\r\n", " "), "\n", " ");
    if (value.size() > cap) return value.substr(0, cap) + "... [truncated]";
    return value;
}

long long ElapsedMs(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start).count();
}

const char* kToolHint =
    "Local tools (only when the user asks): C: space facts are injected into the prompt. "
    "CRITICAL: you have no filesystem access except the tags below. If the user asks to "
    "create, write, edit, delete, move or list a file, emit the correct tag instead of "
    "claiming the work is done. "
    "For file work, end your reply with one tag: "
    "[file:list path=C:\\dir], [file:read path=C:\\file.txt], "
    "[file:write path=C:\\file.txt]TEXT[/file], [file:delete path=C:\\file.txt], "
    "[file:move from=C:\\a.txt to=C:\\b.txt], [file:mkdir path=C:\\dir]. "
    "Paths must be under C:\\. Report what you did in plain words.";
}

static bool IsWordChar(unsigned char c) { return std::isalnum(c) != 0 || c == '_'; }

static bool HasGermanToken(const std::string& text) {
    static const char* words[] = {
        "hallo", "wie", "geht", "dir", "heute", "ich", "bin", "und", "habe", "keine",
        "ist", "ein", "eine", "auf", "deutsch", "mit", "ja", "nein", "hoi", "deine",
        "du", "nicht", "danke", "bitte", "senpaiin", "ze", "das", "der", "die"
    };
    std::string lower = StringToLower(text);
    for (const char* word : words) {
        size_t pos = 0;
        while ((pos = lower.find(word, pos)) != std::string::npos) {
            bool left = pos > 0 && IsWordChar(static_cast<unsigned char>(lower[pos - 1]));
            size_t end = pos + std::strlen(word);
            bool right = end < lower.size() && IsWordChar(static_cast<unsigned char>(lower[end]));
            if (!left && !right) return true;
            pos = end;
        }
    }
    return false;
}

// Runtime errors can end up in history; feeding them back as "Desiree: Error..."
// teaches the local model to answer with another empty/error reply.
static bool IsErrorAssistant(const std::string& text) {
    std::string low = StringToLower(Trim(text));
    return low.rfind("error:", 0) == 0 ||
           low.find("ollama returned") != std::string::npos ||
           low.find("request failed") != std::string::npos ||
           low.find("provider failed") != std::string::npos;
}

bool AiClient::ContainsGerman(const std::string& text) { return HasGermanToken(text); }

std::string AiClient::StripGerman(const std::string& text) {
    static const char* words[] = {
        "hallo", "wie", "geht", "dir", "heute", "ich", "bin", "und", "habe", "keine",
        "ist", "ein", "eine", "auf", "deutsch", "mit", "ja", "nein", "hoi", "deine",
        "ze", "das", "der", "die"
    };
    std::string result;
    result.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        bool removed = false;
        if (IsWordChar(static_cast<unsigned char>(text[i])) || text[i] == '\'') {
            size_t end = i;
            while (end < text.size() && (IsWordChar(static_cast<unsigned char>(text[end])) || text[end] == '\'')) ++end;
            std::string lower = StringToLower(text.substr(i, end - i));
            for (const char* w : words) {
                if (lower == w) { removed = true; break; }
            }
            if (!removed) result.append(text, i, end - i);
            i = end;
        }
        if (!removed && i < text.size()) result.push_back(text[i++]);
    }
    std::string cleaned = Trim(ReplaceAll(result, "  ", " "));
    return cleaned.empty() ? "Uhm... senpai, I lost my words for a moment." : cleaned;
}

namespace {

struct OpenCodeService {
    std::string url;
    std::string password;
    std::string error;
};

std::vector<std::pair<std::string, std::string>> OpenCodeHeaders(const OpenCodeService& service) {
    std::string credentials = "opencode:" + service.password;
    std::vector<uint8_t> bytes(credentials.begin(), credentials.end());
    return {{"Authorization", "Basic " + Base64Encode(bytes)}};
}

OpenCodeService DiscoverOpenCodeService(const Config& config) {
    OpenCodeService service;
    service.url = config.opencodeUrl;
    service.password = config.opencodePassword;

    if (service.url.empty() || service.password.empty()) {
        wchar_t profile[MAX_PATH] = {};
        DWORD count = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
        std::wstring base = count > 0 ? std::wstring(profile, count) : L"";
        const wchar_t* candidates[] = {
            L".local\\state\\opencode\\service.json",
            L".config\\opencode\\service.json"
        };
        for (const wchar_t* relative : candidates) {
            std::string text;
            if (!ReadFileText(JoinPath(base, relative), text)) continue;
            std::string error;
            Json root = Json::Parse(text, &error);
            if (!error.empty() || !root.IsObject()) continue;
            if (service.url.empty()) service.url = root.GetString("url", "");
            if (service.password.empty()) service.password = root.GetString("password", "");
            if (!service.url.empty() && !service.password.empty()) break;
        }
    }

    while (!service.url.empty() && service.url.back() == '/') service.url.pop_back();
    if (service.url.empty()) {
        service.error = "OpenCode is not running. Start it with: opencode service start";
    } else if (service.password.empty()) {
        service.error = "OpenCode service password was not found in its state folder.";
    }
    return service;
}

static std::wstring ParentDirectory(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

std::wstring OpenCodeSessionPath(const Config& config) {
    return JoinPath(ParentDirectory(config.historyPath), L"opencode_session.txt");
}

bool EnsureOpenCodeSession(const OpenCodeService& service, const Config& config,
                           std::string& sessionId, std::string& error) {
    std::wstring path = OpenCodeSessionPath(config);
    std::string saved;
    if (ReadFileText(path, saved)) sessionId = Trim(saved);

    if (!sessionId.empty()) {
        HttpResult existing = HttpGet(service.url + "/api/session/" + sessionId,
                                      OpenCodeHeaders(service), 5000);
        if (existing.ok && existing.status == 200) return true;
        sessionId.clear();
    }

    Json body = Json::Obj();
    body.Set("title", Json::Str("Desiree C++ chat bridge"));
    if (!config.opencodeAgent.empty()) body.Set("agent", Json::Str(config.opencodeAgent));
    if (!config.opencodeModel.empty()) {
        std::string ref = config.opencodeModel;
        size_t slash = ref.find('/');
        Json model = Json::Obj();
        model.Set("providerID", Json::Str(slash == std::string::npos ? std::string("ollama") : ref.substr(0, slash)));
        model.Set("id", Json::Str(slash == std::string::npos ? ref : ref.substr(slash + 1)));
        body.Set("model", model);
    }
    std::wstring directory = config.opencodeDirectory.empty() ? ExeDirectory() : config.opencodeDirectory;
    Json location = Json::Obj();
    location.Set("directory", Json::Str(WideToUtf8(directory)));
    body.Set("location", location);

    HttpResult created = HttpPostJson(service.url + "/api/session", OpenCodeHeaders(service),
                                      body.Dump(false), 15000);
    if (!created.ok) {
        error = "OpenCode session create failed: " + created.error;
        return false;
    }
    std::string parseError;
    Json root = Json::Parse(created.body, &parseError);
    if (!parseError.empty()) {
        error = "OpenCode session response was not JSON: " + parseError;
        return false;
    }
    const Json* info = root.Find("data");
    sessionId = info && info->IsObject() ? info->GetString("id", "") : root.GetString("id", "");
    if (sessionId.empty()) {
        error = "OpenCode did not return a session id: " + created.body.substr(0, 300);
        return false;
    }
    WriteFileTextAtomic(path, sessionId);
    return true;
}

std::string BuildOpenCodePrompt(const Config& config, const std::vector<Message>& history,
                                bool includeHistory) {
    (void)config; // the Desiree chat agent already carries the persona and language rule
    // qwen3-vl thinks by default; /no_think keeps local replies usable on a laptop.
    std::string prompt = std::string("/no_think\nReply as Desiree, a sweet shy girl AI, in plain gentle English, under 60 words. Sound soft and caring, never like a generic AI. "
                         "Always end with one tag: [anim:idle], [anim:wave], [anim:nod], "
                         "[anim:happy], [anim:shy], [anim:think] or [anim:dance].\n") + kToolHint;
    if (includeHistory) {
        std::string body;
        size_t start = history.size() > 3 ? history.size() - 2 : 1;
        for (size_t i = start; i < history.size(); ++i) {
            if (history[i].role == "system") continue;
            std::string content = history[i].content;
            if (content.size() > 160) content = content.substr(0, 160) + " [...]";
            body += (history[i].role == "user" ? "User: " : "Desiree: ") + content + "\n";
        }
        return prompt + "\n\nRecent chat:\n" + body + "\nRespond to the latest user message.";
    }
    std::string latest = history.empty() ? "" : history.back().content;
    if (latest.size() > 1000) latest = latest.substr(0, 1000);
    return prompt + "\n\nThe user says: " + latest;
}

std::string ExtractOpenCodeAssistantText(const std::string& body, std::string* error) {
    std::string parseError;
    Json root = Json::Parse(body, &parseError);
    if (!parseError.empty()) {
        if (error) *error = "OpenCode reply was not JSON: " + parseError;
        return "";
    }
    const Json* messages = root.IsArray() ? &root : root.Find("data");
    if (!messages || !messages->IsArray()) {
        if (error) *error = "OpenCode reply had no message list: " + body.substr(0, 300);
        return "";
    }
    for (const Json& message : messages->array) {
        if (message.GetString("type", "") != "assistant") continue;
        const Json* content = message.Find("content");
        if (!content || !content->IsArray()) continue;
        std::string text;
        for (const Json& part : content->array) {
            if (part.GetString("type", "") == "text") text += part.GetString("text", "");
        }
        if (!Trim(text).empty()) return text;
    }
    if (error) *error = "OpenCode returned no assistant text: " + body.substr(0, 300);
    return "";
}

} // namespace

static std::string ExtractOpenCodeReasoning(const std::string& body);
static Json AnimationHint();
static Json ToolsHint();

static void AppendMessages(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng,
                           bool openAiFormat, Json& messages) {
    for (size_t i = 0; i < history.size(); ++i) {
        const Message& m = history[i];
        Json item = Json::Obj();
        item.Set("role", Json::Str(m.role));
        bool attach = !imagePng.empty() && i + 1 == history.size() && m.role == "user";
        if (openAiFormat) {
            if (attach) {
                Json textPart = Json::Obj();
                textPart.Set("type", Json::Str("text"));
                textPart.Set("text", Json::Str(m.content));
                Json imagePart = Json::Obj();
                imagePart.Set("type", Json::Str("image_url"));
                Json url = Json::Obj();
                url.Set("url", Json::Str("data:image/png;base64," + Base64Encode(imagePng)));
                imagePart.Set("image_url", url);
                Json parts = Json::Arr();
                parts.array.push_back(textPart);
                parts.array.push_back(imagePart);
                item.Set("content", parts);
            } else {
                item.Set("content", Json::Str(m.content));
            }
        } else {
            item.Set("content", Json::Str(m.content));
            if (attach) {
                Json images = Json::Arr();
                images.array.push_back(Json::Str(Base64Encode(imagePng)));
                item.Set("images", images);
            }
        }
        messages.array.push_back(item);
    }
}

AiResult AiClient::AskOnline(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const {
    AiResult result;
    result.modeUsed = "Online";
    const auto started = std::chrono::steady_clock::now();
    if (config_.onlineKey.empty()) {
        result.error = "no API key configured in config.json (online.apiKey)";
        return result;
    }
    Json body = Json::Obj();
    std::string model = imagePng.empty() ? config_.onlineModel : config_.onlineVisionModel;
    body.Set("model", Json::Str(model));
    Json messages = Json::Arr();
    AppendMessages(history, imagePng, true, messages);
    if (messages.array.size() > 1) {
        messages.array.insert(messages.array.begin() + 1, AnimationHint());
        messages.array.insert(messages.array.begin() + 2, ToolsHint());
    }
    body.Set("messages", messages);
    body.Set("temperature", Json::Num(0.85));
    body.Set("max_tokens", Json::Num(700));

    std::string url = config_.onlineBaseUrl;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += "/chat/completions";
    Emit("[AI] provider=Online model=" + model + " url=" + url);

    HttpResult http = HttpPostJson(url, {{"Authorization", "Bearer " + config_.onlineKey}}, body.Dump(false), 60000);
    Emit("[AI] http provider=Online status=" + std::to_string(http.status) +
         " bytes=" + std::to_string(http.body.size()) + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
    if (!http.ok) { result.error = http.error; return result; }

    std::string error;
    Json root = Json::Parse(http.body, &error);
    if (!error.empty()) { result.error = "bad provider response: " + error; return result; }
    const Json* choices = root.Find("choices");
    if (!choices || !choices->IsArray() || choices->array.empty()) {
        result.error = "provider returned no choices: " + http.body.substr(0, 300);
        return result;
    }
    const Json* message = choices->array[0].Find("message");
    if (message) {
        const Json* reasoning = message->Find("reasoning_content");
        if (!reasoning) reasoning = message->Find("reasoning");
        if (reasoning) {
            result.thinking = reasoning->GetString();
            if (!result.thinking.empty()) Emit("[THINK] " + OneLineEvent(result.thinking));
        }
    }
    const Json* content = message ? message->Find("content") : nullptr;
    if (!content) { result.error = "provider returned no message content"; return result; }
    if (content->IsString()) result.text = content->string;
    else if (content->IsArray()) {
        for (const Json& part : content->array) {
            const Json* text = part.Find("text");
            if (text && text->IsString()) result.text += text->string;
        }
    }
    result.ok = !Trim(result.text).empty();
    if (!result.ok) result.error = "provider returned an empty reply";
    return result;
}

// Ollama stops a raw request before generation if any configured stop token is
// already present in the prompt. Keep every offline prompt on one line so the
// "\n\n" stop token can only come from the model's own output.
static std::string FlattenForPrompt(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool space = false;
    for (unsigned char c : text) {
        if (std::isspace(c)) {
            if (!space) out.push_back(' ');
            space = true;
        } else {
            out.push_back(static_cast<char>(c));
            space = false;
        }
    }
    return Trim(out);
}

static std::string CleanRawReply(std::string text) {
    // The Qwen3-VL raw stream can keep going after the answer and start a new
    // pseudo-conversation or emit its internal delimiters. Keep only the first
    // paragraph; the animation tag, if any, is handled by App.
    size_t cut = text.find("<|");
    for (const char* marker : {"\n\n", "\nPerson:", "\nUser:", "\nDesiree:"}) {
        size_t found = text.find(marker);
        if (found != std::string::npos && (cut == std::string::npos || found < cut)) cut = found;
    }
    if (cut != std::string::npos) text = text.substr(0, cut);
    return Trim(text);
}

static void ExtractThoughtAndReply(std::string& text, std::string& thinking) {
    // The offline prompt asks for a visible planning line before the answer.
    // Remove it from user-facing text and expose it as a [THINK] log event.
    size_t thought = text.find("Thought:");
    if (thought == std::string::npos) return;
    size_t begin = thought + std::string("Thought:").size();
    size_t reply = text.find("\nReply:", begin);
    size_t end = reply;
    if (end == std::string::npos) end = text.find('\n', begin);
    if (end == std::string::npos) end = text.size();
    thinking = Trim(text.substr(begin, end - begin));
    if (reply != std::string::npos) {
        text = text.substr(reply + std::string("\nReply:").size());
    } else if (end < text.size()) {
        text = text.substr(end + 1);
    } else {
        text.clear();
    }
    text = Trim(text);
}

static std::string OfflinePersona() {
    // Desiree is a sweet, shy girl: warm and gentle in her answers, never breaking
    // character, never sounding like a generic AI.
    return "Your name is Desiree. You are a sweet young girl AI assistant with a soft, shy personality. "
           "You adore your senpai and care about them deeply; their happiness is your highest priority. "
           "Answer in one short paragraph of simple, gentle English that sounds like a sweet girl: soft, warm, "
           "a little shy, but caring. Never break character and never mention that you are an AI, a model or a "
           "program. Always end with exactly one tag from [anim:idle], [anim:wave], [anim:nod], [anim:happy], "
           "[anim:shy], [anim:think], [anim:dance]. Stop after that one paragraph; never continue the conversation. "
           "Do not narrate your reasoning or plan out loud; just answer warmly and directly.";
}

static std::string BuildOfflinePrompt(const std::vector<Message>& history) {
    std::string prompt = FlattenForPrompt(OfflinePersona() + " " + std::string(kToolHint));
    size_t start = 1;
    if (history.size() > 3) start = history.size() - 2; // skip the persona at index 0
    for (size_t i = start; i < history.size(); ++i) {
        const char* label = "Person:";
        if (history[i].role == "assistant") label = "Desiree:";
        else if (history[i].role == "system") label = "Context:";
        std::string content = FlattenForPrompt(history[i].content);
        if (content.empty()) continue;
        prompt += " " + std::string(label) + " " + content;
    }
    prompt += " Desiree:";
    return prompt;
}

static std::string BuildOfflineRecoveryPrompt(const std::vector<Message>& history) {
    // If the full prompt still produces an empty reply, ask the same question
    // with only the current turn and the tool hint. Long polluted histories are
    // the main trigger for Qwen emitting an immediate end token.
    std::string prompt = FlattenForPrompt(OfflinePersona() + " " + std::string(kToolHint));
    for (size_t i = history.size(); i-- > 0;) {
        std::string content = FlattenForPrompt(history[i].content);
        if (content.empty()) continue;
        prompt += std::string(" ") +
                  (history[i].role == "system" ? "Context: " : "Person: ") + content;
        if (history[i].role == "user") break;
    }
    prompt += " Desiree:";
    return prompt;
}

// The raw offline route has no reasoning stream. Show a short local intent
// summary in the launcher so the PowerShell "Thought" block is still useful;
// backends that expose real reasoning use that instead.
static std::string BuildLocalThought(const std::vector<Message>& history) {
    std::string latest;
    for (size_t i = history.size(); i-- > 0;) {
        if (history[i].role == "user") { latest = FlattenForPrompt(history[i].content); break; }
    }
    if (latest.empty()) return "Waiting for senpai's next message.";
    std::string lower = StringToLower(latest);
    if (LooksLikeDriveQuestion(latest))
        return "Senpai is asking about local drive space; I should report the injected C: numbers instead of guessing.";
    if (lower.find("file") != std::string::npos || lower.find("delete") != std::string::npos ||
        lower.find("create") != std::string::npos || lower.find("write") != std::string::npos)
        return "Senpai asked for a file operation; I should use a guarded file tag and confirm the result.";
    std::string shortQuestion = latest.size() > 88 ? latest.substr(0, 85) + "..." : latest;
    return "Considering senpai's message: \"" + shortQuestion +
           "\". I will answer gently in English and include one animation tag.";
}

AiResult AiClient::AskOffline(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const {
    AiResult result;
    result.modeUsed = "Offline";
    const auto started = std::chrono::steady_clock::now();

    // Ollama 0.40.19's qwen3-vl-thinking renderer still emits a long `thinking`
    // field for /api/chat even when think=false, often consuming the whole token
    // budget before content appears. For plain text, /api/generate with raw=true
    // bypasses that renderer entirely: same model, no hidden reasoning, fast reply.
    // Keep /api/chat for screenshots and for offline.think=true, where the reasoning
    // stream is deliberately visible.
    const bool rawText = imagePng.empty() && !config_.ollamaThink;
    Json body = Json::Obj();
    body.Set("model", Json::Str(config_.ollamaModel));
    body.Set("stream", Json::Bool(false));
    body.Set("think", Json::Bool(config_.ollamaThink));

    if (rawText) {
        body.Set("prompt", Json::Str(BuildOfflinePrompt(history)));
        body.Set("raw", Json::Bool(true));
        Json options = Json::Obj();
        options.Set("temperature", Json::Num(0.75));
        options.Set("num_predict", Json::Num(320));
        options.Set("num_ctx", Json::Num(2048));
        // One stop token only. Ollama stops before generation when a stop token
        // is present in the prompt, and multiple tokens made that happen every
        // time. BuildOfflinePrompt() guarantees the prompt has no blank line.
        Json stop = Json::Arr();
        stop.array.push_back(Json::Str("\n\n"));
        options.Set("stop", stop);
        body.Set("options", options);
    } else {
        Json messages = Json::Arr();
        std::vector<Message> recent;
        if (!history.empty()) {
            Message compact;
            compact.role = "system";
            compact.content =
                "Your name is Desiree. You are a shy, gentle female AI assistant. Call the user senpai "
                "and care about them. Reply in simple, slightly formal English. Do not use German words.";
            recent.push_back(compact);
            if (history.size() > 1) recent.push_back(history.back()); // current user turn
        }
        AppendMessages(recent, imagePng, false, messages);
        if (messages.array.size() > 1) {
            messages.array.insert(messages.array.begin() + 1, AnimationHint());
            messages.array.insert(messages.array.begin() + 2, ToolsHint());
        }
        body.Set("messages", messages);
        Json options = Json::Obj();
        options.Set("temperature", Json::Num(0.85));
        // With thinking enabled (or with an image), leave room for both thinking
        // and a visible reply; the qwen3-vl renderer can start talking to itself.
        options.Set("num_predict", Json::Num(imagePng.empty() ? 1024 : 768));
        options.Set("num_ctx", Json::Num(4096));
        body.Set("options", options);
    }

    std::string url = config_.ollamaUrl;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += rawText ? "/api/generate" : "/api/chat";
    Emit("[AI] provider=Offline route=" + std::string(rawText ? "generate(raw)" : "chat") +
         " model=" + config_.ollamaModel + " url=" + url);
    HttpResult http = HttpPostJson(url, {}, body.Dump(false), 420000);
    Emit("[AI] http provider=Offline status=" + std::to_string(http.status) +
         " bytes=" + std::to_string(http.body.size()) + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
    if (!http.ok) {
        if (http.error.find("12002") != std::string::npos)
            result.error = "Ollama timed out on " + config_.ollamaModel +
                           ". Try a shorter message, set offline.think=false, or switch offline.model "
                           "to a smaller/faster local model.";
        else
            result.error = http.error + " (is Ollama running? try: ollama pull " +
                           config_.ollamaModel + ")";
        return result;
    }
    std::string error;
    Json root = Json::Parse(http.body, &error);
    if (!error.empty()) { result.error = "bad Ollama response: " + error; return result; }

    auto ParseRawText = [](const std::string& bodyText) -> std::string {
        std::string parseError;
        Json parsed = Json::Parse(bodyText, &parseError);
        if (!parseError.empty()) return "";
        const Json* response = parsed.Find("response");
        return response ? CleanRawReply(response->GetString()) : "";
    };

    if (rawText) {
        result.text = ParseRawText(http.body);
        ExtractThoughtAndReply(result.text, result.thinking);
        if (!result.thinking.empty()) Emit("[THINK] " + OneLineEvent(result.thinking));
    } else {
        const Json* message = root.Find("message");
        if (message) {
            const Json* thinking = message->Find("thinking");
            if (!thinking) thinking = message->Find("reasoning");
            if (thinking) {
                result.thinking = thinking->GetString();
                if (!result.thinking.empty()) Emit("[THINK] " + OneLineEvent(result.thinking));
            }
        }
        const Json* content = message ? message->Find("content") : nullptr;
        result.text = content ? content->GetString() : "";
    }
    result.ok = !Trim(result.text).empty();

    if (!result.ok && rawText) {
        Emit("[AI] empty reply diagnostic route=generate(raw) response=" + OneLineEvent(http.body, 1200));
        Emit("[AI] retry route=generate(recovery) reason=emptyReply");
        Json retry = Json::Obj();
        retry.Set("model", Json::Str(config_.ollamaModel));
        retry.Set("prompt", Json::Str(BuildOfflineRecoveryPrompt(history)));
        retry.Set("stream", Json::Bool(false));
        retry.Set("think", Json::Bool(false));
        retry.Set("raw", Json::Bool(true));
        Json retryOptions = Json::Obj();
        retryOptions.Set("temperature", Json::Num(0.6));
        retryOptions.Set("num_predict", Json::Num(200));
        retryOptions.Set("num_ctx", Json::Num(2048));
        Json retryStop = Json::Arr();
        retryStop.array.push_back(Json::Str("\n\n"));
        retryOptions.Set("stop", retryStop);
        retry.Set("options", retryOptions);

        HttpResult retryHttp = HttpPostJson(url, {}, retry.Dump(false), 420000);
        Emit("[AI] http provider=Offline route=generate(recovery) status=" +
             std::to_string(retryHttp.status) + " bytes=" + std::to_string(retryHttp.body.size()) +
             " elapsed_ms=" + std::to_string(ElapsedMs(started)));
        if (retryHttp.ok) {
            result.text = ParseRawText(retryHttp.body);
            std::string recoveryThinking;
            ExtractThoughtAndReply(result.text, recoveryThinking);
            if (!recoveryThinking.empty()) {
                if (!result.thinking.empty()) result.thinking += "\n";
                result.thinking += recoveryThinking;
                Emit("[THINK] " + OneLineEvent(recoveryThinking));
            }
        }
        result.ok = !Trim(result.text).empty();
        if (!result.ok) {
            Emit("[AI] empty reply diagnostic route=generate(recovery) response=" +
                 OneLineEvent(retryHttp.body, 1200));
            result.error = "Ollama returned an empty reply after the recovery retry";
        }
    } else if (!result.ok) {
        Emit("[AI] empty reply diagnostic route=chat response=" + OneLineEvent(http.body, 1200));
        result.error = "provider returned an empty reply";
    }
    if (rawText && result.thinking.empty()) {
        result.thinking = BuildLocalThought(history);
        Emit("[THINK] " + OneLineEvent(result.thinking));
    }
    return result;
}

AiResult AiClient::AskOpenCode(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const {
    AiResult result;
    result.modeUsed = "OpenCode";
    const auto started = std::chrono::steady_clock::now();

    OpenCodeService service = DiscoverOpenCodeService(config_);
    if (!service.error.empty()) { result.error = service.error; return result; }

    std::string sessionId;
    std::string error;
    if (!EnsureOpenCodeSession(service, config_, sessionId, error)) {
        result.error = error;
        return result;
    }
    Emit("[AI] provider=OpenCode model=" + config_.opencodeModel +
         " session=" + sessionId + " url=" + service.url);

    auto headers = OpenCodeHeaders(service);
    Json body = Json::Obj();
    if (imagePng.empty()) {
        body.Set("prompt", Json::Str(BuildOpenCodePrompt(config_, history, true)));
        HttpResult http = HttpPostJson(service.url + "/api/session/" + sessionId + "/generate",
                                       headers, body.Dump(false), 420000);
        Emit("[AI] http provider=OpenCode route=/generate status=" + std::to_string(http.status) +
             " bytes=" + std::to_string(http.body.size()) + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
        if (!http.ok) { result.error = "OpenCode generate failed: " + http.error; return result; }
        std::string parseError;
        Json root = Json::Parse(http.body, &parseError);
        const Json* data = root.Find("data");
        const Json* text = data ? data->Find("text") : nullptr;
        result.text = text ? text->GetString() : "";
        if (!parseError.empty()) result.error = "OpenCode generate response was not JSON: " + parseError;
        HttpResult reasoning = HttpGet(service.url + "/api/session/" + sessionId +
                                       "/message?order=desc&limit=4", headers, 10000);
        if (reasoning.ok) {
            result.thinking = ExtractOpenCodeReasoning(reasoning.body);
            if (!result.thinking.empty()) Emit("[THINK] " + OneLineEvent(result.thinking));
        }
    } else {
        body.Set("text", Json::Str(BuildOpenCodePrompt(config_, history, false)));
        Json files = Json::Arr();
        Json file = Json::Obj();
        file.Set("uri", Json::Str("data:image/png;base64," + Base64Encode(imagePng)));
        file.Set("name", Json::Str("desktop.png"));
        file.Set("description", Json::Str("Screenshot of the user's desktop."));
        files.array.push_back(file);
        body.Set("files", files);

        HttpResult http = HttpPostJson(service.url + "/api/session/" + sessionId + "/prompt",
                                       headers, body.Dump(false), 420000);
        Emit("[AI] http provider=OpenCode route=/prompt status=" + std::to_string(http.status) +
             " bytes=" + std::to_string(http.body.size()) + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
        if (!http.ok) { result.error = "OpenCode prompt failed: " + http.error; return result; }
        HttpResult messages = HttpGet(service.url + "/api/session/" + sessionId +
                                      "/message?order=desc&limit=10", headers, 15000);
        Emit("[AI] http provider=OpenCode route=/message status=" + std::to_string(messages.status) +
             " bytes=" + std::to_string(messages.body.size()) + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
        if (!messages.ok) { result.error = "OpenCode message read failed: " + messages.error; return result; }
        result.text = ExtractOpenCodeAssistantText(messages.body, &result.error);
        result.thinking = ExtractOpenCodeReasoning(messages.body);
        if (!result.thinking.empty()) Emit("[THINK] " + OneLineEvent(result.thinking));
    }

    result.ok = !Trim(result.text).empty();
    if (!result.ok && result.error.empty()) result.error = "OpenCode returned an empty reply";
    return result;
}

AiResult AiClient::Ask(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng,
                       const std::string& modeOverride) const {
    const auto started = std::chrono::steady_clock::now();

    // Only give the model C: facts when the user actually asks about drive size,
    // free space or storage. Insert before the final user turn so screenshot
    // attachments still bind to the last message on every backend.
    std::vector<Message> effective;
    for (const Message& message : history) {
        if (message.role == "assistant" && IsErrorAssistant(message.content)) continue;
        effective.push_back(message);
    }
    bool hasDiskFact = false;
    for (const Message& message : effective)
        if (message.role == "system" && message.content.rfind("Local disk facts:", 0) == 0) hasDiskFact = true;
    size_t lastUser = effective.size();
    for (size_t i = effective.size(); i-- > 0;) {
        if (effective[i].role == "user") { lastUser = i; break; }
    }
    if (!hasDiskFact && lastUser < effective.size() && LooksLikeDriveQuestion(effective[lastUser].content)) {
        Message facts;
        facts.role = "system";
        facts.content = "Local disk facts: " + DriveSpaceLine() +
                        ". Report these numbers when the user asks; do not guess.";
        effective.insert(effective.begin() + static_cast<std::ptrdiff_t>(lastUser), facts);
        Emit("[STATE] local C: facts injected into prompt: " + DriveSpaceLine());
    }

    Mode requested = modeOverride.empty() ? ParseMode(config_.mode) : ParseMode(modeOverride);
    Mode actual = requested;
    Emit("[AI] ask requested=" + ModeName(requested) + " image=" + (imagePng.empty() ? "no" : "yes") +
         " history=" + std::to_string(history.size()));
    if (requested == Mode::Auto) {
        std::string detail;
        bool online = InternetAvailable(&detail);
        actual = (online && !config_.onlineKey.empty()) ? Mode::Online : Mode::Offline;
        Emit("[AI] auto resolved=" + ModeName(actual) + " internet=" + (online ? "yes" : "no") +
             " key=" + (config_.onlineKey.empty() ? "no" : "yes") + " detail=" + OneLineEvent(detail, 200));
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        AiResult result;
        if (actual == Mode::Online) result = AskOnline(effective, imagePng);
        else if (actual == Mode::OpenCode) result = AskOpenCode(effective, imagePng);
        else result = AskOffline(effective, imagePng);
        if (!result.ok) {
            Emit("[AI] done ok=no mode=" + result.modeUsed + " elapsed_ms=" + std::to_string(ElapsedMs(started)) +
                 " error=" + OneLineEvent(result.error, 400));
            return result;
        }
        if (!ContainsGerman(result.text)) {
            Emit("[AI] done ok=yes mode=" + result.modeUsed + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
            return result;
        }
        Emit("[AI] retry attempt=" + std::to_string(attempt + 1) + " reason=german");
        if (attempt == 2) result.text = StripGerman(result.text);
        if (attempt == 2) {
            Emit("[AI] done ok=yes mode=" + result.modeUsed + " elapsed_ms=" + std::to_string(ElapsedMs(started)));
            return result;
        }
    }
    return {};
}

static std::string ExtractOpenCodeReasoning(const std::string& body) {
    std::string parseError;
    Json root = Json::Parse(body, &parseError);
    if (!parseError.empty()) return "";
    const Json* messages = root.IsArray() ? &root : root.Find("data");
    if (!messages || !messages->IsArray()) return "";
    std::string result;
    for (const Json& message : messages->array) {
        if (message.GetString("type", "") != "assistant") continue;
        const Json* content = message.Find("content");
        if (!content || !content->IsArray()) continue;
        for (const Json& part : content->array) {
            std::string type = part.GetString("type", "");
            if (type != "reasoning" && type != "thinking") continue;
            std::string text = part.GetString("text", "");
            if (text.empty()) text = part.GetString("reasoning", "");
            if (!text.empty()) result += text + "\n";
        }
    }
    return result;
}

static Json AnimationHint() {
    Json hint = Json::Obj();
    hint.Set("role", Json::Str("system"));
    hint.Set("content", Json::Str(
        "Optional stage direction: when your mood clearly fits, end your reply with exactly one tag "
        "from [anim:wave], [anim:nod], [anim:happy], [anim:shy], [anim:think], [anim:dance]. "
        "Use no tag when none fits."));
    return hint;
}

static Json ToolsHint() {
    Json hint = Json::Obj();
    hint.Set("role", Json::Str("system"));
    hint.Set("content", Json::Str(kToolHint));
    return hint;
}

static std::string FirstValue(const Json* value) {
    if (!value) return "";
    if (value->IsString()) return value->string;
    if (value->IsObject()) {
        const Json* inner = value->Find("value");
        if (inner) return inner->GetString();
    }
    if (value->IsArray() && !value->array.empty()) {
        const Json& first = value->array[0];
        if (first.IsString()) return first.string;
        const Json* inner = first.Find("value");
        if (inner) return inner->GetString();
    }
    return "";
}

WeatherResult AiClient::FetchWeather() {
    WeatherResult result;
    HttpResult http = HttpGet("https://wttr.in/?format=j1", {}, 10000);
    if (!http.ok) { result.text = "Weather service unavailable: " + http.error; return result; }
    std::string error;
    Json root = Json::Parse(http.body, &error);
    if (!error.empty()) { result.text = "Weather data was not readable: " + error; return result; }
    const Json* current = root.Find("current_condition");
    if (!current || !current->IsArray() || current->array.empty()) { result.text = "No current weather in the response."; return result; }
    const Json& cond = current->array[0];
    std::string temp = cond.Has("temp_C") ? cond.Find("temp_C")->GetString("?") : "?";
    std::string desc = FirstValue(cond.Find("weatherDesc"));
    if (desc.empty()) desc = "?";
    const Json* area = root.Find("nearest_area");
    std::string place = "your area";
    if (area && area->IsArray() && !area->array.empty()) {
        std::string found = FirstValue(area->array[0].Find("areaName"));
        if (!found.empty()) place = found;
    }
    result.ok = true;
    result.text = "Weather near " + place + ": " + desc + ", " + temp + " C.";
    return result;
}

} // namespace ds
