#include "rfl/audio/format_converter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rfl::audio {

namespace {

inline float clamp_sample(float v) noexcept {
    return std::clamp(v, -1.0f, 1.0f);
}

inline int32_t read_i24_packed(const uint8_t* p) noexcept {
    int32_t v = static_cast<int32_t>(p[0]) |
                (static_cast<int32_t>(p[1]) << 8) |
                (static_cast<int32_t>(p[2]) << 16);
    if (v & 0x00800000) {
        v |= 0xFF000000;
    }
    return v;
}

inline void write_i24_packed(uint8_t* p, int32_t v) noexcept {
    v = std::clamp(v, -8388608, 8388607);
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
}

inline float decode_sample(const uint8_t* sample_ptr, SampleFormat fmt) noexcept {
    switch (fmt) {
        case SampleFormat::Pcm16: {
            int16_t s = 0;
            std::memcpy(&s, sample_ptr, sizeof(s));
            return static_cast<float>(s) / 32768.0f;
        }
        case SampleFormat::Pcm24Packed: {
            const int32_t s = read_i24_packed(sample_ptr);
            return static_cast<float>(s) / 8388608.0f;
        }
        case SampleFormat::Pcm24In32: {
            int32_t s = 0;
            std::memcpy(&s, sample_ptr, sizeof(s));
            return static_cast<float>(s >> 8) / 8388608.0f;
        }
        case SampleFormat::Pcm32: {
            int32_t s = 0;
            std::memcpy(&s, sample_ptr, sizeof(s));
            return static_cast<float>(static_cast<double>(s) / 2147483648.0);
        }
        case SampleFormat::Float32: {
            float s = 0.0f;
            std::memcpy(&s, sample_ptr, sizeof(s));
            return std::isfinite(s) ? s : 0.0f;
        }
        default:
            return 0.0f;
    }
}

inline void encode_sample(uint8_t* dst_ptr, SampleFormat fmt, float v) noexcept {
    const float c = clamp_sample(std::isfinite(v) ? v : 0.0f);
    switch (fmt) {
        case SampleFormat::Pcm16: {
            const int32_t s = std::clamp(static_cast<int32_t>(std::lrint(c * 32767.0f)), -32768, 32767);
            const auto out = static_cast<int16_t>(s);
            std::memcpy(dst_ptr, &out, sizeof(out));
            break;
        }
        case SampleFormat::Pcm24Packed: {
            const int32_t s = std::clamp(static_cast<int32_t>(std::lrint(c * 8388607.0f)), -8388608, 8388607);
            write_i24_packed(dst_ptr, s);
            break;
        }
        case SampleFormat::Pcm24In32: {
            const int32_t s = std::clamp(static_cast<int32_t>(std::lrint(c * 8388607.0f)), -8388608, 8388607) << 8;
            std::memcpy(dst_ptr, &s, sizeof(s));
            break;
        }
        case SampleFormat::Pcm32: {
            const int64_t scaled = std::llround(static_cast<double>(c) * 2147483647.0);
            const int32_t s = static_cast<int32_t>(std::clamp<int64_t>(scaled, -2147483648LL, 2147483647LL));
            std::memcpy(dst_ptr, &s, sizeof(s));
            break;
        }
        case SampleFormat::Float32: {
            std::memcpy(dst_ptr, &c, sizeof(c));
            break;
        }
        default:
            break;
    }
}

constexpr uint16_t kStackChannelCap = 16;

} // namespace

