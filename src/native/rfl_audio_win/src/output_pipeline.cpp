#include "rfl/win/output_pipeline.hpp"
#include "rfl/audio/format_converter.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace rfl::win {

OutputPipeline::OutputPipeline(const OutputPipelineConfig& config)
    : config_(config) {
    volume_.store(std::clamp(config.initial_volume, 0.0f, 1.5f), std::memory_order_relaxed);
    muted_.store(config.initial_muted, std::memory_order_relaxed);
    manual_delay_ms_.store(std::clamp(config.initial_delay_ms, 0.0, 1000.0), std::memory_order_relaxed);
    pending_sync_ = config.sync_config;
    sync_controller_.configure(config.sync_config);

    // Preallocate generous ring buffer (1000 ms) so bursty Bluetooth callbacks never drop audio prematurely.
    const size_t ring_frames = static_cast<size_t>(std::max<uint32_t>(48000, config.input_sample_rate));
    ring_.configure(ring_frames, std::max<uint16_t>(1, config.input_channels));
}

OutputPipeline::~OutputPipeline() {
    stop();
}

void OutputPipeline::start() {
    stop();

    if (config_.skip_render_for_default_mirror) {
        set_state(rfl::audio::PipelineState::SkippedDefaultMirror);
        set_error(0, "Skipped duplicate render because this endpoint is the active Windows default playback device in Mirror mode.");
        return;
    }

    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    wake_event_ = ev;
    stop_requested_.store(false, std::memory_order_release);
    reconnect_nudge_.store(false, std::memory_order_release);
    reconnect_attempts_.store(0, std::memory_order_relaxed);
    set_state(rfl::audio::PipelineState::Starting);
    worker_ = std::thread(&OutputPipeline::worker_loop, this);
}

void OutputPipeline::stop() {
    stop_requested_.store(true, std::memory_order_release);
    if (wake_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (wake_event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(wake_event_));
        wake_event_ = nullptr;
    }
    if (state_.load(std::memory_order_acquire) != rfl::audio::PipelineState::SkippedDefaultMirror) {
        set_state(rfl::audio::PipelineState::Stopped);
    }
}

