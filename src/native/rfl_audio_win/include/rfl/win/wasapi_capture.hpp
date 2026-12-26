#pragma once

#include "rfl/audio/types.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace rfl::win {

enum class CaptureSourceKind : uint8_t {
    ProcessExcludeLoopback = 0, // Win10 2004+/Win11 VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK excluding current PID
    EndpointLoopback            // Standard WASAPI loopback on a specific (or default) render endpoint
};

using CaptureAudioCallback = std::function<void(const float* interleaved_frames, size_t frames, const rfl::audio::AudioFormat& format)>;
using CaptureErrorCallback = std::function<void(uint32_t hresult, const std::string& message)>;

class WasapiCapture {
public:
    WasapiCapture() = default;
    ~WasapiCapture();

    WasapiCapture(const WasapiCapture&) = delete;
    WasapiCapture& operator=(const WasapiCapture&) = delete;

    // Starts capture. If source_kind == ProcessExcludeLoopback fails (older Windows or driver),
    // automatically falls back to EndpointLoopback on endpoint_id (or default render device).
    bool start(
        CaptureSourceKind preferred_kind,
        const std::wstring& endpoint_id,
        uint32_t preferred_sample_rate,
        uint16_t preferred_channels,
        CaptureAudioCallback on_audio,
        CaptureErrorCallback on_error);

    void stop();

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] CaptureSourceKind active_kind() const noexcept { return active_kind_.load(std::memory_order_acquire); }
    [[nodiscard]] rfl::audio::AudioFormat format() const noexcept { return active_format_; }
    [[nodiscard]] uint64_t frames_captured() const noexcept { return frames_captured_.load(std::memory_order_relaxed); }

private:
    void run_thread(
        CaptureSourceKind preferred_kind,
        std::wstring endpoint_id,
        uint32_t preferred_sample_rate,
        uint16_t preferred_channels,
        CaptureAudioCallback on_audio,
        CaptureErrorCallback on_error);

    bool run_process_loopback(
        uint32_t sample_rate,
        uint16_t channels,
        const CaptureAudioCallback& on_audio,
        const CaptureErrorCallback& on_error,
        uint32_t& out_hr,
        std::string& out_error);

    bool run_endpoint_loopback(
        const std::wstring& endpoint_id,
        const CaptureAudioCallback& on_audio,
        const CaptureErrorCallback& on_error,
        uint32_t& out_hr,
        std::string& out_error);

    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> running_{false};
    std::atomic<CaptureSourceKind> active_kind_{CaptureSourceKind::EndpointLoopback};
    std::atomic<uint64_t> frames_captured_{0};
    rfl::audio::AudioFormat active_format_{};
    void* stop_event_ = nullptr; // HANDLE
    std::thread worker_;
};

} // namespace rfl::win
