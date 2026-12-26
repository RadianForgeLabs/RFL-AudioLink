#include "rfl/win/multi_output_engine.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace rfl::win {

MultiOutputEngine::MultiOutputEngine() {
    enumerator_.start_monitoring([this](const DeviceChangeEvent& ev) {
        handle_device_change(ev);
    });
}

MultiOutputEngine::~MultiOutputEngine() {
    stop();
    enumerator_.stop_monitoring();
}

std::vector<rfl::audio::DeviceEndpointInfo> MultiOutputEngine::list_devices(bool active_only, bool probe_client3) const {
    return enumerator_.enumerate_render_endpoints(active_only, probe_client3);
}

bool MultiOutputEngine::start(const EngineStartRequest& request, std::string& error_out) {
    stop();

    if (request.outputs.empty()) {
        error_out = "At least one output endpoint must be selected.";
        return false;
    }
    if (request.outputs.size() > kMaxOutputs) {
        error_out = "Too many outputs selected (maximum is " + std::to_string(kMaxOutputs) + ").";
        return false;
    }

    const std::wstring default_id = enumerator_.get_default_render_endpoint_id();
    const uint32_t engine_sr = 48000;
    const uint16_t engine_ch = 2;

    engine_sample_rate_.store(engine_sr, std::memory_order_relaxed);
    engine_channels_.store(engine_ch, std::memory_order_relaxed);
    prefer_client3_.store(request.prefer_audio_client3, std::memory_order_relaxed);
    mode_.store(request.mode, std::memory_order_release);
    current_sync_config_ = request.sync_config;
    generated_frames_.store(0, std::memory_order_relaxed);
    mute_scratch_.assign(engine_sr / 2 * engine_ch, 0.0f);
    capture_fifo_.assign(engine_sr * engine_ch, 0.0f);
    capture_resampled_.assign(engine_sr * engine_ch, 0.0f);
    capture_fifo_frames_ = 0;
    last_capture_sr_ = 0;
    capture_resampler_.configure(engine_ch, 1.0);

    std::string note;
    const auto all_devices = enumerator_.enumerate_render_endpoints(false, false);

    auto find_meta = [&](const std::wstring& id) -> const rfl::audio::DeviceEndpointInfo* {
        for (const auto& d : all_devices) {
            if (_wcsicmp(d.id.c_str(), id.c_str()) == 0) {
                return &d;
            }
        }
        return nullptr;
    };

    std::vector<std::shared_ptr<OutputPipeline>> created;
    created.reserve(request.outputs.size());

    uint32_t skipped_default_count = 0;
    for (const auto& sel : request.outputs) {
        if (sel.endpoint_id.empty()) {
            continue;
        }
        OutputPipelineConfig pcfg{};
        pcfg.endpoint_id = sel.endpoint_id;
        pcfg.input_sample_rate = engine_sr;
        pcfg.input_channels = engine_ch;
        pcfg.initial_volume = sel.volume;
        pcfg.initial_muted = sel.muted;
        pcfg.initial_delay_ms = sel.manual_delay_ms;
        pcfg.prefer_audio_client3 = request.prefer_audio_client3;
        pcfg.sync_config = request.sync_config;

        if (const auto* meta = find_meta(sel.endpoint_id)) {
            pcfg.friendly_name = meta->friendly_name;
            pcfg.transport = meta->transport;
        } else {
            pcfg.friendly_name = sel.endpoint_id;
        }

        // In MirrorLoopback mode, Windows already routes system audio directly to the default endpoint.
        // Skipping duplicate rendering prevents echo/double-playback on the default headset.
        if (request.mode == rfl::audio::EngineMode::MirrorLoopback &&
            !default_id.empty() &&
            _wcsicmp(sel.endpoint_id.c_str(), default_id.c_str()) == 0) {
            pcfg.skip_render_for_default_mirror = true;
            ++skipped_default_count;
        }

        // In IndependentSplit mode, never route the capture source back into itself (prevents feedback).
        if (request.mode == rfl::audio::EngineMode::IndependentSplit &&
            !request.capture_endpoint_id.empty() &&
            _wcsicmp(sel.endpoint_id.c_str(), request.capture_endpoint_id.c_str()) == 0) {
            continue;
        }

        created.push_back(std::make_shared<OutputPipeline>(pcfg));
    }

    if (created.empty()) {
        error_out = "No valid output endpoint IDs provided.";
        return false;
    }

    if (skipped_default_count > 0) {
        note = "Mirror mode: active Windows default endpoint plays directly via OS (skipped duplicate render to avoid echo). Positive delay compensation applies to secondary outputs; symmetric delay across all outputs requires selecting the RFL AudioLink Virtual Speaker.";
    } else if (request.mode == rfl::audio::EngineMode::IndependentSplit && !request.capture_endpoint_id.empty()) {
        note = "Virtual Endpoint mode: capturing system audio from the selected virtual endpoint and routing symmetrically to all selected outputs with independent delay compensation.";
    }

    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        active_default_endpoint_id_ = default_id;
        status_note_ = note;
    }

    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        pipelines_ = created;
    }

    for (auto& p : created) {
        p->start();
    }

    // Mirror Windows overall volume & mute slider from the virtual capture endpoint
    // (or selected capture endpoint) so taskbar slider & keyboard volume keys work seamlessly!
    if (request.mode == rfl::audio::EngineMode::IndependentSplit && !request.capture_endpoint_id.empty()) {
        volume_watcher_.start(request.capture_endpoint_id, [this](float vol, bool muted) {
            master_volume_.store(vol, std::memory_order_relaxed);
            os_master_muted_.store(muted, std::memory_order_release);
            apply_master_gain();
        });
    } else {
        volume_watcher_.stop();
        os_master_muted_.store(false, std::memory_order_release);
    }
    apply_master_gain();

    running_.store(true, std::memory_order_release);

    if (request.mode == rfl::audio::EngineMode::TestTone) {
        stop_generator_.store(false, std::memory_order_release);
        generator_thread_ = std::thread(
            &MultiOutputEngine::generator_loop,
            this,
            request.test_signal,
            request.test_frequency_hz,
            request.test_level_dbfs);
    } else {
        const CaptureSourceKind preferred =
            (request.mode == rfl::audio::EngineMode::MirrorLoopback && request.prefer_process_loopback)
                ? CaptureSourceKind::ProcessExcludeLoopback
                : CaptureSourceKind::EndpointLoopback;

        const bool started = capture_.start(
            preferred,
            request.capture_endpoint_id,
            engine_sr,
            engine_ch,
            [this](const float* data, size_t frames, const rfl::audio::AudioFormat& fmt) {
                const uint32_t target_sr = engine_sample_rate_.load(std::memory_order_relaxed);
                const uint16_t target_ch = engine_channels_.load(std::memory_order_relaxed);
                if (fmt.channels != target_ch || frames == 0 || data == nullptr) {
                    return;
                }
                if (fmt.sample_rate == target_sr) {
                    push_to_outputs(data, frames);
                    return;
                }
                // Resample endpoint-loopback fallback streams (e.g., 44.1 kHz or 96 kHz -> 48 kHz engine bus).
                if (last_capture_sr_ != fmt.sample_rate) {
                    last_capture_sr_ = fmt.sample_rate;
                    capture_fifo_frames_ = 0;
                    capture_resampler_.configure(
                        target_ch,
                        static_cast<double>(fmt.sample_rate) / static_cast<double>(target_sr));
                }
                const size_t max_fifo = capture_fifo_.size() / target_ch;
                const size_t copy_frames = std::min(frames, max_fifo - capture_fifo_frames_);
                if (copy_frames > 0) {
                    std::memcpy(
                        capture_fifo_.data() + capture_fifo_frames_ * target_ch,
                        data,
                        copy_frames * target_ch * sizeof(float));
                    capture_fifo_frames_ += copy_frames;
                }
                size_t consumed = 0;
                const size_t max_out = capture_resampled_.size() / target_ch;
                const size_t produced = capture_resampler_.process(
                    capture_fifo_.data(),
                    capture_fifo_frames_,
                    consumed,
                    capture_resampled_.data(),
                    max_out);
                if (consumed > 0 && consumed < capture_fifo_frames_) {
                    const size_t remain = capture_fifo_frames_ - consumed;
                    std::memmove(
                        capture_fifo_.data(),
                        capture_fifo_.data() + consumed * target_ch,
                        remain * target_ch * sizeof(float));
                    capture_fifo_frames_ = remain;
                } else if (consumed >= capture_fifo_frames_) {
                    capture_fifo_frames_ = 0;
                }
                if (produced > 0) {
                    push_to_outputs(capture_resampled_.data(), produced);
                }
            },
            [this](uint32_t hr, const std::string& msg) {
                std::lock_guard<std::mutex> lock(meta_mutex_);
                status_note_ = "Capture error (" + format_hresult(static_cast<HRESULT>(hr)) + "): " + msg;
            });

        if (!started) {
            stop();
            error_out = "Failed to start audio capture.";
            return false;
        }
    }

    return true;
}

