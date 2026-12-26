#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace rfl::audio {

enum class SampleFormat : uint8_t {
    Unknown = 0,
    Pcm16,
    Pcm24Packed,
    Pcm24In32,
    Pcm32,
    Float32
};

enum class TransportType : uint8_t {
    Unknown = 0,
    BluetoothClassicA2dp,
    BluetoothHandsFree,
    BluetoothLeAudio,
    WiredOrIntegrated,
    UsbAudio,
    Virtual
};

enum class EngineMode : uint8_t {
    Idle = 0,
    MirrorLoopback,
    IndependentSplit,
    TestTone
};

enum class PipelineState : uint8_t {
    Idle = 0,
    Starting,
    Running,
    SkippedDefaultMirror,
    Reconnecting,
    Error,
    Stopped
};

struct AudioFormat {
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    SampleFormat sample_format = SampleFormat::Unknown;
    uint16_t bytes_per_sample = 0;
    uint16_t block_align = 0;
    uint16_t valid_bits_per_sample = 0;

    [[nodiscard]] bool is_valid() const noexcept {
        return sample_rate > 0 && channels > 0 && sample_format != SampleFormat::Unknown && block_align > 0;
    }

    [[nodiscard]] double frames_to_ms(uint64_t frames) const noexcept {
        return sample_rate > 0 ? (static_cast<double>(frames) * 1000.0) / static_cast<double>(sample_rate) : 0.0;
    }

    [[nodiscard]] uint64_t ms_to_frames(double ms) const noexcept {
        return (sample_rate > 0 && ms > 0.0)
            ? static_cast<uint64_t>((ms * static_cast<double>(sample_rate)) / 1000.0 + 0.5)
            : 0;
    }
};

struct SyncConfig {
    double target_buffer_ms = 60.0;
    double min_buffer_ms = 12.0;
    double max_buffer_ms = 180.0;
    double max_drift_ppm = 3000.0;
    double kp = 0.000015;
    double ki = 0.0000005;
    bool enable_drift_compensation = true;
};

struct DeviceEndpointInfo {
    std::wstring id;
    std::wstring friendly_name;
    std::wstring description;
    std::wstring interface_name;
    std::wstring enumerator_name;
    std::wstring pnp_instance_id;
    std::wstring bluetooth_address;
    TransportType transport = TransportType::Unknown;
    bool is_bluetooth = false;
    bool is_active = false;
    bool is_default_console = false;
    bool is_default_multimedia = false;
    bool is_default_communications = false;
    bool supports_audio_client3 = false;
    uint32_t min_period_frames = 0;
    uint32_t fundamental_period_frames = 0;
    uint32_t default_period_frames = 0;
    uint32_t max_period_frames = 0;
    int32_t battery_percent = -1; // -1 means unavailable / not reported by driver
    AudioFormat mix_format{};
};

struct OutputMetrics {
    std::wstring endpoint_id;
    std::wstring friendly_name;
    TransportType transport = TransportType::Unknown;
    PipelineState state = PipelineState::Idle;
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    bool used_audio_client3 = false;
    bool is_muted = false;
    float volume = 1.0f;
    float peak_linear = 0.0f;
    double manual_delay_ms = 0.0;
    double current_buffer_fill_ms = 0.0;
    double target_buffer_ms = 0.0;
    double stack_latency_ms = 0.0;
    double device_period_ms = 0.0;
    double estimated_total_latency_ms = 0.0;
    double resample_ratio = 1.0;
    double drift_ppm = 0.0;
    uint64_t frames_written = 0;
    uint64_t underrun_events = 0;
    uint64_t overrun_events = 0;
    uint64_t dropped_frames = 0;
    uint64_t reprime_events = 0;
    uint32_t reconnect_attempts = 0;
    uint32_t last_hresult = 0;
    std::string last_error;
};

constexpr std::string_view to_string(SampleFormat fmt) noexcept {
    switch (fmt) {
        case SampleFormat::Pcm16: return "PCM16";
        case SampleFormat::Pcm24Packed: return "PCM24";
        case SampleFormat::Pcm24In32: return "PCM24_IN_32";
        case SampleFormat::Pcm32: return "PCM32";
        case SampleFormat::Float32: return "FLOAT32";
        default: return "UNKNOWN";
    }
}

constexpr std::string_view to_string(TransportType type) noexcept {
    switch (type) {
        case TransportType::BluetoothClassicA2dp: return "BluetoothClassicA2DP";
        case TransportType::BluetoothHandsFree: return "BluetoothHandsFree";
        case TransportType::BluetoothLeAudio: return "BluetoothLEAudio";
        case TransportType::WiredOrIntegrated: return "WiredOrIntegrated";
        case TransportType::UsbAudio: return "UsbAudio";
        case TransportType::Virtual: return "Virtual";
        default: return "Unknown";
    }
}

constexpr std::string_view to_string(EngineMode mode) noexcept {
    switch (mode) {
        case EngineMode::MirrorLoopback: return "MirrorLoopback";
        case EngineMode::IndependentSplit: return "IndependentSplit";
        case EngineMode::TestTone: return "TestTone";
        default: return "Idle";
    }
}

constexpr std::string_view to_string(PipelineState state) noexcept {
    switch (state) {
        case PipelineState::Starting: return "Starting";
        case PipelineState::Running: return "Running";
        case PipelineState::SkippedDefaultMirror: return "SkippedDefaultMirror";
        case PipelineState::Reconnecting: return "Reconnecting";
        case PipelineState::Error: return "Error";
        case PipelineState::Stopped: return "Stopped";
        default: return "Idle";
    }
}

} // namespace rfl::audio
