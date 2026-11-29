#include "App.h"
#include "FileTool.h"
#include "Util.h"
#include "Vrm.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace ds {

namespace {
constexpr int IDC_CHAT = 1001;
constexpr int IDC_INPUT = 1002;
constexpr int IDC_SEND = 1003;
constexpr int IDC_SCREENSHOT = 1004;
constexpr int IDC_WEATHER = 1005;
constexpr int IDC_MODE = 1006;
constexpr int IDC_STATUS = 1007;
constexpr int IDC_VIEWPORT = 1008;
constexpr int IDC_LOADVRM = 1009;
constexpr int IDC_VRMPATH = 1010;
constexpr int IDC_EXPR = 1011;
constexpr int IDC_EXPRAPPLY = 1012;
constexpr int IDC_EXPRCLEAR = 1013;
constexpr int IDC_NETSTATUS = 1014;
constexpr int IDC_RENDERSTATUS = 1015;
constexpr int IDC_TRACE = 1016;
constexpr int IDC_ANIM_IDLE = 1017;
constexpr int IDC_ANIM_WAVE = 1018;
constexpr int IDC_ANIM_NOD = 1019;
constexpr int IDC_ANIM_HAPPY = 1020;
constexpr int IDC_ANIM_DANCE = 1021;
constexpr int IDC_ANIM_SHY = 1022;
constexpr int IDC_ANIM_THINK = 1023;
constexpr int IDC_TOOLBAR = 1024;
constexpr int IDC_MODE_AUTO = 1025;
constexpr int IDC_MODE_ONLINE = 1026;
constexpr int IDC_MODE_OFFLINE = 1027;
constexpr int IDC_MODE_OPENCODE = 1028;
constexpr int IDC_DISK = 1029;
constexpr int IDT_RENDER = 1;
constexpr int IDT_NETWORK = 2;
constexpr int IDT_THINK = 3;
constexpr int kImGuiLeftWidth = 490;
constexpr int kImGuiTopBar = 28;
constexpr UINT WM_APP_RESULT = WM_APP + 1;
constexpr UINT WM_APP_NET = WM_APP + 2;
constexpr UINT WM_APP_TRACE = WM_APP + 3;

struct ResultPacket {
    bool ok = false;
    std::string text;
    std::string modeUsed;
    std::string thinking;
    bool tool = false;
};

HFONT gUiFont = nullptr;

HWND MakeControl(HWND parent, const wchar_t* className, const wchar_t* text,
                 DWORD style, int x, int y, int w, int h, int id) {
    HWND hwnd = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style,
                                x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)),
                                nullptr, nullptr);
    if (hwnd && gUiFont) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(gUiFont), TRUE);
    return hwnd;
}

void AddToolbarButton(HWND toolbar, int commandId, const wchar_t* text, bool separator = false) {
    if (!toolbar) return;
    TBBUTTON button = {};
    button.iBitmap = I_IMAGENONE;
    button.idCommand = commandId;
    button.fsState = separator ? 0 : TBSTATE_ENABLED;
    button.fsStyle = separator ? BTNS_SEP : (BTNS_BUTTON | BTNS_SHOWTEXT | BTNS_AUTOSIZE);
    if (!separator) {
        int index = static_cast<int>(SendMessageW(toolbar, TB_ADDSTRINGW, 0, reinterpret_cast<LPARAM>(text)));
        button.iString = index;
    }
    SendMessageW(toolbar, TB_INSERTBUTTONW, static_cast<WPARAM>(0xFFFF), reinterpret_cast<LPARAM>(&button));
}

void UpdateToolbarMode(HWND toolbar, const std::string& mode) {
    if (!toolbar) return;
    static const int ids[] = { IDC_MODE_AUTO, IDC_MODE_ONLINE, IDC_MODE_OFFLINE, IDC_MODE_OPENCODE };
    static const char* names[] = { "auto", "online", "offline", "opencode" };
    for (int i = 0; i < 4; ++i) {
        bool checked = mode == names[i];
        SendMessageW(toolbar, TB_SETSTATE, static_cast<WPARAM>(ids[i]),
                     MAKELONG(TBSTATE_ENABLED | (checked ? TBSTATE_CHECKED : 0), 0));
    }
}

void AppendText(HWND edit, const std::string& utf8) {
    std::wstring text = Utf8ToWide(utf8) + L"\r\n";
    SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
}

// The AI may append [anim:wave] etc. Remove it from spoken/stored text and return the clip.
std::string CleanAnimationTag(std::string& text) {
    static const char* names[] = { "wave", "nod", "happy", "shy", "think", "dance", "idle" };
    std::string lower = StringToLower(text);
    size_t begin = lower.find("[anim:");
    if (begin == std::string::npos) return "";
    size_t end = lower.find(']', begin);
    if (end == std::string::npos) return "";
    std::string value = Trim(lower.substr(begin + 6, end - begin - 6));
    for (const char* name : names) if (value == name) {
        text = Trim(text.substr(0, begin) + text.substr(end + 1));
        return value;
    }
    return "";
}

std::string AnimationFromText(const std::string& text) {
    std::string low = StringToLower(text);
    if (low.find("wave") != std::string::npos || low.find("waving") != std::string::npos) return "wave";
    if (low.find("nod") != std::string::npos || low.find("agree") != std::string::npos) return "nod";
    if (low.find("dance") != std::string::npos) return "dance";
    if (low.find("think") != std::string::npos || low.find("wonder") != std::string::npos ||
        low.find("hmm") != std::string::npos) return "think";
    if (low.find("shy") != std::string::npos || low.find("blush") != std::string::npos ||
        low.find("embarrass") != std::string::npos) return "shy";
    if (low.find("happy") != std::string::npos || low.find("glad") != std::string::npos ||
        low.find("thank") != std::string::npos || low.find("yay") != std::string::npos) return "happy";
    return "";
}

// A small custom button class. Standard buttons keep repainting themselves with
// the Windows 11 theme even when BS_OWNERDRAW draws black, so paint our own HWND.
struct BlackButtonState {
    bool hover = false;
    bool down = false;
    HFONT font = nullptr;
};

LRESULT CALLBACK BlackButtonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<BlackButtonState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        state = new BlackButtonState();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return 0;
    case WM_NCDESTROY:
        delete state;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint = {};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rect = {};
        GetClientRect(hwnd, &rect);
        COLORREF fill = (state && state->down) ? RGB(24, 12, 34) :
                        (state && state->hover) ? RGB(12, 12, 16) : RGB(0, 0, 0);
        HBRUSH brush = CreateSolidBrush(fill);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        HPEN border = CreatePen(PS_SOLID, 1, RGB(96, 82, 116));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, border));
        HBRUSH oldBrush = reinterpret_cast<HBRUSH>(SelectObject(dc, GetStockObject(NULL_BRUSH)));
        Rectangle(dc, rect.left, rect.top, rect.right - 1, rect.bottom - 1);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(border);
        wchar_t label[256] = {};
        GetWindowTextW(hwnd, label, 256);
        HFONT font = (state && state->font) ? state->font : gUiFont;
        HFONT oldFont = font ? reinterpret_cast<HFONT>(SelectObject(dc, font)) : nullptr;
        SetTextColor(dc, RGB(235, 232, 240));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (oldFont) SelectObject(dc, oldFont);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state && !state->hover) {
            state->hover = true;
            TRACKMOUSEEVENT track = {};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (state) state->hover = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (state) state->down = true;
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (state) state->down = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        InvalidateRect(hwnd, nullptr, FALSE);
        RECT rect = {};
        GetClientRect(hwnd, &rect);
        POINT point = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        if (PtInRect(&rect, point)) {
            PostMessageW(GetParent(hwnd), WM_COMMAND,
                         MAKEWPARAM(static_cast<WORD>(GetDlgCtrlID(hwnd)), BN_CLICKED),
                         reinterpret_cast<LPARAM>(hwnd));
        }
        return 0;
    }
    case WM_SETTEXT:
        DefWindowProcW(hwnd, msg, wParam, lParam);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    case WM_SETFONT:
        if (state) state->font = reinterpret_cast<HFONT>(wParam);
        DefWindowProcW(hwnd, msg, wParam, lParam);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    case WM_GETFONT:
        return reinterpret_cast<LRESULT>(state ? state->font : gUiFont);
    case WM_GETDLGCODE:
        return DLGC_BUTTON;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void PostTraceString(HWND hwnd, const std::string& line) {
    auto* packet = new std::string(line);
    if (!IsWindow(hwnd) || !PostMessageW(hwnd, WM_APP_TRACE, 0, reinterpret_cast<LPARAM>(packet))) delete packet;
}

