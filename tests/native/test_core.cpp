#include "rfl_test.hpp"

#include "rfl/audio/delay_line.hpp"
#include "rfl/audio/format_converter.hpp"
#include "rfl/audio/resampler.hpp"
#include "rfl/audio/ring_buffer.hpp"
#include "rfl/audio/signal_generator.hpp"
#include "rfl/audio/sync_controller.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace rfl::audio;

RFL_TEST(RingBuffer_WraparoundAndOverflow) {
    SpscRingBuffer rb(6, 2); // rounds up to 8 frames
    RFL_EXPECT_EQ(rb.capacity_frames(), static_cast<size_t>(8));
    RFL_EXPECT_EQ(rb.available_read(), static_cast<size_t>(0));

    std::vector<float> in(6 * 2);
    for (size_t i = 0; i < 6; ++i) {
        in[i * 2] = static_cast<float>(i + 1);
        in[i * 2 + 1] = -static_cast<float>(i + 1);
    }

    RFL_EXPECT_EQ(rb.write(in.data(), 6), static_cast<size_t>(6));
    RFL_EXPECT_EQ(rb.available_read(), static_cast<size_t>(6));

    std::vector<float> out(4 * 2);
    RFL_EXPECT_EQ(rb.read(out.data(), 4), static_cast<size_t>(4));
    RFL_EXPECT_NEAR(out[0], 1.0f, 1e-6);
    RFL_EXPECT_NEAR(out[7], -4.0f, 1e-6);

    // Wraparound write of 6 frames (capacity free = 6).
    RFL_EXPECT_EQ(rb.write(in.data(), 6), static_cast<size_t>(6));
    RFL_EXPECT_EQ(rb.available_read(), static_cast<size_t>(8));

    // Overflow write of 3 frames should drop 3.
    RFL_EXPECT_EQ(rb.write(in.data(), 3), static_cast<size_t>(0));
    RFL_EXPECT_EQ(rb.dropped_frames(), static_cast<size_t>(3));

    std::vector<float> drain(10 * 2);
    RFL_EXPECT_EQ(rb.read(drain.data(), 10), static_cast<size_t>(8));
    RFL_EXPECT_EQ(rb.underrun_frames(), static_cast<size_t>(2));
    RFL_EXPECT_NEAR(drain[0], 5.0f, 1e-6);
    RFL_EXPECT_NEAR(drain[4], 1.0f, 1e-6);
}

RFL_TEST(FormatConverter_Pcm16AndFloat32RoundTrip) {
    AudioFormat fmt16{48000, 2, SampleFormat::Pcm16, 2, 4, 16};
    const std::vector<float> src = {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 0.25f};
    std::vector<int16_t> pcm16(src.size());
    std::vector<float> rt(src.size());

    RFL_EXPECT_TRUE(FormatConverter::convert_from_float32(src.data(), 2, pcm16.data(), fmt16, 3));
    RFL_EXPECT_TRUE(FormatConverter::convert_to_float32(pcm16.data(), fmt16, rt.data(), 2, 3));

    for (size_t i = 0; i < src.size(); ++i) {
        RFL_EXPECT_NEAR(rt[i], src[i], 1e-3);
    }
}

RFL_TEST(FormatConverter_Pcm24PackedAndSurroundDownmix) {
    AudioFormat fmt24{48000, 2, SampleFormat::Pcm24Packed, 3, 6, 24};
    const std::vector<float> src = {0.25f, -0.75f, 0.5f, -0.25f};
    std::vector<uint8_t> packed(2 * 6);
    std::vector<float> dst(4);

    RFL_EXPECT_TRUE(FormatConverter::convert_from_float32(src.data(), 2, packed.data(), fmt24, 2));
    RFL_EXPECT_TRUE(FormatConverter::convert_to_float32(packed.data(), fmt24, dst.data(), 2, 2));

    for (size_t i = 0; i < src.size(); ++i) {
        RFL_EXPECT_NEAR(dst[i], src[i], 1e-4);
    }

    // 5.1 center-only -> balanced stereo
    AudioFormat fmt51{48000, 6, SampleFormat::Float32, 4, 24, 32};
    const float surround[6] = {0.0f, 0.0f, 0.8f, 0.0f, 0.0f, 0.0f};
    float stereo[2]{};
    RFL_EXPECT_TRUE(FormatConverter::convert_to_float32(surround, fmt51, stereo, 2, 1));
    RFL_EXPECT_NEAR(stereo[0], stereo[1], 1e-6);
    RFL_EXPECT_NEAR(stereo[0], 0.8f * 0.70710678f, 1e-4);
}

