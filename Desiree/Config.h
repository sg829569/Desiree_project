#pragma once
#include <string>
#include "Util.h"

namespace ds {

struct Config {
    std::string persona;
    bool ttsEnabled = true;
    std::string ttsVoiceContains = "Katja";
    int ttsRate = 170;

    std::string onlineBaseUrl = "https://openrouter.ai/api/v1";
    std::string onlineKey;
    std::string onlineModel = "openai/gpt-4o-mini";
    std::string onlineVisionModel = "openai/gpt-4o-mini";

    std::string ollamaUrl = "http://127.0.0.1:11434";
    std::string ollamaModel = "qwen3-vl:4b";
    // Ollama's Qwen3-VL models think by default, which can consume the whole
    // generation budget before any visible reply. false sends Ollama's think=false.
    bool ollamaThink = false;

    // OpenCode backend. Empty url/password means read the running service file.
    std::string opencodeUrl;
    std::string opencodePassword;
    std::string opencodeAgent;
    std::string opencodeModel = "ollama/qwen3-vl:4b";
    std::wstring opencodeDirectory;

    std::wstring vrmPath;
    std::wstring historyPath;
    int historyLimit = 60;
    std::string mode = "auto"; // auto | online | offline | opencode

    // Desktop overlay: render the GUI window as a transparent viewport that
    // floats over the desktop (below the taskbar, above the wallpaper).
    bool desktopEnabled = false;

    // Guarded C: file access. Destructive actions are backed up under data\backups.
    bool fileToolsEnabled = true;
    bool fileToolsAllowWrite = true;
    bool fileToolsAllowDelete = true;
    int fileReadMaxBytes = 32768;

    static Config Load(const std::wstring& directory);
    bool Save(const std::wstring& directory) const;
};

} // namespace ds