std::string OneLineForLog(const std::string& text, size_t cap = 1200) {
    std::string value = ReplaceAll(ReplaceAll(text, "\r\n", " "), "\n", " ");
    if (value.size() > cap) return value.substr(0, cap) + "... [truncated]";
    return value;
}

FileToolConfig ToFileToolConfig(const Config& config) {
    FileToolConfig result;
    result.enabled = config.fileToolsEnabled;
    result.allowWrite = config.fileToolsAllowWrite;
    result.allowDelete = config.fileToolsAllowDelete;
    result.readMaxBytes = static_cast<size_t>(std::max(1024, config.fileReadMaxBytes));
    return result;
}
}

App::~App() {
    closing_ = true;
    if (worker_.joinable()) worker_.join();
    speaker_.Shutdown();
    delete ai_;
    ai_ = nullptr;
}

void App::CommonInit(const std::string& modeOverride) {
    std::wstring dir = ExeDirectory();
    config_ = Config::Load(dir);
    if (!modeOverride.empty()) config_.mode = modeOverride;
    ai_ = new AiClient(config_, [this](const std::string& event) { Log(mainHwnd_, event); });
    std::wstring legacy = JoinPath(dir, L"desiree_chat_history.json");
    if (!FileExists(legacy)) {
        // The original Python history lives in the project root, two levels above bin\x64\Release.
        std::wstring found = FindUpward(dir, L"desiree_chat_history.json", 6);
        if (!found.empty()) legacy = found;
    }
    history_.Init(config_.persona, config_.historyPath, config_.historyLimit, legacy);
    history_.Load();
    speaker_.Start(config_);
}

void App::AppendChat(HWND hwnd, const std::string& line) const {
    if (chatBox_) AppendText(chatBox_, line);
    UNREFERENCED_PARAMETER(hwnd);
}

void App::AppendTrace(HWND hwnd, const std::string& line) {
    UNREFERENCED_PARAMETER(hwnd);
    if (traceBox_) AppendText(traceBox_, line);
}

void App::Log(HWND hwnd, const std::string& line) {
    std::string stamped = "[" + NowStamp() + "] " + line;
    {
        std::lock_guard<std::mutex> lock(logMutex_);
        std::wstring path = JoinPath(JoinPath(ExeDirectory(), L"data"), L"gui.log");
        std::ofstream file(path, std::ios::app | std::ios::binary);
        if (file) file << stamped << "\r\n";
        logLines_.push_back(stamped);
        if (logLines_.size() > 200) logLines_.erase(logLines_.begin(), logLines_.end() - 200);
    }
    PostTraceString(hwnd, stamped);
}

void App::HandleResult(HWND hwnd, const std::string& text, bool ok, bool tool,
                       const std::string& modeUsed, const std::string& thinking) {
    UNREFERENCED_PARAMETER(hwnd);
    // Reasoning is emitted by AiClient's progress callback as soon as it is parsed,
    // so logging it again here would duplicate every [THINK] line.
    UNREFERENCED_PARAMETER(thinking);
    std::string reply = text;
    std::string animation = CleanAnimationTag(reply);
    FileToolOutcome files;
    if (!tool) {
        files = ExecuteFileTags(reply, ToFileToolConfig(config_), LooksLikeFileRequest(lastUserRequest_));
        // Small local models often describe the work instead of emitting a tag.
        // If the user directly requested a concrete C: path, run that operation.
        if (!files.attempted && LooksLikeFileRequest(lastUserRequest_)) {
            std::string command = InterpretFileRequest(lastUserRequest_);
            if (!command.empty()) {
                files.attempted = true;
                files.lines.push_back("[FILE] fallback from user request: " + command);
                files.lines.push_back(ExecuteFileCommand(command, ToFileToolConfig(config_)));
            }
        }
        for (const std::string& line : files.lines) {
            Log(hwnd, line);
            AppendChat(hwnd, line);
        }
        if (Trim(reply).empty() && files.attempted)
            reply = files.ok ? "Done, senpai. I handled that file for you."
                             : "Senpai, that file operation was refused or failed.";
    }
    if (!ok) {
        AppendChat(hwnd, "[Error] " + reply);
        SetWindowTextW(statusBox_, L"Request failed.");
        Log(hwnd, "[ERROR] " + OneLineForLog(reply));
        KillTimer(hwnd, IDT_THINK);
        return;
    }
    if (!animation.empty()) {
        renderer_.PlayAnimation(animation);
        SetWindowTextW(animStatusBox_, Utf8ToWide("Animation: " + animation).c_str());
        Log(hwnd, "[ANIM] source=ai clip=" + animation);
    } else if (!tool) {
        animation = AnimationFromText(reply);
        if (!animation.empty()) {
            renderer_.PlayAnimation(animation);
            SetWindowTextW(animStatusBox_, Utf8ToWide("Animation: " + animation).c_str());
            Log(hwnd, "[ANIM] source=keyword clip=" + animation);
        }
    }
    history_.AddAssistant(reply);
    Log(hwnd, std::string(tool ? "[TOOL] result " : "[REPLY] ") + OneLineForLog(reply));
    AppendChat(hwnd, (tool ? "[Tool] " : "Desiree: ") + reply);
    if (!tool) speaker_.Speak(reply);
    std::string status = tool ? "Tool finished." :
                        files.attempted && !files.ok ? "File operation refused or failed." :
                        "Answered via " + modeUsed + " mode.";
    SetWindowTextW(statusBox_, Utf8ToWide(status).c_str());
    KillTimer(hwnd, IDT_THINK);
}

void App::ApplyUiLayout() {
    if (!mainHwnd_) return;
    RECT client = {};
    GetClientRect(mainHwnd_, &client);
    int width = std::max(1, static_cast<int>(client.right - client.left));
    int height = std::max(1, static_cast<int>(client.bottom - client.top));
    if (legacyControlsVisible_) {
        if (toolbar_) SendMessageW(toolbar_, TB_AUTOSIZE, 0, 0);
        renderer_.SetViewportRect(500, 36, 680, 560);
    } else {
        int x = kImGuiLeftWidth + 2;
        int y = kImGuiTopBar;
        renderer_.SetViewportRect(x, y, std::max(1, width - x - 8), std::max(1, height - y - 8));
    }
}

void App::SetLegacyControlsVisible(bool visible) {
    legacyControlsVisible_ = visible;
    if (!mainHwnd_) return;
    HWND child = GetWindow(mainHwnd_, GW_CHILD);
    while (child) {
        HWND next = GetWindow(child, GW_HWNDNEXT);
        ShowWindow(child, visible ? SW_SHOW : SW_HIDE);
        child = next;
    }
    ApplyUiLayout();
    InvalidateRect(mainHwnd_, nullptr, TRUE);
}

