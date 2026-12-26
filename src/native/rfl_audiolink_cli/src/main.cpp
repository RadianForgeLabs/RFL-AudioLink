#include "rfl/win/com_scope.hpp"
#include "rfl/win/device_enumerator.hpp"
#include "rfl/win/multi_output_engine.hpp"

#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

std::atomic<bool> g_stop{false};

BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stop.store(true, std::memory_order_release);
        return TRUE;
    }
    return FALSE;
}

double get_process_rss_mb() {
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
}

uint64_t filetime_to_u64(const FILETIME& ft) {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

struct CpuSampler {
    uint64_t prev_proc = 0;
    uint64_t prev_wall = 0;
    DWORD cpu_count = 1;

    void init() {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        cpu_count = std::max<DWORD>(1, si.dwNumberOfProcessors);
        FILETIME ct{}, et{}, kt{}, ut{}, now{};
        GetProcessTimes(GetCurrentProcess(), &ct, &et, &kt, &ut);
        GetSystemTimeAsFileTime(&now);
        prev_proc = filetime_to_u64(kt) + filetime_to_u64(ut);
        prev_wall = filetime_to_u64(now);
    }

    double sample_percent() {
        FILETIME ct{}, et{}, kt{}, ut{}, now{};
        GetProcessTimes(GetCurrentProcess(), &ct, &et, &kt, &ut);
        GetSystemTimeAsFileTime(&now);
        const uint64_t proc = filetime_to_u64(kt) + filetime_to_u64(ut);
        const uint64_t wall = filetime_to_u64(now);
        const uint64_t d_proc = proc - prev_proc;
        const uint64_t d_wall = wall - prev_wall;
        prev_proc = proc;
        prev_wall = wall;
        if (d_wall == 0) {
            return 0.0;
        }
        return (100.0 * static_cast<double>(d_proc)) / (static_cast<double>(d_wall) * cpu_count);
    }
};

void print_usage() {
    std::cout
        << "RFL AudioLink Diagnostic & Prototype CLI (v0.1.0)\n\n"
        << "Commands:\n"
        << "  list [--all] [--json]               List audio render endpoints with BT metadata & battery\n"
        << "  probe                               Probe IAudioClient / IAudioClient3 capabilities\n"
        << "  monitor [--seconds N]               Monitor device add/remove/state/default changes\n"
        << "  play-tone --seconds N [--db -24] [--signal chime|sine|silence] [--report path.md] [--bt-only | --endpoints id1 id2 ...]\n"
        << "  mirror --seconds N [--no-process-loopback] [--report path.md] [--endpoints id1 id2 ...]\n"
        << "  split --capture <id> --seconds N [--report path.md] --endpoints id1 id2 ...\n";
}

int cmd_list(bool active_only, bool as_json) {
    rfl::win::DeviceEnumerator enumerator;
    const auto devices = enumerator.enumerate_render_endpoints(active_only, true);

    if (as_json) {
        std::cout << "[\n";
        for (size_t i = 0; i < devices.size(); ++i) {
            const auto& d = devices[i];
            std::cout << "  {"
                      << "\"id\":\"" << rfl::win::json_escape(rfl::win::wide_to_utf8(d.id)) << "\","
                      << "\"name\":\"" << rfl::win::json_escape(rfl::win::wide_to_utf8(d.friendly_name)) << "\","
                      << "\"transport\":\"" << rfl::audio::to_string(d.transport) << "\","
                      << "\"active\":" << (d.is_active ? "true" : "false") << ","
                      << "\"bluetooth\":" << (d.is_bluetooth ? "true" : "false") << ","
                      << "\"defaultMultimedia\":" << (d.is_default_multimedia ? "true" : "false") << ","
                      << "\"battery\":" << d.battery_percent << ","
                      << "\"sampleRate\":" << d.mix_format.sample_rate << ","
                      << "\"channels\":" << d.mix_format.channels << ","
                      << "\"format\":\"" << rfl::audio::to_string(d.mix_format.sample_format) << "\","
                      << "\"client3\":" << (d.supports_audio_client3 ? "true" : "false")
                      << "}" << (i + 1 < devices.size() ? "," : "") << "\n";
        }
        std::cout << "]\n";
        return 0;
    }

    std::cout << "Found " << devices.size() << (active_only ? " active" : " total") << " render endpoint(s):\n\n";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        std::cout << "[" << i << "] " << rfl::win::wide_to_utf8(d.friendly_name);
        if (d.is_default_multimedia) std::cout << "  [DEFAULT-MEDIA]";
        if (d.is_default_console) std::cout << "  [DEFAULT-CONSOLE]";
        if (d.is_default_communications) std::cout << "  [DEFAULT-COMMS]";
        if (!d.is_active) std::cout << "  [INACTIVE]";
        std::cout << "\n";
        std::cout << "    ID:        " << rfl::win::wide_to_utf8(d.id) << "\n";
        std::cout << "    Transport: " << rfl::audio::to_string(d.transport)
                  << " (BT=" << (d.is_bluetooth ? "yes" : "no")
                  << ", Enum=" << rfl::win::wide_to_utf8(d.enumerator_name) << ")\n";
        if (!d.bluetooth_address.empty()) {
            std::cout << "    BT Addr:   " << rfl::win::wide_to_utf8(d.bluetooth_address) << "\n";
        }
        if (d.battery_percent >= 0) {
            std::cout << "    Battery:   " << d.battery_percent << "%\n";
        } else if (d.is_bluetooth) {
            std::cout << "    Battery:   not reported by driver\n";
        }
        if (d.mix_format.is_valid()) {
            std::cout << "    MixFormat: " << d.mix_format.sample_rate << " Hz, "
                      << d.mix_format.channels << " ch, "
                      << rfl::audio::to_string(d.mix_format.sample_format) << "\n";
        }
        if (d.supports_audio_client3) {
            const double def_ms = d.mix_format.frames_to_ms(d.default_period_frames);
            const double min_ms = d.mix_format.frames_to_ms(d.min_period_frames);
            std::cout << std::fixed << std::setprecision(2)
                      << "    Client3:   yes (default=" << d.default_period_frames << "f/" << def_ms
                      << "ms, min=" << d.min_period_frames << "f/" << min_ms
                      << "ms, max=" << d.max_period_frames << "f)\n";
        } else if (d.is_active) {
            std::cout << "    Client3:   no (will use standard IAudioClient)\n";
        }
        std::cout << "\n";
    }
    return 0;
}