RFL_TEST(Resampler_UnityAnd441To48Conversion) {
    // Unity passthrough check
    StreamingResampler rs;
    rs.configure(2, 1.0);
    std::vector<float> in(200 * 2);
    for (size_t i = 0; i < 200; ++i) {
        in[i * 2] = static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * i / 48000.0));
        in[i * 2 + 1] = in[i * 2] * 0.5f;
    }
    std::vector<float> out(100 * 2);
    size_t consumed = 0;
    const size_t produced = rs.process(in.data(), 200, consumed, out.data(), 100);
    RFL_EXPECT_EQ(produced, static_cast<size_t>(100));
    RFL_EXPECT_NEAR(out[0], in[0], 1e-5);
    RFL_EXPECT_NEAR(out[50 * 2], in[50 * 2], 1e-4);

    // 44.1 kHz -> 48 kHz conversion length accuracy
    StreamingResampler up;
    up.configure(2, 44100.0 / 48000.0);
    std::vector<float> in44(4410 * 2, 0.0f);
    for (size_t i = 0; i < 4410; ++i) {
        const float v = static_cast<float>(std::sin(2.0 * 3.14159265358979 * 1000.0 * i / 44100.0));
        in44[i * 2] = v;
        in44[i * 2 + 1] = v;
    }
    std::vector<float> out48(4800 * 2, 0.0f);
    size_t c = 0;
    const size_t p = up.process(in44.data(), 4410, c, out48.data(), 4800);
    RFL_EXPECT_TRUE(p >= 4790);
    // Check 1 kHz peak continuity around output frame 1000
    RFL_EXPECT_NEAR(out48[1000 * 2], std::sin(2.0 * 3.14159265358979 * 1000.0 * 1000.0 / 48000.0), 0.03);
}

RFL_TEST(DelayLine_ExactSampleDelay) {
    DelayLine dl;
    dl.configure(8000, 1, 500.0); // 10 ms == 80 frames
    dl.set_delay_ms(10.0);
    dl.reset();

    std::vector<float> in(120, 0.0f);
    in[0] = 1.0f; // impulse at t = 0
    std::vector<float> out(120, 0.0f);
    dl.process(in.data(), out.data(), 120);

    for (size_t i = 0; i < 120; ++i) {
        if (i == 80) {
            RFL_EXPECT_NEAR(out[i], 1.0f, 1e-6);
        } else {
            RFL_EXPECT_NEAR(out[i], 0.0f, 1e-6);
        }
    }
}

RFL_TEST(SyncController_DriftAndReprime) {
    SyncController sc;
    SyncConfig cfg{};
    cfg.target_buffer_ms = 60.0;
    cfg.min_buffer_ms = 12.0;
    cfg.max_buffer_ms = 180.0;
    cfg.max_drift_ppm = 3000.0;
    sc.configure(cfg);

    // Steady state at target => zero drift
    auto r0 = sc.update(60.0, 0.02);
    RFL_EXPECT_EQ(static_cast<int>(r0.action), static_cast<int>(SyncAction::Normal));
    RFL_EXPECT_NEAR(r0.ratio_multiplier, 1.0, 1e-7);

    // Buffer too full => positive drift (consume slightly faster)
    auto rHigh = sc.update(90.0, 0.05);
    RFL_EXPECT_EQ(static_cast<int>(rHigh.action), static_cast<int>(SyncAction::Normal));
    RFL_EXPECT_TRUE(rHigh.ratio_multiplier > 1.0);

    // Buffer too low => negative drift (consume slightly slower)
    sc.reset();
    auto rLow = sc.update(30.0, 0.05);
    RFL_EXPECT_EQ(static_cast<int>(rLow.action), static_cast<int>(SyncAction::Normal));
    RFL_EXPECT_TRUE(rLow.ratio_multiplier < 1.0);

    // Extreme low/high triggers reprime
    RFL_EXPECT_EQ(static_cast<int>(sc.update(5.0, 0.02).action), static_cast<int>(SyncAction::ReprimeLow));
    RFL_EXPECT_EQ(static_cast<int>(sc.update(220.0, 0.02).action), static_cast<int>(SyncAction::ReprimeHigh));
}

RFL_TEST(SignalGenerator_LevelCalibration) {
    SignalGenerator sg;
    sg.configure(48000, 2, SignalType::Sine, 440.0, -24.0);
    std::vector<float> buf(4800 * 2, 0.0f);
    sg.generate(buf.data(), 4800);

    float peak = 0.0f;
    for (float s : buf) {
        peak = std::max(peak, std::fabs(s));
    }
    // -24 dBFS ~= 0.0631
    RFL_EXPECT_NEAR(peak, 0.0631, 0.002);
}

int main() {
    return rfl::test::run_all();
}