void App::ApplyDesktopWindow(HWND hwnd, bool enable) {
    if (!hwnd) return;
    if (enable) {
        // Transparent layered window: the DirectX swap chain clears to alpha 0
        // and only paints the model, so the desktop wallpaper shows through.
        LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
        exStyle |= WS_EX_LAYERED;
        SetWindowLongW(hwnd, GWL_EXSTYLE, exStyle);
        LONG style = GetWindowLongW(hwnd, GWL_STYLE);
        style |= WS_POPUP;
        style &= ~(WS_CAPTION | WS_BORDER | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
        SetWindowLongW(hwnd, GWL_STYLE, style);
        // Place over the desktop but keep the taskbar above the viewport.
        RECT work = {};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        SetWindowPos(hwnd, HWND_TOP, work.left, work.top, work.right - work.left, work.bottom - work.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        // The reposition changes the client area; refresh the ImGui layout so the
        // chat panel / viewport rect match the new window geometry.
        ApplyUiLayout();
    } else {
        SetWindowLongW(hwnd, GWL_STYLE, originalWindowStyle_);
        SetWindowLongW(hwnd, GWL_EXSTYLE, originalWindowExStyle_);
        SetWindowPos(hwnd, HWND_TOP, normalWindowRect_.left, normalWindowRect_.top,
                     normalWindowRect_.right - normalWindowRect_.left, normalWindowRect_.bottom - normalWindowRect_.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void App::SetDesktopMode(bool enabled) {
    if (desktopMode_ == enabled) return;
    desktopMode_ = enabled;
    if (mainHwnd_) ApplyDesktopWindow(mainHwnd_, enabled);
    config_.desktopEnabled = enabled;
    config_.Save(ExeDirectory());
    renderer_.SetDesktopMode(enabled);
    if (mainHwnd_) {
        Log(mainHwnd_, std::string("[STATE] desktop overlay ") + (enabled ? "enabled" : "disabled"));
        RECT client = {};
        GetClientRect(mainHwnd_, &client);
        ApplyUiLayout();
    }
}

void App::SetGuiMode(HWND hwnd, const std::string& mode) {
    if (config_.mode == mode) return;
    std::string previous = config_.mode;
    config_.mode = mode;
    config_.Save(ExeDirectory());
    if (modeBox_) {
        int index = mode == "online" ? 1 : mode == "offline" ? 2 : mode == "opencode" ? 3 : 0;
        SendMessageW(modeBox_, CB_SETCURSEL, index, 0);
    }
    UpdateToolbarMode(toolbar_, mode);
    Log(hwnd, "[STATE] mode changed from=" + previous + " to=" + mode);
    RefreshModeStatus(hwnd);
}

void App::DrawImGuiOverlay() {
    if (legacyControlsVisible_) return; // Win32 fallback owns the window in that mode.
    ImGuiIO& io = ImGui::GetIO();

    auto controlText = [](HWND control) -> std::string {
        if (!control) return "";
        wchar_t buffer[1024] = {};
        GetWindowTextW(control, buffer, 1024);
        return WideToUtf8(buffer);
    };
    auto submitChat = [this]() {
        std::string text = Trim(quickChat_);
        if (text.empty()) return;
        SetWindowTextW(inputBox_, Utf8ToWide(text).c_str());
        OnGuiCommand(mainHwnd_, IDC_SEND);
        quickChat_[0] = '\0';
    };

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Load model...")) OnGuiCommand(mainHwnd_, IDC_LOADVRM);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("AI")) {
            const char* modes[] = { "auto", "online", "offline", "opencode" };
            for (const char* mode : modes)
                if (ImGui::MenuItem(mode, nullptr, config_.mode == mode)) SetGuiMode(mainHwnd_, mode);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Actions")) {
            if (ImGui::MenuItem("Capture desktop")) OnGuiCommand(mainHwnd_, IDC_SCREENSHOT);
            if (ImGui::MenuItem("Weather")) OnGuiCommand(mainHwnd_, IDC_WEATHER);
            if (ImGui::MenuItem("C: drive size")) OnGuiCommand(mainHwnd_, IDC_DISK);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Avatar")) {
            const char* clips[] = { "Idle", "Wave", "Nod", "Happy", "Dance", "Shy", "Think" };
            const int ids[] = { IDC_ANIM_IDLE, IDC_ANIM_WAVE, IDC_ANIM_NOD, IDC_ANIM_HAPPY,
                                IDC_ANIM_DANCE, IDC_ANIM_SHY, IDC_ANIM_THINK };
            for (int i = 0; i < 7; ++i)
                if (ImGui::MenuItem(clips[i])) OnGuiCommand(mainHwnd_, ids[i]);
            ImGui::Separator();
            if (ImGui::MenuItem("Neutral expression")) OnGuiCommand(mainHwnd_, IDC_EXPRCLEAR);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            bool fallback = legacyControlsVisible_;
            if (ImGui::Checkbox("Win32 controls (fallback)", &fallback)) SetLegacyControlsVisible(fallback);
            if (ImGui::MenuItem("Desktop overlay over desktop", nullptr, &desktopMode_)) SetDesktopMode(!desktopMode_);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    const float menuHeight = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(0, menuHeight), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(kImGuiLeftWidth),
                                    io.DisplaySize.y - menuHeight), ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
    if (!ImGui::Begin("Desiree UI", nullptr, flags)) { ImGui::End(); return; }

    ImGui::TextUnformatted("Chat");
    if (ImGui::BeginChild("ChatLog", ImVec2(0, -250), true)) {
        const auto& items = history_.Items();
        size_t start = items.size() > 120 ? items.size() - 120 : 0;
        for (size_t i = start; i < items.size(); ++i) {
            const Message& message = items[i];
            if (message.role == "system") continue;
            ImGui::TextWrapped("%s: %s", message.role == "user" ? "You" : "Desiree",
                               message.content.c_str());
        }
        ImGui::SetScrollY(ImGui::GetScrollMaxY());
    }
    ImGui::EndChild();

    ImGui::SetNextItemWidth(-84.0f);
    bool submitted = ImGui::InputText("##chat_input", quickChat_, IM_ARRAYSIZE(quickChat_),
                                     ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Send", ImVec2(78, 0)) || submitted) submitChat();

    ImGui::Separator();
    ImGui::TextUnformatted("Avatar animation");
    const char* clips[] = { "Idle", "Wave", "Nod", "Happy", "Dance", "Shy", "Think" };
    const int ids[] = { IDC_ANIM_IDLE, IDC_ANIM_WAVE, IDC_ANIM_NOD, IDC_ANIM_HAPPY,
                        IDC_ANIM_DANCE, IDC_ANIM_SHY, IDC_ANIM_THINK };
    int column = 0;
    for (int i = 0; i < 7; ++i) {
        std::string label = std::string(clips[i]) + "##im";
        if (ImGui::Button(label.c_str(), ImVec2(140, 0))) OnGuiCommand(mainHwnd_, ids[i]);
        if (++column < 3) ImGui::SameLine(); else column = 0;
    }
    ImGui::Text("Playing: %s", renderer_.AnimationName().c_str());

    std::vector<std::string> expressions = renderer_.ExpressionNames();
    expressions.insert(expressions.begin(), "neutral");
    if (expressionIndex_ >= static_cast<int>(expressions.size())) expressionIndex_ = 0;
    if (ImGui::BeginCombo("Expression", expressions[expressionIndex_].c_str())) {
        for (int i = 0; i < static_cast<int>(expressions.size()); ++i)
            if (ImGui::Selectable(expressions[i].c_str(), i == expressionIndex_)) expressionIndex_ = i;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Apply")) {
        if (expressionIndex_ == 0) renderer_.ClearExpressions();
        else renderer_.SetExpression(expressions[expressionIndex_], 1.0f);
    }

    ImGui::Separator();
    int modeIndex = config_.mode == "online" ? 1 : config_.mode == "offline" ? 2 :
                    config_.mode == "opencode" ? 3 : 0;
    const char* modes[] = { "auto", "online", "offline", "opencode" };
    if (ImGui::Combo("Mode", &modeIndex, modes, 4)) SetGuiMode(mainHwnd_, modes[modeIndex]);
    ImGui::TextWrapped("Model: %s", renderer_.Status().c_str());
    std::string voice = speaker_.VoiceName();
    ImGui::TextWrapped("TTS voice: %s", voice.empty() ? "starting..." : voice.c_str());
    ImGui::TextUnformatted(controlText(statusBox_).c_str());

    ImGui::Separator();
    ImGui::TextUnformatted("Live logs / AI thinking");
    if (ImGui::BeginChild("Trace", ImVec2(0, 0), true)) {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(logMutex_);
            size_t start = logLines_.size() > 40 ? logLines_.size() - 40 : 0;
            lines.assign(logLines_.begin() + start, logLines_.end());
        }
        for (const std::string& line : lines) ImGui::TextUnformatted(line.c_str());
        ImGui::SetScrollY(ImGui::GetScrollMaxY());
    }
    ImGui::EndChild();
    ImGui::End();
}

void App::StartAsk(HWND hwnd, const std::string& text) {
    if (worker_.joinable()) worker_.join();
    std::vector<uint8_t> image = pendingImage_;
    lastUserRequest_ = text;
    history_.AddUser(text, image);
    pendingImage_.clear();
    std::vector<Message> snapshot = history_.Items();
    std::string mode = config_.mode;
    AiClient* client = ai_;
    App* app = this;
    askStart_ = std::chrono::steady_clock::now();
    lastStatusLog_ = -1;
    SetTimer(hwnd, IDT_THINK, 1000, nullptr);
    worker_ = std::thread([hwnd, client, app, snapshot, mode, image]() {
        AiResult result = client->Ask(snapshot, image, mode);
        auto* packet = new ResultPacket();
        packet->ok = result.ok;
        packet->text = result.ok ? result.text : result.error;
        packet->modeUsed = result.modeUsed;
        packet->thinking = result.thinking;
        PostMessageW(hwnd, WM_APP_RESULT, 0, reinterpret_cast<LPARAM>(packet));
    });
}

void App::ApplyDarkTheme(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, static_cast<DWORD>(20), &dark, sizeof(dark));
    SetWindowTheme(hwnd, L"DarkMode_Explorer", nullptr);
    HWND controls[] = { chatBox_, inputBox_, modeBox_, expressionBox_, vrmPathBox_, traceBox_, toolbar_ };
    for (HWND control : controls) if (control) SetWindowTheme(control, L"DarkMode_Explorer", nullptr);
    if (!darkBrush_) darkBrush_ = CreateSolidBrush(RGB(18, 18, 22));
    if (!darkAltBrush_) darkAltBrush_ = CreateSolidBrush(RGB(28, 28, 34));
    InvalidateRect(hwnd, nullptr, TRUE);
}

void App::RefreshModeStatus(HWND hwnd) {
    std::string mode = config_.mode;
    AiClient* client = ai_;
    App* app = this;
    std::thread([hwnd, client, mode, app]() {
        std::string detail;
        bool online = client->InternetAvailable(&detail);
        std::string line = "[NET] mode=" + mode + " online=" + (online ? "yes" : "no") +
                           " detail=" + OneLineForLog(detail, 300);
        app->Log(hwnd, line);
        auto* text = new std::string(line);
        PostMessageW(hwnd, WM_APP_NET, 0, reinterpret_cast<LPARAM>(text));
    }).detach();
}

void App::LoadVrmGui(HWND hwnd, const std::wstring& path) {
    if (path.empty()) return;
    std::string error, info;
    if (!renderer_.LoadModel(path, &error, &info)) {
        SetWindowTextW(renderStatusBox_, Utf8ToWide("VRM load failed: " + error).c_str());
        return;
    }
    config_.vrmPath = path;
    config_.Save(ExeDirectory());
    SetWindowTextW(vrmPathBox_, path.c_str());
    SetWindowTextW(renderStatusBox_, Utf8ToWide(info).c_str());
    SendMessageW(expressionBox_, CB_RESETCONTENT, 0, 0);
    SendMessageW(expressionBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"neutral"));
    auto names = renderer_.ExpressionNames();
    for (size_t i = 0; i < names.size() && i < 32; ++i)
        SendMessageW(expressionBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Utf8ToWide(names[i]).c_str()));
    SendMessageW(expressionBox_, CB_SETCURSEL, 0, 0);
    AppendChat(hwnd, "[VRM] " + info);
    SetWindowTextW(animStatusBox_, L"Animation: idle");
    Log(hwnd, "[MODEL] loaded path=" + WideToUtf8(path) + " info=" + OneLineForLog(info, 400));
}

void App::OnGuiCommand(HWND hwnd, int controlId) {
    switch (controlId) {
    case IDC_SEND: {
        wchar_t buffer[4096] = {};
        GetWindowTextW(inputBox_, buffer, 4096);
        std::string text = Trim(WideToUtf8(buffer));
        if (text.empty()) return;
        SetWindowTextW(inputBox_, L"");
        if (text.rfind("/", 0) == 0) {
            if (text == "/clear") { history_.Clear(); SetWindowTextW(chatBox_, L""); AppendChat(hwnd, "[History cleared]"); }
            else if (text.rfind("/anim", 0) == 0) {
                std::string clip = Trim(text.substr(5));
                renderer_.PlayAnimation(clip);
                SetWindowTextW(animStatusBox_, Utf8ToWide("Animation: " + renderer_.AnimationName()).c_str());
                AppendChat(hwnd, "Desiree: Animation set to " + renderer_.AnimationName() + ".");
                Log(hwnd, "GUI command animation: " + renderer_.AnimationName());
            }
            else if (text == "/disk") {
                std::string line = DriveSpaceLine();
                AppendChat(hwnd, "Desiree: " + line);
                Log(hwnd, "FILE " + line);
            }
            else if (text.rfind("/file", 0) == 0) {
                std::string command = Trim(text.substr(5));
                if (command.empty()) {
                    AppendChat(hwnd, "Usage: /file list path=C:\\dir | read path=C:\\file.txt | "
                                     "write path=C:\\file.txt TEXT | delete path=C:\\file.txt | "
                                     "move from=C:\\a.txt to=C:\\b.txt | mkdir path=C:\\dir");
                } else {
                    std::string line = ExecuteFileCommand(command, ToFileToolConfig(config_));
                    AppendChat(hwnd, line);
                    Log(hwnd, line);
                }
            }
            else AppendChat(hwnd, "[Unknown command. Try /clear or /anim wave or /disk]");
            return;
        }
        std::string lower = StringToLower(text);
        if (lower.find("time") != std::string::npos &&
            (lower.find("what") != std::string::npos || lower.find("current") != std::string::npos || lower.find("now") != std::string::npos)) {
            std::string reply = "Uhm... if you are wanting to know, senpai... ze current time right now is exactly "
                              + CurrentTimeString() + ".";
            history_.AddUser(text);
            history_.AddAssistant(reply);
            SetWindowTextW(statusBox_, Utf8ToWide("Answered locally: " + CurrentTimeString()).c_str());
            speaker_.Speak(reply);
            AppendChat(hwnd, "You: " + text);
            AppendChat(hwnd, "Desiree: " + reply);
            return;
        }
        AppendChat(hwnd, "You: " + text);
        if (!pendingImage_.empty()) AppendChat(hwnd, "[screenshot attached to this message]");
        SetWindowTextW(statusBox_, L"Desiree is thinking...");
        StartAsk(hwnd, text);
        break;
    }
    case IDC_SCREENSHOT: {
        std::string error;
        std::vector<uint8_t> png = CaptureDesktopPng(960, &error);
        if (png.empty()) { AppendChat(hwnd, "[Screenshot failed: " + error + "]"); break; }
        std::wstring path = JoinPath(JoinPath(ExeDirectory(), L"data"), L"desktop_capture.png");
        SaveBytes(path, png);
        pendingImage_ = png;
        Log(hwnd, "[TOOL] screenshot bytes=" + std::to_string(png.size()) + " path=" + WideToUtf8(path));
        SetWindowTextW(statusBox_, Utf8ToWide("Desktop captured (" + std::to_string(png.size() / 1024) + " KB). Attach it with your next message.").c_str());
        AppendChat(hwnd, "[Desktop captured. Your next message will include the image.]");
        break;
    }
    case IDC_WEATHER: {
        Log(hwnd, "[TOOL] weather request url=https://wttr.in/?format=j1");
        SetWindowTextW(statusBox_, L"Fetching weather...");
        std::thread([hwnd]() {
            WeatherResult weather = AiClient::FetchWeather();
            auto* packet = new ResultPacket();
            packet->ok = weather.ok;
            packet->text = weather.text;
            packet->tool = true;
            PostMessageW(hwnd, WM_APP_RESULT, 0, reinterpret_cast<LPARAM>(packet));
        }).detach();
        break;
    }
    case IDC_DISK: {
        std::string line = DriveSpaceLine();
        AppendChat(hwnd, "Desiree: " + line);
        SetWindowTextW(statusBox_, Utf8ToWide(line).c_str());
        Log(hwnd, "FILE " + line);
        break;
    }
    case IDC_LOADVRM: {
        wchar_t file[MAX_PATH] = {};
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(OPENFILENAMEW);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"VRM / PMX / glTF binary\0*.vrm;*.pmx;*.glb\0All files\0*.*\0\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) LoadVrmGui(hwnd, file);
        break;
    }
    case IDC_EXPRAPPLY: {
        wchar_t buffer[128] = {};
        GetWindowTextW(expressionBox_, buffer, 128);
        std::string name = WideToUtf8(buffer);
        if (name == "neutral") renderer_.ClearExpressions();
        else renderer_.SetExpression(name, 1.0f);
        SetWindowTextW(renderStatusBox_, Utf8ToWide(renderer_.Status()).c_str());
        break;
    }
    case IDC_EXPRCLEAR:
        renderer_.ClearExpressions();
        SetWindowTextW(renderStatusBox_, Utf8ToWide(renderer_.Status()).c_str());
        break;
    case IDC_MODE_AUTO: SetGuiMode(hwnd, "auto"); break;
    case IDC_MODE_ONLINE: SetGuiMode(hwnd, "online"); break;
    case IDC_MODE_OFFLINE: SetGuiMode(hwnd, "offline"); break;
    case IDC_MODE_OPENCODE: SetGuiMode(hwnd, "opencode"); break;
    case IDC_ANIM_IDLE:
    case IDC_ANIM_WAVE:
    case IDC_ANIM_NOD:
    case IDC_ANIM_HAPPY:
    case IDC_ANIM_DANCE:
    case IDC_ANIM_SHY:
    case IDC_ANIM_THINK: {
        static const char* clips[] = { "idle", "wave", "nod", "happy", "dance", "shy", "think" };
        const char* clip = clips[controlId - IDC_ANIM_IDLE];
        renderer_.PlayAnimation(clip);
        SetWindowTextW(animStatusBox_, Utf8ToWide(std::string("Animation: ") + clip).c_str());
        Log(hwnd, std::string("[ANIM] source=user clip=") + clip);
        break;
    }
    default:
        break;
    }
}

LRESULT CALLBACK App::MainWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app && !app->legacyControlsVisible_) {
        bool imguiInput = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                          (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
                          msg == WM_CHAR || msg == WM_DEADCHAR ||
                          msg == WM_SYSCHAR || msg == WM_SYSDEADCHAR;
        if (imguiInput && ImGui::GetCurrentContext()) {
            LRESULT handled = ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
            if (handled != 0) return handled;
            if (ImGui::GetIO().WantCaptureMouse || ImGui::GetIO().WantCaptureKeyboard) return 0;
        }
    }

    // The 3D area is now part of the main window, so orbit/wheel handling lives
    // here. ImGui's WndProc handler above gets first refusal and swallows input
    // when the pointer is over its panels.
    static bool dragging = false;
    static int lastX = 0, lastY = 0;
    if (app) {
        if (msg == WM_LBUTTONDOWN) {
            dragging = true;
            lastX = LOWORD(lParam); lastY = HIWORD(lParam);
            SetCapture(hwnd);
            return 0;
        }
        if (msg == WM_MOUSEMOVE && dragging) {
            int x = LOWORD(lParam), y = HIWORD(lParam);
            app->renderer_.Orbit(static_cast<float>(x - lastX), static_cast<float>(y - lastY));
            lastX = x; lastY = y;
            return 0;
        }
        if (msg == WM_LBUTTONUP && dragging) {
            dragging = false;
            ReleaseCapture();
            return 0;
        }
        if (msg == WM_RBUTTONDOWN) {
            app->renderer_.ResetCamera();
            return 0;
        }
        if (msg == WM_MOUSEWHEEL) {
            app->renderer_.Zoom(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)));
            return 0;
        }
    }

    switch (msg) {
    case WM_CREATE: {
        app = reinterpret_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->mainHwnd_ = hwnd;
        if (app->uiFont_) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(app->uiFont_), TRUE);
        CREATESTRUCTW* createInfo = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app->originalWindowStyle_ = static_cast<DWORD>(createInfo->style);
        app->originalWindowExStyle_ = static_cast<DWORD>(createInfo->dwExStyle);
        GetWindowRect(hwnd, &app->normalWindowRect_);

        // Win32 fallback toolbar. ImGui mode hides all child windows, including this.
        HINSTANCE instanceHandle = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
        app->toolbar_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
            WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_LIST | TBSTYLE_TOOLTIPS |
            CCS_TOP | CCS_NODIVIDER,
            0, 0, 1180, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(IDC_TOOLBAR)),
            instanceHandle, nullptr);
        if (app->toolbar_) {
            SendMessageW(app->toolbar_, TB_BUTTONSTRUCTSIZE, static_cast<WPARAM>(sizeof(TBBUTTON)), 0);
            if (app->uiFont_) SendMessageW(app->toolbar_, WM_SETFONT, reinterpret_cast<WPARAM>(app->uiFont_), TRUE);
            AddToolbarButton(app->toolbar_, IDC_LOADVRM, L"Load model");
            AddToolbarButton(app->toolbar_, IDC_SCREENSHOT, L"Capture");
            AddToolbarButton(app->toolbar_, IDC_WEATHER, L"Weather");
            AddToolbarButton(app->toolbar_, IDC_DISK, L"Disk");
            AddToolbarButton(app->toolbar_, IDC_SEND, L"Chat");
            AddToolbarButton(app->toolbar_, 0, L"", true);
            AddToolbarButton(app->toolbar_, IDC_MODE_AUTO, L"Auto");
            AddToolbarButton(app->toolbar_, IDC_MODE_ONLINE, L"Online");
            AddToolbarButton(app->toolbar_, IDC_MODE_OFFLINE, L"Offline");
            AddToolbarButton(app->toolbar_, IDC_MODE_OPENCODE, L"Code");
            AddToolbarButton(app->toolbar_, 0, L"", true);
            AddToolbarButton(app->toolbar_, IDC_ANIM_IDLE, L"Idle");
            AddToolbarButton(app->toolbar_, IDC_ANIM_WAVE, L"Wave");
            AddToolbarButton(app->toolbar_, IDC_ANIM_NOD, L"Nod");
            AddToolbarButton(app->toolbar_, IDC_ANIM_HAPPY, L"Happy");
            AddToolbarButton(app->toolbar_, IDC_ANIM_DANCE, L"Dance");
            AddToolbarButton(app->toolbar_, IDC_ANIM_SHY, L"Shy");
            AddToolbarButton(app->toolbar_, IDC_ANIM_THINK, L"Think");
            UpdateToolbarMode(app->toolbar_, app->config_.mode);
            SendMessageW(app->toolbar_, TB_AUTOSIZE, 0, 0);
        }

        app->chatBox_ = MakeControl(hwnd, L"Edit", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY |
                                    WS_VSCROLL | ES_AUTOVSCROLL, 12, 36, 470, 390, IDC_CHAT);
        MakeControl(hwnd, L"Static", L"Live logs / AI thinking", WS_CHILD | WS_VISIBLE,
                    12, 430, 470, 18, IDC_TRACE + 100);
        app->traceBox_ = MakeControl(hwnd, L"Edit", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE |
                                     ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, 12, 450, 470, 76, IDC_TRACE);
        app->animStatusBox_ = MakeControl(hwnd, L"Static", L"Animation: idle", WS_CHILD | WS_VISIBLE,
                                          202, 734, 280, 22, IDC_ANIM_IDLE + 100);
        app->renderStatusBox_ = MakeControl(hwnd, L"Static", L"No VRM loaded.", WS_CHILD | WS_VISIBLE,
                                            500, 674, 680, 60, IDC_RENDERSTATUS);
        app->inputBox_ = MakeControl(hwnd, L"Edit", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                     12, 536, 382, 24, IDC_INPUT);
        MakeControl(hwnd, L"DesireeBlackButton", L"Send", WS_CHILD | WS_VISIBLE, 402, 535, 80, 26, IDC_SEND);
        MakeControl(hwnd, L"DesireeBlackButton", L"Capture Desktop", WS_CHILD | WS_VISIBLE, 12, 570, 150, 26, IDC_SCREENSHOT);
        MakeControl(hwnd, L"DesireeBlackButton", L"Weather", WS_CHILD | WS_VISIBLE, 170, 570, 100, 26, IDC_WEATHER);
        app->modeBox_ = MakeControl(hwnd, L"ComboBox", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                     12, 606, 190, 100, IDC_MODE);
        SendMessageW(app->modeBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"auto"));
        SendMessageW(app->modeBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"online"));
        SendMessageW(app->modeBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"offline"));
        SendMessageW(app->modeBox_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"opencode"));
        int modeIndex = app->config_.mode == "online" ? 1 :
                        app->config_.mode == "offline" ? 2 :
                        app->config_.mode == "opencode" ? 3 : 0;
        SendMessageW(app->modeBox_, CB_SETCURSEL, modeIndex, 0);
        app->netStatusBox_ = MakeControl(hwnd, L"Static", L"Checking network...", WS_CHILD | WS_VISIBLE,
                                          210, 608, 270, 24, IDC_NETSTATUS);
        app->statusBox_ = MakeControl(hwnd, L"Static", L"Ready.", WS_CHILD | WS_VISIBLE,
                                       12, 642, 470, 60, IDC_STATUS);
        MakeControl(hwnd, L"DesireeBlackButton", L"Idle", WS_CHILD | WS_VISIBLE, 12, 706, 90, 26, IDC_ANIM_IDLE);
        MakeControl(hwnd, L"DesireeBlackButton", L"Wave", WS_CHILD | WS_VISIBLE, 107, 706, 90, 26, IDC_ANIM_WAVE);
        MakeControl(hwnd, L"DesireeBlackButton", L"Nod", WS_CHILD | WS_VISIBLE, 202, 706, 90, 26, IDC_ANIM_NOD);
        MakeControl(hwnd, L"DesireeBlackButton", L"Happy", WS_CHILD | WS_VISIBLE, 297, 706, 90, 26, IDC_ANIM_HAPPY);
        MakeControl(hwnd, L"DesireeBlackButton", L"Dance", WS_CHILD | WS_VISIBLE, 392, 706, 90, 26, IDC_ANIM_DANCE);
        MakeControl(hwnd, L"DesireeBlackButton", L"Shy", WS_CHILD | WS_VISIBLE, 12, 734, 90, 26, IDC_ANIM_SHY);
        MakeControl(hwnd, L"DesireeBlackButton", L"Think", WS_CHILD | WS_VISIBLE, 107, 734, 90, 26, IDC_ANIM_THINK);

        app->ApplyUiLayout();
        SetTimer(hwnd, IDT_RENDER, 16, nullptr);
        std::string renderError;
        if (!app->renderer_.Init(hwnd, &renderError)) {
            std::string message = "DirectX11 failed: " + renderError;
            SetWindowTextW(app->renderStatusBox_, Utf8ToWide(message).c_str());
            WriteFileTextAtomic(JoinPath(JoinPath(ExeDirectory(), L"data"), L"renderer_error.txt"), message);
            OutputDebugStringA(message.c_str());
        } else {
            DeleteFileW(JoinPath(JoinPath(ExeDirectory(), L"data"), L"renderer_error.txt").c_str());
            app->renderer_.SetImGuiDraw([app]() { app->DrawImGuiOverlay(); });
        }

        app->vrmPathBox_ = MakeControl(hwnd, L"Edit", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                        500, 606, 500, 24, IDC_VRMPATH);
        MakeControl(hwnd, L"DesireeBlackButton", L"Load Model", WS_CHILD | WS_VISIBLE, 1008, 605, 172, 26, IDC_LOADVRM);
        app->expressionBox_ = MakeControl(hwnd, L"ComboBox", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                           500, 640, 300, 100, IDC_EXPR);
        MakeControl(hwnd, L"DesireeBlackButton", L"Apply", WS_CHILD | WS_VISIBLE, 808, 639, 80, 26, IDC_EXPRAPPLY);
        MakeControl(hwnd, L"DesireeBlackButton", L"Neutral", WS_CHILD | WS_VISIBLE, 896, 639, 90, 26, IDC_EXPRCLEAR);
        app->ApplyDarkTheme(hwnd);
        app->SetLegacyControlsVisible(app->startFallback_);

        std::wstring initialVrm = app->config_.vrmPath;
        if (!app->vrmOverride_.empty()) initialVrm = app->vrmOverride_;
        if (!initialVrm.empty() && FileExists(initialVrm)) app->LoadVrmGui(hwnd, initialVrm);
        if (!app->animOverride_.empty()) {
            app->renderer_.PlayAnimation(app->animOverride_);
            SetWindowTextW(app->animStatusBox_,
                           Utf8ToWide(std::string("Animation: ") + app->renderer_.AnimationName()).c_str());
            app->Log(hwnd, "[ANIM] source=startup clip=" + app->renderer_.AnimationName());
        }
        app->AppendChat(hwnd, "Desiree AI Core Hub (C++). Type a message. Drag the model to rotate, wheel to zoom.");
        app->Log(hwnd, "[SESSION] gui started mode=" + app->config_.mode + " log=data/gui.log");
        app->RefreshModeStatus(hwnd);
        SetTimer(hwnd, IDT_NETWORK, 20000, nullptr);
        if (app->legacyControlsVisible_) SetFocus(app->inputBox_);
        return 0;
    }
    case WM_SIZE:
        if (app) app->ApplyUiLayout();
        return 0;
    case WM_NOTIFY: {
        NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
        if (!app || !header || header->hwndFrom != app->toolbar_ || header->code != NM_CUSTOMDRAW)
            break;
        NMTBCUSTOMDRAW* draw = reinterpret_cast<NMTBCUSTOMDRAW*>(lParam);
        if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
            FillRect(draw->nmcd.hdc, &draw->nmcd.rc,
                     app->darkAltBrush_ ? app->darkAltBrush_
                                        : reinterpret_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)));
            return CDRF_NOTIFYITEMDRAW;
        }
        if (draw->nmcd.dwDrawStage != CDDS_ITEMPREPAINT) break;
        bool checked = SendMessageW(app->toolbar_, TB_ISBUTTONCHECKED,
                                    static_cast<WPARAM>(draw->nmcd.dwItemSpec), 0) != 0;
        HBRUSH brush = app->darkAltBrush_ ? app->darkAltBrush_
                                          : reinterpret_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH));
        HBRUSH temporary = nullptr;
        if (checked) {
            temporary = CreateSolidBrush(RGB(35, 69, 109));
            brush = temporary;
        }
        FillRect(draw->nmcd.hdc, &draw->nmcd.rc, brush);
        if (temporary) DeleteObject(temporary);

        wchar_t label[128] = {};
        SendMessageW(app->toolbar_, TB_GETBUTTONTEXT,
                     static_cast<WPARAM>(draw->nmcd.dwItemSpec), reinterpret_cast<LPARAM>(label));
        RECT text = draw->nmcd.rc;
        if (!label[0]) {
            RECT separator = { (text.left + text.right) / 2, text.top + 4,
                               (text.left + text.right) / 2 + 1, text.bottom - 4 };
            FillRect(draw->nmcd.hdc, &separator,
                     reinterpret_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        } else {
            SetBkMode(draw->nmcd.hdc, TRANSPARENT);
            SetTextColor(draw->nmcd.hdc, RGB(224, 222, 232));
            DrawTextW(draw->nmcd.hdc, label, -1, &text,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        return CDRF_SKIPDEFAULT;
    }
    case WM_COMMAND: {
        if (app && LOWORD(wParam) == IDC_MODE && HIWORD(wParam) == CBN_SELCHANGE) {
            int sel = static_cast<int>(SendMessageW(app->modeBox_, CB_GETCURSEL, 0, 0));
            std::string previousMode = app->config_.mode;
            app->config_.mode = sel == 1 ? "online" : sel == 2 ? "offline" : sel == 3 ? "opencode" : "auto";
            app->config_.Save(ExeDirectory());
            UpdateToolbarMode(app->toolbar_, app->config_.mode);
            app->Log(hwnd, "[STATE] mode changed from=" + previousMode + " to=" + app->config_.mode);
            app->RefreshModeStatus(hwnd);
            return 0;
        }
        bool fromToolbar = app && lParam == reinterpret_cast<LPARAM>(app->toolbar_);
        if (app && (HIWORD(wParam) == BN_CLICKED || fromToolbar)) app->OnGuiCommand(hwnd, LOWORD(wParam));
        return 0;
    }
    case WM_APP_RESULT: {
        std::unique_ptr<ResultPacket> packet(reinterpret_cast<ResultPacket*>(lParam));
        if (!app || !packet) return 0;
        app->HandleResult(hwnd, packet->text, packet->ok, packet->tool,
                          packet->modeUsed, packet->thinking);
        if (app->worker_.joinable()) app->worker_.join();
        return 0;
    }
    case WM_APP_NET: {
        std::unique_ptr<std::string> text(reinterpret_cast<std::string*>(lParam));
        if (app && text) SetWindowTextW(app->netStatusBox_, Utf8ToWide(*text).c_str());
        return 0;
    }
    case WM_APP_TRACE: {
        std::unique_ptr<std::string> line(reinterpret_cast<std::string*>(lParam));
        if (app && line) app->AppendTrace(hwnd, *line);
        return 0;
    }
    case WM_ERASEBKGND:
        // DirectX presents the whole client area; a GDI brush here would flash.
        return 1;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(224, 222, 232));
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(app && app->darkBrush_ ? app->darkBrush_
                                                               : GetStockObject(DKGRAY_BRUSH));
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(238, 236, 244));
        SetBkColor(dc, RGB(28, 28, 34));
        return reinterpret_cast<LRESULT>(app && app->darkAltBrush_ ? app->darkAltBrush_
                                                                   : GetStockObject(BLACK_BRUSH));
    }
    case WM_TIMER:
        if (wParam == IDT_RENDER && app) {
            std::string voice = app->speaker_.VoiceName();
            if (!voice.empty() && voice != app->lastVoiceStatus_) {
                app->lastVoiceStatus_ = voice;
                app->Log(hwnd, "[TTS] voice=" + voice);
            }
            app->renderer_.SetSpeechActivity(app->speaker_.SpeechActivity());
            app->renderer_.Render();
        }
        else if (wParam == IDT_NETWORK && app) app->RefreshModeStatus(hwnd);
        else if (wParam == IDT_THINK && app) {
            auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - app->askStart_).count();
            if (seconds > 0 && seconds % 5 == 0 && seconds != app->lastStatusLog_) {
                app->lastStatusLog_ = static_cast<int>(seconds);
                app->Log(hwnd, "[STATUS] thinking elapsed=" + std::to_string(seconds) +
                               "s mode=" + app->config_.mode);
            }
            std::string status = "Desiree is thinking... " + std::to_string(seconds) + "s";
            SetWindowTextW(app->statusBox_, Utf8ToWide(status).c_str());
        }
        return 0;
    case WM_CLOSE:
        app->closing_ = true;
        KillTimer(hwnd, IDT_NETWORK);
        KillTimer(hwnd, IDT_THINK);
        KillTimer(hwnd, IDT_RENDER);
        app->speaker_.Shutdown();
        if (app->worker_.joinable()) app->worker_.join();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (app) {
            app->renderer_.Shutdown();
            if (app->darkBrush_) DeleteObject(app->darkBrush_);
            if (app->darkAltBrush_) DeleteObject(app->darkAltBrush_);
            if (app->uiFont_) { DeleteObject(app->uiFont_); app->uiFont_ = nullptr; gUiFont = nullptr; }
            if (!app->fontPath_.empty()) RemoveFontResourceExW(app->fontPath_.c_str(), FR_PRIVATE, 0);
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int App::RunGui(HINSTANCE instance, int showCommand,
                const std::wstring& vrmOverride, const std::string& modeOverride,
                const std::string& animOverride, bool fallbackControls, bool desktopMode) {
    vrmOverride_ = vrmOverride;
    animOverride_ = animOverride;
    startFallback_ = fallbackControls;
    desktopMode_ = desktopMode;
    CommonInit(modeOverride);
    if (config_.desktopEnabled) desktopMode_ = true;
    renderer_.SetDesktopMode(desktopMode_);
    INITCOMMONCONTROLSEX controls = {};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&controls);
    darkBrush_ = CreateSolidBrush(RGB(18, 18, 22));

    // FR_PRIVATE keeps the bundled Ubuntu font local to this process; no system install needed.
    fontPath_ = JoinPath(JoinPath(ExeDirectory(), L"assets"), L"Ubuntu-Regular.ttf");
    if (FileExists(fontPath_)) {
        AddFontResourceExW(fontPath_.c_str(), FR_PRIVATE, 0);
        uiFont_ = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, FF_DONTCARE, L"Ubuntu");
        gUiFont = uiFont_;
    }

    WNDCLASSW mainClass = {};
    mainClass.lpfnWndProc = MainWindowProc;
    mainClass.hInstance = instance;
    mainClass.lpszClassName = L"DesireeMainWindow";
    mainClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
    mainClass.hbrBackground = darkBrush_;
    RegisterClassW(&mainClass);

    WNDCLASSW buttonClass = {};
    buttonClass.lpfnWndProc = BlackButtonProc;
    buttonClass.hInstance = instance;
    buttonClass.lpszClassName = L"DesireeBlackButton";
    buttonClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
    buttonClass.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&buttonClass);

    HWND hwnd = CreateWindowExW(desktopMode_ ? WS_EX_LAYERED : 0, L"DesireeMainWindow", L"Desiree AI Core Hub (C++)",
                                desktopMode_ ? (WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS)
                                            : (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS),
                                80, 60, 1200, 800,
                                nullptr, nullptr, instance, this);
    if (!hwnd) { std::cerr << "Could not create the main window\n"; return 1; }
    ShowWindow(hwnd, showCommand);
    // Re-apply after the window is visible; some DWM builds ignore the WM_CREATE call.
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, static_cast<DWORD>(20), &dark, sizeof(dark));
    DWORD caption = static_cast<DWORD>(RGB(24, 24, 30));
    DwmSetWindowAttribute(hwnd, static_cast<DWORD>(35), &caption, sizeof(caption));
    UpdateWindow(hwnd);
    if (desktopMode_) {
        // Transparent 3D viewport over the desktop: borderless layered window that
        // lives above the wallpaper but below the taskbar.
        ApplyDesktopWindow(hwnd, true);
    }

    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    closing_ = true;
    if (worker_.joinable()) worker_.join();
    speaker_.Shutdown();
    return 0;
}