void OutputPipeline::trigger_reconnect_now() noexcept {
    reconnect_nudge_.store(true, std::memory_order_release);
    if (wake_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
}

void OutputPipeline::push_audio(const float* interleaved_frames, size_t frames) noexcept {
    if (config_.skip_render_for_default_mirror || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }
    // Only buffer live audio once this pipeline's WASAPI stream is actively running,
    // avoiding stale startup audio and false overrun drops during BT wake-up or reconnect.
    if (state_.load(std::memory_order_acquire) != rfl::audio::PipelineState::Running) {
        return;
    }
    if (interleaved_frames == nullptr || frames == 0) {
        return;
    }
    const size_t before_drops = ring_.dropped_frames();
    ring_.write(interleaved_frames, frames);
    if (ring_.dropped_frames() > before_drops) {
        overrun_events_.fetch_add(1, std::memory_order_relaxed);
    }
}

void OutputPipeline::set_volume(float volume) noexcept {
    volume_.store(std::clamp(volume, 0.0f, 1.5f), std::memory_order_release);
}

void OutputPipeline::set_master_gain(float gain) noexcept {
    master_gain_.store(std::clamp(gain, 0.0f, 1.0f), std::memory_order_release);
}

void OutputPipeline::set_muted(bool muted) noexcept {
    muted_.store(muted, std::memory_order_release);
}

void OutputPipeline::set_delay_ms(double delay_ms) noexcept {
    manual_delay_ms_.store(std::clamp(delay_ms, 0.0, 1000.0), std::memory_order_release);
}

void OutputPipeline::set_sync_config(const rfl::audio::SyncConfig& sync_config) noexcept {
    std::lock_guard<std::mutex> lock(sync_mutex_);
    pending_sync_ = sync_config;
    sync_dirty_.store(true, std::memory_order_release);
}

void OutputPipeline::set_error(uint32_t hr, const std::string& message) {
    last_hresult_.store(hr, std::memory_order_release);
    std::lock_guard<std::mutex> lock(error_mutex_);
    last_error_ = message;
}

rfl::audio::OutputMetrics OutputPipeline::snapshot() const {
    rfl::audio::OutputMetrics m{};
    m.endpoint_id = config_.endpoint_id;
    m.friendly_name = config_.friendly_name;
    m.transport = config_.transport;
    m.state = state_.load(std::memory_order_acquire);
    m.sample_rate = active_sample_rate_.load(std::memory_order_relaxed);
    m.channels = active_channels_.load(std::memory_order_relaxed);
    m.used_audio_client3 = used_client3_.load(std::memory_order_relaxed);
    m.is_muted = muted_.load(std::memory_order_relaxed);
    m.volume = volume_.load(std::memory_order_relaxed);
    m.peak_linear = peak_linear_.load(std::memory_order_relaxed);
    m.manual_delay_ms = manual_delay_ms_.load(std::memory_order_relaxed);
    m.current_buffer_fill_ms = buffer_fill_ms_.load(std::memory_order_relaxed);
    m.target_buffer_ms = effective_target_ms_.load(std::memory_order_relaxed);
    m.stack_latency_ms = stack_latency_ms_.load(std::memory_order_relaxed);
    m.device_period_ms = device_period_ms_.load(std::memory_order_relaxed);
    m.estimated_total_latency_ms = m.stack_latency_ms + m.current_buffer_fill_ms + m.manual_delay_ms;
    m.resample_ratio = resample_ratio_.load(std::memory_order_relaxed);
    m.drift_ppm = drift_ppm_.load(std::memory_order_relaxed);
    m.frames_written = frames_written_.load(std::memory_order_relaxed);
    m.underrun_events = underrun_events_.load(std::memory_order_relaxed);
    m.overrun_events = overrun_events_.load(std::memory_order_relaxed);
    m.dropped_frames = ring_.dropped_frames();
    m.reprime_events = reprime_events_.load(std::memory_order_relaxed);
    m.reconnect_attempts = reconnect_attempts_.load(std::memory_order_relaxed);
    m.last_hresult = last_hresult_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(error_mutex_);
        m.last_error = last_error_;
    }
    return m;
}

void OutputPipeline::worker_loop() {
    ComInitScope com;
    if (!com.ok()) {
        set_error(static_cast<uint32_t>(com.hr()), "CoInitializeEx failed on output pipeline thread");
        set_state(rfl::audio::PipelineState::Error);
        return;
    }

    uint32_t backoff_ms = 500;
    while (!stop_requested_.load(std::memory_order_acquire)) {
        bool fatal_skip = false;
        const bool clean_stop = run_session(fatal_skip);
        if (clean_stop || stop_requested_.load(std::memory_order_acquire)) {
            break;
        }
        if (fatal_skip) {
            set_state(rfl::audio::PipelineState::Error);
            break;
        }

        // Wait with exponential backoff before trying to reopen this endpoint.
        // Sibling output pipelines are completely unaffected.
        set_state(rfl::audio::PipelineState::Reconnecting);
        reconnect_attempts_.fetch_add(1, std::memory_order_relaxed);

        const auto wait_res = WaitForSingleObject(static_cast<HANDLE>(wake_event_), backoff_ms);
        if (stop_requested_.load(std::memory_order_acquire)) {
            break;
        }
        if (wait_res == WAIT_OBJECT_0 && reconnect_nudge_.exchange(false, std::memory_order_acq_rel)) {
            backoff_ms = 500;
        } else {
            backoff_ms = std::min<uint32_t>(backoff_ms * 2, 5000);
        }
    }
}

