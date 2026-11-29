#include "Config.h"
#include "Json.h"

namespace ds {

static const char* kDefaultPersona =
    "Your name is Desiree. You are a sweet young girl AI assistant with a soft, shy personality. "
    "You adore your senpai and care about them deeply; their happiness is your highest priority. "
    "Answer in one short paragraph of simple, gentle English that sounds like a sweet girl: soft, warm, "
    "a little shy, but caring. Never break character and never mention that you are an AI, a model or a "
    "program. Always end with exactly one tag from [anim:idle], [anim:wave], [anim:nod], [anim:happy], "
    "[anim:shy], [anim:think], [anim:dance]. Stop after that one paragraph; never continue the conversation.";

Config Config::Load(const std::wstring& directory) {
    Config cfg;
    cfg.persona = kDefaultPersona;
    cfg.historyPath = JoinPath(JoinPath(directory, L"data"), L"history.json");
    std::wstring path = JoinPath(directory, L"config.json");
    std::string text;
    if (ReadFileText(path, text)) {
        std::string error;
        Json root = Json::Parse(text, &error);
        if (error.empty() && root.IsObject()) {
            cfg.persona = root.Has("persona") ? root.Find("persona")->GetString(cfg.persona) : cfg.persona;

            const Json* tts = root.Find("tts");
            if (tts && tts->IsObject()) {
                cfg.ttsEnabled = tts->Has("enabled") ? tts->Find("enabled")->GetBool(cfg.ttsEnabled) : cfg.ttsEnabled;
                cfg.ttsVoiceContains = tts->Has("voiceContains") ? tts->Find("voiceContains")->GetString(cfg.ttsVoiceContains) : cfg.ttsVoiceContains;
                cfg.ttsRate = tts->Has("rate") ? tts->Find("rate")->GetInt(cfg.ttsRate) : cfg.ttsRate;
            }
            const Json* online = root.Find("online");
            if (online && online->IsObject()) {
                cfg.onlineBaseUrl = online->Has("baseUrl") ? online->Find("baseUrl")->GetString(cfg.onlineBaseUrl) : cfg.onlineBaseUrl;
                cfg.onlineKey = online->Has("apiKey") ? online->Find("apiKey")->GetString() : "";
                cfg.onlineModel = online->Has("model") ? online->Find("model")->GetString(cfg.onlineModel) : cfg.onlineModel;
                cfg.onlineVisionModel = online->Has("visionModel") ? online->Find("visionModel")->GetString(cfg.onlineVisionModel) : cfg.onlineVisionModel;
            }
            const Json* offline = root.Find("offline");
            if (offline && offline->IsObject()) {
                cfg.ollamaUrl = offline->Has("url") ? offline->Find("url")->GetString(cfg.ollamaUrl) : cfg.ollamaUrl;
                cfg.ollamaModel = offline->Has("model") ? offline->Find("model")->GetString(cfg.ollamaModel) : cfg.ollamaModel;
                cfg.ollamaThink = offline->Has("think") ? offline->Find("think")->GetBool(cfg.ollamaThink) : cfg.ollamaThink;
            }
            const Json* opencode = root.Find("opencode");
            if (opencode && opencode->IsObject()) {
                cfg.opencodeUrl = opencode->Has("url") ? opencode->Find("url")->GetString() : "";
                cfg.opencodePassword = opencode->Has("password") ? opencode->Find("password")->GetString() : "";
                cfg.opencodeAgent = opencode->Has("agent") ? opencode->Find("agent")->GetString() : "";
                cfg.opencodeModel = opencode->Has("model") ? opencode->Find("model")->GetString(cfg.opencodeModel) : cfg.opencodeModel;
                if (opencode->Has("directory")) cfg.opencodeDirectory = Utf8ToWide(opencode->Find("directory")->GetString());
            }
            const Json* tools = root.Find("tools");
            const Json* fileTools = tools ? tools->Find("file") : nullptr;
            if (fileTools && fileTools->IsObject()) {
                cfg.fileToolsEnabled = fileTools->Has("enabled") ? fileTools->Find("enabled")->GetBool(cfg.fileToolsEnabled) : cfg.fileToolsEnabled;
                cfg.fileToolsAllowWrite = fileTools->Has("allowWrite") ? fileTools->Find("allowWrite")->GetBool(cfg.fileToolsAllowWrite) : cfg.fileToolsAllowWrite;
                cfg.fileToolsAllowDelete = fileTools->Has("allowDelete") ? fileTools->Find("allowDelete")->GetBool(cfg.fileToolsAllowDelete) : cfg.fileToolsAllowDelete;
                cfg.fileReadMaxBytes = fileTools->Has("readMaxBytes") ? fileTools->Find("readMaxBytes")->GetInt(cfg.fileReadMaxBytes) : cfg.fileReadMaxBytes;
            }
            if (cfg.fileReadMaxBytes < 1024) cfg.fileReadMaxBytes = 1024;
            const Json* desktop = root.Find("desktop");
            if (desktop && desktop->IsObject()) {
                cfg.desktopEnabled = desktop->Has("enabled") ? desktop->Find("enabled")->GetBool(cfg.desktopEnabled) : cfg.desktopEnabled;
            }
            if (root.Has("vrmPath")) cfg.vrmPath = Utf8ToWide(root.Find("vrmPath")->GetString());
            if (root.Has("historyFile")) cfg.historyPath = JoinPath(directory, Utf8ToWide(root.Find("historyFile")->GetString()));
            cfg.historyLimit = root.Has("historyLimit") ? root.Find("historyLimit")->GetInt(cfg.historyLimit) : cfg.historyLimit;
            cfg.mode = root.Has("mode") ? root.Find("mode")->GetString(cfg.mode) : cfg.mode;
        }
    }
    if (cfg.historyLimit < 8) cfg.historyLimit = 8;
    return cfg;
}

bool Config::Save(const std::wstring& directory) const {
    Json root = Json::Obj();
    root.Set("persona", Json::Str(persona));

    Json tts = Json::Obj();
    tts.Set("enabled", Json::Bool(ttsEnabled));
    tts.Set("voiceContains", Json::Str(ttsVoiceContains));
    tts.Set("rate", Json::Num(ttsRate));
    root.Set("tts", tts);

    Json online = Json::Obj();
    online.Set("baseUrl", Json::Str(onlineBaseUrl));
    online.Set("apiKey", Json::Str(onlineKey));
    online.Set("model", Json::Str(onlineModel));
    online.Set("visionModel", Json::Str(onlineVisionModel));
    root.Set("online", online);

    Json offline = Json::Obj();
    offline.Set("url", Json::Str(ollamaUrl));
    offline.Set("model", Json::Str(ollamaModel));
    offline.Set("think", Json::Bool(ollamaThink));
    root.Set("offline", offline);

    Json opencode = Json::Obj();
    opencode.Set("url", Json::Str(opencodeUrl));
    opencode.Set("password", Json::Str(opencodePassword));
    opencode.Set("agent", Json::Str(opencodeAgent));
    opencode.Set("model", Json::Str(opencodeModel));
    opencode.Set("directory", Json::Str(WideToUtf8(opencodeDirectory)));
    root.Set("opencode", opencode);

    root.Set("vrmPath", Json::Str(WideToUtf8(vrmPath)));
    Json desktop = Json::Obj();
    desktop.Set("enabled", Json::Bool(desktopEnabled));
    root.Set("desktop", desktop);
    root.Set("historyFile", Json::Str("data/history.json"));
    root.Set("historyLimit", Json::Num(historyLimit));
    root.Set("mode", Json::Str(mode));

    Json fileTools = Json::Obj();
    fileTools.Set("enabled", Json::Bool(fileToolsEnabled));
    fileTools.Set("allowWrite", Json::Bool(fileToolsAllowWrite));
    fileTools.Set("allowDelete", Json::Bool(fileToolsAllowDelete));
    fileTools.Set("readMaxBytes", Json::Num(fileReadMaxBytes));
    Json tools = Json::Obj();
    tools.Set("file", fileTools);
    root.Set("tools", tools);

    return WriteFileTextAtomic(JoinPath(directory, L"config.json"), root.Dump(true));
}

} // namespace ds