void MultiOutputEngine::stop() {
    stop_generator_.store(true, std::memory_order_release);
    if (generator_thread_.joinable()) {
        generator_thread_.join();
    }

    capture_.stop();
    volume_watcher_.stop();
    os_master_muted_.store(false, std::memory_order_release);

    std::vector<std::shared_ptr<OutputPipeline>> to_stop;
    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        to_stop.swap(pipelines_);
    }
    for (auto& p : to_stop) {
        p->stop();
    }

    running_.store(false, std::memory_order_release);
    mode_.store(rfl::audio::EngineMode::Idle, std::memory_order_release);
}

void MultiOutputEngine::apply_master_gain() noexcept {
    const bool muted = master_muted_.load(std::memory_order_acquire) ||
                       os_master_muted_.load(std::memory_order_acquire);
    const float gain = muted ? 0.0f : master_volume_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        p->set_master_gain(gain);
    }
}

void MultiOutputEngine::push_to_outputs(const float* interleaved_frames, size_t frames) {
    if (interleaved_frames == nullptr || frames == 0 || calibrating_.load(std::memory_order_acquire)) {
        return;
    }

    // Snapshot shared_ptr list briefly; push_audio itself is wait-free and lock-free.
    // Master volume and mute scaling is applied smoothly inside each OutputPipeline.
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        p->push_audio(interleaved_frames, frames);
    }
}

