#include "rfl/audio/signal_generator.hpp"

#include <algorithm>
#include <cmath>

namespace rfl::audio {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
}

void SignalGenerator::configure(
    uint32_t sample_rate,
    uint16_t channels,
    SignalType type,
    double frequency_hz,
    double level_dbfs) noexcept {
    sample_rate_ = std::max<uint32_t>(8000, sample_rate);
    channels_ = std::max<uint16_t>(1, channels);
    type_ = type;
    frequency_hz_ = std::clamp(frequency_hz, 40.0, 12000.0);
    const double clamped_db = std::clamp(level_dbfs, -90.0, -3.0);
    amplitude_ = std::pow(10.0, clamped_db / 20.0);
    reset();
}

void SignalGenerator::reset() noexcept {
    phase_ = 0.0;
    pulse_phase_ = 0.0;
    total_frames_ = 0;
}

void SignalGenerator::generate(float* dst, size_t frames) noexcept {
    if (dst == nullptr || frames == 0) {
        return;
    }

    if (type_ == SignalType::Silence) {
        std::fill_n(dst, frames * channels_, 0.0f);
        total_frames_ += frames;
        return;
    }

    const double sr = static_cast<double>(sample_rate_);
    const double base_inc = kTwoPi * frequency_hz_ / sr;

    for (size_t f = 0; f < frames; ++f) {
        double sample = 0.0;
        if (type_ == SignalType::Sine) {
            sample = std::sin(phase_) * amplitude_;
            phase_ += base_inc;
            if (phase_ >= kTwoPi) {
                phase_ -= kTwoPi;
            }
        } else {
            // Pleasant alternating two-note chime (A4 / C#5) with smooth Hann-like envelope every 1.0 s.
            const double t = pulse_phase_;
            const double note_freq = ((total_frames_ / sample_rate_) % 2 == 0) ? frequency_hz_ : (frequency_hz_ * 1.259921);
            const double inc = kTwoPi * note_freq / sr;

            double env = 0.0;
            if (t < 0.35) {
                const double x = t / 0.35;
                env = 0.5 * (1.0 - std::cos(kTwoPi * x));
            }
            sample = std::sin(phase_) * amplitude_ * env;
            phase_ += inc;
            if (phase_ >= kTwoPi) {
                phase_ -= kTwoPi;
            }
            pulse_phase_ += 1.0 / sr;
            if (pulse_phase_ >= 1.0) {
                pulse_phase_ -= 1.0;
            }
        }

        const auto fs = static_cast<float>(sample);
        for (uint16_t ch = 0; ch < channels_; ++ch) {
            dst[f * channels_ + ch] = fs;
        }
        ++total_frames_;
    }
}

} // namespace rfl::audio
