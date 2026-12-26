#include "rfl/win/acoustic_calibrator.hpp"
#include "rfl/audio/format_converter.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace rfl::win {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kF0 = 800.0;
constexpr double kF1 = 4500.0;
} // namespace

std::vector<float> AcousticCalibrator::build_chirp_mono() {
    std::vector<float> chirp(kChirpFrames, 0.0f);
    const double dur = static_cast<double>(kChirpFrames) / static_cast<double>(kSampleRate);
    const double k = std::log(kF1 / kF0) / dur;
    for (size_t i = 0; i < kChirpFrames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSampleRate);
        const double phase = kTwoPi * kF0 * (std::exp(k * t) - 1.0) / k;
        const double win = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kChirpFrames - 1)));
        chirp[i] = static_cast<float>(std::sin(phase) * win);
    }
    return chirp;
}

std::vector<float> AcousticCalibrator::build_chirp_stereo(double level_dbfs) {
    const auto mono = build_chirp_mono();
    const float amp = static_cast<float>(std::pow(10.0, std::clamp(level_dbfs, -40.0, -6.0) / 20.0));
    std::vector<float> stereo(mono.size() * 2, 0.0f);
    for (size_t i = 0; i < mono.size(); ++i) {
        const float s = mono[i] * amp;
        stereo[i * 2] = s;
        stereo[i * 2 + 1] = s;
    }
    return stereo;
}

bool AcousticCalibrator::record_default_mic(
    uint32_t duration_ms,
    std::vector<float>& mono_out,
    uint32_t& actual_sample_rate,
    std::string& error_out) {
    mono_out.clear();
    actual_sample_rate = 0;

    ComInitScope com;
    if (!com.ok()) {
        error_out = "COM init failed for microphone capture.";
        return false;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        error_out = "MMDeviceEnumerator creation failed: " + format_hresult(hr);
        return false;
    }

    ComPtr<IMMDevice> mic;
    hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &mic);
    if (FAILED(hr) || !mic) {
        error_out = "No default microphone found (" + format_hresult(hr) + ").";
        return false;
    }

    ComPtr<IAudioClient> client;
    hr = mic->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(hr) || !client) {
        error_out = "Microphone access denied or unavailable (" + format_hresult(hr) + ").";
        return false;
    }

    CoTaskMemScope<WAVEFORMATEX> wfx;
    hr = client->GetMixFormat(wfx.put());
    if (FAILED(hr) || !wfx) {
        error_out = "GetMixFormat failed on microphone (" + format_hresult(hr) + ").";
        return false;
    }

    const rfl::audio::AudioFormat fmt = parse_wave_format(wfx.get());
    if (!fmt.is_valid()) {
        error_out = "Unsupported microphone mix format.";
        return false;
    }
    actual_sample_rate = fmt.sample_rate;

    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000 /* 100 ms */, 0, wfx.get(), nullptr);
    if (FAILED(hr)) {
        error_out = "Microphone Initialize failed (" + format_hresult(hr) + "). Check Windows Microphone Privacy settings.";
        return false;
    }

    ComPtr<IAudioCaptureClient> cap;
    hr = client->GetService(IID_PPV_ARGS(&cap));
    if (FAILED(hr) || !cap) {
        error_out = "GetService(IAudioCaptureClient) failed on mic (" + format_hresult(hr) + ").";
        return false;
    }

    const size_t target_frames = (static_cast<size_t>(fmt.sample_rate) * duration_ms) / 1000;
    mono_out.reserve(target_frames + 4096);
    std::vector<float> tmp;

    hr = client->Start();
    if (FAILED(hr)) {
        error_out = "Microphone Start failed (" + format_hresult(hr) + ").";
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms + 300);
    while (mono_out.size() < target_frames && std::chrono::steady_clock::now() < deadline) {
        Sleep(5);
        UINT32 pkt = 0;
        if (FAILED(cap->GetNextPacketSize(&pkt))) break;
        while (pkt > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
            if (frames > 0) {
                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
                    mono_out.insert(mono_out.end(), frames, 0.0f);
                } else {
                    tmp.resize(frames);
                    rfl::audio::FormatConverter::convert_to_float32(data, fmt, tmp.data(), 1, frames);
                    mono_out.insert(mono_out.end(), tmp.begin(), tmp.end());
                }
            }
            cap->ReleaseBuffer(frames);
            if (FAILED(cap->GetNextPacketSize(&pkt))) break;
        }
    }

    client->Stop();
    return !mono_out.empty();
}

