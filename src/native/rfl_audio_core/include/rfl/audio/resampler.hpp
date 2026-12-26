#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace rfl::audio {

// Allocation-free streaming multichannel cubic Hermite (Catmull-Rom) resampler.
// Supports up to 8 interleaved channels and continuous dynamic ratio adjustments
// for sample-rate conversion and clock drift compensation.
class StreamingResampler {
public:
    static constexpr uint16_t kMaxChannels = 8;

    StreamingResampler() = default;

    void configure(uint16_t channels, double base_ratio) noexcept;
    void reset() noexcept;

    // ratio = input_sample_rate / output_sample_rate
    void set_ratio(double ratio) noexcept;
    [[nodiscard]] double ratio() const noexcept { return ratio_; }
    [[nodiscard]] uint16_t channels() const noexcept { return channels_; }

    // Processes interleaved float input into interleaved float output.
    // Returns number of output frames written. `in_consumed` receives exact input frames consumed.
    size_t process(
        const float* in,
        size_t in_frames,
        size_t& in_consumed,
        float* out,
        size_t out_frames) noexcept;

    // Estimates input frames needed to produce `out_frames`.
    [[nodiscard]] size_t estimate_input_frames(size_t out_frames) const noexcept;

private:
    static float hermite(float ym1, float y0, float y1, float y2, float frac) noexcept;

    uint16_t channels_ = 2;
    double ratio_ = 1.0;
    double phase_ = 0.0; // fractional position in [0, 1) between history_[1] and history_[2]
    bool primed_ = false;
    // 4-frame sliding history window: h[0]=xm1, h[1]=x0, h[2]=x1, h[3]=x2
    std::array<std::array<float, kMaxChannels>, 4> history_{};
    size_t history_fill_ = 0;
};

} // namespace rfl::audio
