#pragma once

#include "rfl/audio/delay_line.hpp"
#include "rfl/audio/resampler.hpp"
#include "rfl/audio/ring_buffer.hpp"
#include "rfl/audio/sync_controller.hpp"
#include "rfl/audio/types.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace rfl::win {

struct OutputPipelineConfig {
    std::wstring endpoint_id;
    std::wstring friendly_name;
    rfl::audio::TransportType transport = rfl::audio::TransportType::Unknown;
    uint32_t input_sample_rate = 48000;
    uint16_t input_channels = 2;
    float initial_volume = 1.0f;
    bool initial_muted = false;
    double initial_delay_ms = 0.0;
    bool skip_render_for_default_mirror = false;
    bool prefer_audio_client3 = false; // Safer false for BT Classic; true can be tested for low-latency endpoints
    rfl::audio::SyncConfig sync_config{};
};

// Fully independent per-device WASAPI output pipeline.
// Owns its own lock-free ring buffer, resampler, delay line, sync controller,
// WASAPI client, and reconnect state machine. Failure here never impacts siblings.
class OutputPipeline {
public:
    explicit OutputPipeline(const OutputPipelineConfig& config);
    ~OutputPipeline();

    OutputPipeline(const OutputPipeline&) = delete;
    OutputPipeline& operator=(const OutputPipeline&) = delete;

    void start();
    void stop();
    void trigger_reconnect_now() noexcept;

    // Producer-side push (lock-free, zero allocations). Called from capture/generator thread.
    void push_audio(const float* interleaved_frames, size_t frames) noexcept;

    // Thread-safe runtime controls (no lock contention with audio thread).
    void set_volume(float volume) noexcept;
    void set_master_gain(float gain) noexcept;
    void set_muted(bool muted) noexcept;
    void set_delay_ms(double delay_ms) noexcept;
    void set_sync_config(const rfl::audio::SyncConfig& sync_config) noexcept;

    [[nodiscard]] const std::wstring& endpoint_id() const noexcept { return config_.endpoint_id; }
    [[nodiscard]] rfl::audio::OutputMetrics snapshot() const;

private:
    void worker_loop();
    bool run_session(bool& fatal_skip_reconnect);
    void set_error(uint32_t hr, const std::string& message);
    void set_state(rfl::audio::PipelineState state) noexcept {
        state_.store(state, std::memory_order_release);
    }

    OutputPipelineConfig config_;
    rfl::audio::SpscRingBuffer ring_;
    rfl::audio::StreamingResampler resampler_;
    rfl::audio::DelayLine delay_line_;
    rfl::audio::SyncController sync_controller_;

    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> reconnect_nudge_{false};
    void* wake_event_ = nullptr; // HANDLE
    std::thread worker_;

    std::atomic<rfl::audio::PipelineState> state_{rfl::audio::PipelineState::Idle};
    std::atomic<float> volume_{1.0f};
    std::atomic<float> master_gain_{1.0f};
    std::atomic<bool> muted_{false};
    std::atomic<double> manual_delay_ms_{0.0};
    std::atomic<bool> sync_dirty_{false};
    std::mutex sync_mutex_;
    rfl::audio::SyncConfig pending_sync_{};

    // Telemetry snapshot atomics
    std::atomic<uint32_t> active_sample_rate_{0};
    std::atomic<uint16_t> active_channels_{0};
    std::atomic<bool> used_client3_{false};
    std::atomic<float> peak_linear_{0.0f};
    std::atomic<double> buffer_fill_ms_{0.0};
    std::atomic<double> effective_target_ms_{60.0};
    std::atomic<double> stack_latency_ms_{0.0};
    std::atomic<double> device_period_ms_{0.0};
    std::atomic<double> resample_ratio_{1.0};
    std::atomic<double> drift_ppm_{0.0};
    std::atomic<uint64_t> frames_written_{0};
    std::atomic<uint64_t> underrun_events_{0};
    std::atomic<uint64_t> overrun_events_{0};
    std::atomic<uint64_t> reprime_events_{0};
    std::atomic<uint32_t> reconnect_attempts_{0};
    std::atomic<uint32_t> last_hresult_{0};

    mutable std::mutex error_mutex_;
    std::string last_error_;
};

} // namespace rfl::win
