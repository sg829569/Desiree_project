#pragma once
#include <string>
#include <thread>
#include <vector>
#include <mutex>
#include <chrono>
#include <windows.h>
#include "Config.h"
#include "History.h"
#include "Ai.h"
#include "Tts.h"
#include "Renderer.h"

namespace ds {

class App {
public:
    ~App();
    int RunGui(HINSTANCE instance, int showCommand,
               const std::wstring& vrmOverride, const std::string& modeOverride,
               const std::string& animOverride = "", bool fallbackControls = false,
               bool desktopMode = false);
    int RunCli(const std::wstring& vrmOverride, const std::string& modeOverride,
               bool noTts, const std::wstring& dumpVrm);

private:
    Config config_;
    History history_;
    AiClient* ai_ = nullptr;
    Speaker speaker_;
    Renderer renderer_;
    std::vector<uint8_t> pendingImage_;
    std::wstring vrmOverride_;
    std::string animOverride_;
    bool startFallback_ = false;
    std::string lastUserRequest_;
    std::string lastVoiceStatus_;

    void CommonInit(const std::string& modeOverride);

    // GUI helpers
    static LRESULT CALLBACK MainWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void OnGuiCommand(HWND hwnd, int controlId);
    void AppendChat(HWND hwnd, const std::string& line) const;
    void AppendTrace(HWND hwnd, const std::string& line);
    void Log(HWND hwnd, const std::string& line);
    void ApplyDarkTheme(HWND hwnd);
    void RefreshModeStatus(HWND hwnd);
    void LoadVrmGui(HWND hwnd, const std::wstring& path);
    void StartAsk(HWND hwnd, const std::string& text);
    void HandleResult(HWND hwnd, const std::string& text, bool ok, bool tool,
                      const std::string& modeUsed, const std::string& thinking);
    void DrawImGuiOverlay();
    void SetLegacyControlsVisible(bool visible);
    void SetGuiMode(HWND hwnd, const std::string& mode);
    void SetDesktopMode(bool enabled);
    void ApplyDesktopWindow(HWND hwnd, bool enable);
    void ApplyUiLayout();

    HWND mainHwnd_ = nullptr;
    HWND chatBox_ = nullptr;
    HWND inputBox_ = nullptr;
    HWND modeBox_ = nullptr;
    HWND statusBox_ = nullptr;
    HWND netStatusBox_ = nullptr;
    HWND vrmPathBox_ = nullptr;
    HWND expressionBox_ = nullptr;
    HWND renderStatusBox_ = nullptr;
    HWND traceBox_ = nullptr;
    HWND animStatusBox_ = nullptr;
    HWND toolbar_ = nullptr;
    HBRUSH darkBrush_ = nullptr;
    HBRUSH darkAltBrush_ = nullptr;
    HFONT uiFont_ = nullptr;
    std::wstring fontPath_;
    bool legacyControlsVisible_ = false;
    bool showAvatarControls_ = true;
    bool desktopMode_ = false; // transparent viewport drawn over the desktop wallpaper
    RECT normalWindowRect_ = { 0, 0, 1200, 800 };
    DWORD originalWindowStyle_ = 0;
    DWORD originalWindowExStyle_ = 0;
    int expressionIndex_ = 0;
    char quickChat_[4096] = {};
    std::vector<std::string> logLines_;
    std::mutex logMutex_;
    std::chrono::steady_clock::time_point askStart_;
    int lastStatusLog_ = -1;
    std::thread worker_;
    bool closing_ = false;
};

} // namespace ds
