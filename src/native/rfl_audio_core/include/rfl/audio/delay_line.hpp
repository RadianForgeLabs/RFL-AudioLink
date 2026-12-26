#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rfl::audio {

// Preallocated multichannel circular delay line (0 to max_delay_ms) with
// click-free linear crossfade when target delay changes at runtime.
class DelayLine {
public:
    DelayLine() = default;

    // Call while audio thread is stopped.
    void configure(uint32_t sample_rate, uint16_t channels, double max_delay_ms = 1000.0);
    void reset() noexcept;

    // Safe to update dynamically from the audio thread or via atomic handoff.
    void set_delay_ms(double delay_ms) noexcept;
    [[nodiscard]] double delay_ms() const noexcept;
    [[nodiscard]] size_t delay_frames() const noexcept { return target_delay_frames_; }
    [[nodiscard]] size_t max_delay_frames() const noexcept { return max_delay_frames_; }

    // Processes interleaved float frames in-place or src -> dst.
    void process(const float* src, float* dst, size_t frames) noexcept;

private:
    uint32_t sample_rate_ = 48000;
    uint16_t channels_ = 2;
    size_t max_delay_frames_ = 0;
    size_t capacity_frames_ = 0;
    size_t write_pos_ = 0;
    size_t current_delay_frames_ = 0;
    size_t target_delay_frames_ = 0;
    size_t fade_remaining_ = 0;
    size_t fade_total_ = 0;
    std::vector<float> buffer_;
};

} // namespace rfl::audio
