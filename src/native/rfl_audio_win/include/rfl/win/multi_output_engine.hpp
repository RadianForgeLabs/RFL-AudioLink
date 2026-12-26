#pragma once

#include "rfl/audio/resampler.hpp"
#include "rfl/audio/signal_generator.hpp"
#include "rfl/audio/types.hpp"
#include "rfl/win/acoustic_calibrator.hpp"
#include "rfl/win/device_enumerator.hpp"
#include "rfl/win/endpoint_volume_watcher.hpp"
#include "rfl/win/output_pipeline.hpp"
#include "rfl/win/wasapi_capture.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rfl::win {

struct EngineOutputSelection {
    std::wstring endpoint_id;
    float volume = 1.0f;
    bool muted = false;
    double manual_delay_ms = 0.0;
};

struct EngineStartRequest {
    rfl::audio::EngineMode mode = rfl::audio::EngineMode::MirrorLoopback;
    std::wstring capture_endpoint_id; // Optional; used for IndependentSplit or endpoint loopback fallback
    std::vector<EngineOutputSelection> outputs;
    rfl::audio::SyncConfig sync_config{};
    bool prefer_audio_client3 = false;
    bool prefer_process_loopback = true;
    rfl::audio::SignalType test_signal = rfl::audio::SignalType::GentlePulseChime;
    double test_frequency_hz = 440.0;
    double test_level_dbfs = -24.0;
};

struct EngineStatusSnapshot {
    bool is_running = false;
    rfl::audio::EngineMode mode = rfl::audio::EngineMode::Idle;
    CaptureSourceKind capture_kind = CaptureSourceKind::EndpointLoopback;
    std::wstring default_endpoint_id;
    uint32_t engine_sample_rate = 48000;
    uint16_t engine_channels = 2;
    uint64_t capture_frames = 0;
    float master_volume = 1.0f;
    bool master_muted = false;
    bool os_volume_linked = false;
    std::string note;
    std::vector<rfl::audio::OutputMetrics> outputs;
};

class MultiOutputEngine {
public:
    static constexpr size_t kMaxOutputs = 8;

    MultiOutputEngine();
    ~MultiOutputEngine();

    MultiOutputEngine(const MultiOutputEngine&) = delete;
    MultiOutputEngine& operator=(const MultiOutputEngine&) = delete;

    std::vector<rfl::audio::DeviceEndpointInfo> list_devices(bool active_only = true, bool probe_client3 = false) const;

    bool start(const EngineStartRequest& request, std::string& error_out);
    void stop();

    // Dynamic updates while engine is running.
    bool set_output_volume(const std::wstring& endpoint_id, float volume);
    bool set_output_muted(const std::wstring& endpoint_id, bool muted);
    bool set_output_delay_ms(const std::wstring& endpoint_id, double delay_ms);
    void set_master_volume(float volume);
    void set_master_mute(bool muted);
    void set_sync_config(const rfl::audio::SyncConfig& sync_config);
    CalibrationReport run_auto_sync();

    // Hot add/remove outputs without stopping existing pipelines.
    bool add_output(const EngineOutputSelection& selection, std::string& error_out);
    bool remove_output(const std::wstring& endpoint_id);

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] float master_volume() const noexcept { return master_volume_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool master_muted() const noexcept {
        return master_muted_.load(std::memory_order_acquire) || os_master_muted_.load(std::memory_order_acquire);
    }
    EngineStatusSnapshot status() const;

private:
    void apply_master_gain() noexcept;
    void push_to_outputs(const float* interleaved_frames, size_t frames);
    void generator_loop(rfl::audio::SignalType signal_type, double frequency_hz, double level_dbfs);
    void handle_device_change(const DeviceChangeEvent& ev);

    DeviceEnumerator enumerator_;
    EndpointVolumeWatcher volume_watcher_;
    WasapiCapture capture_;

    mutable std::mutex pipelines_mutex_;
    std::vector<std::shared_ptr<OutputPipeline>> pipelines_;
    std::vector<float> mute_scratch_; // Protected by producer single-thread access (only capture OR generator active)
    rfl::audio::StreamingResampler capture_resampler_;
    std::vector<float> capture_fifo_;
    std::vector<float> capture_resampled_;
    size_t capture_fifo_frames_ = 0;
    uint32_t last_capture_sr_ = 0;

    std::atomic<bool> running_{false};
    std::atomic<bool> calibrating_{false};
    std::atomic<bool> stop_generator_{false};
    std::atomic<float> master_volume_{1.0f};
    std::atomic<bool> master_muted_{false};
    std::atomic<bool> os_master_muted_{false};
    std::atomic<rfl::audio::EngineMode> mode_{rfl::audio::EngineMode::Idle};
    std::atomic<uint32_t> engine_sample_rate_{48000};
    std::atomic<uint16_t> engine_channels_{2};
    std::atomic<uint64_t> generated_frames_{0};
    std::atomic<bool> prefer_client3_{false};

    rfl::audio::SyncConfig current_sync_config_{};
    std::wstring active_default_endpoint_id_;
    std::string status_note_;
    mutable std::mutex meta_mutex_;
    std::thread generator_thread_;
};

} // namespace rfl::win
