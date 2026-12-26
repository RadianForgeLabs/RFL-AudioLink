#include "rfl/win/ipc_server.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <sddl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace rfl::win {

namespace {

std::string get_current_user_sid_string() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return "local";
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        CloseHandle(token);
        return "local";
    }
    std::vector<BYTE> buf(size);
    std::string sid_str = "local";
    if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
        LPSTR raw_sid = nullptr;
        if (ConvertSidToStringSidA(tu->User.Sid, &raw_sid) && raw_sid != nullptr) {
            sid_str = raw_sid;
            LocalFree(raw_sid);
        }
    }
    CloseHandle(token);
    return sid_str;
}

// Minimal, strict JSON value extraction helpers for our flat command protocol.
// Avoids pulling an extra third-party JSON library into the native audio engine.
std::string unescape_json_string(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            const char n = raw[++i];
            switch (n) {
                case '\"': out.push_back('\"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(n); break;
            }
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

bool find_json_value_start(const std::string& json, const std::string& key, size_t& pos) {
    const std::string needle = "\"" + key + "\"";
    size_t idx = json.find(needle);
    if (idx == std::string::npos) {
        return false;
    }
    idx = json.find(':', idx + needle.size());
    if (idx == std::string::npos) {
        return false;
    }
    ++idx;
    while (idx < json.size() && std::isspace(static_cast<unsigned char>(json[idx]))) {
        ++idx;
    }
    pos = idx;
    return idx < json.size();
}

bool json_get_string(const std::string& json, const std::string& key, std::string& out) {
    size_t pos = 0;
    if (!find_json_value_start(json, key, pos) || json[pos] != '\"') {
        return false;
    }
    ++pos;
    std::string raw;
    while (pos < json.size()) {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            raw.push_back(json[pos]);
            raw.push_back(json[pos + 1]);
            pos += 2;
            continue;
        }
        if (json[pos] == '\"') {
            out = unescape_json_string(raw);
            return true;
        }
        raw.push_back(json[pos++]);
    }
    return false;
}

bool json_get_double(const std::string& json, const std::string& key, double& out) {
    size_t pos = 0;
    if (!find_json_value_start(json, key, pos)) {
        return false;
    }
    char* end = nullptr;
    const double val = std::strtod(json.c_str() + pos, &end);
    if (end == json.c_str() + pos) {
        return false;
    }
    out = val;
    return true;
}

bool json_get_bool(const std::string& json, const std::string& key, bool& out) {
    size_t pos = 0;
    if (!find_json_value_start(json, key, pos)) {
        return false;
    }
    if (json.compare(pos, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

std::vector<std::string> json_get_string_array(const std::string& json, const std::string& key) {
    std::vector<std::string> out;
    size_t pos = 0;
    if (!find_json_value_start(json, key, pos) || json[pos] != '[') {
        return out;
    }
    ++pos;
    while (pos < json.size()) {
        while (pos < json.size() && (std::isspace(static_cast<unsigned char>(json[pos])) || json[pos] == ',')) {
            ++pos;
        }
        if (pos >= json.size() || json[pos] == ']') {
            break;
        }
        if (json[pos] != '\"') {
            break;
        }
        ++pos;
        std::string raw;
        while (pos < json.size()) {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                raw.push_back(json[pos]);
                raw.push_back(json[pos + 1]);
                pos += 2;
                continue;
            }
            if (json[pos] == '\"') {
                ++pos;
                break;
            }
            raw.push_back(json[pos++]);
        }
        out.push_back(unescape_json_string(raw));
    }
    return out;
}

std::string serialize_devices_json(const std::vector<rfl::audio::DeviceEndpointInfo>& devices) {
    std::ostringstream oss;
    oss << "{\"ok\":true,\"devices\":[";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        if (i > 0) oss << ",";
        oss << "{"
            << "\"id\":\"" << json_escape(wide_to_utf8(d.id)) << "\","
            << "\"friendlyName\":\"" << json_escape(wide_to_utf8(d.friendly_name)) << "\","
            << "\"description\":\"" << json_escape(wide_to_utf8(d.description)) << "\","
            << "\"enumerator\":\"" << json_escape(wide_to_utf8(d.enumerator_name)) << "\","
            << "\"pnpInstanceId\":\"" << json_escape(wide_to_utf8(d.pnp_instance_id)) << "\","
            << "\"bluetoothAddress\":\"" << json_escape(wide_to_utf8(d.bluetooth_address)) << "\","
            << "\"transport\":\"" << rfl::audio::to_string(d.transport) << "\","
            << "\"isBluetooth\":" << (d.is_bluetooth ? "true" : "false") << ","
            << "\"isActive\":" << (d.is_active ? "true" : "false") << ","
            << "\"isDefaultConsole\":" << (d.is_default_console ? "true" : "false") << ","
            << "\"isDefaultMultimedia\":" << (d.is_default_multimedia ? "true" : "false") << ","
            << "\"supportsAudioClient3\":" << (d.supports_audio_client3 ? "true" : "false") << ","
            << "\"batteryPercent\":" << d.battery_percent << ","
            << "\"sampleRate\":" << d.mix_format.sample_rate << ","
            << "\"channels\":" << d.mix_format.channels << ","
            << "\"sampleFormat\":\"" << rfl::audio::to_string(d.mix_format.sample_format) << "\","
            << "\"minPeriodFrames\":" << d.min_period_frames << ","
            << "\"defaultPeriodFrames\":" << d.default_period_frames
            << "}";
    }
    oss << "]}";
    return oss.str();
}

std::string serialize_status_json(const EngineStatusSnapshot& s) {
    std::ostringstream oss;
    oss << "{\"ok\":true,\"status\":{"
        << "\"isRunning\":" << (s.is_running ? "true" : "false") << ","
        << "\"mode\":\"" << rfl::audio::to_string(s.mode) << "\","
        << "\"captureKind\":\"" << (s.capture_kind == CaptureSourceKind::ProcessExcludeLoopback ? "ProcessExcludeLoopback" : "EndpointLoopback") << "\","
        << "\"defaultEndpointId\":\"" << json_escape(wide_to_utf8(s.default_endpoint_id)) << "\","
        << "\"engineSampleRate\":" << s.engine_sample_rate << ","
        << "\"engineChannels\":" << s.engine_channels << ","
        << "\"captureFrames\":" << s.capture_frames << ","
        << "\"masterVolume\":" << s.master_volume << ","
        << "\"masterMuted\":" << (s.master_muted ? "true" : "false") << ","
        << "\"osVolumeLinked\":" << (s.os_volume_linked ? "true" : "false") << ","
        << "\"note\":\"" << json_escape(s.note) << "\","
        << "\"outputs\":[";
    for (size_t i = 0; i < s.outputs.size(); ++i) {
        const auto& o = s.outputs[i];
        if (i > 0) oss << ",";
        oss << "{"
            << "\"endpointId\":\"" << json_escape(wide_to_utf8(o.endpoint_id)) << "\","
            << "\"friendlyName\":\"" << json_escape(wide_to_utf8(o.friendly_name)) << "\","
            << "\"transport\":\"" << rfl::audio::to_string(o.transport) << "\","
            << "\"state\":\"" << rfl::audio::to_string(o.state) << "\","
            << "\"sampleRate\":" << o.sample_rate << ","
            << "\"channels\":" << o.channels << ","
            << "\"usedAudioClient3\":" << (o.used_audio_client3 ? "true" : "false") << ","
            << "\"isMuted\":" << (o.is_muted ? "true" : "false") << ","
            << "\"volume\":" << o.volume << ","
            << "\"peakLinear\":" << o.peak_linear << ","
            << "\"manualDelayMs\":" << o.manual_delay_ms << ","
            << "\"bufferFillMs\":" << o.current_buffer_fill_ms << ","
            << "\"targetBufferMs\":" << o.target_buffer_ms << ","
            << "\"stackLatencyMs\":" << o.stack_latency_ms << ","
            << "\"devicePeriodMs\":" << o.device_period_ms << ","
            << "\"estimatedTotalLatencyMs\":" << o.estimated_total_latency_ms << ","
            << "\"resampleRatio\":" << o.resample_ratio << ","
            << "\"driftPpm\":" << o.drift_ppm << ","
            << "\"framesWritten\":" << o.frames_written << ","
            << "\"underrunEvents\":" << o.underrun_events << ","
            << "\"overrunEvents\":" << o.overrun_events << ","
            << "\"droppedFrames\":" << o.dropped_frames << ","
            << "\"reprimeEvents\":" << o.reprime_events << ","
            << "\"reconnectAttempts\":" << o.reconnect_attempts << ","
            << "\"lastHresult\":" << o.last_hresult << ","
            << "\"lastError\":\"" << json_escape(o.last_error) << "\""
            << "}";
    }
    oss << "]}}";
    return oss.str();
}

} // namespace

IpcServer::IpcServer(MultiOutputEngine& engine) : engine_(engine) {}

IpcServer::~IpcServer() {
    stop();
}

std::wstring IpcServer::default_pipe_name() {
    return L"\\\\.\\pipe\\RFL.AudioLink." + utf8_to_wide(get_current_user_sid_string());
}

bool IpcServer::start(std::wstring pipe_name) {
    stop();
    pipe_name_ = std::move(pipe_name);
    stop_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    accept_thread_ = std::thread(&IpcServer::accept_loop, this);
    return true;
}

void IpcServer::stop() {
    if (!running_.load(std::memory_order_acquire) && !accept_thread_.joinable()) {
        return;
    }
    stop_requested_.store(true, std::memory_order_release);

    // Unblock pending ConnectNamedPipe by briefly connecting and closing as current user.
    HANDLE wake = CreateFileW(
        pipe_name_.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (wake != INVALID_HANDLE_VALUE) {
        CloseHandle(wake);
    }

    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    running_.store(false, std::memory_order_release);
}

void IpcServer::accept_loop() {
    const std::string sid = get_current_user_sid_string();
    const std::string sddl = "D:(A;;GA;;;" + sid + ")(A;;GA;;;SY)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    SECURITY_ATTRIBUTES* sa_ptr = nullptr;

    if (ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = sd;
        sa.bInheritHandle = FALSE;
        sa_ptr = &sa;
    }

    while (!stop_requested_.load(std::memory_order_acquire)) {
        HANDLE pipe = CreateNamedPipeW(
            pipe_name_.c_str(),
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            65536,
            65536,
            0,
            sa_ptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(100);
            continue;
        }

        const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!connected || stop_requested_.load(std::memory_order_acquire)) {
            CloseHandle(pipe);
            continue;
        }

        handle_client(pipe);
        FlushFileBuffers(pipe);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }

    if (sd != nullptr) {
        LocalFree(sd);
    }
    running_.store(false, std::memory_order_release);
}

void IpcServer::handle_client(void* pipe_handle) {
    HANDLE pipe = static_cast<HANDLE>(pipe_handle);
    std::string pending;
    char buf[4096];

    while (!stop_requested_.load(std::memory_order_acquire)) {
        DWORD bytes_read = 0;
        const BOOL ok = ReadFile(pipe, buf, sizeof(buf), &bytes_read, nullptr);
        if (!ok || bytes_read == 0) {
            break;
        }
        pending.append(buf, bytes_read);

        size_t nl = 0;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }
            std::string reply = process_command(line);
            reply.push_back('\n');
            DWORD written = 0;
            WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &written, nullptr);
        }
    }
}

