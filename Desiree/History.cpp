#include "History.h"
#include "Json.h"
#include <algorithm>

namespace ds {

static bool IsJunkText(const std::string& text) {
    std::string lower = StringToLower(text);
    return Trim(text).empty()
        || lower.find("internal matrix stuttered") != std::string::npos
        || lower.find("deine senpai") != std::string::npos
        || lower.rfind("error:", 0) == 0
        || lower.find("ollama returned") != std::string::npos
        || lower.find("request failed") != std::string::npos;
}

void History::Init(std::string personaText, std::wstring historyPath, int historyLimit, std::wstring legacy) {
    persona = std::move(personaText);
    path = std::move(historyPath);
    legacyPath = std::move(legacy);
    limit = std::max(8, historyLimit);
    Reset();
}

void History::Reset() {
    items.clear();
    Message system;
    system.role = "system";
    system.content = persona;
    items.push_back(system);
}

bool History::IsJunkAssistant(const std::string& text) { return IsJunkText(text); }

static void ReadMessages(const Json& root, const std::string& persona, int limit, std::vector<Message>& out) {
    out.clear();
    Message system;
    system.role = "system";
    system.content = persona;
    out.push_back(system);

    bool awaitingAssistant = false; // an assistant reply must follow a user message
    if (root.IsArray()) {
        for (const Json& entry : root.array) {
            if (!entry.IsObject()) continue;
            std::string role = entry.Has("role") ? entry.Find("role")->GetString() : "";
            std::string content = entry.Has("content") ? entry.Find("content")->GetString() : "";
            if (role == "system") continue; // persona is always authoritative
            if (role == "user") {
                if (Trim(content).empty()) continue;
                if (out.size() > 1 && out.back().role == "user") {
                    // Old logs often contain several user lines for one failed reply; merge them.
                    out.back().content += "\n" + content;
                } else {
                    Message m; m.role = "user"; m.content = content;
                    out.push_back(m);
                }
                awaitingAssistant = true;
            } else if (role == "assistant") {
                if (IsJunkText(content)) continue;
                if (!awaitingAssistant) {
                    // Old files had orphan replies (e.g. the local clock answer). Repair ordering.
                    Message repair; repair.role = "user"; repair.content = "(earlier conversation context)";
                    out.push_back(repair);
                }
                Message m; m.role = "assistant"; m.content = content;
                out.push_back(m);
                awaitingAssistant = false;
            }
            if (static_cast<int>(out.size()) > limit) break;
        }
    }
    while (static_cast<int>(out.size()) > limit && out.size() > 1) out.erase(out.begin() + 1);
}

bool History::Load() {
    std::string text;
    std::wstring source = path;

    if (!ReadFileText(source, text) && !legacyPath.empty() && FileExists(legacyPath)) {
        // First run of the C++ build: migrate the old Python history, repairing it on the way.
        if (ReadFileText(legacyPath, text)) {
            std::string error;
            Json legacy = Json::Parse(text, &error);
            Json clean = Json::Arr();
            if (error.empty() && legacy.IsArray()) {
                for (const Json& entry : legacy.array) {
                    if (!entry.IsObject()) continue;
                    std::string role = entry.Has("role") ? entry.Find("role")->GetString() : "";
                    if (role == "user" || role == "assistant") clean.array.push_back(entry);
                }
            }
            text = clean.Dump(true);
        }
    }
    if (text.empty()) { Reset(); return false; }

    std::string error;
    Json root = Json::Parse(text, &error);
    if (!error.empty()) { Reset(); return false; }
    ReadMessages(root, persona, limit, items);
    return true;
}

bool History::Save() {
    Json root = Json::Arr();
    for (size_t i = 1; i < items.size(); ++i) {
        Json entry = Json::Obj();
        entry.Set("role", Json::Str(items[i].role));
        entry.Set("content", Json::Str(items[i].content));
        root.array.push_back(entry);
    }
    return WriteFileTextAtomic(path, root.Dump(true));
}

void History::Clear() { Reset(); Save(); }

void History::AddUser(const std::string& text, std::vector<uint8_t> imagePng) {
    Message m;
    m.role = "user";
    m.content = text;
    m.imagePng = std::move(imagePng);
    items.push_back(m);
    while (static_cast<int>(items.size()) > limit && items.size() > 1) items.erase(items.begin() + 1);
    Save();
}

void History::AddAssistant(const std::string& text) {
    if (IsJunkAssistant(text)) return;
    if (items.size() < 2 || items.back().role != "user") return; // preserve user/assistant pairing
    Message m;
    m.role = "assistant";
    m.content = text;
    items.push_back(m);
    while (static_cast<int>(items.size()) > limit && items.size() > 1) items.erase(items.begin() + 1);
    Save();
}

} // namespace ds