bool AcousticCalibrator::find_chirp_arrival_ms(
    const std::vector<float>& recorded_mono,
    uint32_t recorded_sr,
    const std::vector<float>& template_mono,
    uint32_t template_sr,
    double search_start_ms,
    double search_end_ms,
    double& arrival_ms_out,
    double& snr_out) {
    arrival_ms_out = 0.0;
    snr_out = 0.0;
    if (recorded_mono.empty() || template_mono.empty() || recorded_sr == 0 || template_sr == 0) {
        return false;
    }

    // Resample template to recorded_sr if microphone rate differs from 48 kHz.
    std::vector<float> tmpl;
    if (recorded_sr == template_sr) {
        tmpl = template_mono;
    } else {
        const size_t new_len = static_cast<size_t>((static_cast<double>(template_mono.size()) * recorded_sr) / template_sr);
        tmpl.resize(new_len, 0.0f);
        for (size_t i = 0; i < new_len; ++i) {
            const double src_pos = (static_cast<double>(i) * template_sr) / recorded_sr;
            const size_t idx = std::min(template_mono.size() - 1, static_cast<size_t>(src_pos));
            const size_t next = std::min(template_mono.size() - 1, idx + 1);
            const float frac = static_cast<float>(src_pos - idx);
            tmpl[i] = template_mono[idx] * (1.0f - frac) + template_mono[next] * frac;
        }
    }

    if (recorded_mono.size() <= tmpl.size() + 16) {
        return false;
    }

    const size_t start_idx = std::min(
        recorded_mono.size() - tmpl.size() - 1,
        static_cast<size_t>((std::max(0.0, search_start_ms) * recorded_sr) / 1000.0));
    const size_t end_idx = std::min(
        recorded_mono.size() - tmpl.size(),
        static_cast<size_t>((std::max(search_start_ms + 1.0, search_end_ms) * recorded_sr) / 1000.0));
    if (end_idx <= start_idx) {
        return false;
    }

    // Step by 8 samples (~0.17 ms) for fast, crisp envelope correlation, then refine locally ±8 samples.
    constexpr size_t kCoarseStep = 8;
    double best_val = 0.0;
    size_t best_idx = start_idx;
    double sum_sq = 0.0;
    size_t count = 0;

    for (size_t i = start_idx; i < end_idx; i += kCoarseStep) {
        double acc = 0.0;
        for (size_t j = 0; j < tmpl.size(); j += 2) {
            acc += static_cast<double>(recorded_mono[i + j]) * static_cast<double>(tmpl[j]);
        }
        const double mag = std::fabs(acc);
        sum_sq += mag * mag;
        ++count;
        if (mag > best_val) {
            best_val = mag;
            best_idx = i;
        }
    }

    // Local 1-sample refinement around coarse peak.
    const size_t r_start = (best_idx > kCoarseStep) ? (best_idx - kCoarseStep) : start_idx;
    const size_t r_end = std::min(end_idx, best_idx + kCoarseStep + 1);
    double fine_best = 0.0;
    size_t fine_idx = best_idx;
    for (size_t i = r_start; i < r_end; ++i) {
        double acc = 0.0;
        for (size_t j = 0; j < tmpl.size(); ++j) {
            acc += static_cast<double>(recorded_mono[i + j]) * static_cast<double>(tmpl[j]);
        }
        const double mag = std::fabs(acc);
        if (mag > fine_best) {
            fine_best = mag;
            fine_idx = i;
        }
    }

    const double rms = (count > 0) ? std::sqrt(sum_sq / static_cast<double>(count)) : 1e-9;
    // Scale coarse rms by 2 since fine loop summed every sample instead of stride 2.
    snr_out = fine_best / std::max(1e-9, rms * 2.0);
    arrival_ms_out = (static_cast<double>(fine_idx) * 1000.0) / static_cast<double>(recorded_sr);
    return true;
}

} // namespace rfl::win
