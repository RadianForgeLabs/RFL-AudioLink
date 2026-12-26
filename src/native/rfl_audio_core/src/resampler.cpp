#include "rfl/audio/resampler.hpp"

#include <algorithm>
#include <cmath>

namespace rfl::audio {

void StreamingResampler::configure(uint16_t channels, double base_ratio) noexcept {
    channels_ = std::clamp<uint16_t>(channels, 1, kMaxChannels);
    set_ratio(base_ratio);
    reset();
}

void StreamingResampler::reset() noexcept {
    phase_ = 0.0;
    primed_ = false;
    history_fill_ = 0;
    for (auto& frame : history_) {
        frame.fill(0.0f);
    }
}

void StreamingResampler::set_ratio(double ratio) noexcept {
    if (!std::isfinite(ratio) || ratio <= 0.0) {
        return;
    }
    ratio_ = std::clamp(ratio, 0.125, 8.0);
}

float StreamingResampler::hermite(float ym1, float y0, float y1, float y2, float frac) noexcept {
    // 4-point, 3rd-order Hermite (Catmull-Rom) interpolation.
    const float c0 = y0;
    const float c1 = 0.5f * (y1 - ym1);
    const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

size_t StreamingResampler::estimate_input_frames(size_t out_frames) const noexcept {
    return static_cast<size_t>(std::ceil(static_cast<double>(out_frames) * ratio_)) + 4;
}

size_t StreamingResampler::process(
    const float* in,
    size_t in_frames,
    size_t& in_consumed,
    float* out,
    size_t out_frames) noexcept {
    in_consumed = 0;
    if (in == nullptr || out == nullptr || out_frames == 0) {
        return 0;
    }

    auto load_frame = [&](size_t slot, const float* src) noexcept {
        for (uint16_t ch = 0; ch < channels_; ++ch) {
            history_[slot][ch] = src[ch];
        }
    };

    if (!primed_) {
        while (history_fill_ < 4 && in_consumed < in_frames) {
            const float* fptr = in + in_consumed * channels_;
            if (history_fill_ == 0) {
                // Duplicate first frame into h[0] and h[1] so output starts at exact sample 0.
                load_frame(0, fptr);
                load_frame(1, fptr);
                history_fill_ = 2;
            } else {
                load_frame(history_fill_, fptr);
                ++history_fill_;
            }
            ++in_consumed;
        }
        if (history_fill_ < 4) {
            return 0;
        }
        primed_ = true;
    }

    size_t out_produced = 0;
    while (out_produced < out_frames) {
        while (phase_ >= 1.0) {
            if (in_consumed >= in_frames) {
                return out_produced;
            }
            history_[0] = history_[1];
            history_[1] = history_[2];
            history_[2] = history_[3];
            load_frame(3, in + in_consumed * channels_);
            ++in_consumed;
            phase_ -= 1.0;
        }

        const float frac = static_cast<float>(phase_);
        float* dst = out + out_produced * channels_;
        for (uint16_t ch = 0; ch < channels_; ++ch) {
            dst[ch] = hermite(history_[0][ch], history_[1][ch], history_[2][ch], history_[3][ch], frac);
        }
        ++out_produced;
        phase_ += ratio_;
    }

    return out_produced;
}

} // namespace rfl::audio
