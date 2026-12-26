#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rfl::win {

struct CalibrationDeviceResult {
    std::wstring endpoint_id;
    std::wstring friendly_name;
    bool detected = false;
    double measured_latency_ms = 0.0;
    double applied_delay_ms = 0.0;
    double snr = 0.0;
    std::string note;
};

struct CalibrationReport {
    bool ok = false;
    std::string message;
    std::vector<CalibrationDeviceResult> results;
};

// Acoustic time-difference-of-arrival (TDOA) latency calibrator.
// Plays a short Hann-windowed log sine chirp (800 Hz -> 4500 Hz) sequentially through
// each active output pipeline, captures via the default Windows microphone, and locates
// each headset's exact acoustic arrival time via normalized matched-filter cross-correlation.
class AcousticCalibrator {
public:
    static constexpr uint32_t kSampleRate = 48000;
    static constexpr size_t kChirpFrames = 2880; // 60 ms at 48 kHz

    // Generates the interleaved stereo chirp probe (800 Hz -> 4500 Hz, -15 dBFS).
    static std::vector<float> build_chirp_stereo(double level_dbfs = -15.0);

    // Generates mono template matching build_chirp_stereo() for cross-correlation.
    static std::vector<float> build_chirp_mono();

    // Captures mono float32 audio from the default Windows microphone for `duration_ms`.
    // Returns false and populates `error_out` if mic is unavailable or permission is denied.
    static bool record_default_mic(
        uint32_t duration_ms,
        std::vector<float>& mono_out,
        uint32_t& actual_sample_rate,
        std::string& error_out);

    // Finds peak arrival offset (in milliseconds) of `template_mono` inside `recorded_mono`.
    // Returns SNR = peak_corr / rms_noise_corr.
    static bool find_chirp_arrival_ms(
        const std::vector<float>& recorded_mono,
        uint32_t recorded_sr,
        const std::vector<float>& template_mono,
        uint32_t template_sr,
        double search_start_ms,
        double search_end_ms,
        double& arrival_ms_out,
        double& snr_out);
};

} // namespace rfl::win
