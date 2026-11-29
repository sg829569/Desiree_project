#pragma once
#include <string>
#include <vector>
#include "Util.h"

namespace ds {

struct Message {
    std::string role;    // system | user | assistant
    std::string content;
    std::vector<uint8_t> imagePng; // optional, never written to disk
};

class History {
public:
    void Init(std::string persona, std::wstring path, int limit, std::wstring legacyPath = L"");

    bool Load();
    bool Save();
    void Clear();

    void AddUser(const std::string& text, std::vector<uint8_t> imagePng = {});
    void AddAssistant(const std::string& text);

    const std::vector<Message>& Items() const { return items; }
    const std::string& Persona() const { return persona; }
    const std::wstring& Path() const { return path; }

private:
    std::string persona;
    std::wstring path;
    std::wstring legacyPath;
    int limit = 60;
    std::vector<Message> items;

    void Reset();
    static bool IsJunkAssistant(const std::string& text);
};

} // namespace ds
