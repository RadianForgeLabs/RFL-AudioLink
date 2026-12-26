#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rfl::audio {

// Wait-free single-producer, single-consumer ring buffer for interleaved float audio frames.
// Zero allocations after configure(). Suitable for real-time audio threads.
class SpscRingBuffer {
public:
    SpscRingBuffer() = default;

    explicit SpscRingBuffer(size_t min_capacity_frames, size_t channels) {
        configure(min_capacity_frames, channels);
    }

    // Not thread-safe; call only while producer and consumer threads are stopped.
    void configure(size_t min_capacity_frames, size_t channels) {
        channels_ = std::max<size_t>(1, channels);
        size_t cap = 1;
        while (cap < std::max<size_t>(2, min_capacity_frames)) {
            cap <<= 1;
        }
        capacity_frames_ = cap;
        mask_ = cap - 1;
        buffer_.assign(capacity_frames_ * channels_, 0.0f);
        reset();
    }

    // Safe to call when only resetting logically from consumer or stopped state.
    void reset() noexcept {
        write_index_.store(0, std::memory_order_relaxed);
        read_index_.store(0, std::memory_order_relaxed);
        dropped_frames_.store(0, std::memory_order_relaxed);
        underrun_frames_.store(0, std::memory_order_relaxed);
    }

    // Discards all buffered frames from the consumer side.
    void clear_from_consumer() noexcept {
        const size_t w = write_index_.load(std::memory_order_acquire);
        read_index_.store(w, std::memory_order_release);
    }

    [[nodiscard]] size_t capacity_frames() const noexcept { return capacity_frames_; }
    [[nodiscard]] size_t channels() const noexcept { return channels_; }

    [[nodiscard]] size_t available_read() const noexcept {
        const size_t w = write_index_.load(std::memory_order_acquire);
        const size_t r = read_index_.load(std::memory_order_relaxed);
        return w - r;
    }

    [[nodiscard]] size_t available_write() const noexcept {
        const size_t w = write_index_.load(std::memory_order_relaxed);
        const size_t r = read_index_.load(std::memory_order_acquire);
        return capacity_frames_ - (w - r);
    }

    [[nodiscard]] size_t dropped_frames() const noexcept {
        return dropped_frames_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] size_t underrun_frames() const noexcept {
        return underrun_frames_.load(std::memory_order_relaxed);
    }

    // Producer side: writes up to `frames` interleaved float frames.
    // Returns number of frames actually written. Remaining frames are counted as dropped.
    size_t write(const float* src, size_t frames) noexcept {
        if (capacity_frames_ == 0 || frames == 0 || src == nullptr) {
            return 0;
        }
        const size_t w = write_index_.load(std::memory_order_relaxed);
        const size_t r = read_index_.load(std::memory_order_acquire);
        const size_t free_frames = capacity_frames_ - (w - r);
        const size_t to_write = std::min(frames, free_frames);

        if (to_write < frames) {
            dropped_frames_.fetch_add(frames - to_write, std::memory_order_relaxed);
        }

        if (to_write > 0) {
            const size_t offset = w & mask_;
            const size_t first = std::min(to_write, capacity_frames_ - offset);
            const size_t second = to_write - first;

            std::memcpy(
                buffer_.data() + offset * channels_,
                src,
                first * channels_ * sizeof(float));

            if (second > 0) {
                std::memcpy(
                    buffer_.data(),
                    src + first * channels_,
                    second * channels_ * sizeof(float));
            }

            write_index_.store(w + to_write, std::memory_order_release);
        }

        return to_write;
    }

    // Consumer side: reads up to `frames` interleaved float frames into `dst`.
    // Returns number of frames actually read.
    size_t read(float* dst, size_t frames) noexcept {
        if (capacity_frames_ == 0 || frames == 0 || dst == nullptr) {
            return 0;
        }
        const size_t r = read_index_.load(std::memory_order_relaxed);
        const size_t w = write_index_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t to_read = std::min(frames, avail);

        if (to_read < frames) {
            underrun_frames_.fetch_add(frames - to_read, std::memory_order_relaxed);
        }

        if (to_read > 0) {
            const size_t offset = r & mask_;
            const size_t first = std::min(to_read, capacity_frames_ - offset);
            const size_t second = to_read - first;

            std::memcpy(
                dst,
                buffer_.data() + offset * channels_,
                first * channels_ * sizeof(float));

            if (second > 0) {
                std::memcpy(
                    dst + first * channels_,
                    buffer_.data(),
                    second * channels_ * sizeof(float));
            }

            read_index_.store(r + to_read, std::memory_order_release);
        }

        return to_read;
    }

    // Consumer side: discards up to `frames` without copying.
    size_t discard(size_t frames) noexcept {
        if (capacity_frames_ == 0 || frames == 0) {
            return 0;
        }
        const size_t r = read_index_.load(std::memory_order_relaxed);
        const size_t w = write_index_.load(std::memory_order_acquire);
        const size_t to_discard = std::min(frames, w - r);
        read_index_.store(r + to_discard, std::memory_order_release);
        return to_discard;
    }

private:
    size_t capacity_frames_ = 0;
    size_t mask_ = 0;
    size_t channels_ = 0;
    std::vector<float> buffer_;

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
    alignas(64) std::atomic<size_t> write_index_{0};
    alignas(64) std::atomic<size_t> read_index_{0};
    alignas(64) std::atomic<size_t> dropped_frames_{0};
    alignas(64) std::atomic<size_t> underrun_frames_{0};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
};

} // namespace rfl::audio