void MultiOutputEngine::generator_loop(rfl::audio::SignalType signal_type, double frequency_hz, double level_dbfs) {
    const uint32_t sr = engine_sample_rate_.load(std::memory_order_relaxed);
    const uint16_t ch = engine_channels_.load(std::memory_order_relaxed);
    constexpr size_t kChunkFrames = 480; // 10 ms at 48 kHz

    rfl::audio::SignalGenerator gen;
    gen.configure(sr, ch, signal_type, frequency_hz, level_dbfs);
    std::vector<float> chunk(kChunkFrames * ch, 0.0f);

    MmcssScope mmcss(L"Pro Audio");

    using clock = std::chrono::steady_clock;
    const auto tick_duration = std::chrono::microseconds(10000);
    auto next_tick = clock::now();

    while (!stop_generator_.load(std::memory_order_acquire)) {
        gen.generate(chunk.data(), kChunkFrames);
        push_to_outputs(chunk.data(), kChunkFrames);
        generated_frames_.fetch_add(kChunkFrames, std::memory_order_relaxed);

        next_tick += tick_duration;
        const auto now = clock::now();
        if (next_tick > now) {
            std::this_thread::sleep_until(next_tick);
        } else if (now - next_tick > std::chrono::milliseconds(100)) {
            next_tick = now;
        }
    }
}

void MultiOutputEngine::handle_device_change(const DeviceChangeEvent& ev) {
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }

    if (ev.kind == DeviceChangeKind::StateChanged && ev.new_state == DEVICE_STATE_ACTIVE) {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        for (auto& p : pipelines_) {
            if (_wcsicmp(p->endpoint_id().c_str(), ev.endpoint_id.c_str()) == 0) {
                p->trigger_reconnect_now();
            }
        }
    } else if (ev.kind == DeviceChangeKind::Added) {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        for (auto& p : pipelines_) {
            if (_wcsicmp(p->endpoint_id().c_str(), ev.endpoint_id.c_str()) == 0) {
                p->trigger_reconnect_now();
            }
        }
    } else if (ev.kind == DeviceChangeKind::DefaultChanged && ev.default_role == eMultimedia) {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        active_default_endpoint_id_ = ev.endpoint_id;
    }
}