std::string IpcServer::process_command(const std::string& json_line) {
    std::string cmd;
    if (!json_get_string(json_line, "cmd", cmd)) {
        return "{\"ok\":false,\"error\":\"Missing 'cmd' field\"}";
    }

    if (cmd == "ping") {
        return "{\"ok\":true,\"version\":\"0.1.0\",\"service\":\"rfl_audio_host\"}";
    }

    if (cmd == "list_devices") {
        bool active_only = true;
        bool probe = false;
        json_get_bool(json_line, "activeOnly", active_only);
        json_get_bool(json_line, "probeClient3", probe);
        return serialize_devices_json(engine_.list_devices(active_only, probe));
    }

    if (cmd == "get_status") {
        return serialize_status_json(engine_.status());
    }

    if (cmd == "start") {
        std::string mode_str = "MirrorLoopback";
        json_get_string(json_line, "mode", mode_str);

        EngineStartRequest req{};
        if (mode_str == "TestTone") {
            req.mode = rfl::audio::EngineMode::TestTone;
        } else if (mode_str == "IndependentSplit") {
            req.mode = rfl::audio::EngineMode::IndependentSplit;
        } else {
            req.mode = rfl::audio::EngineMode::MirrorLoopback;
        }

        std::string capture_id;
        if (json_get_string(json_line, "captureEndpointId", capture_id)) {
            req.capture_endpoint_id = utf8_to_wide(capture_id);
        }

        double target_ms = 60.0;
        if (json_get_double(json_line, "targetBufferMs", target_ms)) {
            req.sync_config.target_buffer_ms = std::clamp(target_ms, 20.0, 250.0);
        }

        bool drift = true;
        if (json_get_bool(json_line, "enableDriftCompensation", drift)) {
            req.sync_config.enable_drift_compensation = drift;
        }

        const auto ids = json_get_string_array(json_line, "endpointIds");
        for (const auto& id : ids) {
            EngineOutputSelection sel{};
            sel.endpoint_id = utf8_to_wide(id);
            req.outputs.push_back(std::move(sel));
        }

        std::string err;
        if (!engine_.start(req, err)) {
            return "{\"ok\":false,\"error\":\"" + json_escape(err) + "\"}";
        }
        return serialize_status_json(engine_.status());
    }

    if (cmd == "stop") {
        engine_.stop();
        return serialize_status_json(engine_.status());
    }

    if (cmd == "add_output") {
        std::string id;
        if (!json_get_string(json_line, "endpointId", id)) {
            return "{\"ok\":false,\"error\":\"Missing endpointId\"}";
        }
        EngineOutputSelection sel{};
        sel.endpoint_id = utf8_to_wide(id);
        double vol = 1.0, delay = 0.0;
        bool muted = false;
        json_get_double(json_line, "volume", vol);
        json_get_double(json_line, "delayMs", delay);
        json_get_bool(json_line, "muted", muted);
        sel.volume = static_cast<float>(vol);
        sel.manual_delay_ms = delay;
        sel.muted = muted;

        std::string err;
        if (!engine_.add_output(sel, err)) {
            return "{\"ok\":false,\"error\":\"" + json_escape(err) + "\"}";
        }
        return "{\"ok\":true}";
    }

    if (cmd == "remove_output") {
        std::string id;
        if (!json_get_string(json_line, "endpointId", id)) {
            return "{\"ok\":false,\"error\":\"Missing endpointId\"}";
        }
        const bool removed = engine_.remove_output(utf8_to_wide(id));
        return removed ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Output not found\"}";
    }

    if (cmd == "set_volume") {
        std::string id;
        double vol = 1.0;
        if (!json_get_string(json_line, "endpointId", id) || !json_get_double(json_line, "volume", vol)) {
            return "{\"ok\":false,\"error\":\"Missing endpointId or volume\"}";
        }
        const bool ok = engine_.set_output_volume(utf8_to_wide(id), static_cast<float>(vol));
        return ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Output not found\"}";
    }

    if (cmd == "set_muted") {
        std::string id;
        bool muted = false;
        if (!json_get_string(json_line, "endpointId", id) || !json_get_bool(json_line, "muted", muted)) {
            return "{\"ok\":false,\"error\":\"Missing endpointId or muted\"}";
        }
        const bool ok = engine_.set_output_muted(utf8_to_wide(id), muted);
        return ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Output not found\"}";
    }

    if (cmd == "set_delay") {
        std::string id;
        double delay_ms = 0.0;
        if (!json_get_string(json_line, "endpointId", id) || !json_get_double(json_line, "delayMs", delay_ms)) {
            return "{\"ok\":false,\"error\":\"Missing endpointId or delayMs\"}";
        }
        const bool ok = engine_.set_output_delay_ms(utf8_to_wide(id), delay_ms);
        return ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Output not found\"}";
    }

    if (cmd == "set_master_volume") {
        double vol = 1.0;
        if (!json_get_double(json_line, "volume", vol)) {
            return "{\"ok\":false,\"error\":\"Missing volume\"}";
        }
        engine_.set_master_volume(static_cast<float>(vol));
        return "{\"ok\":true}";
    }

    if (cmd == "set_master_mute") {
        bool muted = false;
        if (!json_get_bool(json_line, "muted", muted)) {
            return "{\"ok\":false,\"error\":\"Missing muted\"}";
        }
        engine_.set_master_mute(muted);
        return "{\"ok\":true}";
    }

    if (cmd == "auto_sync") {
        const auto rep = engine_.run_auto_sync();
        std::ostringstream oss;
        oss << "{\"ok\":" << (rep.ok ? "true" : "false")
            << ",\"message\":\"" << json_escape(rep.message) << "\""
            << ",\"results\":[";
        for (size_t i = 0; i < rep.results.size(); ++i) {
            const auto& r = rep.results[i];
            if (i > 0) oss << ",";
            oss << "{"
                << "\"endpointId\":\"" << json_escape(wide_to_utf8(r.endpoint_id)) << "\","
                << "\"friendlyName\":\"" << json_escape(wide_to_utf8(r.friendly_name)) << "\","
                << "\"detected\":" << (r.detected ? "true" : "false") << ","
                << "\"measuredLatencyMs\":" << r.measured_latency_ms << ","
                << "\"appliedDelayMs\":" << r.applied_delay_ms << ","
                << "\"snr\":" << r.snr << ","
                << "\"note\":\"" << json_escape(r.note) << "\""
                << "}";
        }
        oss << "]}";
        return oss.str();
    }

    return "{\"ok\":false,\"error\":\"Unknown command: " + json_escape(cmd) + "\"}";
}

} // namespace rfl::win