void FormatConverter::map_channels(
    const float* src_frame,
    uint16_t src_channels,
    float* dst_frame,
    uint16_t dst_channels) noexcept {
    if (src_channels == 0 || dst_channels == 0) {
        return;
    }

    if (src_channels == dst_channels) {
        std::memcpy(dst_frame, src_frame, src_channels * sizeof(float));
        return;
    }

    // Mono -> multi-channel (duplicate mono into L/R, zero remaining).
    if (src_channels == 1) {
        const float mono = src_frame[0];
        dst_frame[0] = mono;
        if (dst_channels >= 2) {
            dst_frame[1] = mono;
        }
        for (uint16_t ch = 2; ch < dst_channels; ++ch) {
            dst_frame[ch] = 0.0f;
        }
        return;
    }

    // Multi-channel -> mono average of front L/R (or all channels for >2).
    if (dst_channels == 1) {
        float sum = 0.0f;
        for (uint16_t ch = 0; ch < src_channels; ++ch) {
            sum += src_frame[ch];
        }
        dst_frame[0] = clamp_sample(sum / static_cast<float>(src_channels));
        return;
    }

    // Surround -> stereo (ITU-R BS.775-inspired fold-down for 5.1 / 7.1).
    if (dst_channels == 2 && src_channels >= 6) {
        constexpr float kCenter = 0.70710678f;
        constexpr float kSurround = 0.5f;
        float left = src_frame[0] + kCenter * src_frame[2] + kSurround * src_frame[4];
        float right = src_frame[1] + kCenter * src_frame[2] + kSurround * src_frame[5];
        if (src_channels >= 8) {
            left += kSurround * src_frame[6];
            right += kSurround * src_frame[7];
        }
        dst_frame[0] = clamp_sample(left);
        dst_frame[1] = clamp_sample(right);
        return;
    }

    // Generic channel mapping: copy overlapping channels and zero pad any extras.
    const uint16_t copy_count = std::min(src_channels, dst_channels);
    for (uint16_t ch = 0; ch < copy_count; ++ch) {
        dst_frame[ch] = src_frame[ch];
    }
    for (uint16_t ch = copy_count; ch < dst_channels; ++ch) {
        dst_frame[ch] = 0.0f;
    }
}

bool FormatConverter::convert_to_float32(
    const void* src,
    const AudioFormat& src_format,
    float* dst,
    uint16_t dst_channels,
    size_t frames) noexcept {
    if (src == nullptr || dst == nullptr || !src_format.is_valid() || dst_channels == 0) {
        return false;
    }
    if (frames == 0) {
        return true;
    }
    if (src_format.channels > kStackChannelCap) {
        return false;
    }

    const auto* src_bytes = static_cast<const uint8_t*>(src);
    const size_t step = src_format.bytes_per_sample;
    const size_t stride = src_format.block_align;

    // Fast path for identical Float32 interleaved layout.
    if (src_format.sample_format == SampleFormat::Float32 && src_format.channels == dst_channels && stride == dst_channels * sizeof(float)) {
        std::memcpy(dst, src, frames * dst_channels * sizeof(float));
        return true;
    }

    float scratch[kStackChannelCap]{};
    for (size_t f = 0; f < frames; ++f) {
        const uint8_t* frame_ptr = src_bytes + f * stride;
        for (uint16_t ch = 0; ch < src_format.channels; ++ch) {
            scratch[ch] = decode_sample(frame_ptr + ch * step, src_format.sample_format);
        }
        map_channels(scratch, src_format.channels, dst + f * dst_channels, dst_channels);
    }

    return true;
}

bool FormatConverter::convert_from_float32(
    const float* src,
    uint16_t src_channels,
    void* dst,
    const AudioFormat& dst_format,
    size_t frames,
    float gain) noexcept {
    if (src == nullptr || dst == nullptr || !dst_format.is_valid() || src_channels == 0) {
        return false;
    }
    if (frames == 0) {
        return true;
    }
    if (dst_format.channels > kStackChannelCap) {
        return false;
    }

    auto* dst_bytes = static_cast<uint8_t*>(dst);
    const size_t step = dst_format.bytes_per_sample;
    const size_t stride = dst_format.block_align;

    float scratch[kStackChannelCap]{};
    for (size_t f = 0; f < frames; ++f) {
        map_channels(src + f * src_channels, src_channels, scratch, dst_format.channels);
        uint8_t* frame_ptr = dst_bytes + f * stride;
        for (uint16_t ch = 0; ch < dst_format.channels; ++ch) {
            encode_sample(frame_ptr + ch * step, dst_format.sample_format, scratch[ch] * gain);
        }
    }

    return true;
}

} // namespace rfl::audio