bool MultiOutputEngine::set_output_volume(const std::wstring& endpoint_id, float volume) {
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        if (_wcsicmp(p->endpoint_id().c_str(), endpoint_id.c_str()) == 0) {
            p->set_volume(volume);
            return true;
        }
    }
    return false;
}

bool MultiOutputEngine::set_output_muted(const std::wstring& endpoint_id, bool muted) {
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        if (_wcsicmp(p->endpoint_id().c_str(), endpoint_id.c_str()) == 0) {
            p->set_muted(muted);
            return true;
        }
    }
    return false;
}

bool MultiOutputEngine::set_output_delay_ms(const std::wstring& endpoint_id, double delay_ms) {
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        if (_wcsicmp(p->endpoint_id().c_str(), endpoint_id.c_str()) == 0) {
            p->set_delay_ms(delay_ms);
            return true;
        }
    }
    return false;
}

void MultiOutputEngine::set_master_volume(float volume) {
    const float v = std::clamp(volume, 0.0f, 1.0f);
    master_volume_.store(v, std::memory_order_relaxed);
    if (volume_watcher_.is_active()) {
        volume_watcher_.set_volume(v);
    }
    apply_master_gain();
}

void MultiOutputEngine::set_master_mute(bool muted) {
    master_muted_.store(muted, std::memory_order_release);
    if (volume_watcher_.is_active()) {
        volume_watcher_.set_mute(muted);
    }
    apply_master_gain();
}

