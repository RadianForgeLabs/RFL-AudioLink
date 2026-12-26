#pragma once

#include "rfl/audio/types.hpp"

#include <cstddef>
#include <cstdint>

namespace rfl::audio {

// Allocation-free interleaved sample format and channel layout converter.
class FormatConverter {
public:
    // Converts interleaved samples in `src_format` to interleaved Float32 with `dst_channels`.
    static bool convert_to_float32(
        const void* src,
        const AudioFormat& src_format,
        float* dst,
        uint16_t dst_channels,
        size_t frames) noexcept;

    // Converts interleaved Float32 with `src_channels` into `dst_format` with gain applied.
    static bool convert_from_float32(
        const float* src,
        uint16_t src_channels,
        void* dst,
        const AudioFormat& dst_format,
        size_t frames,
        float gain = 1.0f) noexcept;

    // Maps one interleaved frame from `src_channels` to `dst_channels`.
    static void map_channels(
        const float* src_frame,
        uint16_t src_channels,
        float* dst_frame,
        uint16_t dst_channels) noexcept;
};

} // namespace rfl::audio
