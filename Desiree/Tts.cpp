#include "Tts.h"
#include "Util.h"
#include <windows.h>
#include <sapi.h>
#include <algorithm>
#include <cmath>
#include <vector>

#pragma comment(lib, "sapi.lib")

namespace ds {

Speaker::~Speaker() { Shutdown(); }

void Speaker::Start(const Config& config) {
    config_ = config;
    enabled_ = config.ttsEnabled;
    if (worker_.joinable()) return;
    stop_ = false;
    worker_ = std::thread([this] { Run(); });
}

void Speaker::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void Speaker::SetEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
    if (!enabled) {
        while (!queue_.empty()) queue_.pop();
    }
}

float Speaker::SpeechActivity() const {
    if (!speaking_.load()) return 0.0f;
    long long start = speakStartMs_.load();
    float seconds = speakSeconds_.load();
    long long now = static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    float elapsed = std::max(0.0f, static_cast<float>(now - start) / 1000.0f);
    float envelope = seconds > 0.0f
        ? std::sin(3.14159265f * std::min(1.0f, elapsed / seconds))
        : 1.0f;
    float syllable = 0.5f + 0.5f * std::sin(elapsed * 11.5f);
    return std::max(0.0f, std::min(1.0f, 0.12f + 0.88f * syllable * std::max(0.0f, envelope)));
}

void Speaker::Speak(const std::string& text) {
    if (Trim(text).empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!enabled_ || stop_) return;
        queue_.push(text);
    }
    cv_.notify_one();
}

static std::string TokenString(ISpObjectToken* token, const wchar_t* valueName) {
    if (!token) return "";
    WCHAR* value = nullptr;
    if (FAILED(token->GetStringValue(valueName, &value)) || !value) {
        value = nullptr;
        if (FAILED(token->GetStringValue(nullptr, &value)) || !value) return "";
    }
    std::string result = WideToUtf8(value);
    CoTaskMemFree(value);
    return result;
}

void Speaker::Run() {
    CoInitialize(nullptr);
    {
        ISpVoice* voice = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice))) {
            ISpObjectTokenCategory* category = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL,
                                           IID_ISpObjectTokenCategory, (void**)&category))) {
                if (SUCCEEDED(category->SetId(SPCAT_VOICES, FALSE))) {
                    IEnumSpObjectTokens* tokens = nullptr;
                    if (SUCCEEDED(category->EnumTokens(nullptr, nullptr, &tokens))) {
                        ULONG count = 0;
                        tokens->GetCount(&count);
                        ISpObjectToken* chosen = nullptr;
                        std::vector<ISpObjectToken*> candidates;
                        std::vector<std::string> names;
                        std::string wanted = StringToLower(config_.ttsVoiceContains);
                        for (ULONG i = 0; i < count; ++i) {
                            ISpObjectToken* token = nullptr;
                            if (FAILED(tokens->Item(i, &token))) continue;
                            candidates.push_back(token);
                            names.push_back(TokenString(token, L"FriendlyName"));
                        }
                        auto choose = [&](const std::string& needle) -> ISpObjectToken* {
                            if (needle.empty()) return nullptr;
                            for (size_t i = 0; i < candidates.size(); ++i) {
                                if (StringToLower(names[i]).find(needle) != std::string::npos)
                                    return candidates[i];
                            }
                            return nullptr;
                        };
                        if (!wanted.empty()) chosen = choose(wanted);
                        if (!chosen && (wanted.empty() || wanted.find("katja") != std::string::npos))
                            chosen = choose("katja");
                        if (!chosen && (wanted.find("hedda") != std::string::npos ||
                                        wanted.find("german") != std::string::npos))
                            chosen = choose("hedda");

                        {
                            std::lock_guard<std::mutex> lock(nameMutex_);
                            if (chosen) {
                                voiceName_ = TokenString(chosen, L"FriendlyName");
                                voice->SetVoice(chosen);
                            } else {
                                voiceName_ = "SAPI default voice (requested voice not found)";
                            }
                            OutputDebugStringA(("TTS voice selected: " + voiceName_ + "\n").c_str());
                        }
                        for (ISpObjectToken* token : candidates) {
                            if (token != chosen) token->Release();
                        }
                        if (chosen) chosen->Release();
                        tokens->Release();
                    }
                }
                category->Release();
            }

            int rate = static_cast<int>(std::max(-10, std::min(10, (config_.ttsRate - 170) / 30)));
            voice->SetRate(rate);
            voice->SetVolume(100);

            while (true) {
                std::string text;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
                    if (stop_ && queue_.empty()) break;
                    text = queue_.front();
                    queue_.pop();
                }
                if (!enabled_ || text.empty()) continue;
                std::wstring wide = Utf8ToWide(text);
                size_t words = 1 + static_cast<size_t>(std::count(text.begin(), text.end(), ' '));
                float estimate = std::max(1.2f, std::min(45.0f, 1.2f + static_cast<float>(words) * 0.36f));
                speakStartMs_ = static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count());
                speakSeconds_ = estimate;
                speaking_ = true;
                voice->Speak(wide.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
                voice->WaitUntilDone(60000);
                speaking_ = false;
            }
            voice->Release();
        }
    }
    CoUninitialize();
}

} // namespace ds