CalibrationReport MultiOutputEngine::run_auto_sync() {
    CalibrationReport report{};
    if (!running_.load(std::memory_order_acquire)) {
        report.message = "Start streaming before running Auto Sync.";
        return report;
    }

    std::vector<std::shared_ptr<OutputPipeline>> copy;
    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        for (const auto& p : pipelines_) {
            const auto st = p->snapshot().state;
            if (st == rfl::audio::PipelineState::Running) {
                copy.push_back(p);
            }
        }
    }

    if (copy.size() < 2) {
        report.message = "Connect and stream at least 2 outputs to auto-sync.";
        return report;
    }

    // Save current per-device state so we can restore cleanly on partial/failed calibration.
    struct SavedState {
        std::shared_ptr<OutputPipeline> pipeline;
        bool muted = false;
        double delay_ms = 0.0;
        std::wstring id;
        std::wstring name;
    };
    std::vector<SavedState> saved;
    saved.reserve(copy.size());
    for (const auto& p : copy) {
        const auto s = p->snapshot();
        saved.push_back({p, s.is_muted, s.manual_delay_ms, s.endpoint_id, s.friendly_name});
    }

    const auto chirp_stereo = AcousticCalibrator::build_chirp_stereo(-15.0);
    const auto chirp_mono = AcousticCalibrator::build_chirp_mono();
    const std::vector<float> silence_10ms(480 * 2, 0.0f);

    calibrating_.store(true, std::memory_order_release);
    // Briefly wait for any in-flight capture callback to exit push_to_outputs.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // Ensure full audible probe gain during chirp (restore right after).
    const float prev_master_vol = master_volume_.load(std::memory_order_relaxed);
    const bool prev_master_mute = master_muted_.load(std::memory_order_relaxed);
    const bool prev_os_mute = os_master_muted_.load(std::memory_order_relaxed);
    for (const auto& s : saved) {
        s.pipeline->set_master_gain(1.0f);
        s.pipeline->set_muted(true);
        s.pipeline->set_delay_ms(0.0);
    }

    size_t detected_count = 0;
    double max_latency_ms = 0.0;
    std::string mic_error;

    for (size_t i = 0; i < saved.size(); ++i) {
        CalibrationDeviceResult res{};
        res.endpoint_id = saved[i].id;
        res.friendly_name = saved[i].name;

        // Unmute ONLY target headset i for its chirp probe.
        saved[i].pipeline->set_muted(false);

        std::vector<float> recorded;
        uint32_t rec_sr = 0;
        std::string rec_err;
        bool rec_ok = false;

        std::thread mic_thread([&]() {
            rec_ok = AcousticCalibrator::record_default_mic(780, recorded, rec_sr, rec_err);
        });

        // Prime target pipeline with 150 ms silence while mic opens and stabilizes.
        const auto t_start = std::chrono::steady_clock::now();
        constexpr int kChirpOffsetMs = 160;
        for (int ms = 0; ms < kChirpOffsetMs; ms += 10) {
            saved[i].pipeline->push_audio(silence_10ms.data(), 480);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        const double chirp_push_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t_start).count();
        saved[i].pipeline->push_audio(chirp_stereo.data(), AcousticCalibrator::kChirpFrames);

        // Keep pipeline primed with silence while listening for the acoustic arrival.
        for (int ms = 0; ms < 560; ms += 10) {
            saved[i].pipeline->push_audio(silence_10ms.data(), 480);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        mic_thread.join();
        saved[i].pipeline->set_muted(true);

        if (!rec_ok) {
            mic_error = rec_err;
            res.note = rec_err;
            report.results.push_back(std::move(res));
            break;
        }

        double arr_ms = 0.0;
        double snr = 0.0;
        if (AcousticCalibrator::find_chirp_arrival_ms(
                recorded, rec_sr, chirp_mono, AcousticCalibrator::kSampleRate,
                chirp_push_ms, chirp_push_ms + 500.0, arr_ms, snr) && snr >= 3.0) {
            res.detected = true;
            res.measured_latency_ms = std::max(0.0, arr_ms - chirp_push_ms);
            res.snr = snr;
            res.note = "Detected";
            max_latency_ms = std::max(max_latency_ms, res.measured_latency_ms);
            ++detected_count;
        } else {
            res.snr = snr;
            res.note = "Low SNR (bring headset closer to mic)";
        }

        report.results.push_back(std::move(res));
    }

    // Restore original mutes and master gain.
    master_volume_.store(prev_master_vol, std::memory_order_relaxed);
    master_muted_.store(prev_master_mute, std::memory_order_relaxed);
    os_master_muted_.store(prev_os_mute, std::memory_order_relaxed);
    for (const auto& s : saved) {
        s.pipeline->set_muted(s.muted);
    }
    apply_master_gain();

    if (!mic_error.empty()) {
        for (const auto& s : saved) {
            s.pipeline->set_delay_ms(s.delay_ms);
        }
        calibrating_.store(false, std::memory_order_release);
        report.ok = false;
        report.message = "Auto Sync failed: " + mic_error;
        return report;
    }

    if (detected_count < 2) {
        for (const auto& s : saved) {
            s.pipeline->set_delay_ms(s.delay_ms);
        }
        calibrating_.store(false, std::memory_order_release);
        report.ok = false;
        report.message = "Could not hear at least 2 headsets clearly. Place headsets near the laptop mic, turn volume up, and retry Auto Sync.";
        return report;
    }

    std::string summary = "Auto Sync applied: ";
    bool first = true;
    for (size_t i = 0; i < report.results.size(); ++i) {
        auto& r = report.results[i];
        if (r.detected) {
            r.applied_delay_ms = std::clamp(max_latency_ms - r.measured_latency_ms, 0.0, 500.0);
            saved[i].pipeline->set_delay_ms(r.applied_delay_ms);
        } else {
            saved[i].pipeline->set_delay_ms(saved[i].delay_ms);
        }
        if (!first) summary += ", ";
        first = false;
        summary += wide_to_utf8(r.friendly_name) + (r.detected ? (" +" + std::to_string(static_cast<int>(r.applied_delay_ms + 0.5)) + "ms") : " (skipped)");
    }

    calibrating_.store(false, std::memory_order_release);
    report.ok = true;
    report.message = summary;
    return report;
}

void MultiOutputEngine::set_sync_config(const rfl::audio::SyncConfig& sync_config) {
    current_sync_config_ = sync_config;
    std::lock_guard<std::mutex> lock(pipelines_mutex_);
    for (auto& p : pipelines_) {
        p->set_sync_config(sync_config);
    }
}

