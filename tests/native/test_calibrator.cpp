#include "rfl_test.hpp"
#include "rfl/win/acoustic_calibrator.hpp"

#include <cmath>
#include <vector>

RFL_TEST(AcousticCalibrator_FindsExactChirpArrival) {
    constexpr uint32_t sr = rfl::win::AcousticCalibrator::kSampleRate;
    const auto tmpl = rfl::win::AcousticCalibrator::build_chirp_mono();
    RFL_EXPECT_EQ(tmpl.size(), rfl::win::AcousticCalibrator::kChirpFrames);

    // Synthesize a 700 ms room recording with tiny background noise and the chirp arriving at exactly 243.5 ms.
    const size_t total_frames = static_cast<size_t>(sr * 0.7);
    std::vector<float> rec(total_frames, 0.0f);
    for (size_t i = 0; i < total_frames; ++i) {
        rec[i] = 0.005f * static_cast<float>(std::sin(2.0 * 3.14159265 * 120.0 * i / sr));
    }
    const size_t insert_at = static_cast<size_t>(0.2435 * sr);
    for (size_t j = 0; j < tmpl.size(); ++j) {
        rec[insert_at + j] += 0.25f * tmpl[j];
    }

    double arrival_ms = 0.0;
    double snr = 0.0;
    const bool ok = rfl::win::AcousticCalibrator::find_chirp_arrival_ms(
        rec, sr, tmpl, sr, 50.0, 600.0, arrival_ms, snr);
    RFL_EXPECT_TRUE(ok);
    RFL_EXPECT_NEAR(arrival_ms, 243.5, 0.5);
    RFL_EXPECT_TRUE(snr > 8.0);
}

int main() {
    return rfl::test::run_all();
}