int App::RunCli(const std::wstring& vrmOverride, const std::string& modeOverride,
                bool noTts, const std::wstring& dumpVrm) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    CommonInit(modeOverride);
    if (noTts) speaker_.SetEnabled(false);

    if (!dumpVrm.empty()) {
        VrmModel model;
        if (!LoadVrm(dumpVrm, model)) {
            std::cout << "VRM load failed: " << model.error << "\n";
            return 1;
        }
        std::cout << model.Info() << "\n";
        return 0;
    }

    if (!vrmOverride.empty()) {
        VrmModel probe;
        if (LoadVrm(vrmOverride, probe)) std::cout << "[VRM] " << probe.Info() << "\n";
        else std::cout << "[VRM load failed] " << probe.error << "\n";
        config_.vrmPath = vrmOverride;
        config_.Save(ExeDirectory());
    }

    std::string netDetail;
    bool online = ai_->InternetAvailable(&netDetail);
    std::cout << "Desiree terminal mode | mode=" << config_.mode << " | internet="
              << (online ? "YES" : "NO") << " (" << netDetail << ")\n";
    std::cout << "Voice: " << speaker_.VoiceName() << " | history: "
              << WideToUtf8(history_.Path()) << " (" << history_.Items().size() << " messages)\n";
    std::cout << "Commands: /mode auto|online|offline|opencode  /anim idle|wave|nod|happy|think|shy|dance  /disk  /file <op path=...>  /screenshot  /weather  /vrm <path>  /info  /clear  /quit\n\n";

    std::string line;
    while (true) {
        std::cout << "You: ";
        std::cout.flush();
        if (!std::getline(std::cin, line)) break;
        std::string text = Trim(line);
        if (text.empty()) continue;
        std::string lower = StringToLower(text);

        if (text == "/quit" || text == "/exit") break;
        if (text.rfind("/mode", 0) == 0) {
            std::string value = Trim(text.substr(5));
            Mode mode = AiClient::ParseMode(value);
            switch (mode) {
            case Mode::Online: config_.mode = "online"; break;
            case Mode::Offline: config_.mode = "offline"; break;
            case Mode::OpenCode: config_.mode = "opencode"; break;
            default: config_.mode = "auto"; break;
            }
            config_.Save(ExeDirectory());
            std::cout << "Desiree: Mode set to " << config_.mode << ".\n";
            continue;
        }
        if (text == "/disk") {
            std::cout << "Desiree: " << DriveSpaceLine() << "\n";
            Log(nullptr, "FILE " + DriveSpaceLine());
            continue;
        }
        if (text.rfind("/file", 0) == 0) {
            std::string command = Trim(text.substr(5));
            if (command.empty()) {
                std::cout << "Desiree: Usage: /file list path=C:\\dir | read path=C:\\file.txt | "
                             "write path=C:\\file.txt TEXT | delete path=C:\\file.txt | "
                             "move from=C:\\a.txt to=C:\\b.txt | mkdir path=C:\\dir\n";
            } else {
                std::string line = ExecuteFileCommand(command, ToFileToolConfig(config_));
                std::cout << line << "\n";
                Log(nullptr, line);
            }
            continue;
        }
        if (text.rfind("/anim", 0) == 0) {
            std::string clip = Trim(text.substr(5));
            renderer_.PlayAnimation(clip);
            std::cout << "Desiree: Animation set to " << renderer_.AnimationName() << ".\n";
            continue;
        }
        if (text == "/screenshot") {
            std::string error;
            std::vector<uint8_t> png = CaptureDesktopPng(960, &error);
            if (png.empty()) { std::cout << "Desiree: Screenshot failed: " << error << "\n"; }
            else {
                pendingImage_ = png;
                std::wstring path = JoinPath(JoinPath(ExeDirectory(), L"data"), L"desktop_capture.png");
                SaveBytes(path, png);
                std::cout << "Desiree: Desktop captured. Your next message will include the image.\n";
            }
            continue;
        }
        if (text == "/weather") {
            WeatherResult weather = AiClient::FetchWeather();
            std::cout << "Desiree: " << weather.text << "\n";
            continue;
        }
        if (text.rfind("/vrm", 0) == 0) {
            std::wstring path = Utf8ToWide(Trim(text.substr(4)));
            VrmModel model;
            if (LoadVrm(path, model)) {
                config_.vrmPath = path;
                config_.Save(ExeDirectory());
                std::cout << "Desiree: " << model.Info() << "\n";
            } else std::cout << "Desiree: VRM load failed: " << model.error << "\n";
            continue;
        }
        if (text == "/info") {
            std::cout << "Voice: " << speaker_.VoiceName() << " | offline model: " << config_.ollamaModel
                      << " | online model: " << config_.onlineModel
                      << " | opencode model: " << config_.opencodeModel << "\n";
            continue;
        }
        if (text == "/clear") { history_.Clear(); std::cout << "Desiree: History cleared.\n"; continue; }

        if (lower.find("time") != std::string::npos &&
            (lower.find("what") != std::string::npos || lower.find("current") != std::string::npos || lower.find("now") != std::string::npos)) {
            std::string reply = "Uhm... if you are wanting to know, senpai... ze current time right now is exactly "
                              + CurrentTimeString() + ".";
            history_.AddUser(text);
            history_.AddAssistant(reply);
            std::cout << "Desiree: " << reply << "\n";
            speaker_.Speak(reply);
            continue;
        }

        lastUserRequest_ = text;
        history_.AddUser(text, pendingImage_);
        std::vector<Message> snapshot = history_.Items();
        AiResult result = ai_->Ask(snapshot, pendingImage_, config_.mode);
        pendingImage_.clear();
        if (!result.thinking.empty()) {
            std::string oneLine = OneLineForLog(result.thinking, 2400);
            // AiClient already wrote [THINK] to gui.log through its progress callback.
            std::cout << "[THINK] " << oneLine << "\n";
        }
        std::string source = result.ok ? result.text : "";
        FileToolOutcome files = ExecuteFileTags(source, ToFileToolConfig(config_), LooksLikeFileRequest(text));
        if (!files.attempted && LooksLikeFileRequest(text)) {
            std::string command = InterpretFileRequest(text);
            if (!command.empty()) {
                files.attempted = true;
                std::cout << "[FILE] fallback from user request: " << command << "\n";
                Log(nullptr, "[FILE] fallback from user request: " + command);
                files.lines.push_back(ExecuteFileCommand(command, ToFileToolConfig(config_)));
            }
        }
        for (const std::string& line : files.lines) {
            std::cout << line << "\n";
            Log(nullptr, line);
        }
        if (Trim(source).empty() && files.attempted)
            source = files.ok ? "Done, senpai. I handled that file for you."
                              : "Senpai, that file operation was refused or failed.";

        if (result.ok) {
            std::string reply = source;
            std::string animation = CleanAnimationTag(reply);
            if (animation.empty()) animation = AnimationFromText(reply);
            if (!animation.empty()) {
                renderer_.PlayAnimation(animation);
                std::cout << "[animation] " << animation << "\n";
            }
            history_.AddAssistant(reply);
            std::cout << "Desiree (" << result.modeUsed << "): " << reply << "\n";
            speaker_.Speak(reply);
        } else {
            std::cout << "Desiree: Error: " << result.error << "\n";
            Log(nullptr, "ERROR: " + result.error);
        }
    }
    std::cout << "Goodbye, senpai.\n";
    return 0;
}

} // namespace ds
