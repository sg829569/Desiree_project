#pragma once
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include "Config.h"

namespace ds {

// SAPI5 voice output. Speech happens on its own COM thread, so the GUI never blocks.
class Speaker {
public:
    ~Speaker();
    void Start(const Config& config);
    void Speak(const std::string& text);
    void Shutdown();
    void SetEnabled(bool enabled);
    std::string VoiceName() const {
        std::lock_guard<std::mutex> lock(nameMutex_);
        return voiceName_;
    }

    // Approximate speaking state/energy used by the renderer for talk motion.
    bool IsSpeaking() const { return speaking_.load(); }
    float SpeechActivity() const;

private:
    void Run();

    Config config_;
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<std::string> queue_;
    bool stop_ = false;
    bool enabled_ = true;
    mutable std::mutex nameMutex_;
    std::string voiceName_;
    std::atomic<bool> speaking_{ false };
    std::atomic<long long> speakStartMs_{ 0 };
    std::atomic<float> speakSeconds_{ 0.0f };
};

} // namespace ds
