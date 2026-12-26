#include "rfl/audio/delay_line.hpp"

#include <algorithm>
#include <cmath>

namespace rfl::audio {

void DelayLine::configure(uint32_t sample_rate, uint16_t channels, double max_delay_ms) {
    sample_rate_ = std::max<uint32_t>(8000, sample_rate);
    channels_ = std::max<uint16_t>(1, channels);
    const double clamped_ms = std::clamp(max_delay_ms, 0.0, 5000.0);
    max_delay_frames_ = static_cast<size_t>(std::ceil((clamped_ms * static_cast<double>(sample_rate_)) / 1000.0));
    capacity_frames_ = std::max<size_t>(1, max_delay_frames_ + 1);
    fade_total_ = std::max<size_t>(1, static_cast<size_t>(sample_rate_ * 0.015)); // 15 ms crossfade
    buffer_.assign(capacity_frames_ * channels_, 0.0f);
    reset();
}

void DelayLine::reset() noexcept {
    std::fill(buffer_.begin(), buffer_.end(), 0.0f);
    write_pos_ = 0;
    current_delay_frames_ = target_delay_frames_;
    fade_remaining_ = 0;
}

void DelayLine::set_delay_ms(double delay_ms) noexcept {
    const size_t new_delay = std::min(
        max_delay_frames_,
        static_cast<size_t>(std::llround((std::max(0.0, delay_ms) * static_cast<double>(sample_rate_)) / 1000.0)));
    if (new_delay != target_delay_frames_) {
        if (fade_remaining_ == 0) {
            current_delay_frames_ = target_delay_frames_;
        }
        target_delay_frames_ = new_delay;
        fade_remaining_ = fade_total_;
    }
}

double DelayLine::delay_ms() const noexcept {
    return sample_rate_ > 0
        ? (static_cast<double>(target_delay_frames_) * 1000.0) / static_cast<double>(sample_rate_)
        : 0.0;
}

void DelayLine::process(const float* src, float* dst, size_t frames) noexcept {
    if (src == nullptr || dst == nullptr || frames == 0 || capacity_frames_ == 0) {
        return;
    }

    // Fast bypass when settled at 0 ms delay.
    if (target_delay_frames_ == 0 && fade_remaining_ == 0) {
        for (size_t f = 0; f < frames; ++f) {
            float* wptr = buffer_.data() + write_pos_ * channels_;
            const float* sptr = src + f * channels_;
            float* dptr = dst + f * channels_;
            for (uint16_t ch = 0; ch < channels_; ++ch) {
                const float s = sptr[ch];
                wptr[ch] = s;
                dptr[ch] = s;
            }
            if (++write_pos_ >= capacity_frames_) {
                write_pos_ = 0;
            }
        }
        return;
    }

    for (size_t f = 0; f < frames; ++f) {
        const float* sptr = src + f * channels_;
        float* wptr = buffer_.data() + write_pos_ * channels_;
        for (uint16_t ch = 0; ch < channels_; ++ch) {
            wptr[ch] = sptr[ch];
        }

        const size_t new_pos = (write_pos_ + capacity_frames_ - target_delay_frames_) % capacity_frames_;
        const float* new_ptr = buffer_.data() + new_pos * channels_;
        float* dptr = dst + f * channels_;

        if (fade_remaining_ > 0) {
            const size_t old_pos = (write_pos_ + capacity_frames_ - current_delay_frames_) % capacity_frames_;
            const float* old_ptr = buffer_.data() + old_pos * channels_;
            const float alpha = 1.0f - static_cast<float>(fade_remaining_) / static_cast<float>(fade_total_);
            for (uint16_t ch = 0; ch < channels_; ++ch) {
                dptr[ch] = old_ptr[ch] * (1.0f - alpha) + new_ptr[ch] * alpha;
            }
            --fade_remaining_;
            if (fade_remaining_ == 0) {
                current_delay_frames_ = target_delay_frames_;
            }
        } else {
            for (uint16_t ch = 0; ch < channels_; ++ch) {
                dptr[ch] = new_ptr[ch];
            }
        }

        if (++write_pos_ >= capacity_frames_) {
            write_pos_ = 0;
        }
    }
}

} // namespace rfl::audio