bool MultiOutputEngine::add_output(const EngineOutputSelection& selection, std::string& error_out) {
    if (!running_.load(std::memory_order_acquire)) {
        error_out = "Engine is not running.";
        return false;
    }

    rfl::audio::DeviceEndpointInfo meta{};
    enumerator_.get_endpoint_info(selection.endpoint_id, meta, false);

    std::wstring default_id;
    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        default_id = active_default_endpoint_id_;
    }

    OutputPipelineConfig pcfg{};
    pcfg.endpoint_id = selection.endpoint_id;
    pcfg.friendly_name = meta.friendly_name.empty() ? selection.endpoint_id : meta.friendly_name;
    pcfg.transport = meta.transport;
    pcfg.input_sample_rate = engine_sample_rate_.load(std::memory_order_relaxed);
    pcfg.input_channels = engine_channels_.load(std::memory_order_relaxed);
    pcfg.initial_volume = selection.volume;
    pcfg.initial_muted = selection.muted;
    pcfg.initial_delay_ms = selection.manual_delay_ms;
    pcfg.prefer_audio_client3 = prefer_client3_.load(std::memory_order_relaxed);
    pcfg.sync_config = current_sync_config_;
    pcfg.skip_render_for_default_mirror =
        (mode_.load(std::memory_order_relaxed) == rfl::audio::EngineMode::MirrorLoopback &&
         !default_id.empty() &&
         _wcsicmp(selection.endpoint_id.c_str(), default_id.c_str()) == 0);

    auto pipeline = std::make_shared<OutputPipeline>(pcfg);
    const bool muted = master_muted_.load(std::memory_order_acquire) ||
                       os_master_muted_.load(std::memory_order_acquire);
    pipeline->set_master_gain(muted ? 0.0f : master_volume_.load(std::memory_order_relaxed));

    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        if (pipelines_.size() >= kMaxOutputs) {
            error_out = "Maximum output count reached.";
            return false;
        }
        for (const auto& existing : pipelines_) {
            if (_wcsicmp(existing->endpoint_id().c_str(), selection.endpoint_id.c_str()) == 0) {
                error_out = "Endpoint already active.";
                return false;
            }
        }
        pipelines_.push_back(pipeline);
    }

    pipeline->start();
    return true;
}

bool MultiOutputEngine::remove_output(const std::wstring& endpoint_id) {
    std::shared_ptr<OutputPipeline> removed;
    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        auto it = std::find_if(pipelines_.begin(), pipelines_.end(), [&](const auto& p) {
            return _wcsicmp(p->endpoint_id().c_str(), endpoint_id.c_str()) == 0;
        });
        if (it == pipelines_.end()) {
            return false;
        }
        removed = *it;
        pipelines_.erase(it);
    }
    if (removed) {
        removed->stop();
    }
    return true;
}

EngineStatusSnapshot MultiOutputEngine::status() const {
    EngineStatusSnapshot snap{};
    snap.is_running = running_.load(std::memory_order_acquire);
    snap.mode = mode_.load(std::memory_order_acquire);
    snap.capture_kind = capture_.active_kind();
    snap.engine_sample_rate = engine_sample_rate_.load(std::memory_order_relaxed);
    snap.engine_channels = engine_channels_.load(std::memory_order_relaxed);
    snap.capture_frames = (snap.mode == rfl::audio::EngineMode::TestTone)
        ? generated_frames_.load(std::memory_order_relaxed)
        : capture_.frames_captured();
    snap.master_volume = master_volume_.load(std::memory_order_relaxed);
    snap.master_muted = master_muted_.load(std::memory_order_acquire) || os_master_muted_.load(std::memory_order_acquire);
    snap.os_volume_linked = volume_watcher_.is_active();

    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        snap.default_endpoint_id = active_default_endpoint_id_;
        snap.note = status_note_;
    }

    std::vector<std::shared_ptr<OutputPipeline>> copy;
    {
        std::lock_guard<std::mutex> lock(pipelines_mutex_);
        copy = pipelines_;
    }
    snap.outputs.reserve(copy.size());
    for (const auto& p : copy) {
        snap.outputs.push_back(p->snapshot());
    }
    return snap;
}

} // namespace rfl::win
