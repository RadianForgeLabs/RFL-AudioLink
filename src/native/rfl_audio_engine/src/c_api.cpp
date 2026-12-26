#include "rfl_audiolink/c_api.h"
#include "rfl/win/com_scope.hpp"
#include "rfl/win/multi_output_engine.hpp"

#include <cstring>
#include <new>
#include <sstream>
#include <string>

struct RflEngineHandle {
    rfl::win::MultiOutputEngine engine;
};

namespace {

char* dup_string(const std::string& s) {
    char* out = new (std::nothrow) char[s.size() + 1];
    if (out != nullptr) {
        std::memcpy(out, s.data(), s.size());
        out[s.size()] = '\0';
    }
    return out;
}

void write_error(char* buf, int buf_size, const std::string& err) {
    if (buf == nullptr || buf_size <= 0) {
        return;
    }
    const size_t n = std::min(static_cast<size_t>(buf_size - 1), err.size());
    std::memcpy(buf, err.data(), n);
    buf[n] = '\0';
}

} // namespace

extern "C" {

RFL_API RflEngineHandle* rfl_engine_create(void) {
    return new (std::nothrow) RflEngineHandle();
}

RFL_API void rfl_engine_destroy(RflEngineHandle* handle) {
    delete handle;
}

RFL_API char* rfl_engine_list_devices_json(RflEngineHandle* handle, int active_only, int probe_client3) {
    if (handle == nullptr) {
        return dup_string("[]");
    }
    const auto devices = handle->engine.list_devices(active_only != 0, probe_client3 != 0);
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        if (i > 0) oss << ",";
        oss << "{"
            << "\"id\":\"" << rfl::win::json_escape(rfl::win::wide_to_utf8(d.id)) << "\","
            << "\"friendlyName\":\"" << rfl::win::json_escape(rfl::win::wide_to_utf8(d.friendly_name)) << "\","
            << "\"transport\":\"" << rfl::audio::to_string(d.transport) << "\","
            << "\"isBluetooth\":" << (d.is_bluetooth ? "true" : "false") << ","
            << "\"isActive\":" << (d.is_active ? "true" : "false") << ","
            << "\"batteryPercent\":" << d.battery_percent << ","
            << "\"sampleRate\":" << d.mix_format.sample_rate << ","
            << "\"channels\":" << d.mix_format.channels << ","
            << "\"supportsAudioClient3\":" << (d.supports_audio_client3 ? "true" : "false")
            << "}";
    }
    oss << "]";
    return dup_string(oss.str());
}

RFL_API int rfl_engine_start(
    RflEngineHandle* handle,
    int mode,
    const char** endpoint_ids_utf8,
    int endpoint_count,
    double target_buffer_ms,
    char* error_buf,
    int error_buf_size) {
    if (handle == nullptr || endpoint_ids_utf8 == nullptr || endpoint_count <= 0) {
        write_error(error_buf, error_buf_size, "Invalid arguments to rfl_engine_start");
        return 0;
    }

    rfl::win::EngineStartRequest req{};
    if (mode == 0) {
        req.mode = rfl::audio::EngineMode::TestTone;
    } else if (mode == 2) {
        req.mode = rfl::audio::EngineMode::IndependentSplit;
    } else {
        req.mode = rfl::audio::EngineMode::MirrorLoopback;
    }
    req.sync_config.target_buffer_ms = target_buffer_ms > 0.0 ? target_buffer_ms : 60.0;

    for (int i = 0; i < endpoint_count; ++i) {
        if (endpoint_ids_utf8[i] != nullptr) {
            rfl::win::EngineOutputSelection sel{};
            sel.endpoint_id = rfl::win::utf8_to_wide(endpoint_ids_utf8[i]);
            req.outputs.push_back(std::move(sel));
        }
    }

    std::string err;
    if (!handle->engine.start(req, err)) {
        write_error(error_buf, error_buf_size, err);
        return 0;
    }
    return 1;
}

RFL_API void rfl_engine_stop(RflEngineHandle* handle) {
    if (handle != nullptr) {
        handle->engine.stop();
    }
}

RFL_API int rfl_engine_set_volume(RflEngineHandle* handle, const char* endpoint_id_utf8, float volume) {
    if (handle == nullptr || endpoint_id_utf8 == nullptr) {
        return 0;
    }
    return handle->engine.set_output_volume(rfl::win::utf8_to_wide(endpoint_id_utf8), volume) ? 1 : 0;
}

RFL_API int rfl_engine_set_muted(RflEngineHandle* handle, const char* endpoint_id_utf8, int muted) {
    if (handle == nullptr || endpoint_id_utf8 == nullptr) {
        return 0;
    }
    return handle->engine.set_output_muted(rfl::win::utf8_to_wide(endpoint_id_utf8), muted != 0) ? 1 : 0;
}

RFL_API int rfl_engine_set_delay_ms(RflEngineHandle* handle, const char* endpoint_id_utf8, double delay_ms) {
    if (handle == nullptr || endpoint_id_utf8 == nullptr) {
        return 0;
    }
    return handle->engine.set_output_delay_ms(rfl::win::utf8_to_wide(endpoint_id_utf8), delay_ms) ? 1 : 0;
}

RFL_API void rfl_engine_set_master_mute(RflEngineHandle* handle, int muted) {
    if (handle != nullptr) {
        handle->engine.set_master_mute(muted != 0);
    }
}

RFL_API char* rfl_engine_get_status_json(RflEngineHandle* handle) {
    if (handle == nullptr) {
        return dup_string("{}");
    }
    const auto s = handle->engine.status();
    std::ostringstream oss;
    oss << "{"
        << "\"isRunning\":" << (s.is_running ? "true" : "false") << ","
        << "\"mode\":\"" << rfl::audio::to_string(s.mode) << "\","
        << "\"captureFrames\":" << s.capture_frames << ","
        << "\"outputCount\":" << s.outputs.size()
        << "}";
    return dup_string(oss.str());
}

RFL_API void rfl_free_string(char* str) {
    delete[] str;
}

} // extern "C"
