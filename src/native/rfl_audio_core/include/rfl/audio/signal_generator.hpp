#pragma once

#include <cstddef>
#include <cstdint>

namespace rfl::audio {

enum class SignalType : uint8_t {
    Silence = 0,
    Sine,
    GentlePulseChime
};

// Safe, phase-continuous interleaved stereo/multichannel test signal generator.
class SignalGenerator {
public:
    SignalGenerator() = default;

    void configure(uint32_t sample_rate, uint16_t channels, SignalType type, double frequency_hz = 440.0, double level_dbfs = -24.0) noexcept;
    void reset() noexcept;

    void generate(float* dst, size_t frames) noexcept;

private:
    uint32_t sample_rate_ = 48000;
    uint16_t channels_ = 2;
    SignalType type_ = SignalType::GentlePulseChime;
    double frequency_hz_ = 440.0;
    double amplitude_ = 0.063; // ~ -24 dBFS
    double phase_ = 0.0;
    double pulse_phase_ = 0.0;
    uint64_t total_frames_ = 0;
};

} // namespace rfl::audio
