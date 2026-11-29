#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace ds {

std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);

bool ReadFileText(const std::wstring& path, std::string& out);
bool WriteFileTextAtomic(const std::wstring& path, const std::string& contents, std::string* error = nullptr);
bool FileExists(const std::wstring& path);
std::wstring ExeDirectory();
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);
std::wstring FindUpward(const std::wstring& startDirectory, const std::wstring& fileName, int maxLevels = 6);

std::string Base64Encode(const std::vector<uint8_t>& bytes);
std::string StringToLower(std::string text);
std::string Trim(const std::string& text);
std::string ReplaceAll(std::string text, const std::string& from, const std::string& to);
std::string CurrentTimeString();
std::string NowStamp();

// Returns PNG bytes for the whole virtual desktop, downscaled to maxWidth (0 = no scaling).
std::vector<uint8_t> CaptureDesktopPng(int maxWidth = 1280, std::string* error = nullptr);
bool SaveBytes(const std::wstring& path, const std::vector<uint8_t>& bytes);

// Minimal PNG encoder (stored DEFLATE blocks, no zlib dependency).
std::vector<uint8_t> EncodePng(const std::vector<uint8_t>& rgba, int width, int height);

} // namespace ds
