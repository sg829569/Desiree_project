#pragma once
#include <functional>
#include <string>
#include <vector>
#include "Config.h"
#include "History.h"

namespace ds {

enum class Mode { Auto, Online, Offline, OpenCode };

struct AiResult {
    bool ok = false;
    std::string text;
    std::string error;
    std::string modeUsed;
    std::string thinking; // provider reasoning/"thinking" when the backend exposes it
};

struct WeatherResult {
    bool ok = false;
    std::string text;
};

class AiClient {
public:
    using ProgressFn = std::function<void(const std::string& event)>;
    explicit AiClient(Config config, ProgressFn progress = {})
        : config_(std::move(config)), progress_(std::move(progress)) {}

    static Mode ParseMode(const std::string& value);
    static std::string ModeName(Mode mode);

    bool InternetAvailable(std::string* detail = nullptr) const;

    // imagePng is attached to the final user message when non-empty.
    AiResult Ask(const std::vector<Message>& history,
                 const std::vector<uint8_t>& imagePng = {},
                 const std::string& modeOverride = "") const;

    static WeatherResult FetchWeather();
    static bool ContainsGerman(const std::string& text);
    static std::string StripGerman(const std::string& text);

private:
    Config config_;
    ProgressFn progress_;
    void Emit(const std::string& event) const { if (progress_) progress_(event); }
    AiResult AskOnline(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const;
    AiResult AskOffline(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const;
    AiResult AskOpenCode(const std::vector<Message>& history, const std::vector<uint8_t>& imagePng) const;
};

} // namespace ds