int cmd_monitor(int seconds) {
    rfl::win::DeviceEnumerator enumerator;
    if (!enumerator.start_monitoring([](const rfl::win::DeviceChangeEvent& ev) {
            const char* kind = "Unknown";
            switch (ev.kind) {
                case rfl::win::DeviceChangeKind::Added: kind = "Added"; break;
                case rfl::win::DeviceChangeKind::Removed: kind = "Removed"; break;
                case rfl::win::DeviceChangeKind::StateChanged: kind = "StateChanged"; break;
                case rfl::win::DeviceChangeKind::DefaultChanged: kind = "DefaultChanged"; break;
                case rfl::win::DeviceChangeKind::PropertyChanged: kind = "PropertyChanged"; break;
            }
            if (ev.kind != rfl::win::DeviceChangeKind::PropertyChanged) {
                std::cout << "[EVENT] " << kind
                          << " id=" << rfl::win::wide_to_utf8(ev.endpoint_id)
                          << " state=" << ev.new_state
                          << " role=" << ev.default_role << "\n";
                std::cout.flush();
            }
        })) {
        std::cerr << "Failed to register IMMNotificationClient.\n";
        return 1;
    }
    std::cout << "Monitoring audio device changes for " << seconds << "s (Ctrl+C to stop)...\n";
    for (int i = 0; i < seconds * 10 && !g_stop.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    enumerator.stop_monitoring();
    return 0;
}

struct OutputAgg {
    std::string name;
    std::string id;
    std::string state;
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    double fill_min = std::numeric_limits<double>::max();
    double fill_max = 0.0;
    double fill_sum = 0.0;
    double drift_min = std::numeric_limits<double>::max();
    double drift_max = std::numeric_limits<double>::lowest();
    double drift_sum = 0.0;
    uint64_t samples = 0;
    uint64_t frames_written = 0;
    uint64_t underruns = 0;
    uint64_t overruns = 0;
    uint64_t drops = 0;
    uint64_t reprimes = 0;
    uint32_t reconnects = 0;
    std::string last_error;
};

int run_stream_session(const rfl::win::EngineStartRequest& req, int seconds, const std::wstring& report_path) {
    rfl::win::MultiOutputEngine engine;
    std::string err;
    if (!engine.start(req, err)) {
        std::cerr << "Failed to start engine: " << err << "\n";
        return 1;
    }

    CpuSampler cpu;
    cpu.init();

    const double start_rss_mb = get_process_rss_mb();
    double max_rss_mb = start_rss_mb;
    double end_rss_mb = start_rss_mb;
    double cpu_sum = 0.0;
    double cpu_max = 0.0;
    uint64_t cpu_samples = 0;
    std::unordered_map<std::wstring, OutputAgg> aggs;

    const auto start_time = std::chrono::steady_clock::now();
    std::cout << "Running mode=" << rfl::audio::to_string(req.mode)
              << " outputs=" << req.outputs.size()
              << " duration=" << seconds << "s\n";

    while (!g_stop.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const auto s = engine.status();
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();
        const double cpu_pct = cpu.sample_percent();
        const double rss_mb = get_process_rss_mb();
        cpu_sum += cpu_pct;
        cpu_max = std::max(cpu_max, cpu_pct);
        ++cpu_samples;
        max_rss_mb = std::max(max_rss_mb, rss_mb);
        end_rss_mb = rss_mb;

        const char* source_label = "EndpointLoopback";
        if (s.mode == rfl::audio::EngineMode::TestTone) {
            source_label = "TestToneGenerator";
        } else if (s.capture_kind == rfl::win::CaptureSourceKind::ProcessExcludeLoopback) {
            source_label = "ProcessLoopback";
        }

        std::cout << std::fixed << std::setprecision(1)
                  << "\n[t=" << elapsed << "s] source=" << source_label
                  << " frames=" << s.capture_frames
                  << " cpu=" << cpu_pct << "% rss=" << rss_mb << "MB\n";
        if (!s.note.empty()) {
            std::cout << "  Note: " << s.note << "\n";
        }
        for (const auto& o : s.outputs) {
            auto& agg = aggs[o.endpoint_id];
            agg.name = rfl::win::wide_to_utf8(o.friendly_name);
            agg.id = rfl::win::wide_to_utf8(o.endpoint_id);
            agg.state = std::string(rfl::audio::to_string(o.state));
            agg.sample_rate = o.sample_rate;
            agg.channels = o.channels;
            agg.frames_written = o.frames_written;
            agg.underruns = o.underrun_events;
            agg.overruns = o.overrun_events;
            agg.drops = o.dropped_frames;
            agg.reprimes = o.reprime_events;
            agg.reconnects = o.reconnect_attempts;
            agg.last_error = o.last_error;
            if (o.state == rfl::audio::PipelineState::Running && o.frames_written > 0) {
                agg.fill_min = std::min(agg.fill_min, o.current_buffer_fill_ms);
                agg.fill_max = std::max(agg.fill_max, o.current_buffer_fill_ms);
                agg.fill_sum += o.current_buffer_fill_ms;
                agg.drift_min = std::min(agg.drift_min, o.drift_ppm);
                agg.drift_max = std::max(agg.drift_max, o.drift_ppm);
                agg.drift_sum += o.drift_ppm;
                ++agg.samples;
            }

            std::cout << std::fixed << std::setprecision(2)
                      << "  - " << agg.name
                      << " [" << agg.state << "]"
                      << " fmt=" << o.sample_rate << "Hz/" << o.channels << "ch"
                      << " c3=" << (o.used_audio_client3 ? "y" : "n")
                      << " frames=" << o.frames_written
                      << " fill=" << o.current_buffer_fill_ms << "/" << o.target_buffer_ms << "ms"
                      << " stackLat=" << o.stack_latency_ms << "ms"
                      << " period=" << o.device_period_ms << "ms"
                      << " drift=" << o.drift_ppm << "ppm"
                      << " ur=" << o.underrun_events
                      << " or=" << o.overrun_events
                      << " drop=" << o.dropped_frames
                      << " repr=" << o.reprime_events
                      << " rec=" << o.reconnect_attempts
                      << " peak=" << o.peak_linear;
            if (!o.last_error.empty()) {
                std::cout << " err=\"" << o.last_error << "\"";
            }
            std::cout << "\n";
        }
        std::cout.flush();

        if (seconds > 0 && elapsed >= static_cast<double>(seconds)) {
            break;
        }
    }

    const auto final_snap = engine.status();
    const double total_elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();
    engine.stop();

    const double avg_cpu = cpu_samples > 0 ? (cpu_sum / static_cast<double>(cpu_samples)) : 0.0;
    const double rss_delta = end_rss_mb - start_rss_mb;

    std::ostringstream md;
    md << "# RFL AudioLink Soak & Compatibility Report\n\n"
       << "- **Mode**: `" << rfl::audio::to_string(req.mode) << "`\n"
       << "- **Duration**: " << std::fixed << std::setprecision(1) << total_elapsed << " s\n"
       << "- **Outputs Configured**: " << final_snap.outputs.size() << "\n"
       << "- **CPU Usage**: avg " << std::setprecision(2) << avg_cpu << "%, max " << cpu_max << "%\n"
       << "- **Memory (RSS)**: start " << start_rss_mb << " MB, end " << end_rss_mb
       << " MB, peak " << max_rss_mb << " MB (delta " << std::showpos << rss_delta << std::noshowpos << " MB)\n\n"
       << "| Endpoint | State | Format | Frames | Avg Fill (ms) | Fill Range (ms) | Avg Drift (ppm) | Drift Range (ppm) | UR | OR | Drops | Reprimes | Reconnects |\n"
       << "|---|---|---|---:|---:|---|---:|---|---:|---:|---:|---:|---:|\n";

    for (const auto& o : final_snap.outputs) {
        auto it = aggs.find(o.endpoint_id);
        if (it == aggs.end()) continue;
        const auto& a = it->second;
        const double avg_fill = a.samples > 0 ? a.fill_sum / static_cast<double>(a.samples) : 0.0;
        const double avg_drift = a.samples > 0 ? a.drift_sum / static_cast<double>(a.samples) : 0.0;
        md << "| " << a.name << " | " << a.state << " | " << a.sample_rate << " Hz / " << a.channels << " ch | "
           << a.frames_written << " | " << std::setprecision(2) << avg_fill << " | ";
        if (a.samples > 0) {
            md << a.fill_min << "–" << a.fill_max;
        } else {
            md << "—";
        }
        md << " | " << avg_drift << " | ";
        if (a.samples > 0) {
            md << a.drift_min << " to " << a.drift_max;
        } else {
            md << "—";
        }
        md << " | " << a.underruns << " | " << a.overruns << " | " << a.drops
           << " | " << a.reprimes << " | " << a.reconnects << " |\n";
    }

    if (!report_path.empty()) {
        std::ofstream ofs(report_path.c_str(), std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << md.str();
            std::cout << "\nSaved Markdown report to: " << rfl::win::wide_to_utf8(report_path) << "\n";
        } else {
            std::cerr << "\nWarning: failed to write report to " << rfl::win::wide_to_utf8(report_path) << "\n";
        }
    }

    std::cout << "\n" << std::fixed << std::setprecision(2)
              << "Summary: CPU avg=" << avg_cpu << "% max=" << cpu_max
              << "% | RSS start=" << start_rss_mb << "MB end=" << end_rss_mb
              << "MB peak=" << max_rss_mb << "MB (delta=" << std::showpos << rss_delta << std::noshowpos << "MB)\n";

    int running_ok = 0;
    int skipped_ok = 0;
    for (const auto& o : final_snap.outputs) {
        if (o.state == rfl::audio::PipelineState::Running && o.frames_written > 0) {
            ++running_ok;
        } else if (o.state == rfl::audio::PipelineState::SkippedDefaultMirror) {
            ++skipped_ok;
        }
    }
    std::cout << "Final: " << running_ok << " streaming pipeline(s), "
              << skipped_ok << " default-mirror skipped, total=" << final_snap.outputs.size() << "\n";
    return (running_ok > 0) ? 0 : 2;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    rfl::win::ComInitScope com;
    if (!com.ok()) {
        std::cerr << "CoInitializeEx failed: " << rfl::win::format_hresult(com.hr()) << "\n";
        return 1;
    }

    SetConsoleCtrlHandler(on_ctrl, TRUE);

    if (argc < 2) {
        print_usage();
        return 0;
    }

    const std::wstring cmd = argv[1];
    if (cmd == L"list" || cmd == L"probe") {
        bool active_only = true;
        bool as_json = false;
        for (int i = 2; i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--all") active_only = false;
            else if (a == L"--json") as_json = true;
        }
        return cmd_list(active_only, as_json);
    }

    if (cmd == L"monitor") {
        int seconds = 15;
        for (int i = 2; i < argc; ++i) {
            if (std::wstring(argv[i]) == L"--seconds" && i + 1 < argc) {
                seconds = std::max(1, _wtoi(argv[++i]));
            }
        }
        return cmd_monitor(seconds);
    }

    if (cmd == L"play-tone" || cmd == L"mirror" || cmd == L"split") {
        rfl::win::EngineStartRequest req{};
        req.mode = (cmd == L"play-tone")
            ? rfl::audio::EngineMode::TestTone
            : (cmd == L"split" ? rfl::audio::EngineMode::IndependentSplit : rfl::audio::EngineMode::MirrorLoopback);

        int seconds = 5;
        bool bt_only = false;
        bool reading_endpoints = false;
        std::wstring report_path;

        for (int i = 2; i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--seconds" && i + 1 < argc) {
                seconds = std::max(1, _wtoi(argv[++i]));
                reading_endpoints = false;
            } else if (a == L"--report" && i + 1 < argc) {
                report_path = argv[++i];
                reading_endpoints = false;
            } else if (a == L"--db" && i + 1 < argc) {
                req.test_level_dbfs = _wtof(argv[++i]);
                reading_endpoints = false;
            } else if (a == L"--freq" && i + 1 < argc) {
                req.test_frequency_hz = _wtof(argv[++i]);
                reading_endpoints = false;
            } else if (a == L"--signal" && i + 1 < argc) {
                const std::wstring sig = argv[++i];
                if (sig == L"sine") req.test_signal = rfl::audio::SignalType::Sine;
                else if (sig == L"silence") req.test_signal = rfl::audio::SignalType::Silence;
                else req.test_signal = rfl::audio::SignalType::GentlePulseChime;
                reading_endpoints = false;
            } else if (a == L"--capture" && i + 1 < argc) {
                req.capture_endpoint_id = argv[++i];
                reading_endpoints = false;
            } else if (a == L"--target-ms" && i + 1 < argc) {
                req.sync_config.target_buffer_ms = std::clamp(_wtof(argv[++i]), 20.0, 250.0);
                reading_endpoints = false;
            } else if (a == L"--no-process-loopback") {
                req.prefer_process_loopback = false;
                reading_endpoints = false;
            } else if (a == L"--client3") {
                req.prefer_audio_client3 = true;
                reading_endpoints = false;
            } else if (a == L"--bt-only") {
                bt_only = true;
                reading_endpoints = false;
            } else if (a == L"--endpoints") {
                reading_endpoints = true;
            } else if (reading_endpoints) {
                rfl::win::EngineOutputSelection sel{};
                sel.endpoint_id = a;
                req.outputs.push_back(std::move(sel));
            }
        }

        if (req.outputs.empty()) {
            rfl::win::DeviceEnumerator enumerator;
            const auto devices = enumerator.enumerate_render_endpoints(true, false);
            for (const auto& d : devices) {
                if (bt_only) {
                    if (d.transport == rfl::audio::TransportType::BluetoothClassicA2dp ||
                        d.transport == rfl::audio::TransportType::BluetoothLeAudio) {
                        req.outputs.push_back({d.id, 1.0f, false, 0.0});
                    }
                } else if (d.transport != rfl::audio::TransportType::BluetoothHandsFree) {
                    req.outputs.push_back({d.id, 1.0f, false, 0.0});
                }
            }
        }

        if (req.outputs.empty()) {
            std::cerr << "No matching output endpoints found.\n";
            return 1;
        }
        return run_stream_session(req, seconds, report_path);
    }

    print_usage();
    return 1;
}
