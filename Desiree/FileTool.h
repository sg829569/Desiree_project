#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace ds {

struct FileToolConfig {
    bool enabled = true;
    bool allowWrite = true;
    bool allowDelete = true;
    std::size_t readMaxBytes = 32768;
};

struct FileToolOutcome {
    bool attempted = false;
    bool ok = true;
    std::vector<std::string> lines;
};

// Machine facts and intent detection.
std::string DriveSpaceLine();
bool LooksLikeDriveQuestion(const std::string& text);
bool LooksLikeFileRequest(const std::string& text);

// Deterministic fallback for direct user requests such as "create a file at
// C:\x.txt with the text hello". Returns an executable /file command or "".
std::string InterpretFileRequest(const std::string& text);

// Executes [file:...] tags found in an AI reply. Recognised tags are removed
// from `reply` before it is shown, spoken or stored.
FileToolOutcome ExecuteFileTags(std::string& reply, const FileToolConfig& config, bool userRequested);

// Direct command runner used by the CLI /file command and tests.
// Example: "write path=C:\\tmp\\note.txt Hello from Desiree"
std::string ExecuteFileCommand(const std::string& command, const FileToolConfig& config);

} // namespace ds
