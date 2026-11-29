#include "App.h"
#include "Util.h"
#include <windows.h>
#include <iostream>
#include <cstdio>
#include <string>

namespace {

bool WantsConsole(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = ds::StringToLower(ds::WideToUtf8(argv[i]));
        if (arg == "--cli" || arg == "-cli" || arg == "-c" ||
            arg == "--dump-vrm" || arg == "--vrm-info" ||
            arg == "--help" || arg == "-h" || arg == "/?") return true;
    }
    return false;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    // This is a console-subsystem executable so terminal mode behaves like any other CLI.
    // In GUI mode, detach from the console so the user only sees the application window.
    if (!WantsConsole(argc, argv) && GetConsoleWindow()) FreeConsole();

    bool cli = false;
    bool noTts = false;
    std::string mode;
    std::string anim;
    bool fallback = false;
    bool desktop = false;
    std::wstring vrm;
    std::wstring dumpVrm;

    for (int i = 1; i < argc; ++i) {
        std::string arg = ds::StringToLower(ds::WideToUtf8(argv[i]));
        auto next = [&](std::wstring& target) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "Missing value after " << ds::WideToUtf8(argv[i]) << "\n";
                return false;
            }
            target = argv[++i];
            return true;
        };
        if (arg == "--cli" || arg == "-cli" || arg == "-c") cli = true;
        else if (arg == "--gui" || arg == "-gui") cli = false;
        else if (arg == "--online") mode = "online";
        else if (arg == "--offline") mode = "offline";
        else if (arg == "--opencode" || arg == "--code") mode = "opencode";
        else if (arg == "--auto") mode = "auto";
        else if (arg == "--vrm") { if (!next(vrm)) return 2; }
        else if (arg == "--anim") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value after " << ds::WideToUtf8(argv[i]) << "\n";
                return 2;
            }
            anim = ds::WideToUtf8(argv[++i]);
        }
        else if (arg == "--dump-vrm" || arg == "--vrm-info") { if (!next(dumpVrm)) return 2; cli = true; }
        else if (arg == "--no-tts") noTts = true;
        else if (arg == "--fallback" || arg == "--win32-controls") fallback = true;
        else if (arg == "--desktop" || arg == "-desktop") desktop = true;
        else if (arg == "--help" || arg == "-h" || arg == "/?") {
            std::cout << "Desiree AI Core Hub (C++)\n\n"
                      << "  Desiree.exe                       Launch the GUI\n"
                      << "  Desiree.exe --cli                 Terminal chat mode\n"
                      << "  Desiree.exe --cli --online        Force online API\n"
                      << "  Desiree.exe --cli --offline       Force local Ollama\n"
                      << "  Desiree.exe --cli --opencode      Force the OpenCode HTTP backend\n"
                      << "  Desiree.exe --cli --auto          Detect internet, choose automatically\n"
                      << "  Desiree.exe --vrm <file.vrm>      Open a VRM in the GUI\n"
                      << "  Desiree.exe --anim <clip>         Start the GUI playing idle|wave|nod|happy|think|shy|dance\n"
                      << "  Desiree.exe --fallback            Start with the Win32 toolbar/controls instead of ImGui\n"
                      << "  Desiree.exe --desktop             Start the GUI as a transparent viewport over the desktop\n"
                      << "  Desiree.exe --cli --vrm <file>    Inspect a VRM in terminal mode\n"
                      << "  Desiree.exe --dump-vrm <file>     Print VRM metadata and exit\n"
                      << "  Desiree.exe --cli --no-tts        Terminal mode without speech\n";
            return 0;
        } else {
            std::cerr << "Unknown argument: " << ds::WideToUtf8(argv[i]) << "\n";
        }
    }

    ds::App app;
    if (cli || !dumpVrm.empty()) return app.RunCli(vrm, mode, noTts, dumpVrm);
    return app.RunGui(GetModuleHandle(nullptr), SW_SHOW, vrm, mode, anim, fallback, desktop);
}