bool OutputPipeline::run_session(bool& fatal_skip_reconnect) {
    fatal_skip_reconnect = false;

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        set_error(static_cast<uint32_t>(hr), "MMDeviceEnumerator creation failed: " + format_hresult(hr));
        return false;
    }

    ComPtr<IMMDevice> device;
    hr = enumerator->GetDevice(config_.endpoint_id.c_str(), &device);
    if (FAILED(hr) || !device) {
        set_error(static_cast<uint32_t>(hr), "Endpoint unavailable: " + format_hresult(hr));
        return false;
    }

    DWORD dev_state = 0;
    if (SUCCEEDED(device->GetState(&dev_state)) && dev_state != DEVICE_STATE_ACTIVE) {
        set_error(static_cast<uint32_t>(AUDCLNT_E_DEVICE_INVALIDATED), "Endpoint is not active (state=" + std::to_string(dev_state) + ")");
        return false;
    }

    ComPtr<IAudioClient> client;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(hr) || !client) {
        set_error(static_cast<uint32_t>(hr), "Activate(IAudioClient) failed: " + format_hresult(hr));
        return false;
    }

    CoTaskMemScope<WAVEFORMATEX> mix_wfx;
    hr = client->GetMixFormat(mix_wfx.put());
    if (FAILED(hr) || !mix_wfx) {
        set_error(static_cast<uint32_t>(hr), "GetMixFormat failed: " + format_hresult(hr));
        return false;
    }

    rfl::audio::AudioFormat out_fmt = parse_wave_format(mix_wfx.get());
    if (!out_fmt.is_valid()) {
        set_error(static_cast<uint32_t>(AUDCLNT_E_UNSUPPORTED_FORMAT), "Unsupported endpoint mix format");
        fatal_skip_reconnect = true;
        return false;
    }

    UniqueHandle audio_event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!audio_event) {
        set_error(static_cast<uint32_t>(HRESULT_FROM_WIN32(GetLastError())), "Failed to create render event handle");
        return false;
    }

    bool used_c3 = false;
    bool event_driven = false;
    REFERENCE_TIME def_period = 0;
    REFERENCE_TIME min_period = 0;
    client->GetDevicePeriod(&def_period, &min_period);

    // Optional IAudioClient3 probe (primarily beneficial for low-latency wired/USB endpoints).
    if (config_.prefer_audio_client3) {
        ComPtr<IAudioClient3> client3;
        if (SUCCEEDED(client.As(&client3)) && client3) {
            UINT32 def_p = 0, fund_p = 0, min_p = 0, max_p = 0;
            if (SUCCEEDED(client3->GetSharedModeEnginePeriod(mix_wfx.get(), &def_p, &fund_p, &min_p, &max_p)) && min_p > 0) {
                const HRESULT c3_hr = client3->InitializeSharedAudioStream(
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                    def_p,
                    mix_wfx.get(),
                    nullptr);
                if (SUCCEEDED(c3_hr) && SUCCEEDED(client3->SetEventHandle(audio_event.get()))) {
                    used_c3 = true;
                    event_driven = true;
                    hr = S_OK;
                }
            }
        }
    }

    // Standard IAudioClient initialization (broadest Bluetooth A2DP/HFP/LE Audio compatibility).
    if (!used_c3) {
        constexpr REFERENCE_TIME kRenderBufferDuration = 500000; // 50 ms shared-mode buffer
        hr = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
            kRenderBufferDuration,
            0,
            mix_wfx.get(),
            nullptr);

        if (SUCCEEDED(hr) && SUCCEEDED(client->SetEventHandle(audio_event.get()))) {
            event_driven = true;
        } else {
            // Fallback to timer-driven shared mode if driver rejects EVENTCALLBACK.
            ComPtr<IAudioClient> fallback_client;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(fallback_client.GetAddressOf())))) {
                client = fallback_client;
                hr = client->Initialize(
                    AUDCLNT_SHAREMODE_SHARED,
                    0,
                    kRenderBufferDuration,
                    0,
                    mix_wfx.get(),
                    nullptr);
            }
        }
    }

    if (FAILED(hr)) {
        set_error(static_cast<uint32_t>(hr), "IAudioClient::Initialize failed: " + format_hresult(hr));
        return false;
    }

    UINT32 buffer_frames = 0;
    hr = client->GetBufferSize(&buffer_frames);
    if (FAILED(hr) || buffer_frames == 0) {
        set_error(static_cast<uint32_t>(hr), "GetBufferSize failed: " + format_hresult(hr));
        return false;
    }

    REFERENCE_TIME stream_latency_hns = 0;
    client->GetStreamLatency(&stream_latency_hns);

    ComPtr<IAudioRenderClient> render_client;
    hr = client->GetService(IID_PPV_ARGS(&render_client));
    if (FAILED(hr) || !render_client) {
        set_error(static_cast<uint32_t>(hr), "GetService(IAudioRenderClient) failed: " + format_hresult(hr));
        return false;
    }

    // Configure DSP state and preallocate all real-time scratch buffers BEFORE Start().
    const uint16_t in_ch = std::max<uint16_t>(1, config_.input_channels);
    const double base_ratio = static_cast<double>(config_.input_sample_rate) / static_cast<double>(out_fmt.sample_rate);
    resampler_.configure(std::min<uint16_t>(in_ch, rfl::audio::StreamingResampler::kMaxChannels), base_ratio);
    delay_line_.configure(out_fmt.sample_rate, std::min<uint16_t>(in_ch, rfl::audio::StreamingResampler::kMaxChannels), 1000.0);
    delay_line_.set_delay_ms(manual_delay_ms_.load(std::memory_order_relaxed));
    delay_line_.reset();

    // Ensure ring target exceeds the endpoint's WASAPI buffer burst so Bluetooth A2DP
    // refills cannot immediately trigger false ReprimeLow events.
    rfl::audio::SyncConfig effective_sync = config_.sync_config;
    const double endpoint_buf_ms = out_fmt.frames_to_ms(buffer_frames);
    effective_sync.target_buffer_ms = std::max(effective_sync.target_buffer_ms, endpoint_buf_ms + 25.0);
    effective_sync.max_buffer_ms = std::max(effective_sync.max_buffer_ms, effective_sync.target_buffer_ms + 120.0);
    effective_sync.min_buffer_ms = std::min(effective_sync.min_buffer_ms, effective_sync.target_buffer_ms * 0.25);
    sync_controller_.configure(effective_sync);
    effective_target_ms_.store(effective_sync.target_buffer_ms, std::memory_order_relaxed);

    const size_t max_out_block = std::max<size_t>(buffer_frames, out_fmt.sample_rate / 10);
    const size_t max_in_fifo = std::max<size_t>(4096, static_cast<size_t>(std::ceil(max_out_block * base_ratio)) + 512);
    const uint16_t work_ch = std::min<uint16_t>(in_ch, rfl::audio::StreamingResampler::kMaxChannels);

    std::vector<float> input_fifo(max_in_fifo * work_ch, 0.0f);
    std::vector<float> resampled_buf(max_out_block * work_ch, 0.0f);
    std::vector<float> delayed_buf(max_out_block * work_ch, 0.0f);
    size_t fifo_frames = 0;

    // Pre-fill WASAPI buffer with silence so start is click-free.
    {
        BYTE* init_data = nullptr;
        if (SUCCEEDED(render_client->GetBuffer(buffer_frames, &init_data)) && init_data != nullptr) {
            render_client->ReleaseBuffer(buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
        }
    }

    // Align ring buffer near target fill before starting playback.
    ring_.clear_from_consumer();
    active_sample_rate_.store(out_fmt.sample_rate, std::memory_order_relaxed);
    active_channels_.store(out_fmt.channels, std::memory_order_relaxed);
    used_client3_.store(used_c3, std::memory_order_relaxed);
    stack_latency_ms_.store(static_cast<double>(stream_latency_hns) / 10000.0, std::memory_order_relaxed);
    device_period_ms_.store(static_cast<double>(def_period) / 10000.0, std::memory_order_relaxed);
    set_error(0, "");

    hr = client->Start();
    if (FAILED(hr)) {
        set_error(static_cast<uint32_t>(hr), "IAudioClient::Start (render) failed: " + format_hresult(hr));
        return false;
    }

    // Re-query stream latency after Start(), since some drivers report 0 before streaming begins.
    if (stream_latency_hns == 0) {
        REFERENCE_TIME started_latency = 0;
        if (SUCCEEDED(client->GetStreamLatency(&started_latency)) && started_latency > 0) {
            stack_latency_ms_.store(static_cast<double>(started_latency) / 10000.0, std::memory_order_relaxed);
        }
    }

    set_state(rfl::audio::PipelineState::Running);
    MmcssScope mmcss(L"Pro Audio");

    auto last_tick = std::chrono::steady_clock::now();
    float smoothed_gain = muted_.load(std::memory_order_relaxed)
        ? 0.0f
        : (volume_.load(std::memory_order_relaxed) * master_gain_.load(std::memory_order_relaxed));
    float held_peak = 0.0f;
    bool waiting_for_initial_prime = true;
    const size_t target_in_frames = static_cast<size_t>((effective_sync.target_buffer_ms * config_.input_sample_rate) / 1000.0);

    // Zero heap allocations inside this render loop.
    while (!stop_requested_.load(std::memory_order_acquire)) {
        if (event_driven) {
            HANDLE handles[2] = {static_cast<HANDLE>(wake_event_), audio_event.get()};
            const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, 200);
            if (stop_requested_.load(std::memory_order_acquire)) {
                break;
            }
            if (wait_res == WAIT_TIMEOUT) {
                // Re-check stream health on timeout.
                UINT32 test_pad = 0;
                const HRESULT pad_hr = client->GetCurrentPadding(&test_pad);
                if (FAILED(pad_hr)) {
                    set_error(static_cast<uint32_t>(pad_hr), "Stream stalled/invalidated: " + format_hresult(pad_hr));
                    client->Stop();
                    return false;
                }
            }
        } else {
            WaitForSingleObject(static_cast<HANDLE>(wake_event_), 5);
            if (stop_requested_.load(std::memory_order_acquire)) {
                break;
            }
        }

        if (sync_dirty_.exchange(false, std::memory_order_acq_rel)) {
            rfl::audio::SyncConfig updated{};
            {
                std::lock_guard<std::mutex> lock(sync_mutex_);
                updated = pending_sync_;
            }
            sync_controller_.configure(updated);
        }

        UINT32 padding = 0;
        hr = client->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            set_error(static_cast<uint32_t>(hr), "GetCurrentPadding failed: " + format_hresult(hr));
            client->Stop();
            return false;
        }

        const UINT32 frames_available = (padding < buffer_frames) ? (buffer_frames - padding) : 0;
        if (frames_available == 0) {
            continue;
        }

        const auto now = std::chrono::steady_clock::now();
        const double dt_s = std::clamp(std::chrono::duration<double>(now - last_tick).count(), 0.001, 0.25);
        last_tick = now;

        const size_t avail_ring_frames = ring_.available_read();
        const double fill_ms = (static_cast<double>(avail_ring_frames + fifo_frames) * 1000.0) / static_cast<double>(config_.input_sample_rate);
        buffer_fill_ms_.store(fill_ms, std::memory_order_relaxed);
        delay_line_.set_delay_ms(manual_delay_ms_.load(std::memory_order_relaxed));

        BYTE* render_data = nullptr;
        hr = render_client->GetBuffer(frames_available, &render_data);
        if (FAILED(hr) || render_data == nullptr) {
            set_error(static_cast<uint32_t>(hr), "IAudioRenderClient::GetBuffer failed: " + format_hresult(hr));
            client->Stop();
            return false;
        }

        if (waiting_for_initial_prime) {
            if (avail_ring_frames + fifo_frames < target_in_frames) {
                render_client->ReleaseBuffer(frames_available, AUDCLNT_BUFFERFLAGS_SILENT);
                peak_linear_.store(0.0f, std::memory_order_relaxed);
                continue;
            }
            waiting_for_initial_prime = false;
        }

        // Update drift PI controller.
        const auto sync = sync_controller_.update(fill_ms, dt_s);
        double active_ratio = base_ratio;
        if (sync.action == rfl::audio::SyncAction::ReprimeHigh) {
            // Drain excess down to target level to restore bounded latency.
            const size_t total_buffered = ring_.available_read();
            if (total_buffered > target_in_frames) {
                ring_.discard(total_buffered - target_in_frames);
            }
            fifo_frames = 0;
            resampler_.reset();
            reprime_events_.fetch_add(1, std::memory_order_relaxed);
        } else if (sync.action == rfl::audio::SyncAction::ReprimeLow) {
            reprime_events_.fetch_add(1, std::memory_order_relaxed);
            waiting_for_initial_prime = true;
            render_client->ReleaseBuffer(frames_available, AUDCLNT_BUFFERFLAGS_SILENT);
            peak_linear_.store(0.0f, std::memory_order_relaxed);
            continue;
        } else {
            active_ratio = base_ratio * sync.ratio_multiplier;
            drift_ppm_.store(sync.drift_ppm, std::memory_order_relaxed);
        }

        resampler_.set_ratio(active_ratio);
        resample_ratio_.store(active_ratio, std::memory_order_relaxed);

        // Pull enough input frames from the lock-free ring into the small contiguous FIFO.
        const size_t need_in = std::min(max_in_fifo, resampler_.estimate_input_frames(frames_available));
        if (fifo_frames < need_in) {
            const size_t pull = need_in - fifo_frames;
            const size_t got = ring_.read(input_fifo.data() + fifo_frames * work_ch, pull);
            fifo_frames += got;
        }

        size_t consumed = 0;
        const size_t produced = resampler_.process(
            input_fifo.data(),
            fifo_frames,
            consumed,
            resampled_buf.data(),
            frames_available);

        if (consumed > 0 && consumed < fifo_frames) {
            const size_t remain = fifo_frames - consumed;
            std::memmove(
                input_fifo.data(),
                input_fifo.data() + consumed * work_ch,
                remain * work_ch * sizeof(float));
            fifo_frames = remain;
        } else if (consumed >= fifo_frames) {
            fifo_frames = 0;
        }

        if (produced < frames_available) {
            underrun_events_.fetch_add(1, std::memory_order_relaxed);
            std::fill_n(
                resampled_buf.data() + produced * work_ch,
                static_cast<size_t>(frames_available - produced) * work_ch,
                0.0f);
        }

        delay_line_.process(resampled_buf.data(), delayed_buf.data(), frames_available);

        const float target_gain = muted_.load(std::memory_order_relaxed)
            ? 0.0f
            : (volume_.load(std::memory_order_relaxed) * master_gain_.load(std::memory_order_relaxed));
        // Simple gentle per-buffer gain smoothing to avoid clicks on slider drag or mute toggle.
        const float gain_step = (target_gain - smoothed_gain) / static_cast<float>(frames_available);
        float peak = 0.0f;
        for (UINT32 f = 0; f < frames_available; ++f) {
            smoothed_gain += gain_step;
            float* fptr = delayed_buf.data() + static_cast<size_t>(f) * work_ch;
            for (uint16_t ch = 0; ch < work_ch; ++ch) {
                const float s = fptr[ch] * smoothed_gain;
                fptr[ch] = s;
                const float a = std::fabs(s);
                if (a > peak) {
                    peak = a;
                }
            }
        }
        smoothed_gain = target_gain;
        // Time-based peak-hold decay (~450 ms time constant) independent of device period.
        const float decay = static_cast<float>(std::exp(-dt_s / 0.45));
        held_peak = std::max(peak, held_peak * decay);
        peak_linear_.store(held_peak, std::memory_order_relaxed);

        rfl::audio::FormatConverter::convert_from_float32(
            delayed_buf.data(),
            work_ch,
            render_data,
            out_fmt,
            frames_available,
            1.0f);

        render_client->ReleaseBuffer(frames_available, 0);
        frames_written_.fetch_add(frames_available, std::memory_order_relaxed);
    }

    client->Stop();
    return true;
}

} // namespace rfl::win
